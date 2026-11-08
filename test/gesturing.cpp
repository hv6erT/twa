#include "twa/shortcuts.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/snapshot.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"
#include "strokes.hpp"

// The mouse in the shortcuts: gestures are written next to keys in the panels' settings
// (`DoubleClick`, `RightClick`, `MiddleClick`, `Ctrl+Click`), the right button and Ctrl with the
// left mark by default and a double click opens, a plain left click only moves the cursor whatever
// the settings say, and a gesture given to another action does that action on the row clicked.
// Settings from before gestures keep the mouse marking (`revised`).
namespace {

namespace stdfs = std::filesystem;

using twa::ui::Gesture;
using twa::ui::Shortcuts;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

// A folder with two subfolders and three files.
struct Bench {
    // Makes the folder under the name, empty first.
    explicit Bench(std::string_view name) : base(nooked(name)) {
        stdfs::create_directories(base / "kat");
        stdfs::create_directories(base / "inny");

        for (const char* each : {"a.txt", "b.txt", "c.txt"}) std::ofstream{base / each} << "x";
    }

    stdfs::path base;
};

// The screen row whose left half holds the text, or -1.
int line_of(const talcite::Snapshot& shown, std::string_view said) {
    for (int y = 0; y < shown.size().high; ++y)
        if (read(shown, y).substr(0, 40).find(said) != std::string::npos) return y;

    return -1;
}

// Shows the left panel in the folder and waits until it stands there.
void stood(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {80, 24}});
}

// A press and a release of the button at the row, with the modifiers.
void clicked(twa::ui::Panels& one, int y, talcite::ui::Mouse button, talcite::ui::Mods mods = {}) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{5, y}, press, button, mods};

        (void)one.dispatch(what);
    }
}

}

TRIAL("Shortcuts: gestures are written and read back, and only the panels take them") {
    const std::optional<std::vector<twa::ui::Chord>> chords = Shortcuts::parsed("Ins, RightClick, Ctrl+Click");
    const std::optional<std::vector<Gesture>> gestures = Shortcuts::gestured("Ins, RightClick, Ctrl+Click");

    OUGHT(chords.has_value() && chords->size() == 1);
    OUGHT(gestures.has_value() && gestures->size() == 2);

    if (gestures && gestures->size() == 2) {
        OUGHT((*gestures)[0] == (Gesture{talcite::ui::Mouse::right, false, {}}));
        OUGHT((*gestures)[1] == (Gesture{talcite::ui::Mouse::left, false, ctrl}));
    }

    for (const std::string_view one : {"DoubleClick", "RightClick", "MiddleClick", "Ctrl+Click", "Alt+Shift+Click", "Ctrl+DoubleClick", "Shift+RightClick"}) {
        const std::optional<std::vector<Gesture>> read_back = Shortcuts::gestured(one);

        OUGHT(read_back.has_value() && read_back->size() == 1);

        if (read_back && read_back->size() == 1) SAME(Shortcuts::written(read_back->front()), std::string{one});
    }

    SAME(Shortcuts::gestured("ctrl+click")->front(), (Gesture{talcite::ui::Mouse::left, false, ctrl}));

    // A plain click is no gesture: the left button always moves the cursor.
    OUGHT(!Shortcuts::readable(twa::ui::Act::open, "Click"));
    OUGHT(!Shortcuts::readable(twa::ui::Act::open, "Enter, Click"));
    OUGHT(!Shortcuts::readable(twa::ui::Act::open, "TripleClick"));
    OUGHT(Shortcuts::readable(twa::ui::Act::open, "Enter, DoubleClick"));

    // The editor and the viewer have no rows to click.
    OUGHT(!twa::ui::Keys<twa::ui::Deed>::readable(twa::ui::Deed{}, "DoubleClick"));

    const Shortcuts built = Shortcuts::built();

    SAME(built.listed(twa::ui::Act::mark), std::string{"Ins, Ctrl+T, RightClick, Ctrl+Click"});
    SAME(built.listed(twa::ui::Act::open), std::string{"Enter, DoubleClick"});
    OUGHT(built.struck(Gesture{talcite::ui::Mouse::left, true, {}}) == twa::ui::Act::open);
    OUGHT(built.clashes().empty());

    // The same gesture for two actions: the earlier one keeps it, and the clash says which gesture.
    twa::Settings settings;

    settings.set("shortcuts", "panels", "help", std::string{"F1, MiddleClick"});
    settings.set("shortcuts", "panels", "menu", std::string{"F2, MiddleClick"});

    const Shortcuts clashed = Shortcuts::read(settings);

    OUGHT(clashed.struck(Gesture{talcite::ui::Mouse::middle, false, {}}) == twa::ui::Act::help);
    OUGHT(clashed.gestures(twa::ui::Act::menu).empty());
    OUGHT(clashed.clashes().size() == 1 && clashed.clashes().front().gesture == (Gesture{talcite::ui::Mouse::middle, false, {}}));
}

