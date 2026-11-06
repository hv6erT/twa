#include "twa/quickview.hpp"

#include <exception>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "talcite/pool.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "archives.hpp"
#include "loading.hpp"
#include "infosheet.hpp"
#include "posterpage.hpp"
#include "sheets.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

// How long the cursor rests on a thing before the quick view asks the disk about it, as Info waits:
// the arrows passing down a list must not send a reading, a decoding of a poster or the weighing of
// a folder to the disk for every row they cross.
constexpr std::chrono::milliseconds resting{250};

// The size of a folder tree, one folder at a time, in one loop: only the folders still to read are
// kept, not the whole tree, which under a drive or a share root runs to millions of entries (a chain
// of promises, one per folder, would keep them all until the end). Links are not followed, so a link
// back up does not loop. A folder that cannot be read adds nothing. Dropping the promise stops it
// between two folders.
talcite::Promise<std::uintmax_t> summed(std::filesystem::path root) {
    std::vector<std::filesystem::path> pending{std::move(root)};
    std::uintmax_t whole = 0;

    while (!pending.empty()) {
        const std::filesystem::path next = std::move(pending.back());

        pending.pop_back();

        std::vector<talcite::fs::Entry> found;

        try {
            found = co_await talcite::fs::list(next);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }

        for (const talcite::fs::Entry& each : found) {
            if (each.kind == talcite::fs::Kind::file) whole += each.size;
            else if (each.kind == talcite::fs::Kind::folder) pending.push_back(each.where);
        }
    }

    co_return whole;
}

}

// The quick view, like Quick view in Midnight Commander: it takes the place of the other panel and
// shows what is under the cursor of the active one. It does not know the panel: it gets `Pointed`, a
// copy of what is under the cursor, every time the panel says the cursor may have moved
// (`PointedEvent`).
//
// Three kinds of content share one box: the preview sheet (the same `Preview` as under F3, read the
// same way, through `headed` and `loaded`), a sheet of text with a picture above it, and an empty
// space with a caption (`..`, a place under This computer, a file that cannot be opened). The sheet
// shows a shelf item (its card with the poster in its corner, `PosterPage`, since a film on the
// shelf is shown by its card rather than its video bytes), a piece of music by its tags with its
// cover in the corner (`tracked`), and a folder by what it holds (`foldered`). The frame carries
// the name of what is being looked at.
//
// The latest cursor position wins: each new `look` drops the reading for the previous one, which
// cancels it, so scrolling quickly through a list does not leave a queue of files on the pool that
// nobody is looking at any more. And none starts before the cursor has rested on the thing for a
// moment (`resting`), so the arrows passing down a list send nothing to the disk at all.
QuickView::QuickView(talcite::Seam<talcite::ImageProvider> images, codecs::Readers readers)
    : images_(std::move(images)), readers_(std::move(readers)), holder_(std::make_shared<talcite::ui::Box>()),
      preview_(std::make_shared<Preview>()), poster_(std::make_shared<talcite::ui::Image>()),
      card_(std::make_shared<talcite::ui::Viewer>()), sheet_(std::make_shared<PosterPage>(card_, poster_)),
      empty_(std::make_shared<talcite::ui::Span>("")) {
    role("twa.panel");
    card_->role("twa.viewer");
    card_->wrapped(false);
    poster_->role("twa.image");
    empty_->justify(talcite::ui::Justify::center);

    children().add(holder_);

    hold(empty_);

    // A new room for the sheet, a new width or a picture come or gone: it is written for it.
    roomed_ = sheet_->on<RoomEvent>([this](RoomEvent&) {
        described();

        return true;
    });
}

// Cancels any reading still under way.
QuickView::~QuickView() {
    weighing_.reset();
    loading_.reset();
}

// The key of tidying up, for the sentence about a folder that looks like films; empty when the
// panels do not propose tidying up (`shelf.recognize` set to menu).
void QuickView::tidied_by(std::string key) {
    tidy_ = std::move(key);

    if (showing_ == Showing::folder) described();
}

