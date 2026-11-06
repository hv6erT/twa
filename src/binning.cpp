#include "twa/panels.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"
#include "twa/plan.hpp"
#include "carriage.hpp"
#include "den.hpp"
#include "libraries.hpp"
#include "looking.hpp"
#include "messages.hpp"

// The library's trash as a place in a panel, opened from the Library menu: at its top the folders
// of the history entries that sent things there, with what made each entry, when, and how long the
// trash still keeps it; below them what the entry sent there, under the paths it had in the
// library. The panel walks it as folders on the disk, so F3 views and F5 copies as anywhere (into
// the same library through the plan of a drop), while F6 restores what is marked through a plan and
// an entry of the history, and F8 deletes it for good after a question. Nothing else changes it:
// whatever would make, rename or edit there does nothing (`binnable`). `..` at the top and Esc lead
// back where the panel stood before.
namespace twa::ui {

// Whether the action works in the library's trash: what reads it (F3, Enter, F5, the selections,
// the clipboard's copying of paths), F6 that restores, F8 that deletes for good, and what goes
// elsewhere or works on the whole library (undo and redo). Not what would make, rename or edit
// things in it (F4, F7, cutting and pasting), the user menu with its commands, the terminal, nor
// tidying up or the card, since the trash holds no shelf.
bool Panels::binnable(Act act) {
    switch (act) {
        case Act::menu:
        case Act::edit:
        case Act::mkdir:
        case Act::cut:
        case Act::paste:
        case Act::card:
        case Act::tidy:
        case Act::terminal:
        case Act::lend: return false;
        default: return true;
    }
}

// Biblioteka ▸ Kosz biblioteki…: the active panel goes into the trash of the library it stands
// in, at its top, and remembers where it stood, to go back there (`leave_bin`). A trash that is
// empty, or not there at all, says so in a message, and the panel stays where it is. In the trash
// already, the panel goes to its top.
void Panels::open_bin() {
    const std::size_t side = side_of(active_);
    const std::optional<shelf::Library>& on = shelves_[side];

    if (active_->computer() || active_->inside() != nullptr || !on.has_value()) return;

    const std::filesystem::path top = shelf::den_of(on->root) / "trash";

    if (active_->bin() != nullptr) {
        visit(active_, top);

        return;
    }

    const std::string name = talcite::fs::to_string(on->root.filename());
    const std::shared_ptr<Panel> panel = active_;

    tend(talcite::fs::list(top)
             .then([](std::vector<talcite::fs::Entry> listed) { return !listed.empty(); })
             .recover([](const std::exception&) { return false; })
             .here()
             .then([this, panel, side, top, name](bool any) {
                 const Lang& said = Lang::instance();

                 if (!any) {
                     unbidden(note(said.get("librarymenu", "trash", "text"), filled(said.get("bin", "none"), {name}), nullptr));

                     return;
                 }

                 bin_back_[side] = panel->location();

                 visit(panel, top);
             })
             .recover([this](const std::exception& why) { unbidden(failure(why.what())); }),
         {});
}

// A folder of the library's trash as the panel's content (`Bin`): no shelf, no scan and no lens,
// since nothing there is in the library. At the top each entry's folder shows the moment of its
// entry in the time column, and what made it and how long the trash keeps it in columns of their
// own; the trash keeps things for the library's period, or the program's when the library has
// none.
void Panels::binned(const std::shared_ptr<Panel>& one, const std::filesystem::path& where, const shelf::Library& on,
                    std::vector<talcite::fs::Entry> entries, std::vector<shelf::Binned> bins) {
    Bin bin;
    bin.top = shelf::den_of(on.root) / "trash";
    bin.library = talcite::fs::to_string(on.root.filename());
    bin.keep = on.trash_days ? std::chrono::days{*on.trash_days} : trash_period(settings_);

    const bool top = twa::same(where, bin.top);

    for (const shelf::Binned& each : bins) bin.entries.emplace((top ? where : bin.top) / std::to_string(each.number), each);

    if (top)
        for (talcite::fs::Entry& each : entries)
            if (const auto found = bin.entries.find(each.where); found != bin.entries.end()) each.modified = found->second.when;

    one->bin(std::move(bin));
    one->hold(where, std::move(entries), std::nullopt, {});
}

// Leaves the library's trash: the panel goes back where it stood before the Library menu took it
// there, or, when it came in some other way, to the library's root.
void Panels::leave_bin(const std::shared_ptr<Panel>& one) {
    const Bin* bin = one->bin();

    if (bin == nullptr) return;

    const std::size_t side = side_of(one);

    std::filesystem::path back = bin_back_[side].empty() ? bin->top.parent_path().parent_path() : bin_back_[side];

    bin_back_[side].clear();

    visit(one, std::move(back));
}

// F6 in the library's trash: what is marked, or what stands under the cursor, goes back where it
// was in the library, through the plan window and an entry of the history, so Ctrl+Z sends it
// back to the trash. The plan is computed in the background, as a looking of the library, and not
// while a job of the queue works on the library (`busy_with`); with nothing to restore a message
// says so.
void Panels::restore_binned() {
    const Bin* bin = active_->bin();
    const std::filesystem::path root = active_->library_root();

    if (bin == nullptr || root.empty() || held_back()) return;

    std::vector<std::filesystem::path> these;

    for (const talcite::fs::Entry* each : targets()) these.push_back(each->where);

    if (these.empty() || busy_with(root)) return;

    const std::string name = bin->library;

    if (!look_out(Work::library, root, filled(Lang::instance().get("looking", "restore"), {name}))) return;

    keep_looking(Work::library, shelf::restored(shelf::History{root, codecs::json()}, std::move(these))
                                    .here()
                                    .then([this, name](shelf::Plan plan) {
                                        const Lang& said = Lang::instance();
                                        const std::string title = filled(said.get("restore", "title"), {name});

                                        if (!worth(plan)) {
                                            unbidden(note(title, said.get("restore", "none"), nullptr));

                                            return;
                                        }

                                        offered(std::move(plan), title);
                                    })
                                    .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

}