// By default the right button and Ctrl with the left mark, and a plain left click moves the cursor
// to another row without taking the marks with it: it chooses, it does not add to the choice.
TRIAL("Mouse: by default the right button and Ctrl+Click mark, a left click only moves the cursor") {
    talcite::Loop loop;

    const Bench bench{"twa-gesty-domyslne"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    stood(loop, one, bench.base);

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});
    const int a = line_of(shown, "a.txt");
    const int b = line_of(shown, "b.txt");
    const int c = line_of(shown, "c.txt");

    OUGHT(a > 0 && b > a && c > b);

    clicked(one, a, talcite::ui::Mouse::right);
    clicked(one, b, talcite::ui::Mouse::left, ctrl);

    SAME(one.left()->marked().size(), std::size_t{2});

    clicked(one, c, talcite::ui::Mouse::left);

    SAME(one.left()->marked().size(), std::size_t{2});
    SAME(one.left()->current()->where.filename(), stdfs::path{"c.txt"});

    clicked(one, a, talcite::ui::Mouse::left);

    SAME(one.left()->marked().size(), std::size_t{2});
    SAME(one.left()->current()->where.filename(), stdfs::path{"a.txt"});
}

// The right button given to Open opens the row it clicks (here a folder, which is entered) and
// marks nothing; with no gesture of marking left on it, dragging with it paints nothing either.
TRIAL("Mouse: the right button given to Open opens, and neither marks nor paints") {
    talcite::Loop loop;

    const Bench bench{"twa-gesty-prawy"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    settings.set("shortcuts", "panels", "mark", std::string{"Ins"});
    settings.set("shortcuts", "panels", "open", std::string{"Enter, DoubleClick, RightClick"});
    one.rekeyed();

    stood(loop, one, bench.base);

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});
    const int a = line_of(shown, "a.txt");
    const int c = line_of(shown, "c.txt");
    const int folder = line_of(shown, "/kat");

    OUGHT(a > 0 && c > a && folder > 0);

    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::move, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{5, press == talcite::ui::Press::down ? a : c}, press, talcite::ui::Mouse::right};

        (void)one.dispatch(what);
    }

    OUGHT(one.left()->marked().empty());

    // Ctrl with the left button no longer marks either: Mark has Ins only.
    clicked(one, a, talcite::ui::Mouse::left, ctrl);

    OUGHT(one.left()->marked().empty());

    clicked(one, folder, talcite::ui::Mouse::right);

    OUGHT(awaited(loop, [&one, &bench] { return one.left()->where() == bench.base / "kat"; }));
}