// Puts `inside` into the box in place of what was there, unless it is already shown.
void QuickView::hold(const std::shared_ptr<talcite::ui::Node>& inside) {
    if (holder_->children().many() > 0 && holder_->children()[0] == inside) return;

    holder_->children().clear();
    holder_->children().add(inside);
}

// Whether the box shows the sheet of a shelf item.
bool QuickView::carded() const { return holder_->children().many() > 0 && holder_->children()[0] == sheet_; }

// Whether the box shows the empty space with a caption.
bool QuickView::blank() const { return holder_->children().many() > 0 && holder_->children()[0] == empty_; }

// A shelf item gets its sheet, an ordinary file the preview sheet, everything else the empty space
// with its name. The same file as a moment ago is not read a second time (the panel also sends
// `PointedEvent` for a lens result and for sizing, while the cursor stays put); the sheet, on the
// other hand, is compared by its text, since the card may have changed.
void QuickView::look(const Pointed& what) {
    // A member of an archive is no file to read: the view names it and says how to see it, and on
    // `..` what the archive is.
    if (what.archived) {
        if (what.upward || !what.entry) emptied({}, archives::stated(what.archived->archive));
        else emptied(talcite::fs::to_string(what.entry->where.filename()), Lang::instance().get("archive", "quick"));

        return;
    }

    if (what.item.has_value()) {
        shelved(*what.item, what.judgment);

        return;
    }

    if (!what.entry.has_value() || what.upward) {
        emptied({});

        return;
    }

    const talcite::fs::Entry& one = *what.entry;

    if (one.reach == talcite::fs::Kind::file) {
        if (readers_.meta.bound() && shelf::media(one.where) == shelf::Media::audio) tracked(one.where, one.modified);
        else filed(one.where);

        return;
    }

    if (one.reach == talcite::fs::Kind::folder) {
        foldered(one.where, one.modified);

        return;
    }

    emptied(talcite::fs::to_string(one.where.filename()));
}

// Cancels any reading and shows the empty space titled `title` with the caption `said`. What the
// view held goes with it, the poster and the card included, since a picture may take tens of
// megabytes and an open preview holds its file.
void QuickView::emptied(std::string title, std::string said) {
    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();
    item_.reset();
    judgment_.reset();
    showing_ = Showing::nothing;

    where_.clear();
    sheet_text_.clear();
    preview_->clear();
    poster_->clear();
    card_->hold(talcite::Bytes{});

    this->title(std::move(title));
    empty_->text(std::move(said));

    hold(empty_);
}

// An ordinary file, read the way F3 reads it: the announcement (name and size in the sheet's frame),
// the head, the choice between image and text, then the content. A file that cannot be opened is not
// reported in a window as under F3: the view follows the cursor, so windows would pop up from mere
// scrolling. A caption in the middle says it instead.
void QuickView::filed(const std::filesystem::path& where) {
    if (where == where_ && showing_ == Showing::file) return;

    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();

    where_ = where;
    showing_ = Showing::file;
    sheet_text_.clear();

    title(talcite::fs::to_string(where.filename()));
    preview_->await(where);
    hold(preview_);

    loading_.emplace(talcite::later(resting)
                         .then([where] { return headed(where); })
                         .here()
                         .then([this, where](Headed got) {
                             preview_->await(where, got.head);

                             return loaded(got, images_);
                         })
                         .here()
                         .then([this, where](Loaded made) {
                             if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                             else preview_->show(where, std::move(made.feed), std::move(made.head));
                         })
                         .recover([this, where](const std::exception&) {
                             emptied(talcite::fs::to_string(where.filename()),
                                     filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}));

                             where_ = where;
                             showing_ = Showing::file;
                         }));
}

