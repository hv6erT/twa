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
#include "loading.hpp"
#include "sheets.hpp"

namespace twa::ui {

namespace {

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
// shows a shelf item (the poster above the card, since a film on the shelf is shown by its card
// rather than its video bytes), a piece of music by its tags and its cover (`tracked`), and a
// folder by what it holds (`foldered`). The frame carries the name of what is being looked at.
//
// The latest cursor position wins: each new `look` drops the reading for the previous one, which
// cancels it, so scrolling quickly through a list does not leave a queue of files on the pool that
// nobody is looking at any more.
QuickView::QuickView(talcite::Seam<talcite::ImageProvider> images, codecs::Readers readers)
    : images_(std::move(images)), readers_(std::move(readers)), holder_(std::make_shared<talcite::ui::Box>()),
      preview_(std::make_shared<Preview>()), sheet_(std::make_shared<talcite::ui::Column>()),
      poster_(std::make_shared<talcite::ui::Image>()), card_(std::make_shared<talcite::ui::Viewer>()),
      empty_(std::make_shared<talcite::ui::Span>("")) {
    role("twa.panel");
    card_->role("twa.viewer");
    card_->wrapped(true);
    poster_->role("twa.image");
    empty_->justify(talcite::ui::Justify::center);

    // The poster takes the upper half when there is one; otherwise the card has all the room.
    const auto above = std::make_shared<talcite::ui::Box>([this](talcite::ui::Size room) {
        return postered_ ? talcite::ui::Size{room.wide, room.high / 2} : talcite::ui::Size{room.wide, 0};
    });

    above->children().add(poster_);
    sheet_->children().add(above);
    sheet_->children().add(card_);

    children().add(holder_);

    hold(empty_);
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

    if (showing_ == Showing::folder) described_folder();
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
    if (what.item.has_value()) {
        shelved(*what.item);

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
    showing_ = Showing::nothing;

    where_.clear();
    sheet_text_.clear();
    preview_->clear();
    poster_->clear();
    card_->hold(talcite::Bytes{});
    postered_ = false;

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

    loading_.emplace(headed(where)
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
// same limit as F3); without the image seam or without a poster the card takes all the room.
void QuickView::shelved(const shelf::Item& item) {
    std::string text = sheet(item);

    if (item.path == where_ && showing_ == Showing::shelf && text == sheet_text_) return;

    const bool same = item.path == where_ && showing_ == Showing::shelf;

    where_ = item.path;
    showing_ = Showing::shelf;
    sheet_text_ = std::move(text);

    title(talcite::fs::to_string(item.path.filename()));
    card_->hold(talcite::bytes(sheet_text_));
    hold(sheet_);

    if (same) return;

    loading_.reset();
    weighing_.reset();
    contents_.reset();
    weight_.reset();
    told_.reset();
    preview_->clear();
    poster_->clear();

    postered_ = !item.poster.empty() && images_.bound();

    if (!postered_) return;

    loading_.emplace(drawn(item.poster, images_)
                         .here()
                         .then([this](talcite::Figure figure) {
                             poster_->hold(std::move(figure));
                             poster_->play(true);
                         })
                         .recover([this](const std::exception&) { postered_ = false; }));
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
    preview_->clear();
    poster_->clear();
    postered_ = false;

    title(talcite::fs::to_string(where.filename()));

    sheet_text_ = Lang::instance().get("quick", "reading");
    card_->hold(talcite::bytes(sheet_text_));
    hold(sheet_);

    const codecs::Meta meta = readers_.meta;
    const talcite::Seam<talcite::ImageProvider> images = images_;

    loading_.emplace(meta.described(where)
                         .here()
                         .then([this, where, meta, images](talcite::meta::Description told) -> talcite::Promise<void> {
                             sheet_text_ = sounded(told, where);
                             card_->hold(talcite::bytes(sheet_text_));

                             std::size_t which = 0;

                             for (std::size_t at = 0; at < told.pictures.size(); ++at)
                                 if (told.pictures[at].role == talcite::meta::Role::front) {
                                     which = at;

                                     break;
                                 }

                             const bool picturing = !told.pictures.empty() && images.bound() && told.pictures[which].size <= pictured;

                             told_ = std::move(told);

                             if (!picturing) return talcite::ready();

                             postered_ = true;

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
                                 .recover([this](const std::exception&) { postered_ = false; });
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
    preview_->clear();
    poster_->clear();
    postered_ = false;

    title(talcite::fs::to_string(where.filename()));

    sheet_text_ = Lang::instance().get("quick", "reading");
    card_->hold(talcite::bytes(sheet_text_));
    hold(sheet_);

    const codecs::Xml xml = readers_.xml;

    loading_.emplace(
        talcite::fs::list(where)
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

                described_folder();

                weighing_.emplace(summed(where)
                                      .here()
                                      .then([this](std::uintmax_t size) {
                                          weight_ = size;

                                          described_folder();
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

// After a change of language: the sheet of a folder or of a piece of music is written anew in it.
// A shelf item's card is compared by its text at the next look, and a file has no words of its own.
void QuickView::reword() {
    if (showing_ == Showing::folder) described_folder();

    if (showing_ == Showing::track && told_) {
        sheet_text_ = sounded(*told_, where_);
        card_->hold(talcite::bytes(sheet_text_));
    }
}

// The sheet of a folder from what is known of it so far.
void QuickView::described_folder() {
    if (!contents_) return;

    const Lang& said = Lang::instance();
    const Contents& one = *contents_;

    sheet_text_ = filled(said.counted(one.files, "quick", "files"), {std::to_string(one.files)}) + " · " +
                  filled(said.counted(one.folders, "quick", "folders"), {std::to_string(one.folders)}) + "\n";

    if (weight_) sheet_text_ += said.get("info", "size") + ": " + spoken(*weight_) + "\n";

    if (one.films && !tidy_.empty())
        sheet_text_ += "\n" + filled(said.counted(one.positions, "panel", "proposal"), {std::to_string(one.positions), tidy_}) + "\n";

    card_->hold(talcite::bytes(sheet_text_));
}

// Tab from the active panel moves the focus here, to whatever can be scrolled.
void QuickView::enter() {
    if (root() == nullptr) return;

    if (carded()) card_->focus();
    else if (!blank()) preview_->focus();
}

}