// Without DoubleClick in Open a double click does nothing; the middle button can take Open in its
// place, and a double click can be given to Mark.
TRIAL("Mouse: a double click only opens while Open has it; the middle button can open instead") {
    talcite::Loop loop;

    const Bench bench{"twa-gesty-dwuklik"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    settings.set("shortcuts", "panels", "open", std::string{"Enter, MiddleClick"});
    settings.set("shortcuts", "panels", "mark", std::string{"Ins, DoubleClick"});
    one.rekeyed();

    stood(loop, one, bench.base);

    talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});
    const int folder = line_of(shown, "/kat");
    const int a = line_of(shown, "a.txt");

    OUGHT(folder > 0 && a > 0);

    clicked(one, folder, talcite::ui::Mouse::left);
    clicked(one, folder, talcite::ui::Mouse::left);
    settled(loop);

    SAME(one.left()->where(), bench.base);
    SAME(one.left()->marked().size(), std::size_t{1});

    // A gesture that marks toggles the row it clicks, as the right button does, and the cursor stays
    // there; Mark from the keyboard steps down.
    SAME(one.left()->current()->where.filename(), stdfs::path{"kat"});

    clicked(one, a, talcite::ui::Mouse::left);
    clicked(one, a, talcite::ui::Mouse::left);

    SAME(one.left()->marked().size(), std::size_t{2});

    clicked(one, folder, talcite::ui::Mouse::middle);

    OUGHT(awaited(loop, [&one, &bench] { return one.left()->where() == bench.base / "kat"; }));
}

// Settings from before gestures: someone with their own keys for Mark gets the two gestures that
// used to mark by themselves, once; a later removal stays; the built-in value needs nothing.
TRIAL("Settings: revision 1 gives one's own Mark keys the mouse, once") {
    twa::Settings untouched;

    OUGHT(twa::revised(untouched));
    SAME(untouched.get<std::string>("shortcuts", "panels", "mark"), std::string{"Ins, Ctrl+T, RightClick, Ctrl+Click"});
    OUGHT(!untouched.changed("shortcuts", "panels", "mark"));
    SAME(untouched.get<int>("revision", "number"), 1);
    OUGHT(!twa::revised(untouched));

    twa::Settings own;

    own.set("shortcuts", "panels", "mark", std::string{"Ins"});

    OUGHT(twa::revised(own));
    SAME(own.get<std::string>("shortcuts", "panels", "mark"), std::string{"Ins, RightClick, Ctrl+Click"});

    own.set("shortcuts", "panels", "mark", std::string{"Ins"});

    OUGHT(!twa::revised(own));
    SAME(own.get<std::string>("shortcuts", "panels", "mark"), std::string{"Ins"});

    twa::Settings none;

    none.set("shortcuts", "panels", "mark", std::string{});

    OUGHT(twa::revised(none));
    SAME(none.get<std::string>("shortcuts", "panels", "mark"), std::string{"RightClick, Ctrl+Click"});

    twa::Settings chosen;

    chosen.set("shortcuts", "panels", "mark", std::string{"Ins, MiddleClick"});

    OUGHT(twa::revised(chosen));
    SAME(chosen.get<std::string>("shortcuts", "panels", "mark"), std::string{"Ins, MiddleClick"});
}

// The screen revises its settings once it stands (`Panels::revise`): it writes the file and reads
// the keys again, so the right button marks at once for someone whose Mark had only Ins.
TRIAL("Settings: the screen revises its settings, saves them and marks with the mouse at once") {
    talcite::Loop loop;

    const Bench bench{"twa-gesty-rewizja"};
    const stdfs::path file = nooked("twa-gesty-rewizja-ustawienia") / "settings.json";

    twa::Settings settings{file};

    settings.set("shortcuts", "panels", "mark", std::string{"Ins"});

    twa::ui::Panels one{settings};

    one.revise();

    OUGHT(awaited(loop, [&file] { return stdfs::exists(file); }));

    twa::Settings read_back{file};

    SAME(outcome(loop, read_back.read()), std::string{});
    SAME(read_back.get<int>("revision", "number"), 1);
    SAME(read_back.get<std::string>("shortcuts", "panels", "mark"), std::string{"Ins, RightClick, Ctrl+Click"});

    stood(loop, one, bench.base);

    const int a = line_of(one.render({{0, 0}, {80, 24}}), "a.txt");

    clicked(one, a, talcite::ui::Mouse::right);

    SAME(one.left()->marked().size(), std::size_t{1});
}
