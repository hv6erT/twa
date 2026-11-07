#include "twa/panels.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"

#include "batch.hpp"
#include "deeds.hpp"
#include "facets.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "text.hpp"

// What Info changes of the thing it shows (`ChangeEvent`): the name through the queue, as F6
// renames, with the clash window when the name is taken, and the panel's cursor following the
// thing to its new name; the time, the permissions and the attributes at once, on the pool, with a
// message when the system refuses; Recognize as... and the card through the windows of the
// library. Each window is pinned to the thing it was opened for, not to the cursor. The name goes
// into the panels' history as F6 does, and so does each of the other changes, as an entry of its
// own (`shelf::Altered`).
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

// The number of characters (as the screen shows them) of the text.
std::size_t characters(std::string_view text) {
    std::size_t made = 0;

    for (std::size_t at = 0; at < text.size(); at = talcite::cluster_after(text, at)) ++made;

    return made;
}

// A change from Info with its entry of the panels' history at `root`: the intent before it, its
// outcome after it, and the entry closed, as aborted when the system refused. A cancelled change
// leaves the entry open, for recovery to settle by the disk.
talcite::Promise<void> logged_change(stdfs::path root, shelf::Altered change) {
    const std::shared_ptr<shelf::Logbook> book = co_await shelf::Logbook::opened(shelf::History{root, codecs::json()}, shelf::Cause::info, 1);
    const std::optional<shelf::Address> at = co_await book->intended(0, change);

    std::exception_ptr failure;
    std::string why;

    try {
        co_await shelf::refaceted(change.at, change.facet, change.after);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception& told) {
        failure = std::current_exception();
        why = told.what();
    }

    if (failure) {
        co_await book->missed(at, shelf::Missed{change.at, shelf::Amiss::refused, why});
        co_await book->closed(shelf::Ended::aborted);

        std::rethrow_exception(failure);
    }

    co_await book->done(at, change);
    co_await book->closed(shelf::Ended::done);
}

// A typed name without the spaces at its end, which Windows Explorer cannot handle and which are
// almost always a slip of the keyboard.
std::string trimmed_name(std::string typed) {
    while (!typed.empty() && typed.back() == ' ') typed.pop_back();

    return typed;
}

}

// A change asked from Info: Recognize as... and the card act on the item under the active panel's
// cursor, which is what Info shows; the rest opens its small window for the entry Info shows. Of a
// member of an archive only opening is asked.
void Panels::info_changed(Change what, const Pointed& pointed) {
    if (pointed.archived && (what == Change::recognize || what == Change::card)) return;

    if (what == Change::recognize) {
        open_recognize();

        return;
    }

    if (what == Change::card) {
        open_card();

        return;
    }

    if (!pointed.entry) return;

    // In an archive Open and Open with… take the member out first, and nothing else changes: the
    // archive is read only.
    if (pointed.archived) {
        if (active_->inside() == nullptr || (what != Change::open && what != Change::open_with)) return;

        fetch(active_, pointed.entry->where, what == Change::open ? Fetch::open : Fetch::open_with);

        return;
    }

    // Open and Open with… go the way of the panel's keys (opening.cpp).
    if (what == Change::open) {
        open_file(pointed.entry->where);

        return;
    }

    if (what == Change::open_with) {
        open_file_with(pointed.entry->where, {});

        return;
    }

    const talcite::fs::Entry entry = *pointed.entry;
    const std::string name = talcite::fs::to_string(entry.where.filename());
    const Lang& said = Lang::instance();

    switch (what) {
        case Change::name: {
            const auto asked = std::make_shared<Prompt>(said.get("rename", "title"), filled(said.get("rename", "prompt"), {name}), name);
            const std::weak_ptr<Prompt> weak = asked;

            asked->hinted(said.get("rename", "hint"));

            // The cursor before the extension of a file, where a new name usually changes.
            if (entry.kind == talcite::fs::Kind::file && entry.where.has_stem() && entry.where.has_extension())
                asked->cursor_at(characters(talcite::fs::to_string(entry.where.stem())));

            asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, entry](talcite::ui::CloseEvent&) {
                const auto one = weak.lock();

                if (!one || !one->changed()) return false;

                renamed(entry.where, trimmed_name(one->value()));

                return false;
            }));

            modals_->open(asked);

            return;
        }
        case Change::time: {
            const auto asked = std::make_shared<Stamp>(said.get("stamp", "title"), filled(said.get("stamp", "prompt"), {name}), entry.modified);
            const std::weak_ptr<Stamp> weak = asked;

            asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, where = entry.where, before = entry.modified](talcite::ui::CloseEvent&) {
                const auto one = weak.lock();

                if (one && one->value())
                    altered(shelf::Altered{where, shelf::Facet::time, shelf::faceted(before), shelf::faceted(*one->value())}, "time");

                return false;
            }));

            modals_->open(asked);

            return;
        }
        case Change::rights: {
            const auto asked = std::make_shared<Rights>(said.get("rights", "title"), filled(said.get("rights", "prompt"), {name}), entry.rights);
            const std::weak_ptr<Rights> weak = asked;

            asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, where = entry.where, before = entry.rights](talcite::ui::CloseEvent&) {
                const auto one = weak.lock();

                if (one && one->value())
                    altered(shelf::Altered{where, shelf::Facet::rights, shelf::faceted(before), shelf::faceted(*one->value())}, "rights");

                return false;
            }));

            modals_->open(asked);

            return;
        }
        case Change::attributes: {
            const auto asked = std::make_shared<Flags>(said.get("flags", "title"), filled(said.get("flags", "prompt"), {name}), entry.attributes);
            const std::weak_ptr<Flags> weak = asked;

            asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, where = entry.where, before = entry.attributes](talcite::ui::CloseEvent&) {
                const auto one = weak.lock();

                if (one && one->value())
                    altered(shelf::Altered{where, shelf::Facet::attributes, shelf::faceted(before), shelf::faceted(*one->value())},
                            "attributes");

                return false;
            }));

            modals_->open(asked);

            return;
        }
        default: return;
    }
}

