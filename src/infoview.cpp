#include "twa/infoview.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/ascii.hpp"
#include "talcite/bytes.hpp"
#include "talcite/pool.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/listings.hpp"
#include "twa/plan.hpp"
#include "twa/recall.hpp"

#include "census.hpp"
#include "infosheet.hpp"
#include "lanes.hpp"
#include "loading.hpp"
#include "posterpage.hpp"
#include "prose.hpp"
#include "tagged.hpp"

namespace twa::ui {

// What Info knows of the thing it is showing, and the work still under way for it. A new thing gets
// a new state: the old one goes with all its work, which cancels it, so nothing that comes late for
// a thing no longer shown lands on the new one.
struct InfoState {
    Pointed pointed;
    std::filesystem::path subject;
    std::chrono::sys_seconds changed{};
    bool upward = false;
    bool live = false;
    std::optional<talcite::fs::Volume> volume;
    std::string owner;
    std::string group;
    std::optional<talcite::fs::Entry> folder;
    std::optional<FolderCount> contents;
    std::optional<std::uintmax_t> weight;
    bool weighing = false;
    bool listing = false;
    std::optional<shelf::Look> look;
    std::optional<Prose> prose;
    std::optional<shelf::Library> library;
    std::optional<Census> census;
    bool censusing = false;
    std::optional<std::vector<shelf::Episode>> episodes;
    Pictures pictures;
    bool seriesing = false;
    std::vector<Song> songs;
    bool singing = false;
    bool reading = false;
    bool resting = false;
    std::size_t beat = 0;
    Written written;
    std::optional<talcite::Promise<void>> rest;
    std::optional<talcite::Promise<void>> volumed;
    std::optional<talcite::Promise<void>> owned;
    std::optional<talcite::Promise<void>> grouped;
    std::optional<talcite::Promise<void>> entered;
    std::optional<talcite::Promise<void>> listed;
    std::optional<talcite::Promise<void>> weighed;
    std::optional<talcite::Promise<void>> looked;
    std::optional<talcite::Promise<void>> found;
    std::optional<talcite::Promise<void>> counted;
    std::optional<talcite::Promise<void>> series;
    std::optional<talcite::Promise<void>> sung;
    std::optional<talcite::Promise<void>> drawn;
    std::optional<talcite::Promise<void>> beating;
};

namespace {

// How often the turning glyph turns while something is counted.
constexpr std::chrono::milliseconds pacing{100};

// How long the cursor rests on a thing before Info asks the disk about it.
constexpr std::chrono::milliseconds resting{250};

// How many entries of a library's root the census scans in one pool job, as the panel does.
constexpr std::size_t portion = 24;

// What the census needs of one video: its entry (the size) and what the tag reader says of it (the
// picture), without the listing of its folder, which tells only the subtitles beside it; nothing
// when it cannot be read.
talcite::Promise<std::optional<shelf::Look>> glanced(std::filesystem::path video, codecs::Meta meta) {
    try {
        const talcite::fs::Entry one = co_await talcite::fs::entry(video);

        co_return co_await shelf::looked(one, {}, std::move(meta));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    co_return std::nullopt;
}

// What a pointing is about: the folder for `..`, the item, the entry, the place.
[[nodiscard]] std::filesystem::path subject_of(const Pointed& what) {
    if (what.upward) return what.folder;

    if (what.item) return what.item->path;

    if (what.entry) return what.entry->where;

    if (what.place) return what.place->where;

    return {};
}

// Whether the file is a PDF document, by its name: the content decides only once it is read.
[[nodiscard]] bool documented(const std::filesystem::path& where) {
    const std::string ending = talcite::ascii::lowered(talcite::fs::to_string(where.extension()));

    return ending == ".pdf";
}

// A button of the sheet chosen, with the mouse or with Enter: the view turns it into a change of
// the thing it shows (`ChangeEvent`).
class ChosenEvent : public talcite::ui::Event {
public:
    // The change of the button chosen.
    explicit ChosenEvent(Change what) : what_(what) {}

    // The change of the button chosen.
    [[nodiscard]] Change what() const { return what_; }

private:
    Change what_;
};

}

// The text of Info with the buttons of what can be changed in it (`Chance`). Without the focus it
// is a viewer like any other. With the focus, and with buttons on the sheet, Up and Down go from
// button to button, in their order on the sheet, the chosen one in its own role, and Enter chooses
// it; the other keys scroll as in any viewer. A click on a button chooses it, with or without the
// focus. A choice is announced (`ChosenEvent`), not carried out: the sheet does not know the thing.
class Sheet final : public talcite::ui::Viewer {
public:
    // The marks of the sheet and its buttons, with the text the view has just given the viewer. The
    // chosen button stays the same one by its place in the order while there are as many; else the
    // first.
    void marked(std::vector<talcite::ui::Mark> given, std::vector<Chance> chances) {
        if (chances.size() != chances_.size()) at_ = 0;

        base_ = std::move(given);
        chances_ = std::move(chances);

        shown();
    }

