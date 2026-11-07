#include "twa/panels.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "proving.hpp"
#include "stage.hpp"

// A library shown as a plain folder: Left/Right ▸ Library as a folder switches the panel between
// the shelf and the folder, marks its state, and lasts while the panel stays in that library; what
// happens to the files does not change.

namespace {

namespace stdfs = std::filesystem;

// Writes a file under the root, creating its directories.
void put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

// A film library in a fresh folder, with one film in its place.
stdfs::path library_at(std::string_view name) {
    const stdfs::path root = nooked(name);

    twa::shelf::founded(twa::shelf::Library{root}, twa::codecs::json()).get();

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    return root;
}

// The item of the Left menu with the given text, or null.
talcite::ui::MenuItem* left_item(twa::ui::Panels& one, const std::string& text) {
    const std::shared_ptr<talcite::ui::Menu>& menu = one.menubar()->menus()[0];

    for (std::size_t at = 0; at < menu->children().many(); ++at)
        if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(menu->children()[at].get()); item != nullptr && item->text() == text)
            return item;

    return nullptr;
}

// Turns the loop until the left panel stands in `where` with its listing read and its shelf work,
// if any, done.
bool standing(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] {
        return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving();
    });
}

}

// The item stands dim outside a library and works in one: the panel shows the library's root with
// the plain columns and no shelf, its title says so, and the item carries its mark. Picked again,
// the shelf comes back.
TRIAL("Library as a folder: the Left menu switches the library to a plain folder and back") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-jako-folder");
    const stdfs::path outside = nooked("twa-jako-folder-poza");

    put(outside, "a.txt");

    twa::ui::Panels one{settings};

    one.visit(one.left(), outside);

    ought(standing(loop, one, outside));

    (void)one.render({{0, 0}, {100, 30}});

    talcite::ui::MenuItem* bare = left_item(one, "Library as a folder");

    ought(bare != nullptr);

    if (bare == nullptr) return;

    ought(!bare->enabled());
    same(bare->checked(), std::optional<bool>{false});

    one.visit(one.left(), root);

    ought(standing(loop, one, root));
    ought(one.left()->shelved());
    ought(bare->enabled());

    bare->pick();

    ought(awaited(loop, [&one, &root] {
        return one.left()->bare() != nullptr && one.left()->where() == root && !one.left()->shelved() && !one.left()->entries().empty();
    }));

    // No scan and no lens work on the folder.
    ought(!one.left()->shelving());
    ought(!one.left()->lens_due());

    settled(loop);

    ought(one.left()->judgment(root / "Heat (1995)") == nullptr);
    ought(one.left()->items().empty());
    same(bare->checked(), std::optional<bool>{true});

    const talcite::Snapshot plain = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plain, "twa-jako-folder · as a folder"));
    ought(!row(plain, "/Heat (1995)").empty() && row(plain, "/Heat (1995)").find("SUB-DIR") != std::string::npos);
    ought(row(plain, "Title").empty());

    bare->pick();

    ought(standing(loop, one, root));
    ought(awaited(loop, [&one] { return one.left()->shelved() && !one.left()->items().empty(); }));
    ought(one.left()->bare() == nullptr);
    same(bare->checked(), std::optional<bool>{false});
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "· as a folder"));
}

// The showing lasts while the panel walks the library, and leaving the library ends it, also for
// This computer: coming back, the library is a shelf again.
TRIAL("Library as a folder: it lasts inside the library and ends outside it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-jako-folder-wyjscie");
    const stdfs::path outside = nooked("twa-jako-folder-wyjscie-poza");

    put(outside, "a.txt");

    twa::ui::Panels one{settings};

    one.visit(one.left(), root);

    ought(standing(loop, one, root));

    (void)one.render({{0, 0}, {100, 30}});

    talcite::ui::MenuItem* bare = left_item(one, "Library as a folder");

    ought(bare != nullptr);

    if (bare == nullptr) return;

    bare->pick();

    ought(awaited(loop, [&one] { return one.left()->bare() != nullptr && !one.left()->shelved() && !one.left()->entries().empty(); }));

    one.visit(one.left(), root / "Heat (1995)");

    ought(standing(loop, one, root / "Heat (1995)"));
    ought(one.left()->bare() != nullptr);
    ought(!one.left()->shelved());

    one.visit(one.left(), outside);

    ought(standing(loop, one, outside));
    ought(one.left()->bare() == nullptr);

    one.visit(one.left(), root);

    ought(standing(loop, one, root));
    ought(awaited(loop, [&one] { return one.left()->shelved(); }));

    // This computer ends it too.
    bare->pick();

    ought(awaited(loop, [&one] { return one.left()->bare() != nullptr && !one.left()->shelved() && !one.left()->entries().empty(); }));

    one.visit(one.left(), {});

    ought(awaited(loop, [&one] { return one.left()->computer(); }));
    ought(one.left()->bare() == nullptr);
}

// What happens to the files does not change: F8 in a library shown as a folder follows the rule of
// the library, so with the question switched off it deletes at once.
TRIAL("Library as a folder: F8 follows the rule of the library") {
    twa::Settings settings;

    settings.set("shelf", "confirm_erase", false);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-jako-folder-usun");

    put(root, "notatka.txt");

    twa::ui::Panels one{settings};

    one.visit(one.left(), root);

    ought(standing(loop, one, root));

    one.left()->table()->focus();

    (void)one.render({{0, 0}, {100, 30}});

    talcite::ui::MenuItem* bare = left_item(one, "Library as a folder");

    ought(bare != nullptr);

    if (bare == nullptr) return;

    bare->pick();

    ought(awaited(loop, [&one] { return one.left()->bare() != nullptr && !one.left()->shelved() && !one.left()->entries().empty(); }));

    const std::vector<talcite::fs::Entry> all = one.left()->entries();

    for (std::size_t at = 0; at < all.size(); ++at)
        if (all[at].where.filename() == "notatka.txt") one.left()->table()->which(at);

    ought(pressed(one, talcite::ui::Code::f8));
    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&root] { return !stdfs::exists(root / "notatka.txt"); }));
}
