#include "twa/panels.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "talcite/random.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"
#include "archives.hpp"
#include "batch.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "subshell.hpp"

// A panel in an archive (ZIP, tar, tar.gz), read only. Enter on the archive's file opens it on the
// pool, through the unpacker of the seams, and the panel shows its root; its folders are walked in
// memory, and `..` at the root leads back to the folder that holds the file, the cursor on it. The
// place is a path through the file (C:\Films\extras.zip\menu), so the trail, "Go to..." and the
// state of the next start lead into it too, once the disk has said that the file is there. The
// folder that holds the file is listened to: a change of the file opens the archive again. F3,
// Enter and Open with... take a member out into twa's own scratch folder first, since the viewer
// and the programs of the system open files.
namespace twa::ui {

// Whether the action works in an archive: what reads the members does (F3, Enter, Open with..., F5
// which extracts, the selections); what would change the archive or hand its paths to the system as
// files does not (F4, F6, F7, F8, the clipboard, the user menu with its file macros), nor what
// works on a library, since an archive is none.
bool Panels::unpacked(Act act) {
    switch (act) {
        case Act::menu:
        case Act::edit:
        case Act::move:
        case Act::mkdir:
        case Act::erase:
        case Act::clip:
        case Act::cut:
        case Act::paste:
        case Act::card:
        case Act::tidy:
        case Act::undo:
        case Act::redo: return false;
        default: return true;
    }
}

// Opens the archive `file` on the pool and shows its folder `inner` (or the nearest one it still
// holds), going down into the archives inside it that `inner` goes through (`descended`), the way a
// folder is entered (`visit_folder`): one promise per panel, a reading number, the herald when it
// takes a while, Esc. Before the reading the folder that holds the file is watched, unless it
// already is. A file that is no archive, or a damaged one, leaves the panel where it was with a
// message.
void Panels::open_archive(const std::shared_ptr<Panel>& one, std::filesystem::path file, std::filesystem::path inner) {
    const std::size_t side = side_of(one);
    const std::filesystem::path where = inner.empty() ? file : file / inner;
    const std::filesystem::path folder = file.parent_path();

    tell(side, {});

    if (one->computer() || one->location() != where) heading(side, where);

    const std::uint64_t which = entering(side, one, where);

    talcite::Promise<talcite::fs::Watch> watching = hearings_[side] && heeded_[side] == folder
                                                        ? talcite::ready(talcite::fs::Watch{})
                                                        : talcite::fs::watch(folder).recover([](const std::exception&) {
                                                              return talcite::fs::Watch{};
                                                          });

    visits_[side].emplace(
        std::move(watching)
            .then([file, unpacking = readers_.unpacking](talcite::fs::Watch watch) {
                return talcite::archive::opened(file, unpacking).then([watch](talcite::archive::Archive made) {
                    return std::pair{watch, std::move(made)};
                });
            })
            .here()
            .then([this, file, inner](std::pair<talcite::fs::Watch, talcite::archive::Archive> made) {
                return descended(Inside{std::move(made.second), {}, file, nullptr}, inner).then([watch = made.first](Inside got) {
                    return std::pair{watch, std::move(got)};
                });
            })
            .here()
            .then([this, one, which, where](std::pair<talcite::fs::Watch, Inside> made) {
                arrived_archive(one, which, where, std::move(made.second), std::move(made.first));
            })
            .recover([this, where](const std::exception& why) {
                failed(*modals_, filled(Lang::instance().get("archive", "unopened"), {talcite::fs::to_string(where)}) + "\n" + why.what());
            })
            .finally([this, alive = std::weak_ptr<int>{life_}, side, which] {
                if (!alive.expired()) visited(side, which);
            }));
}

// Goes from a level of the archive the panel stands in down through the archive inside it that
// `rest` goes through, as a reading of the panel: the inner archive is taken out (or found taken
// out before, `copied`) and opened on the pool, so Enter on an archive inside an archive enters
// it. The folder that holds the outermost file stays the one listened to.
void Panels::descend_archive(const std::shared_ptr<Panel>& one, Inside level, std::filesystem::path rest) {
    const std::size_t side = side_of(one);
    const std::filesystem::path where = rest.empty() ? level.place : level.place / rest;

    tell(side, {});
    heading(side, where);

    const std::uint64_t which = entering(side, one, where);

    visits_[side].emplace(descended(std::move(level), std::move(rest))
                              .here()
                              .then([this, one, which, where](Inside got) { arrived_archive(one, which, where, std::move(got), {}); })
                              .recover([this, where](const std::exception& why) {
                                  failed(*modals_, filled(Lang::instance().get("archive", "unopened"), {talcite::fs::to_string(where)}) + "\n" + why.what());
                              })
                              .finally([this, alive = std::weak_ptr<int>{life_}, side, which] {
                                  if (!alive.expired()) visited(side, which);
                              }));
}

// A reading of an archive came: the panel shows the level it reached, without a library, and
// listens to the folder of the outermost file (with `watch` when the reading set one up).
void Panels::arrived_archive(const std::shared_ptr<Panel>& one, std::uint64_t which, const std::filesystem::path& where, Inside got,
                             talcite::fs::Watch watch) {
    const std::size_t side = side_of(one);

    succeeded(side, which, one->computer() || one->location() != where);

    shelves_[side].reset();

    one->library_root({});
    one->hold(std::move(got));

    listen(side, std::move(watch));

    Menus::governed(*this);

    placed();

    if (one == active_) subshell_->followed();
}

// The level an archive's path `rest` leads to from `level`: down through every archive inside the
// archive that the path goes through (`archives::packed_in`), each taken out and opened in turn,
// to the deepest folder that is there. Each level keeps the one above it, and the path through
// which it is seen. The work on the disk goes to the pool; the levels are built on the loop.
talcite::Promise<Inside> Panels::descended(Inside level, std::filesystem::path rest) {
    for (;;) {
        const std::optional<std::filesystem::path> packed = archives::packed_in(level.archive, rest);

        if (!packed) {
            level.inner = archives::nearest(level.archive, rest);

            co_return level;
        }

        const std::filesystem::path file = co_await copied(level.archive, *packed).here();

        talcite::archive::Archive deeper = co_await talcite::archive::opened(file, readers_.unpacking).here();

        const std::filesystem::path below = archives::inner_of(level.place / *packed, level.place / rest);
        const std::filesystem::path place = level.place / *packed;

        level.inner = packed->parent_path();

        Inside next{std::move(deeper), {}, place, std::make_shared<const Inside>(std::move(level))};

        level = std::move(next);
        rest = below;
    }
}

// The file of the archive `member` inside `archive`, taken out into the scratch folder: once per
// archive and member in a session, so that walking out of an inner archive and back in does not
// take it out again. The archive is kept with its copy: a newer reading of the outer archive (its
// file changed) is another archive and takes its member out anew.
talcite::Promise<std::filesystem::path> Panels::copied(talcite::archive::Archive archive, std::filesystem::path member) {
    for (const Copied& one : copies_)
        if (&one.from.members() == &archive.members() && one.member == member) return talcite::ready(std::filesystem::path(one.file));

    return fetched(archive, member).here().then([this, archive, member](std::filesystem::path file) {
        copies_.push_back(Copied{archive, member, file});

        return file;
    });
}

// Goes to the folder `inner` of a level of the archive the panel stands in, or to the nearest one
// it holds, without the disk: the level is in memory. It still counts as a reading of the panel,
// which ends at once, so that one still running (the archive opened again) gives way to it.
void Panels::walk_archive(const std::shared_ptr<Panel>& one, Inside level, std::filesystem::path inner) {
    const std::size_t side = side_of(one);

    level.inner = archives::nearest(level.archive, std::move(inner));

    tell(side, {});

    const std::uint64_t which = entering(side, one, level.location());

    succeeded(side, which, true);

    one->hold(std::move(level));

    Menus::governed(*this);

    placed();

    if (one == active_) subshell_->followed();

    visited(side, which);
}

// A path that may go through an archive's file (a step along the trail, "Go to...", the state of
// the last run): the disk tells first whether it does (`archives::way_to`), then the archive is
// opened or the folder entered. The question is a wait of the panel, as for a remembered place: an
// entry made meanwhile wins, and Esc gives it up.
void Panels::seek_archive(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    const std::size_t side = side_of(one);

    tell(side, {});
    heading(side, where);

    seekings_[side].reset();

    const std::uint64_t which = awaiting(side);

    seekings_[side].emplace(archives::way_to(where)
                                .here()
                                .then([this, one, side, which, where](std::optional<archives::Way> way) {
                                    if (!awaited(side, which)) return;

                                    if (way) open_archive(one, way->file, way->inner);
                                    else visit_folder(one, where);

                                    waited_out(side);
                                })
                                .recover([this, side, which](const std::exception& why) { stranded(side, which, why); }));
}

// F3, Enter or Open with... on a member of the archive the panel stands in: the member is taken out
// (`fetched`), and then the extracted file is viewed or opened as a file of a folder would be. A
// member no extraction takes says why instead. The extraction is a wait of the panel: the status
// line says it once it takes a while, an entry made meanwhile wins, Esc gives it up and stops it.
void Panels::fetch(const std::shared_ptr<Panel>& one, std::filesystem::path entry, Fetch then) {
    const talcite::archive::Member* member = one->member(entry);
    const Inside* in = one->inside();

    if (member == nullptr || in == nullptr || member->kind != talcite::fs::Kind::file) return;

    const std::string name = talcite::fs::to_string(entry.filename());

    if (member->refusal != talcite::archive::Refusal::none) {
        failed(*modals_, filled(Lang::instance().get("archive", "skipped"), {name, archives::refused(member->refusal)}));

        return;
    }

    const std::size_t side = side_of(one);

    tell(side, {});
    heading(side, entry);

    fetchings_[side].reset();

    const std::uint64_t which = awaiting(side);

    fetchings_[side].emplace(fetched(in->archive, member->name)
                                 .here()
                                 .then([this, side, which, then, entry](std::filesystem::path file) {
                                     if (!awaited(side, which)) return;

                                     waited_out(side);

                                     switch (then) {
                                         case Fetch::view: view(std::move(file), entry); return;
                                         case Fetch::open: open_file(std::move(file)); return;
                                         case Fetch::open_with: open_file_with(std::move(file), {}); return;
                                     }
                                 })
                                 .recover([this, side, which, name](const std::exception& why) {
                                     if (!awaited(side, which)) return;

                                     tell(side, {});
                                     waited_out(side);

                                     failed(*modals_, filled(Lang::instance().get("archive", "failed"), {name}) + "\n" + why.what());
                                 }));
}

// File > Unpack...: the archive under the active panel's cursor is opened on the pool (a wait of
// the panel, as `fetch` is), and then the window asks where it goes (`unpack_asked`). On anything
// but an archive's file the hint line says what the item works on.
void Panels::open_unpack() {
    if (active_->computer() || active_->inside() != nullptr) return;

    const std::size_t side = side_of(active_);
    const talcite::fs::Entry* held = active_->current();

    if (held == nullptr || active_->upward() || held->reach != talcite::fs::Kind::file || !talcite::archive::format_of(held->where)) {
        tell(side, Lang::instance().get("unpack", "none"));

        return;
    }

    const std::filesystem::path file = held->where;
    const std::filesystem::path to = opposite(active_)->where();

    tell(side, {});
    heading(side, file);

    fetchings_[side].reset();

    const std::uint64_t which = awaiting(side);

    fetchings_[side].emplace(talcite::archive::opened(file, readers_.unpacking)
                                 .here()
                                 .then([this, side, which, to](talcite::archive::Archive archive) {
                                     if (!awaited(side, which)) return;

                                     waited_out(side);

                                     unpack_asked(side, std::move(archive), to);
                                 })
                                 .recover([this, side, which, file](const std::exception& why) {
                                     if (!awaited(side, which)) return;

                                     tell(side, {});
                                     waited_out(side);

                                     failed(*modals_, filled(Lang::instance().get("archive", "unopened"), {talcite::fs::to_string(file)}) + "\n" + why.what());
                                 }));
}

// The window of File > Unpack... over the opened archive, the field starting with `to` (the other
// panel's folder). The whole archive goes: every entry of its root, as F5 in the archive would
// take them all, into the target or into a folder of its own there, which is made first. The tick
// starts on unless the root holds a single folder. A relative path is taken from the folder that
// holds the archive's file, where Browse... starts too. An empty archive says so instead.
void Panels::unpack_asked(std::size_t side, talcite::archive::Archive archive, std::filesystem::path to) {
    const std::vector<std::size_t> root = archive.within({});

    if (root.empty()) {
        tell(side, Lang::instance().get("unpack", "empty"));

        return;
    }

    std::vector<std::filesystem::path> these;

    for (const std::size_t at : root) these.push_back(archive.where() / archive.members()[at].name);

    const bool split = root.size() > 1 || archive.members()[root.front()].kind != talcite::fs::Kind::folder;
    const std::filesystem::path apart = archives::apart(archive.where());
    const std::filesystem::path here = archive.where().parent_path();

    const auto window = std::make_shared<UnpackPrompt>(talcite::fs::to_string(archive.where().filename()), archives::files(archive),
                                                       talcite::fs::to_string(apart), talcite::fs::to_string(to), split);
    const std::weak_ptr<UnpackPrompt> weak = window;

    window->keep(window->on<BrowseEvent>([this, here, weak](BrowseEvent& what) {
        tend(browsing(what.typed(), here, true)
                 .here()
                 .then([weak](std::optional<std::string> got) {
                     if (const auto one = weak.lock()) one->browsed(got);
                 })
                 .recover([](const std::exception&) {}),
             {});

        return true;
    }));

    window->keep(window->on<talcite::ui::CloseEvent>([this, archive, these, here, apart, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->answer()) return false;

        std::filesystem::path target = here / talcite::fs::from_string(one->answer()->to);

        if (!one->answer()->apart) {
            Batch::unpack(*this, archive, archive.where(), these, target);

            return false;
        }

        target /= apart;

        tend(talcite::fs::make_folder(target)
                 .here()
                 .then([this, archive, these, target] { Batch::unpack(*this, archive, archive.where(), these, target); })
                 .recover([this, target](const std::exception& why) {
                     failed(*modals_, filled(Lang::instance().get("error", "make"), {talcite::fs::to_string(target)}) + "\n" + why.what());
                 }),
             {});

        return false;
    }));