    // Another thing: the first of its buttons will be the chosen one.
    void restart() { at_ = 0; }

    // The buttons of the sheet, in their order.
    [[nodiscard]] const std::vector<Chance>& chances() const { return chances_; }

    // The chosen button's place in the order.
    [[nodiscard]] std::size_t chosen() const { return at_; }

protected:
    using talcite::ui::Viewer::handle;

    // Up, Down and Enter among the buttons while there are any; all the rest as in a viewer.
    bool handle(talcite::ui::KeyEvent& what) override {
        const talcite::ui::Mods mods = what.mods();
        const talcite::ui::Code code = what.key().code();

        if (chances_.empty() || mods.ctrl || mods.alt || mods.shift) return Viewer::handle(what);

        if (code == talcite::ui::Code::up || code == talcite::ui::Code::down) {
            if (code == talcite::ui::Code::up && at_ > 0) --at_;
            if (code == talcite::ui::Code::down && at_ + 1 < chances_.size()) ++at_;

            (void)reveal(talcite::ui::Place{chances_[at_].line, chances_[at_].from});

            shown();

            return true;
        }

        if (code == talcite::ui::Code::enter) {
            (void)trigger(ChosenEvent{chances_[at_].what});

            return true;
        }

        return Viewer::handle(what);
    }

    // A left click on a button chooses it; anywhere else it is a click on a viewer.
    bool handle(talcite::ui::ClickEvent& what) override {
        if (what.button() == talcite::ui::Mouse::left && !what.mods().ctrl) {
            if (const std::optional<talcite::ui::Place> place = place_of(local(what.where()))) {
                for (std::size_t which = 0; which < chances_.size(); ++which) {
                    const Chance& one = chances_[which];

                    if (one.line != place->line || place->byte < one.from || place->byte >= one.upto) continue;

                    at_ = which;

                    if (root() != nullptr) focus();

                    shown();

                    (void)trigger(ChosenEvent{one.what});

                    return true;
                }
            }
        }

        return Viewer::handle(what);
    }

    // The chosen button shows only while the sheet has the focus.
    bool handle(talcite::ui::FocusEvent& what) override {
        const bool made = talcite::ui::Node::handle(what);

        shown();

        return made;
    }

    // The same when the focus leaves.
    bool handle(talcite::ui::UnfocusEvent& what) override {
        const bool made = talcite::ui::Node::handle(what);

        shown();

        return made;
    }

private:
    // The sheet's own marks, and over them the chosen button in its role while focused.
    void shown() {
        std::vector<talcite::ui::Mark> made = base_;

        if (focused() && at_ < chances_.size()) {
            const Chance& one = chances_[at_];

            made.push_back(talcite::ui::Mark{one.line, one.from, one.upto, "twa.info.chosen"});
        }

        marks().all(made);
    }