// A shelf item: the poster and the card. The poster is read on the pool (the whole file, with the
// same limit as F3); without the image seam or without a poster the card takes all the room. The
// same item again only writes its card anew, which may have changed, and its verdict.
void QuickView::shelved(const shelf::Item& item, const std::optional<shelf::Judgment>& judgment) {
    const bool same = item.path == where_ && showing_ == Showing::shelf;

    where_ = item.path;
    showing_ = Showing::shelf;
    item_ = item;
    judgment_ = judgment;

    title(talcite::fs::to_string(item.path.filename()));
    hold(sheet_);

    if (same) {
        described();

        return;
    }

    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();
    preview_->clear();
    poster_->clear();
    sheet_text_.clear();

    described();

    if (item.poster.empty() || !images_.bound()) return;

    loading_.emplace(talcite::later(resting)
                         .then([poster = item.poster, images = images_] { return drawn(poster, images); })
                         .here()
                         .then([this](talcite::Figure figure) {
                             poster_->hold(std::move(figure));
                             poster_->play(true);
                         })
                         .recover([](const std::exception&) {}));
}

// A piece of music: its tags as a sheet (`sounded`) and its cover above it, the front one when there
// are several. Both are read on the pool; a file whose tags cannot be read is shown as any file is,
// and stays so until the file changes, rather than being tried again at every look.
void QuickView::tracked(const std::filesystem::path& where, std::chrono::sys_seconds changed) {
    if (where == where_ && changed == changed_ && (showing_ == Showing::track || showing_ == Showing::file)) return;

    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();

    where_ = where;
    changed_ = changed;
    showing_ = Showing::track;
    item_.reset();
    judgment_.reset();
    preview_->clear();
    poster_->clear();

    title(talcite::fs::to_string(where.filename()));
    sheet_text_.clear();
    described();
    hold(sheet_);

    const codecs::Meta meta = readers_.meta;
    const talcite::Seam<talcite::ImageProvider> images = images_;

    loading_.emplace(talcite::later(resting)
                         .then([meta, where] { return meta.described(where); })
                         .here()
                         .then([this, where, meta, images](talcite::meta::Description told) -> talcite::Promise<void> {
                             std::size_t which = 0;

                             for (std::size_t at = 0; at < told.pictures.size(); ++at)
                                 if (told.pictures[at].role == talcite::meta::Role::front) {
                                     which = at;

                                     break;
                                 }

                             const bool picturing = !told.pictures.empty() && images.bound() && told.pictures[which].size <= pictured;

                             told_ = std::move(told);

                             described();

                             if (!picturing) return talcite::ready();

                             return meta.pictured(where, which)
                                 .then([images](talcite::Bytes raw) {
                                     if (raw.size() > pictured || talcite::format_of(raw) == talcite::Format::none)
                                         throw std::runtime_error{"twa: not a picture"};

                                     return talcite::figured(std::move(raw), images);
                                 })
                                 .here()
                                 .then([this](talcite::Figure figure) {
                                     poster_->hold(std::move(figure));
                                     poster_->play(true);
                                 })
                                 .recover([](const std::exception&) {});
                         })
                         .recover([this, where](const std::exception&) { filed(where); }));
}