    modals_->open(window);
}

// Takes the member `inner` of the archive out into a folder of its own in twa's scratch folder, so
// that two members of one name, or a file a program still holds open, never meet. The scratch
// folder lies in the system's temporary folder under a name no one can guess, made at the first
// need and readable by its owner only; it goes when the program ends (`parted`). The promise gives
// the extracted file.
talcite::Promise<std::filesystem::path> Panels::fetched(talcite::archive::Archive archive, std::filesystem::path inner) {
    if (scratch_.empty()) {
        std::uint64_t roll = 0;

        for (const std::byte one : talcite::random(8)) roll = (roll << 8) | std::to_integer<std::uint64_t>(one);

        scratch_ = talcite::fs::temp() / ("twa-" + std::to_string(roll));
    }

    const std::filesystem::path scratch = scratch_;
    const std::filesystem::path to = scratch_ / std::to_string(++fetches_) / inner.filename();

    return talcite::fs::make_folder(to.parent_path())
        .then([scratch] { return talcite::fs::rights(scratch, std::filesystem::perms::owner_all); })
        .then([archive, inner, to] { return archive.extracted({talcite::archive::Pick{inner, to}}, talcite::fs::Conflict::overwrite); })
        .then([to](std::vector<talcite::archive::Member> left) {
            if (!left.empty()) throw std::runtime_error(archives::refused(left.front().refusal));

            return to;
        });
}

}
