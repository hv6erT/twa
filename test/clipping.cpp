#include "twa/panels.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "twa/panel.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

// A folder with a subfolder, two files and an empty target folder `cel`.
stdfs::path room() {
    const stdfs::path made = nooked("twa-schowek");

    std::error_code why;

    stdfs::create_directories(made / "podkatalog", why);
    stdfs::create_directories(made / "cel", why);

    std::ofstream{made / "a.txt"} << "aa";
    std::ofstream{made / "b.txt"} << "bb";

    return made;
}

// Whether the panel lists an entry of that name.
bool listed(const twa::ui::Panel& one, const char* name) {
    for (const talcite::fs::Entry& each : one.entries())
        if (each.where.filename() == name) return true;

    return false;
}

// The screen with both panels read: the left in the folder, the right in its `cel`, and the left
// active.
void opened(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(awaited(loop, [&one, where] {
        return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving() && one.right()->where() == where / "cel";
    }));

    (void)one.render({{0, 0}, {80, 24}});
}

// Files on the clipboard, copied or cut.
talcite::Files files(std::vector<stdfs::path> paths, talcite::Handing how) {
    talcite::Files made;

    made.paths = std::move(paths);
    made.how = how;

    return made;
}

}

// The entries the panel works on go to the clipboard: the one under the cursor, or the marked ones.
// Ctrl+C gives them as copied, Ctrl+X X as cut, and the hint line says which.
TRIAL("Clipboard: Ctrl+C gives the entries as copied, Ctrl+X X as cut, and the hint line says so") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto pocket = std::make_shared<Pocket>();

    twa::ui::Panels one{settings, {}, {}, {}, talcite::Seam<talcite::Clipboard>{pocket}};

    const stdfs::path where = room();

    opened(loop, one, where);

    // The left panel: `..`, cel, podkatalog, a.txt, b.txt.
    one.left()->table()->which(3);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"a.txt"});

    OUGHT(pressed(one, U'c', ctrl));
    OUGHT(pocket->files.has_value());
    OUGHT(pocket->files.has_value() && pocket->files->paths == std::vector<stdfs::path>{where / "a.txt"});
    OUGHT(pocket->files.has_value() && pocket->files->how == talcite::Handing::copy);
    SAME(one.hint()->text(), std::string{"Clipboard: 1 to copy"});

    OUGHT(pressed(one, U'a', ctrl));
    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'x'));
    OUGHT(!one.prefixed());
    OUGHT(pocket->files.has_value() && pocket->files->paths.size() == 4);
    OUGHT(pocket->files.has_value() && pocket->files->how == talcite::Handing::cut);
    SAME(one.hint()->text(), std::string{"Clipboard: 4 to move"});

    // A clipboard that keeps the files only within the program says so.
    pocket->system = false;

    OUGHT(pressed(one, U'c', ctrl));
    SAME(one.hint()->text(), std::string{"Clipboard within twa only: 4 to paste"});
}

// Without a clipboard for files nothing pretends to work.
TRIAL("Clipboard: without a clipboard Ctrl+C says the files were not taken, Ctrl+V finds none") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = room();

    opened(loop, one, where);

    one.left()->table()->which(3);

    OUGHT(pressed(one, U'c', ctrl));
    SAME(one.hint()->text(), std::string{"The clipboard did not take the files"});

    OUGHT(pressed(one, U'v', ctrl));
    SAME(one.hint()->text(), std::string{"There are no files on the clipboard"});
}