// A new name for the thing at `where`, in its folder, through the queue as F6 renames: a name with
// a separator is refused with a word, the same name changes nothing. The panel that shows the
// folder puts its cursor on the new name once its listing has it (`renamed_shown`).
void Panels::renamed(const std::filesystem::path& where, const std::string& name) {
    const Lang& said = Lang::instance();

    if (name.empty() || name == talcite::fs::to_string(where.filename())) return;

    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
        failed(*modals_, said.get("rename", "bad"));

        return;
    }

    const stdfs::path target = where.parent_path() / talcite::fs::from_string(name);

    for (std::size_t side = 0; side < 2; ++side) {
        const std::shared_ptr<Panel>& one = panel_at(side);

        if (!one->computer() && one->where() == where.parent_path()) renaming_[side] = target;
    }

    Batch::start(*this, Operation::move, {where}, target);
}

// A change of the time, the permissions or the attributes, on the pool, into the panels' history
// when they keep one; the panels standing in the folder read it again after it, and a refusal says
// what could not be set (`error.<what>`) and why.
void Panels::altered(shelf::Altered change, const char* what) {
    const std::filesystem::path where = change.at;

    talcite::Promise<void> work =
        panel_history_.empty() ? shelf::refaceted(change.at, change.facet, change.after) : logged_change(panel_history_, std::move(change));

    tend(std::move(work).here().recover([this, where, what](const std::exception& why) {
        failed(*modals_, filled(Lang::instance().get("error", what), {talcite::fs::to_string(where)}) + "\n" + why.what());
    }),
         where.parent_path());
}

// After a listing of the panel on `side`: the cursor goes to the name a rename from Info aimed at,
// once the listing has it; a listing of another folder lets the aim go.
void Panels::renamed_shown(std::size_t side) {
    std::optional<std::filesystem::path>& aim = renaming_[side];

    if (!aim) return;

    const std::shared_ptr<Panel>& one = panel_at(side);

    if (one->computer() || one->where() != aim->parent_path()) {
        aim.reset();

        return;
    }

    const std::vector<talcite::fs::Entry> shown = one->entries();

    for (std::size_t at = 0; at < shown.size(); ++at) {
        if (shown[at].where != *aim) continue;

        one->table()->which(at);
        aim.reset();

        return;
    }
}

}