    std::vector<talcite::ui::Mark> base_;
    std::vector<Chance> chances_;
    std::size_t at_ = 0;
};

// Info, like Info in MC: in place of the other panel it tells about what is under the active
// panel's cursor, in sections, each with what is known of the thing by now (`infosheet.cpp` writes
// them). A file: its entry, the picture, sound and subtitles of a video, the tags and the sampling
// of a piece of music with the album it belongs to, the pages and fonts of a PDF document, how a
// text is written; a folder: what it holds and how large it is; a shelf item: first what it is,
// beside its poster in the upper left corner (`PosterPage`), then its plot and the file of its
// content, and only then its folder; a series: also its seasons and the pictures of its episodes;
// the root of a library (pointed at, or `..` inside it): the census of the library. Last comes the
// volume.
//
// Part comes at once from the entry; the rest is read on the pool and added as it arrives, the
// slow sums (the size of a folder, the census, the episodes) one step after another with a turning
// glyph, so the window is never empty while it counts.
InfoView::InfoView(codecs::Readers readers, talcite::Seam<talcite::ImageProvider> images)
    : Frame(Lang::instance().get("info", "title")), readers_(std::move(readers)), images_(std::move(images)),
      sheet_(std::make_shared<Sheet>()), viewer_(sheet_), poster_(std::make_shared<talcite::ui::Image>()),
      page_(std::make_shared<PosterPage>(viewer_, poster_)), state_(std::make_unique<InfoState>()) {
    role("twa.panel");
    viewer_->role("twa.viewer");
    viewer_->wrapped(false);
    poster_->role("twa.image");

    children().add(page_);

    // A button chosen on the sheet is a change of the thing shown: the screen opens its window.
    chosen_ = sheet_->on<ChosenEvent>([this](ChosenEvent& what) {
        if (state_->live) (void)trigger(ChangeEvent{what.what(), state_->pointed});

        return true;
    });

    // A new room for the text, a new width or a poster come or gone: the sheet is written for it.
    roomed_ = page_->on<RoomEvent>([this](RoomEvent&) {
        told();

        return true;
    });
}

// Drops the state with all its work first, so that none of it comes back into a dead view.
InfoView::~InfoView() { state_.reset(); }

// The text of the sheet now shown.
const std::string& InfoView::text() const { return state_->written.text; }

// Whether something is still being counted: the size or the contents of a folder, the census of
// a library, the episodes of a series, the tracks of an album.
bool InfoView::counting() const {
    const InfoState& kept = *state_;

    return kept.weighing || kept.listing || kept.censusing || kept.seriesing || kept.singing;
}

// Whether anything about the thing is still under way: something counted, the file read for its
// picture, its sound, its document or its text, or the rest before the disk is asked.
bool InfoView::reading() const { return counting() || state_->reading || state_->resting; }

// Where the libraries' memory lives on this computer (the program's cache), for the census that
// scans a library itself; empty means no memory, and every NFO is read.
void InfoView::recall_at(std::filesystem::path folder) { recall_folder_ = std::move(folder); }

// Shows what the panel now points at. The same thing as before (the panel also says `PointedEvent`
// for a lens result and for weighing) is only written again, with what the panel now knows of it;
// another thing starts anew.
void InfoView::look(const Pointed& what) {
    const std::filesystem::path subject = subject_of(what);
    const std::chrono::sys_seconds changed = what.entry ? what.entry->modified : std::chrono::sys_seconds{};

    if (state_->live && subject == state_->subject && what.upward == state_->upward && changed == state_->changed) {
        state_->pointed = what;

        if (state_->census && !what.verdicts.empty()) {
            state_->census->verdicts.clear();

            for (const shelf::Verdict one : what.verdicts) ++state_->census->verdicts[one];
        }

        counted_from(what);
        told();

        return;
    }

    state_ = std::make_unique<InfoState>();
    state_->pointed = what;
    state_->subject = subject;
    state_->changed = changed;
    state_->upward = what.upward;
    state_->live = !subject.empty() && (what.entry || what.item || what.upward);

    poster_->clear();
    sheet_->restart();

    noted();
    rested();
    told();
}

// What the panel already knows of the thing, without the disk: the entry of a folder, and the
// size of an item the panel has weighed.
void InfoView::noted() {
    InfoState& kept = *state_;

    if (!kept.live || kept.pointed.upward) return;

    const Pointed& what = kept.pointed;

    if (what.item) {
        if (what.entry && what.entry->kind == talcite::fs::Kind::folder) {
            kept.folder = what.entry;
            kept.weight = what.item->size;
        }

        return;
    }

    if (what.entry && what.entry->reach == talcite::fs::Kind::folder) kept.folder = what.entry;
}

// The disk is asked only once the cursor has rested on the thing for a moment (`resting`): the
// arrows passing down a list must not send the weighing of a folder, the census of a library and
// the reading of a video to the disk for every row they cross. On a network share those requests
// queue at the server before the other panel's own, and that panel stops getting its folders.
// Inside an archive there is nothing to ask the disk: the archive told everything (`told`).
void InfoView::rested() {
    InfoState& kept = *state_;

    if (!kept.live || kept.pointed.archived) return;

    kept.resting = true;
    kept.rest.emplace(talcite::later(resting).here().then([this] {
        state_->resting = false;

        began();
        told();
    }));
}

// Starts the reading for a new thing: the volume and the owner always, then by what it is: the
// folder a panel stands in, an item of a library, a folder, a film or a song, a document with a
// description, or a text.
void InfoView::began() {
    InfoState& kept = *state_;

    if (!kept.live) return;

    const Pointed& what = kept.pointed;
    const std::filesystem::path where = kept.subject;

    kept.volumed.emplace(talcite::fs::mounted(where)
                             .then([](std::filesystem::path root) { return talcite::fs::volume(root); })
                             .here()
                             .then([this](talcite::fs::Volume got) {
                                 state_->volume = std::move(got);

                                 told();
                             })
                             .recover([](const std::exception&) {}));

    if (what.upward) {
        kept.entered.emplace(talcite::fs::entry(where)
                                 .here()
                                 .then([this](talcite::fs::Entry got) {
                                     owned(got);
                                     state_->folder = std::move(got);

                                     told();
                                 })
                                 .recover([](const std::exception&) {}));

        folder_of(where, true);
        library_of(where);

        return;
    }

    if (what.entry) owned(*what.entry);

    if (what.item) return item_began(*what.item, what.entry && what.entry->kind == talcite::fs::Kind::folder);

    if (!what.entry) return;

    const talcite::fs::Entry& one = *what.entry;

    if (one.reach == talcite::fs::Kind::folder) {
        folder_of(one.where, true);
        library_of(one.where);

        return;
    }

    if (one.reach != talcite::fs::Kind::file) return;

    const shelf::Media media = shelf::media(one.where);

    if (media == shelf::Media::video || media == shelf::Media::audio) {
        looked_at(one.where);

        if (media == shelf::Media::audio) sung_in(one.where.parent_path());

        return;
    }

    if (documented(one.where) && readers_.meta.bound()) return described_at(one.where);

    prosed(one.where);
}

// The names of the entry's owner and group, each when the entry has one, asked on the pool.
void InfoView::owned(const talcite::fs::Entry& one) {
    if (one.owner) {
        state_->owned.emplace(talcite::fs::owner(*one.owner)
                                  .here()
                                  .then([this](std::string got) {
                                      state_->owner = std::move(got);

                                      told();
                                  })
                                  .recover([](const std::exception&) {}));
    }

    if (one.group) {
        state_->grouped.emplace(talcite::fs::group(*one.group)
                                    .here()
                                    .then([this](std::string got) {
                                        state_->group = std::move(got);

                                        told();
                                    })
                                    .recover([](const std::exception&) {}));
    }
}

// An item of a library: its folder when it has one of its own (`boxed`), its poster, a series' or
// an album's own reading, the streams of its film or song, and the album of a single track.
void InfoView::item_began(const shelf::Item& item, bool boxed) {
    InfoState& kept = *state_;

    if (boxed) folder_of(item.path, !item.size);

    if (!item.poster.empty() && images_.bound()) {
        kept.drawn.emplace(drawn(item.poster, images_)
                               .here()
                               .then([this](talcite::Figure figure) {
                                   poster_->hold(std::move(figure));
                                   poster_->play(true);
                               })
                               .recover([](const std::exception&) {}));
    }

    if (item.card.identity.kind == shelf::Kind::series) {
        kept.seriesing = true;
        kept.series.emplace(seriesed(item).recover([this](const std::exception&) {
            state_->seriesing = false;

            told();
        }));
    }

    if (item.card.identity.kind == shelf::Kind::album) sung_in(item.path);

    const shelf::Media media = item.content.empty() ? shelf::Media::other : shelf::media(item.content);

    if (media == shelf::Media::video || media == shelf::Media::audio) looked_at(item.content);

    if (media == shelf::Media::audio && item.card.identity.kind == shelf::Kind::track) sung_in(item.content.parent_path());
}

// The streams of a film or a song (`shelf::looked`), read on the pool.
void InfoView::looked_at(const std::filesystem::path& one) {
    state_->reading = true;
    state_->looked.emplace(shelf::looked(one, readers_.meta)
                               .here()
                               .then([this](shelf::Look got) {
                                   state_->look = std::move(got);
                                   state_->reading = false;

                                   told();
                               })
                               .recover([this](const std::exception&) {
                                   state_->reading = false;

                                   told();
                               }));
}

// The album in a folder (`sung`), read on the pool.
void InfoView::sung_in(const std::filesystem::path& folder) {
    state_->singing = true;
    state_->sung.emplace(sung(folder).recover([this](const std::exception&) {
        state_->singing = false;

        told();
    }));
}

// The description of a document the reader of metadata knows (a PDF and its kin).
void InfoView::described_at(const std::filesystem::path& one) {
    state_->reading = true;
    state_->looked.emplace(readers_.meta.described(one)
                               .here()
                               .then([this, one](talcite::meta::Description got) {
                                   shelf::Look made;

                                   made.name = one;
                                   made.told = std::move(got);
                                   state_->look = std::move(made);
                                   state_->reading = false;

                                   told();
                               })
                               .recover([this](const std::exception&) {
                                   state_->reading = false;

                                   told();
                               }));
}

// The sums of a text (`prose_of`), read on the pool.
void InfoView::prosed(const std::filesystem::path& one) {
    state_->reading = true;
    state_->looked.emplace(prose_of(one)
                               .here()
                               .then([this](std::optional<Prose> got) {
                                   state_->prose = std::move(got);
                                   state_->reading = false;

                                   told();
                               })
                               .recover([this](const std::exception&) {
                                   state_->reading = false;

                                   told();
                               }));
}

// What a folder holds, read on the pool, and its size, weighed as a separate job, since a large
// folder takes long; without `weigh` its size is known already.
void InfoView::folder_of(const std::filesystem::path& where, bool weigh) {
    InfoState& kept = *state_;

    kept.listing = true;
    kept.listed.emplace(talcite::fs::list(where)
                            .here()
                            .then([this](std::vector<talcite::fs::Entry> listed) {
                                FolderCount made;

                                for (const talcite::fs::Entry& each : listed) {
                                    if (each.kind == talcite::fs::Kind::folder) ++made.folders;
                                    else ++made.files;
                                }

                                state_->contents = made;
                                state_->listing = false;

                                told();
                            })
                            .recover([this](const std::exception&) {
                                state_->listing = false;

                                told();
                            }));

    if (!weigh) return;

    kept.weighing = true;
    kept.weighed.emplace(shelf::weighed(where)
                             .here()
                             .then([this](std::uintmax_t size) {
                                 state_->weight = size;
                                 state_->weighing = false;

                                 told();
                             })
                             .recover([this](const std::exception&) {
                                 state_->weighing = false;

                                 told();
                             }));
}

// Whether the folder is the root of a library; if it is, its census starts.
void InfoView::library_of(const std::filesystem::path& where) {
    state_->found.emplace(shelf::found(where, codecs::json())
                              .here()
                              .then([this, where](std::optional<shelf::Library> on) {
                                  if (!on || on->root.lexically_normal() != where.lexically_normal()) return;

                                  InfoState& kept = *state_;

                                  kept.library = *on;
                                  kept.census = Census{};

                                  for (const shelf::Verdict one : kept.pointed.verdicts) ++kept.census->verdicts[one];

                                  kept.censusing = true;

                                  counted_from(kept.pointed);
                                  told();
                              })
                              .recover([](const std::exception&) {}));
}

// The census starts from the items of the root once they are known. On `..` of the root the panel
// beside has scanned it already: its items come with the pointing, and while its scan still runs
// the census waits for them (`look` brings the next pointing here). A root pointed at from outside,
// or one whose scan the panel gave up, the census scans itself (`scanned_root`). Once started, it
// is not started again.
void InfoView::counted_from(const Pointed& what) {
    InfoState& kept = *state_;

    if (!kept.library || !kept.census || kept.counted) return;

    const bool beside = what.upward && what.folder.lexically_normal() == kept.library->root.lexically_normal();

    if (beside && !what.items && what.scanning) return;

    kept.counted.emplace(censused(*kept.library, beside ? what.items : nullptr).recover([this](const std::exception&) {
        state_->censusing = false;

        told();
    }));
}

// The items of a library's root, scanned in portions as the panel scans them, each a pool job, so
// that the census stops at the next portion when Info shows something else, rather than finishing
// a scan of the whole root on the share. The folders are read once through one store of listings,
// and the NFOs the library's memory holds unchanged are not read again.
talcite::Promise<std::vector<shelf::Item>> InfoView::scanned_root(shelf::Library library) {
    codecs::Readers readers = readers_;

    readers.listings = std::make_shared<shelf::Listings>();

    const std::filesystem::path file = shelf::recall_file(recall_folder_, library.root);
    const codecs::Json json = codecs::json();

    const auto listed = std::make_shared<const std::vector<talcite::fs::Entry>>(co_await talcite::fs::list(library.root).here());
    const auto kept = std::make_shared<const shelf::Recall>(
        file.empty() ? shelf::Recall{} : co_await talcite::run(talcite::io(), [file, json] { return shelf::read_recall(file, json); }).here());

    std::vector<shelf::Item> made;

    for (std::size_t at = 0; at < listed->size(); at += portion) {
        const std::size_t end = std::min(at + portion, listed->size());

        std::vector<talcite::fs::Entry> these(listed->begin() + static_cast<std::ptrdiff_t>(at), listed->begin() + static_cast<std::ptrdiff_t>(end));

        shelf::Scanned got = co_await talcite::run(talcite::io(), [library, readers, listed, these = std::move(these), kept] {
                                 return shelf::scanned(library.root, *listed, these, library, readers, *kept);
                             }).here();

        made.insert(made.end(), std::make_move_iterator(got.items.begin()), std::make_move_iterator(got.items.end()));
    }

    co_return made;
}

// The census of a library, step by step on the loop, each step read on the pool: the items (from
// the panel, or scanned in portions), the history, the episodes of each series, then the picture of
// every video, one after another. A step that fails adds nothing and the census goes on;
// cancelling it (another thing is shown) stops it at the next step.
talcite::Promise<void> InfoView::censused(shelf::Library library, std::shared_ptr<const std::vector<shelf::Item>> items) {
    const codecs::Readers readers = readers_;

    if (!items) items = std::make_shared<const std::vector<shelf::Item>>(co_await scanned_root(library));

    std::vector<std::pair<std::filesystem::path, shelf::Kind>> videos;
    std::vector<shelf::Item> series;

    for (const shelf::Item& one : *items) {
        counted(*state_->census, one);

        if (one.card.identity.kind == shelf::Kind::series) series.push_back(one);
        else if (!one.content.empty() && shelf::media(one.content) == shelf::Media::video) videos.emplace_back(one.content, one.card.identity.kind);
    }

    state_->census->listed = true;
    state_->census->pictures.total = videos.size();

    told();

    try {
        const std::vector<shelf::Entry> history = co_await shelf::History{library.root, codecs::json()}.entries().here();

        counted(*state_->census, history);
        told();
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    for (const shelf::Item& one : series) {
        try {
            const std::vector<shelf::Episode> episodes = co_await shelf::episodes(one, library, readers).here();

            counted(*state_->census, episodes);

            for (const shelf::Episode& each : episodes) videos.emplace_back(each.video, shelf::Kind::episode);

            state_->census->pictures.total = videos.size();

            told();
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }

    // The pictures a few at a time (`lanes`): on a network share every video costs a few round
    // trips and a read of its header, and the server answers several requests in the time of one.
    for (std::size_t from = 0; from < videos.size(); from += lanes) {
        std::vector<talcite::Promise<std::optional<shelf::Look>>> batch;

        for (std::size_t at = from; at < std::min(videos.size(), from + lanes); ++at) batch.push_back(glanced(videos[at].first, readers.meta));

        const std::vector<std::optional<shelf::Look>> looks = co_await talcite::all(std::move(batch)).here();

        for (std::size_t at = 0; at < looks.size(); ++at) {
            if (looks[at]) counted(*state_->census, *looks[at], videos[from + at].second);
            else ++state_->census->pictures.looked;
        }

        told();
    }

    state_->censusing = false;

    told();
}

// The episodes of a series and then the picture of each of them, one after another.
talcite::Promise<void> InfoView::seriesed(shelf::Item item) {
    const codecs::Readers readers = readers_;
    const std::optional<shelf::Library> library = co_await shelf::found(item.path, codecs::json()).here();

    if (!library) {
        state_->seriesing = false;

        told();

        co_return;
    }

    const std::vector<shelf::Episode> episodes = co_await shelf::episodes(item, *library, readers).here();

    state_->episodes = episodes;
    state_->pictures.total = episodes.size();

    told();

    for (const shelf::Episode& one : episodes) {
        try {
            const shelf::Look look = co_await shelf::looked(one.video, readers.meta).here();

            counted(state_->pictures, look);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
            ++state_->pictures.looked;
        }

        told();
    }

    state_->seriesing = false;

    told();
}

// The tracks of an album: the sound files of its folder in the order of their names, then the
// title and running time of each from its tags, one after another.
talcite::Promise<void> InfoView::sung(std::filesystem::path folder) {
    const codecs::Meta meta = readers_.meta;

    std::vector<talcite::fs::Entry> listed = co_await talcite::fs::list(folder).here();

    std::sort(listed.begin(), listed.end(), [](const talcite::fs::Entry& one, const talcite::fs::Entry& two) { return one.where < two.where; });

    for (const talcite::fs::Entry& each : listed)
        if (each.kind == talcite::fs::Kind::file && shelf::media(each.where) == shelf::Media::audio)
            state_->songs.push_back(Song{each.where, talcite::fs::to_string(each.where.stem()), std::nullopt, each.size});

    told();

    for (std::size_t at = 0; at < state_->songs.size() && meta.bound(); ++at) {
        const std::filesystem::path where = state_->songs[at].where;

        try {
            const talcite::meta::Description told_of = co_await meta.described(where).here();
            const shelf::Tagged tags = shelf::tags_of(told_of);

            Song& one = state_->songs[at];

            if (!tags.title.empty()) one.title = tags.title;

            one.length = told_of.properties.duration ? told_of.properties.duration : tags.duration;
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }

        told();
    }

    state_->singing = false;

    told();
}

// Rebuilds the sheet from what is known now, for the room the page gives it, and hands it to the
// viewer, only when it changed; the viewer stays scrolled where it was, unless the sheet is the
// first one of the thing. While something is counted, the beat keeps the turning glyph turning.
void InfoView::told() {
    InfoState& kept = *state_;
    const talcite::ui::Skin& skin = this->skin();
    const Pointed& what = kept.pointed;
    const Room& room = page_->room();

    Facts facts;

    if (kept.live && what.archived) {
        archive_facts(facts, what.archived->archive, what.archived->place, what.upward || !what.entry ? nullptr : &*what.entry,
                      what.member ? &*what.member : nullptr, skin);
    } else if (kept.live) {
        // A shelf item tells first what it is and what it holds, its video in one short section;
        // where it lies (its folder, or its file, and the volume) comes after that, briefly.
        Facts place;

        if (what.upward) {
            folder_facts(facts, kept.subject, kept.folder ? &*kept.folder : nullptr, kept.weight, kept.contents, kept.owner, kept.group, skin, kept.beat);
        } else if (what.item) {
            // In a library the name is the layout's: the time and the rights change here, the name
            // through what the item is.
            const Changeable can{false, true, true};
            const bool music = what.item->card.identity.kind == shelf::Kind::track;

            if (!music) {
                item_facts(facts, *what.item, what.judgment, skin, true, room);
                plot_facts(facts, *what.item, skin, room);
            }

            if (kept.episodes) episode_facts(facts, *kept.episodes, kept.pictures, skin, kept.beat);

            if (kept.folder) folder_facts(place, kept.subject, &*kept.folder, kept.weight, kept.contents, kept.owner, kept.group, skin, kept.beat, can, true);
            else if (what.entry) file_facts(place, *what.entry, kept.owner, kept.group, skin, can);

            named_by_layout(place);
        } else if (what.entry) {
            const Changeable can{true, true, true};

            if (kept.folder) folder_facts(facts, kept.subject, &*kept.folder, kept.weight, kept.contents, kept.owner, kept.group, skin, kept.beat, can);
            else file_facts(facts, *what.entry, kept.owner, kept.group, skin, can);
        }

        if (kept.look) {
            if (shelf::picture_of(*kept.look) != nullptr && what.item) {
                content_facts(facts, *kept.look, skin);
            } else if (shelf::picture_of(*kept.look) != nullptr) {
                picture_facts(facts, *kept.look, skin);
                sound_facts(facts, *kept.look, skin);
                subtitle_facts(facts, *kept.look, skin);
            } else if (kept.look->told && kept.look->told->document) {
                document_facts(facts, *kept.look->told, skin);
            } else if (kept.look->told && shelf::media(kept.look->name) == shelf::Media::audio) {
                track_facts(facts, *kept.look, what.judgment, what.item.has_value(), skin);
            }
        }

        album_facts(facts, kept.songs, kept.look ? kept.look->name : std::filesystem::path{}, !kept.singing, skin, kept.beat);

        if (kept.prose) prose_facts(facts, *kept.prose, skin);

        if (!place.empty() && !facts.empty()) facts.push_back(Said{});

        std::move(place.begin(), place.end(), std::back_inserter(facts));

        if (kept.library && kept.census) library_facts(facts, *kept.census, *kept.library, skin, kept.beat);

        volume_facts(facts, kept.subject, kept.volume, skin, what.item.has_value());
    }

    Written made = written(facts, room);

    if (counting() && !kept.beating) {
        kept.beating.emplace(talcite::later(pacing).here().then([this] {
            state_->beating.reset();
            ++state_->beat;

            told();
        }));
    }

    if (same(made, kept.written)) return;

    const bool again = !kept.written.text.empty();
    const std::optional<std::size_t> top = viewer_->first();
    const std::size_t left = viewer_->left();

    kept.written = std::move(made);

    viewer_->hold(talcite::bytes(kept.written.text));

    if (again && top) viewer_->first(*top);

    if (again) viewer_->left(left);

    sheet_->marked(kept.written.marks, kept.written.chances);
}

// After a change of language: the sheet is written anew in it.
void InfoView::reword() {
    title(Lang::instance().get("info", "title"));

    told();
}

// Entering the view focuses its viewer, so that the text can be scrolled.
void InfoView::enter() {
    if (root() != nullptr) viewer_->focus();
}

}
