#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "browse.hpp"
#include "desk.hpp"
#include "said.hpp"

// The window of the folders: the lines of the branches of its tree, hidden folders shown and hidden
// by Alt+., and letters typed that jump among the folders of a level.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::BrowseForm;
using twa::trial::Desk;

// Folders under /home of `desk`: Dokumenty (Alfa in it), Dom (Zeszyty in it), Dół, Filmy, and
// .config (app in it), which is hidden.
void furnished(Desk& desk) {
    for (const char* one : {"/home/Dokumenty", "/home/Dokumenty/Alfa", "/home/Dom", "/home/Dom/Zeszyty", "/home/Dół", "/home/Filmy", "/home/.config", "/home/.config/app"}) desk.folder(one);

    tal::wait(desk.loop, desk.memory->change(Path{"/home/.config"}, tal::fs::Changing{tal::fs::Attributes{true, false, false, false}}));
}

// The window of the folders of `desk` open at /home on `scene`, showing hidden folders when
// `hidden` says so.
struct Shown {
    Shown(Desk& desk, Scene& scene, bool hidden) : document(scene.time()) {
        tal::Layers& layers = document.children().add<tal::Layers>();

        form = std::make_shared<BrowseForm>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}, std::vector<twa::PaneFolder>{}, false, [](Path) {}, twa::Browsing::folder, hidden);
        (void)layers.open(form);
        scene.show(document);
        form->focused();
        settled(desk, scene);
    }

    // Settles the loop of `desk` and then the scene.
    static void settled(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder of the current row.
    [[nodiscard]] Path current() const { return form->folders().line(*form->tree().current).where; }

    tal::Document document;
    std::shared_ptr<BrowseForm> form;
};

}

// The tree draws the lines of its branches. A hidden folder shows only after Alt+., and goes again
// with it, the cursor staying on its folder; shown from the start when asked. Letters typed jump to
// the first folder of the level that begins with them, case aside, and show under the tree; one
// that leads nowhere leaves the cursor and is shown as wrong; Backspace takes a letter back, Esc
// forgets them and leaves the window open, any other key forgets them.
TRIAL("Browse: the lines of the branches, hidden folders, letters that jump") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    Shown shown{desk, scene, false};

    SAME(shown.current(), Path{"/home"});
    OUGHT(*shown.form->tree().branches);
    OUGHT(scene.where("└─▾ /").has_value());
    OUGHT(scene.where("  └─▸ home").has_value());

    scene.press(Key{Code::right});
    Shown::settled(desk, scene);

    OUGHT(scene.where("  └─▾ home").has_value());
    OUGHT(scene.where("    ├─▸ Dokumenty").has_value());
    OUGHT(scene.where("    └─▸ Filmy").has_value());
    OUGHT(!shown.form->folders().row_of(Path{"/home/.config"}));

    scene.press(Key{U'.', Mods{.alt = true}});
    Shown::settled(desk, scene);

    OUGHT(shown.form->folders().row_of(Path{"/home/.config"}).has_value());
    SAME(shown.current(), Path{"/home"});

    shown.form->tree().current = *shown.form->folders().row_of(Path{"/home/.config"});
    scene.press(Key{Code::right});
    Shown::settled(desk, scene);
    scene.press(Key{U'.', Mods{.alt = true}});
    Shown::settled(desk, scene);

    OUGHT(!shown.form->folders().row_of(Path{"/home/.config"}));
    SAME(shown.current(), Path{"/home"});

    std::size_t filmy = 0;

    for (std::size_t row = 0; row < shown.form->folders().rows(); ++row)
        if (shown.form->folders().line(row).where == Path{"/home/Filmy"}) ++filmy;

    SAME(filmy, std::size_t{1});

    shown.form->tree().current = *shown.form->folders().row_of(Path{"/home/Filmy"});
    scene.type("d");
    scene.wait(0ms);

    SAME(shown.current(), Path{"/home/Dokumenty"});

    scene.type("OM");
    scene.wait(0ms);

    SAME(shown.current(), Path{"/home/Dom"});
    SAME(*shown.form->jump().text, twa::said::browse::jump("dOM"));
    OUGHT(scene.where(twa::said::browse::jump("dOM")).has_value());
    OUGHT(!shown.form->jump().has_class("warn"));

    scene.type("x");
    scene.wait(0ms);

    SAME(shown.current(), Path{"/home/Dom"});
    OUGHT(shown.form->jump().has_class("warn"));

    scene.press(Key{Code::backspace});
    scene.press(Key{Code::backspace});
    scene.wait(0ms);

    SAME(*shown.form->jump().text, twa::said::browse::jump("dO"));
    SAME(shown.current(), Path{"/home/Dokumenty"});
    OUGHT(!shown.form->jump().has_class("warn"));

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    SAME(*shown.form->jump().text, std::string{});
    OUGHT(shown.form->parent() != nullptr);

    scene.type("f");
    scene.press(Key{Code::up});
    scene.wait(0ms);

    SAME(*shown.form->jump().text, std::string{});
    SAME(shown.current(), Path{"/home/Dół"});

    scene.press(Key{Code::up});
    scene.type("dó");
    scene.wait(0ms);

    SAME(shown.current(), Path{"/home/Dół"});

    scene.press(Key{Code::backspace});
    scene.wait(0ms);

    SAME(*shown.form->jump().text, twa::said::browse::jump("d"));

    shown.form->tree().current = tal::wait(desk.loop, shown.form->folders().revealed(Path{"/home/Dom/Zeszyty"})).value_or(0);
    shown.form->tree().current = tal::wait(desk.loop, shown.form->folders().revealed(Path{"/home/Dokumenty/Alfa"})).value_or(0);
    Shown::settled(desk, scene);
    scene.press(Key{Code::escape});
    scene.type("z");
    scene.wait(0ms);

    SAME(shown.current(), Path{"/home/Dokumenty/Alfa"});
    OUGHT(shown.form->jump().has_class("warn"));

    Scene again{{.screen = {100, 30}}};
    const Shown hidden{desk, again, true};

    again.press(Key{Code::right});
    Shown::settled(desk, again);

    OUGHT(hidden.form->folders().row_of(Path{"/home/.config"}).has_value());
}
