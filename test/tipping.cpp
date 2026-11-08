#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

// The item of a menu of the bar (0 Left, 1 File, 2 Command, 3 Options, 4 Right) with this text, or
// null.
talcite::ui::MenuItem* item(twa::ui::Panels& one, std::size_t menu, const std::string& text) {
    for (const auto& each : one.menubar()->menus()[menu]->children())
        if (auto* made = dynamic_cast<talcite::ui::MenuItem*>(each.get()); made != nullptr && made->text() == text) return made;

    return nullptr;
}

// The text of a File menu item from the language file.
std::string filed(const char* key) { return twa::Lang::instance().get("file", key, "text"); }

}

// An item of the File menu does what its key does, and the hint line says for a while what was
// done and under which key: the label from the Shortcuts page, a dot, the first key.
TRIAL("Tips: an item of the File menu says what was done and under which key") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::MenuItem* made = item(one, 1, filed("mkdir"));

    OUGHT(made != nullptr);

    if (made == nullptr) return;

    made->pick();

    SAME(one.hint()->text(), std::string{"Make directory · F7"});
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Make directory · F7"));
}

// A key says it too, since a key pressed by mistake puzzles as much as a stray click, and a switch
// says how it left things.
TRIAL("Tips: a key says it too, and a switch says how it left things") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    SAME(one.hint()->text(), std::string{"Hidden files: shown · Alt+."});

    OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    SAME(one.hint()->text(), std::string{"Hidden files: hidden · Alt+."});
}

// While the quick filter lasts, the tip that starts it names its own keys: Enter, Esc, and Tab on
// to the Filter window, with the name the window has in the menus. The key that ends it says what
// was done, as any other.
TRIAL("Tips: the quick filter names its keys while it lasts") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'f', talcite::ui::Mods{.ctrl = true}));
    OUGHT(one.left()->narrowing());
    SAME(one.hint()->text(), std::string{"Quick filter · Enter keeps · Esc brings back · Tab Filter…"});

    OUGHT(pressed(one, U'f', talcite::ui::Mods{.ctrl = true}));
    OUGHT(!one.left()->narrowing());
    SAME(one.hint()->text(), std::string{"Quick filter · Ctrl+F"});
}

// The keys the tip names work only while the quick filter lasts, so the tip ends with it, whatever
// ends it: Enter, Esc, Tab on to the Filter window.
TRIAL("Tips: the quick filter's tip goes at once when the filter ends") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    const std::string before = one.hint()->text();
    const std::string tipped = "Quick filter · Enter keeps · Esc brings back · Tab Filter…";

    for (const talcite::ui::Code ending : {talcite::ui::Code::enter, talcite::ui::Code::escape, talcite::ui::Code::tab}) {
        OUGHT(pressed(one, U'f', talcite::ui::Mods{.ctrl = true}));
        SAME(one.hint()->text(), tipped);

        OUGHT(pressed(one, ending));
        OUGHT(!one.left()->narrowing());
        OUGHT(one.hint()->text() != tipped);

        if (ending != talcite::ui::Code::tab) SAME(one.hint()->text(), before);

        for (int closing = 0; closing < 3 && one.modals()->current() != nullptr; ++closing)
            (void)pressed(one, talcite::ui::Code::escape);

        OUGHT(one.modals()->current() == nullptr);
    }
}

// The key is the one the settings give, and an action without a key says only what was done.
TRIAL("Tips: the key comes from the settings, an action without one says only what was done") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("shortcuts", "panels", "hidden", "Alt+H");
    settings.set("shortcuts", "panels", "mkdir", "");

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'h', talcite::ui::Mods{.alt = true}));
    SAME(one.hint()->text(), std::string{"Hidden files: shown · Alt+H"});

    talcite::ui::MenuItem* made = item(one, 1, filed("mkdir"));

    OUGHT(made != nullptr);

    if (made == nullptr) return;

    one.modals()->close();

    made->pick();

    SAME(one.hint()->text(), std::string{"Make directory"});
}

// An action that puts a message of its own into the hint line gets no tip: without a clipboard
// Ctrl+C says the files were not taken. A tip runs out after a while, and the line says again what
// it said before; a message coming meanwhile ends it at once.
TRIAL("Tips: a message wins over the tip, and the tip runs out") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    talcite::fs::Entry file;

    file.where = "/lewy/a.txt";
    file.kind = talcite::fs::Kind::file;

    one.left()->hold("/lewy", {file});

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, U'c', talcite::ui::Mods{.ctrl = true}));
    OUGHT(!one.hint()->text().empty());
    OUGHT(one.hint()->text().find("·") == std::string::npos);

    const std::string message = one.hint()->text();

    OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    OUGHT(one.hint()->text().starts_with("Hidden files"));

    OUGHT(awaited(loop, [&one, &message] {
        (void)one.elapse();

        return one.hint()->text() == message;
    }));
}

// The setting turns the tips off.
TRIAL("Tips: the setting turns them off") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("appearance", "tips", false);

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    SAME(one.hint()->text(), std::string{});
}

// In every bundled language the tip of a switch and of a menu item stands whole in the hint line of
// an 80-column screen.
TRIAL("Tips: in every language a tip stands whole in 80 columns") {
    talcite::Loop loop;

    const std::filesystem::path lang = std::filesystem::path{__FILE__}.parent_path().parent_path() / "lang";

    std::error_code why;

    std::size_t files = 0;

    for (const auto& file : std::filesystem::directory_iterator{lang, why}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const std::string code = talcite::fs::to_string(file.path().stem());

        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::Settings settings;

        twa::ui::Panels one{settings};

        one.left()->hold("/lewy", {});

        (void)one.render({{0, 0}, {80, 24}});

        // The tip of the switch, and its state the other way round.
        for (int twice = 0; twice < 2; ++twice) {
            OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));

            const std::string tip = one.hint()->text();

            if (!anywhere(one.render({{0, 0}, {80, 24}}), tip)) ::tal::testing::fell(__FILE__, __LINE__, code + ": cut: " + tip);
        }

        talcite::ui::MenuItem* made = item(one, 1, filed("mkdir"));

        OUGHT(made != nullptr);

        if (made == nullptr) continue;

        made->pick();

        const std::string tip = one.hint()->text();

        if (!anywhere(one.render({{0, 0}, {80, 24}}), tip)) ::tal::testing::fell(__FILE__, __LINE__, code + ": cut: " + tip);
    }

    OUGHT(files >= 14);

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