// A folder that is not a shelf item: how many files and folders it holds, read on the pool, its
// size once it is weighed (a separate job, since a large folder takes long), and for a folder outside
// any library that looks like films the same sentence as the panel's hint line when one enters it,
// so that one learns it before entering.
void QuickView::foldered(const std::filesystem::path& where, std::chrono::sys_seconds changed) {
    if (where == where_ && changed == changed_ && showing_ == Showing::folder) return;

    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();

    where_ = where;
    changed_ = changed;
    showing_ = Showing::folder;
    item_.reset();
    judgment_.reset();
    preview_->clear();
    poster_->clear();

    title(talcite::fs::to_string(where.filename()));
    sheet_text_.clear();
    described();
    hold(sheet_);

    const codecs::Xml xml = readers_.xml;

    loading_.emplace(
        talcite::later(resting)
            .then([where] { return talcite::fs::list(where); })
            .then([where, xml](std::vector<talcite::fs::Entry> listed) -> talcite::Promise<Contents> {
                Contents made;

                for (const talcite::fs::Entry& each : listed) {
                    const std::string name = talcite::fs::to_string(each.where.filename());
                    const bool folder = each.kind == talcite::fs::Kind::folder;

                    if (folder) ++made.folders;
                    else ++made.files;

                    if (!name.empty() && name.front() != '.' && (folder || shelf::media(each.where) == shelf::Media::video))
                        ++made.positions;
                }

                if (!shelf::promising(std::span<const talcite::fs::Entry>{listed})) return talcite::ready(made);

                return shelf::found(where, codecs::json()).then([where, xml, made](std::optional<shelf::Library> on) {
                    return talcite::run(talcite::io(), [where, xml, made, inside = on.has_value()]() {
                        Contents seen = made;

                        seen.films = !inside && shelf::inspected(where, xml).realm == shelf::Realm::film;

                        return seen;
                    });
                });
            })
            .here()
            .then([this, where](Contents made) {
                contents_ = made;

                described();

                weighing_.emplace(summed(where)
                                      .here()
                                      .then([this](std::uintmax_t size) {
                                          weight_ = size;

                                          described();
                                      })
                                      .recover([](const std::exception&) {}));
            })
            .recover([this, where](const std::exception&) {
                emptied(talcite::fs::to_string(where.filename()),
                        filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}));

                where_ = where;
                showing_ = Showing::folder;
            }));
}

// After a change of language: the sheet is written anew in it; a file has no words of its own.
void QuickView::reword() { described(); }

// The sheet of what is shown, from what is known of it so far, for the room the page gives it: a
// shelf item's card (`card_facts`), a piece of music's tags beside its cover, a folder's contents
// and size with the sentence about films; "reading" while nothing is known yet. The viewer takes it
// only when it changed, and stays scrolled where it was.
void QuickView::described() {
    if (showing_ != Showing::shelf && showing_ != Showing::track && showing_ != Showing::folder) return;

    const Lang& said = Lang::instance();
    const Room& room = sheet_->room();

    Facts facts;

    if (showing_ == Showing::shelf && item_) {
        card_facts(facts, *item_, judgment_, skin(), room);
    } else if (showing_ == Showing::track && told_) {
        for (const std::string& one : split(sounded(*told_, where_), '\n')) line(facts, inked(one));

        if (!facts.empty() && facts.back().text.text.empty()) facts.pop_back();

        beside_poster(facts, 0);
    } else if (showing_ == Showing::folder && contents_) {
        const Contents& one = *contents_;

        line(facts, inked(filled(said.counted(one.files, "quick", "files"), {std::to_string(one.files)}) + " · " +
                          filled(said.counted(one.folders, "quick", "folders"), {std::to_string(one.folders)})));

        if (weight_) line(facts, inked(said.get("info", "size") + ": " + spoken(*weight_)));

        if (one.films && !tidy_.empty()) {
            line(facts, {});
            paragraph(facts, filled(said.counted(one.positions, "panel", "proposal"), {std::to_string(one.positions), tidy_}), room);
        }
    } else {
        line(facts, inked(said.get("quick", "reading")));
    }

    const Written made = written(facts, room);

    if (made.text == sheet_text_) return;

    const bool again = !sheet_text_.empty();
    const std::optional<std::size_t> top = card_->first();

    sheet_text_ = made.text;

    card_->hold(talcite::bytes(sheet_text_));
    card_->marks().all(made.marks);

    if (again && top) card_->first(*top);
}

// Tab from the active panel moves the focus here, to whatever can be scrolled.
void QuickView::enter() {
    if (root() == nullptr) return;

    if (carded()) card_->focus();
    else if (!blank()) preview_->focus();
}

}
