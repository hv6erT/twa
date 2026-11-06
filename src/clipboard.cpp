#include "twa/panels.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "commandline.hpp"

namespace twa::ui {

// Ctrl+C and Ctrl+X X: the entries the active panel works on (`Panel::targets`) go to the clipboard
// as copied or cut, to be pasted here, in the other panel or in a graphical file manager. The hint
// line says how it went: on the system clipboard, kept for pasting within twa only (over ssh, for
// example, where the system clipboard is not the user's), or refused. The places of This computer
// are not files and go nowhere, nor do the members of an archive, nor what the queue takes away
// from here (`targets`).
void Panels::clip(talcite::Handing how) {
    if (active_->computer() || active_->inside() != nullptr || held_back()) return;

    const std::vector<const talcite::fs::Entry*> chosen = targets();

    if (chosen.empty()) return;

    talcite::Files what;

    what.how = how;

    for (const talcite::fs::Entry* each : chosen) what.paths.push_back(each->where);

    const Lang& said = Lang::instance();
    const std::string count = std::to_string(what.paths.size());

    if (clipboard_.bound() && clipboard_.provider().give(what))
        announce(filled(said.get("clip", how == talcite::Handing::cut ? "cut" : "copied"), {count}));
    else if (clipboard_.bound() && clipboard_.provider().taken().has_value())
        announce(filled(said.get("clip", "kept"), {count}));
    else
        announce(said.get("clip", "refused"));
}

// Ctrl+V, a terminal paste, Ctrl+X V and Paste files in the File menu: the files on the clipboard go
// into the active panel's folder, copied, or moved after a cut, the same way as with F5 and F6
// (`delivered`), so a folder in a library may turn the paste into a drop with a plan. A cut leaves
// the clipboard as the move starts, as in Explorer: a second paste would look for the files where
// they no longer are. Without files on the clipboard, `always` says so in the hint line; otherwise
// the paste is left to whoever handles it next. Returns whether the paste was handled.
bool Panels::pasted(bool always) {
    const Lang& said = Lang::instance();

    std::optional<talcite::Files> got;

    if (clipboard_.bound()) got = clipboard_.provider().taken();

    if (!got.has_value() || got->paths.empty()) {
        if (always) announce(said.get("clip", "empty"));

        return always;
    }

    if (active_->computer() || active_->where().empty()) {
        announce(said.get("clip", "nowhere"));

        return true;
    }

    const bool moving = got->how == talcite::Handing::cut;

    if (moving) (void)clipboard_.provider().give({});

    delivered(std::move(got->paths), active_->where(), moving);

    return true;
}

// A paste from the terminal while the table of a panel has the focus. Windows Terminal keeps Ctrl+V
// for itself and sends the clipboard's text instead, the paths of copied files included, so the
// clipboard is asked for files first (`pasted`). Plain text pasted over a panel goes to the command
// line, as typing does; a paste anywhere else goes on as before.
bool Panels::handle(talcite::ui::PasteEvent& what) {
    if (modals_->current() == nullptr && active_->table()->focused()) {
        if (pasted(false)) return true;

        Commands::inserted(*this, what.text());

        return true;
    }

    return Root::handle(what);
}

}