// Ctrl+V pastes into the active panel's folder: a copy leaves the files and the clipboard as they
// were, a cut moves the files and leaves the clipboard empty, so a second paste has nothing to move.
TRIAL("Clipboard: Ctrl+V copies into the active panel, after a cut Ctrl+X V moves and empties the clipboard") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto pocket = std::make_shared<Pocket>();

    twa::ui::Panels one{settings, {}, {}, {}, talcite::Seam<talcite::Clipboard>{pocket}};

    const stdfs::path where = room();

    opened(loop, one, where);

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(one.active() == one.right());

    pocket->files = files({where / "a.txt"}, talcite::Handing::copy);

    OUGHT(pressed(one, U'v', ctrl));
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "a.txt") && one.modals()->current() == nullptr; }));
    OUGHT(stdfs::exists(where / "a.txt"));
    OUGHT(pocket->files.has_value());

    pocket->files = files({where / "b.txt"}, talcite::Handing::cut);

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'v'));
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "b.txt") && one.modals()->current() == nullptr; }));
    OUGHT(!stdfs::exists(where / "b.txt"));
    OUGHT(!pocket->files.has_value());

    OUGHT(pressed(one, U'v', ctrl));
    SAME(one.hint()->text(), std::string{"There are no files on the clipboard"});
}

// Windows Terminal turns Ctrl+V into a paste of the clipboard's text, so a terminal paste in a panel
// asks the clipboard for files first. Without files the text goes to the command line, as typing
// does.
TRIAL("Clipboard: a terminal paste in a panel pastes files, and plain text goes to the command line") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto pocket = std::make_shared<Pocket>();

    twa::ui::Panels one{settings, {}, {}, {}, talcite::Seam<talcite::Clipboard>{pocket}};

    const stdfs::path where = room();

    opened(loop, one, where);

    talcite::ui::PasteEvent plain{"zwykły tekst"};

    OUGHT(one.dispatch(plain));
    SAME(one.command()->text(), std::string{"zwykły tekst"});
    OUGHT(one.command()->focused());

    // Esc empties the line and gives the keys back to the panel.
    OUGHT(pressed(one, talcite::ui::Code::escape));
    SAME(one.command()->text(), std::string{});
    OUGHT(one.left()->table()->focused());

    OUGHT(pressed(one, talcite::ui::Code::tab));

    pocket->files = files({where / "a.txt"}, talcite::Handing::copy);

    talcite::ui::PasteEvent pasted{talcite::fs::to_string(where / "a.txt")};

    OUGHT(one.dispatch(pasted));
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "a.txt"); }));
}

// Paste files in the File menu does what Ctrl+V does, and its hint column says so.
TRIAL("Clipboard: Paste files in the File menu pastes into the active panel") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto pocket = std::make_shared<Pocket>();

    twa::ui::Panels one{settings, {}, {}, {}, talcite::Seam<talcite::Clipboard>{pocket}};

    const stdfs::path where = room();

    opened(loop, one, where);

    OUGHT(pressed(one, talcite::ui::Code::tab));

    pocket->files = files({where / "a.txt", where / "podkatalog"}, talcite::Handing::copy);

    talcite::ui::MenuItem* found = nullptr;

    for (const auto& menu : one.menubar()->menus())
        for (std::size_t at = 0; at < menu->children().many(); ++at)
            if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(menu->children()[at].get());
                item != nullptr && item->hint() == "Ctrl+V")
                found = item;

    OUGHT(found != nullptr);

    if (found == nullptr) return;

    found->pick();

    OUGHT(awaited(loop, [&one] {
        return listed(*one.right(), "a.txt") && listed(*one.right(), "podkatalog") && one.modals()->current() == nullptr;
    }));
}

// This computer lists places, not files: Ctrl+C there gives nothing, and a paste has no folder to go
// into, which the hint line says.
TRIAL("Clipboard: This computer gives nothing to the clipboard and takes no paste") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto pocket = std::make_shared<Pocket>();

    twa::ui::Panels one{settings, {}, {}, {}, talcite::Seam<talcite::Clipboard>{pocket}};

    const stdfs::path where = room();

    opened(loop, one, where);

    OUGHT(pressed(one, talcite::ui::Code::f1, talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return one.left()->computer(); }));

    OUGHT(pressed(one, U'c', ctrl));
    OUGHT(!pocket->files.has_value());

    pocket->files = files({where / "a.txt"}, talcite::Handing::copy);

    OUGHT(pressed(one, U'v', ctrl));
    SAME(one.hint()->text(), std::string{"Files cannot be pasted here"});
}
