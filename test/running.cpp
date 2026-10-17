#include "twa/program.hpp"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/capabilities.hpp"
#include "talcite/event.hpp"
#include "talcite/image.hpp"
#include "talcite/modals.hpp"
#include "talcite/fs.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/table.hpp"
#include "talcite/view.hpp"
#include "talcite/term.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "talcite/shape.hpp"
#include "talcite/viewer.hpp"
#include "twa/viewscreen.hpp"
#include "twa/about.hpp"
#include "twa/codecs.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/source.hpp"
#include "twa/handbook.hpp"
#include "twa/lang.hpp"
#include "twa/roster.hpp"
#include "twa/skins.hpp"
#include "twa/panels.hpp"
#include "twa/paths.hpp"
#include "twa/preferences.hpp"
#include "twa/editscreen.hpp"
#include "twa/settings.hpp"

#include "image.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

using twa::ui::Program;

namespace {

namespace stdfs = std::filesystem;

// A directory with the file plik.txt (holding "abc") and a subdirectory. The program starts in the
// current directory, so a trial enters it for the program's lifetime.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-program");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// A stand-in source named TMDB: every search gives one candidate.
class Told : public twa::shelf::Source {
public:
    // Always rejects: the stand-in has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(twa::shelf::Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // The name shown to the user, as for the real TMDB source.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The id of the real TMDB source.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Takes every kind.
    [[nodiscard]] bool suits(twa::shelf::Kind) const override { return true; }

    // Counts the call and answers with Heat (1995), TMDB id 949.
    [[nodiscard]] talcite::Promise<std::vector<twa::shelf::Candidate>> seek(twa::shelf::Identity,
                                                                           twa::shelf::Tongue) override {
        calls.fetch_add(1);

        twa::shelf::Candidate made;

        made.source = "tmdb";
        made.id = "949";
        made.card.identity.title = "Heat";
        made.card.identity.years.from = 1995;

        return talcite::run(talcite::io(), [made]() -> std::vector<twa::shelf::Candidate> { return std::vector<twa::shelf::Candidate>{made}; });
    }

    // The candidate's own card, unchanged.
    [[nodiscard]] talcite::Promise<twa::shelf::Card> detail(twa::shelf::Candidate one, twa::shelf::Tongue) override {
        return talcite::run(talcite::io(), [one]() -> twa::shelf::Card { return one.card; });
    }

    std::atomic<int> calls{0};
};

struct Here {
    stdfs::path was;

    // Enters the directory, remembering the current one.
    explicit Here(const stdfs::path& where) {
        std::error_code why;

        was = stdfs::current_path(why);
        stdfs::current_path(where, why);
    }

    // Returns to the directory that was current before.
    ~Here() {
        std::error_code why;

        stdfs::current_path(was, why);
    }

    Here(const Here&) = delete;
    Here& operator=(const Here&) = delete;
    Here(Here&&) = delete;
    Here& operator=(Here&&) = delete;
};

// Writes a handbook at the path the screen asks for, in the substituted settings directory.
void booked(const std::string& json) {
    std::error_code why;

    stdfs::create_directories(twa::paths::user(), why);

    std::ofstream{twa::Handbook::where(), std::ios::binary} << json;
}

// Removes the handbook written by `booked`.
void unbooked() {
    std::error_code why;

    stdfs::remove(twa::Handbook::where(), why);
}

// Writes a 1x1 PNG with data, which the real decoder accepts.
void pictured(const stdfs::path& where) {
    std::ofstream out{where, std::ios::binary};

    const unsigned char png[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
                                 0x0c, 0x49, 0x44, 0x41, 0x54, 0x08, 0xd7, 0x63, 0xf8, 0xcf, 0xc0, 0x00,
                                 0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xdd, 0x8d, 0xb0, 0x00, 0x00, 0x00,
                                 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    out.write(reinterpret_cast<const char*>(png), sizeof png);
}

// The trial's settings file, fresh and separate every time: the program reads the settings itself,
// and whatever a previous trial wrote (OK in the options, Alt+period) must not reach the next one.
// The panels start in the current directory (`panel.start` set to here), because the trials of this
// file put their files there; starting from memory and This computer are tested in `starting.cpp`.
// The language is English outright, because the built-in auto would speak the system's language,
// and the trials read texts. The program state (state.json) lies next to the settings file, so it
// is fresh too.
stdfs::path aside() {
    const stdfs::path made = nooked("twa-program-ustawienia") / "settings.json";

    std::ofstream{made, std::ios::binary} << R"({"appearance": {"language": "en-US"}, "panel": {"start": "here"}})"
                                          << '\n';

    return made;
}

// The program's start is a chain of promises (settings, language, skin), so the panels appear only
// after turns of the loop. This turns it until they stand on the terminal.
twa::ui::Panels& begun(talcite::Loop& loop, talcite::Term& term, Program& program) {
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    return program.panels();
}

}

// The program assembles the application: the panels exist from the start, stand first on the list
// and are the screen shown.
TRIAL("Program: the panels exist from the start, on the list and on the terminal") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    same(program.screens().many(), std::size_t{1});
    ought(&program.screens()[0] == &program.panels());
    ought(term.shown() == &program.panels());

    // Both panels start in the current directory.
    ought(awaited(loop, [&program, where] {
        return program.panels().left()->where() == where && !program.panels().left()->entries().empty() &&
               program.panels().right()->where() == where;
    }));
}

// F4 on a file: the editor joins the list, stands on the terminal and gets the file, and F10 sends
// it away and returns to the panels. A second F4 creates it anew.
TRIAL("Program: F4 shows the editor, F10 returns to the panels") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    // Row 2 is plik.txt (after `..` and podkatalog).
    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    same(program.screens().many(), std::size_t{2});

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    same(scribe->draft()->where(), where / "plik.txt");

    ought(awaited(loop, [scribe, &term] {
        (void)term.shown()->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    // F10 without changes leaves without asking.
    ought(pressed(*scribe, talcite::ui::Code::f10));

    same(program.screens().many(), std::size_t{1});
    ought(term.shown() == &panels);

    // A second F4: a new editor, on the list again.
    ought(pressed(panels, talcite::ui::Code::f4));

    same(program.screens().many(), std::size_t{2});
    ought(dynamic_cast<twa::ui::EditScreen*>(term.shown()) != nullptr);
    ought(term.shown() != scribe);
}

// F3 on a file: the preview joins the same way, and F3 in it returns to the panels. The editor and
// the preview stand on the list together, and a key goes to the one that is shown.
TRIAL("Program: F3 shows the preview and the list holds both screens") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    same(program.screens().many(), std::size_t{2});
    same(glance->preview()->where(), where / "plik.txt");

    // Now the editor as well: three screens on the list.
    ought(pressed(*glance, talcite::ui::Code::f3));
    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{1});

    ought(pressed(panels, talcite::ui::Code::f4));
    ought(pressed(panels, talcite::ui::Code::f3));

    same(program.screens().many(), std::size_t{3});
    ought(dynamic_cast<twa::ui::ViewScreen*>(term.shown()) != nullptr);
}

// Saving in the editor refreshes the panels standing in the file's directory. The screens live in
// separate roots and tell each other about it only through `Program`.
TRIAL("Program: saving in the editor refreshes the panels") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    const auto sized = [&panels] {
        for (const talcite::fs::Entry& each : panels.left()->entries())
            if (each.where.filename() == "plik.txt") return each.size;

        return std::uintmax_t{0};
    };

    same(sized(), std::uintmax_t{3});

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe, &term] {
        (void)term.shown()->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    typed(*scribe, "XY");

    ought(pressed(*scribe, talcite::ui::Code::f2));
    ought(awaited(loop, [&sized] { return sized() == 5; }));
}


// The image seam goes from `Program` to the preview: a file with a PNG header opens as an image,
// not as text. Without the seam it would be text, the same decision as in `ViewScreen`; here the
// path is tested: the decoder enters in app/twa.cpp, and `Program` passes it on.
TRIAL("Program: the image seam reaches the preview") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    pictured(where / "zdjecie.png");

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()},
                    pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    // The rows: `..`, podkatalog, plik.txt, zdjecie.png.
    panels.left()->table()->which(3);

    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    same(glance->preview()->where(), where / "zdjecie.png");

    ought(awaited(loop, [glance] {
        (void)glance->render({{0, 0}, {80, 24}});

        return !glance->preview()->awaiting();
    }));

    same(glance->preview()->format(), talcite::Format::png);
}

// The sources and the image seam reach the panels from `Program`: tidying up asks the source, and
// About draws the logo as an image on its tab of films.
TRIAL("Program: the sources reach tidying up and the image seam reaches the About window") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-program-zrodla");

    std::ofstream{where / "heat.mkv"} << "wideo";

    Here here{where};

    const auto source = std::make_shared<Told>();

    talcite::Term term{{}, muted()};
    Program program{term,
                    settings,
                    twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                    talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()},
                    pocketed(),
                    {talcite::Seam<twa::shelf::Source>{source}}};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    ought(pressed(panels, U't', talcite::ui::Mods{.alt = true}));

    // The window opens at once and asks the source in the background; the row then says what the
    // source proposes.
    ought(awaited(loop, [&panels] { return dynamic_cast<twa::ui::ReviewDialog*>(panels.modals()->current()) != nullptr; }));
    ought(awaited(loop, [&panels] { return anywhere(panels.render({{0, 0}, {140, 30}}), "TMDB: "); }));
    same(source->calls.load(), 1);

    panels.modals()->close();

    // The logo lies in the user directory; the window reads it only when it opens.
    const stdfs::path logo = twa::paths::user() / "images" / "tmdb.png";

    std::error_code why;

    stdfs::create_directories(logo.parent_path(), why);

    pictured(logo);

    (void)panels.render({{0, 0}, {100, 30}});

    ought(pressed(panels, talcite::ui::Code::f9));
    ought(pressed(panels, U'O'));
    ought(pressed(panels, U'A'));

    auto* about = dynamic_cast<twa::ui::About*>(panels.modals()->current());

    ought(about != nullptr);

    // The logo stands on the tab of films.
    ought(pressed(panels, talcite::ui::Code::right));

    const std::function<bool(talcite::ui::Node&)> drawn = [&drawn](talcite::ui::Node& one) {
        if (dynamic_cast<talcite::ui::Image*>(&one) != nullptr) return true;

        for (std::size_t at = 0; at < one.children().many(); ++at)
            if (drawn(*one.children()[at])) return true;

        return false;
    };

    ought(awaited(loop, [&drawn, about] { return drawn(*about); }));

    panels.modals()->close();

    stdfs::remove(logo, why);

    // Tidying up stored the list of libraries; wait for the file so the write does not land in the
    // next trial.
    ought(awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    }));
}

// The output of a handbook command (F2 with "view": true) goes to the preview: the panels announce
// an `OutputEvent`, and `Program` calls `ViewScreen::show` under the command's title.
TRIAL("Program: the output of an F2 command shows in the preview") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    booked(R"({"commands": [{"key": "e", "text": "Echo file", "view": true, "run": ["echo hello"]}]})");

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    ought(pressed(panels, talcite::ui::Code::f2));
    ought(awaited(loop, [&panels] { return panels.modals()->current() != nullptr; }));

    typed(panels, "e");

    ought(awaited(loop,
                  [&term] { return dynamic_cast<twa::ui::ViewScreen*>(term.shown()) != nullptr; }));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    same(talcite::fs::to_string(glance->preview()->where()), std::string{"Echo file"});
    ought(awaited(loop, [glance] {
        (void)glance->render({{0, 0}, {80, 24}});

        return glance->preview()->viewer()->lines().has_value();
    }));

    unbooked();
}

namespace {

// A silent console that calls itself xterm-kitty; without any exchange the probe infers graphics
// from that.
class Kitty : public Mute {
public:
    // TERM is xterm-kitty; every other variable is as in `Mute`.
    [[nodiscard]] std::optional<std::string> variable(std::string_view name) const override {
        if (name == "TERM") return std::string{"xterm-kitty"};

        return Mute::variable(name);
    }
};

}

// The skin and the color depth come from the settings: `Program` puts the skin on the panels and
// hands the color depth to the terminal, so a `Term` with the wish mono reports mono even if the
// terminal can do more. Pictures (`appearance.pictures`) are a wish too: by default pixels when the
// terminal has them, so nothing turns graphics off, and the picture characters are sextants, which
// the trial's silent console allows; `sextants` turns pixels off, and `blocks` also takes block
// characters.
TRIAL("Program: the skin from the settings on the panels, color depth and pictures in the terminal") {
    twa::Settings settings{aside()};

    same(settings.get<std::string>("appearance", "pictures"), std::string{"pixels"});

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    std::error_code why;

    stdfs::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-program.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    // The program reads the settings itself, from the file, as at startup, so the trial puts them
    // there.
    settings.set("appearance", "skin", "proba-program");
    settings.set("appearance", "colors", "mono");
    settings.set("panel", "start", "here");
    settings.set("appearance", "language", "en-US");

    same(outcome(loop, settings.write()), std::string{});

    {

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        // `Term::reconfigure` defers the wish to the loop, so the color depth arrives one turn later;
        // in the program this happens before the panels' first frame.
        ought(awaited(loop, [&term] { return term.colors() == talcite::Colors::mono; }));
        ought(term.blocks() == talcite::ui::Blocks::sextants);

        const talcite::Style got = program.panels().skin().style("talcite.normal");

        ought(!got.foreground.transparent);
        same(static_cast<int>(got.foreground.red), 255);

        // The preview and the editor wear the panels' skin: they get it from the program and do not
        // read it themselves.
        twa::ui::Panels& panels = program.panels();

        ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

        panels.left()->table()->which(2);

        ought(pressed(panels, talcite::ui::Code::f3));

        auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

        ought(glance != nullptr);
        same(static_cast<int>(glance->skin().style("talcite.normal").foreground.red), 255);

        ought(pressed(*glance, talcite::ui::Code::f3));
        ought(term.shown() == &panels);
        ought(pressed(panels, talcite::ui::Code::f4));

        auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

        ought(scribe != nullptr);
        same(static_cast<int>(scribe->skin().style("talcite.normal").foreground.red), 255);
    }

    stdfs::remove(twa::skins::where() / "proba-program.json", why);

    // The skin file is gone: the program runs on the built-in skin and leaves the name in the
    // settings alone, since a vanished file is no reason to forget which skin the user chose.
    {

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        ought(program.panels().skin().style("talcite.normal").foreground.transparent);
        same(settings.get<std::string>("appearance", "skin"), std::string{"proba-program"});
        ought(settings.changed("appearance", "skin"));

        // A pending reconfiguration of the terminal holds a pointer to its state, so the loop must
        // run it before the terminal is destroyed, because the trial turns the loop again later.
        settled(loop);
    }

    // A terminal that introduces itself as kitty: the probe says "graphics", so it shows whether the
    // wish turned graphics off. Pixels, the default, do not; sextants and blocks do.

    const auto graphed = [&loop, &settings](const char* said, talcite::Graphics wanted, talcite::ui::Blocks grain) {
        settings.set("appearance", "pictures", said);

        same(outcome(loop, settings.write()), std::string{});

        talcite::Term term{{}, talcite::Seam<talcite::Console>{std::make_shared<Kitty>()}};
        Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        ought(awaited(loop, [&term, wanted, grain] { return term.graphics() == wanted && term.blocks() == grain; }));

        settled(loop);
    };

    graphed("pixels", talcite::Graphics::kitty, talcite::ui::Blocks::sextants);
    graphed("sextants", talcite::Graphics::none, talcite::ui::Blocks::sextants);
    graphed("blocks", talcite::Graphics::none, talcite::ui::Blocks::basic);

    stdfs::remove(settings.where(), why);
}

// Alt+} and Alt+{ cycle through the list of screens, both ways, from every screen, like ScreenNext
// and ScreenPrev in Midnight Commander. The screen stays on the list meanwhile, so the editor
// survives a return to the panels with the file it holds.
TRIAL("Program: Alt+} and Alt+{ cycle through the screens") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    // From the editor to the panels and back; the editor stays on the list with the file open.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{2});

    ought(pressed(panels, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == scribe);
    same(scribe->draft()->where(), where / "plik.txt");

    // The brace alone, without Alt, switches nothing.
    ought(pressed(*scribe, U'}'));
    ought(term.shown() == scribe);

    // There is one editor: F4 from the panels returns to the same screen instead of creating
    // another.
    ought(pressed(*scribe, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    ought(pressed(panels, talcite::ui::Code::f4));
    ought(term.shown() == scribe);
    same(program.screens().many(), std::size_t{2});

    // The same in the other direction.
    ought(pressed(*scribe, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    // A third screen, the preview. The order on the list is the order of joining.
    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    same(program.screens().many(), std::size_t{3});

    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    ought(pressed(panels, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == glance);

    // There is also one preview: F3 from the panels returns to it.
    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    ought(pressed(panels, talcite::ui::Code::f3));
    ought(term.shown() == glance);
    same(program.screens().many(), std::size_t{3});
}

// Alt+` opens the list window on the modal stack of the shown screen; Enter on a row switches, Esc
// changes nothing. The Screen list item in the Command menu does the same.
TRIAL("Program: Alt+` shows the screen list and a choice switches") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    // The window is on the editor's modal stack, because the editor stands on the terminal; the rows
    // say what is what.
    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));

    auto* window = dynamic_cast<twa::ui::Roster*>(scribe->modals()->current());

    ought(window != nullptr);
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "Panels"));
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "Edit: "));

    // The cursor stands on the shown screen, so Enter without a move changes nothing.
    ought(pressed(*scribe, talcite::ui::Code::enter));
    ought(scribe->modals()->current() == nullptr);
    ought(term.shown() == scribe);

    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));

    // Esc: nothing changes.
    ought(pressed(*scribe, talcite::ui::Code::escape));
    ought(scribe->modals()->current() == nullptr);
    ought(term.shown() == scribe);

    // Enter on the first row: the panels.
    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));
    ought(pressed(*scribe, talcite::ui::Code::up));
    ought(pressed(*scribe, talcite::ui::Code::enter));

    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{2});

    // The Screen list item in the Command menu sends the same key.
    auto* listed = dynamic_cast<talcite::ui::MenuItem*>(panels.menubar()->menus()[2]->children()[13].get());

    ought(listed != nullptr);

    listed->pick();

    ought(dynamic_cast<twa::ui::Roster*>(panels.modals()->current()) != nullptr);
    ought(pressed(panels, talcite::ui::Code::down));
    ought(pressed(panels, talcite::ui::Code::enter));

    ought(term.shown() == scribe);
}

// Options confirmed at the panels tune a screen that stands on the list even though it is not
// shown: here the editor, to which Alt+} returns.
TRIAL("Program: OK in the options tunes the editor standing on the list") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(!scribe->draft()->editor()->wrapped());

    // To the panels without removing the editor.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(panels.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    // The skin file is in place before the options window reads the list; otherwise the choice
    // would not be on it.
    std::error_code why;

    stdfs::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-opcje.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    stdfs::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"menu":{"left":{"text":"Lewy"}},"editmenu":{"file":{"text":"Plik"}}})";

    wanted->pick();

    ought(awaited(loop, [&panels] { return panels.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(panels.modals()->current());

    ought(window != nullptr);

    // A new skin, wrapping and language: the editor gets everything though it is off screen, the same
    // skin the panels put on after the options and the menu in the language the panels have already
    // read, so it is tuned only once both have arrived.
    settings.set("editor", "wrap", true);
    settings.set("appearance", "skin", "proba-opcje");
    settings.set("appearance", "language", "xx-PL");
    window->revert();

    ought(pressed(panels, talcite::ui::Code::enter));

    ought(awaited(loop, [scribe] { return scribe->draft()->editor()->wrapped(); }));
    same(static_cast<int>(scribe->skin().style("talcite.normal").foreground.red), 255);
    ought(anywhere(panels.render({{0, 0}, {80, 24}}), "Lewy"));
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "Plik"));

    stdfs::remove(twa::skins::where() / "proba-opcje.json", why);
    stdfs::remove(twa::Lang::where() / "xx-PL.json", why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// F10 in the panels ends the program, but screen by screen, as in Midnight Commander: every open
// screen gets a chance to leave in its own way, and the editor asks about unsaved changes. Cancel
// stops the exit.
TRIAL("Program: exiting asks the editor about unsaved changes, Cancel stops it") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    typed(*scribe, "X");

    ought(scribe->draft()->editor()->dirty());

    // To the panels; the editor stays on the list, with unsaved changes.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    // F10 in the panels: the question is asked in the editor, which comes onto the terminal.
    ought(pressed(panels, talcite::ui::Code::f10));

    ought(term.shown() == scribe);
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "File was modified"));

    // Cancel: nothing leaves, and the file on disk is unchanged.
    ought(pressed(*scribe, U'C'));

    ought(scribe->modals()->current() == nullptr);
    same(program.screens().many(), std::size_t{2});
    ought(term.shown() == scribe);

    // Now No: the editor leaves, the panels remain, and the exit goes on.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(pressed(panels, talcite::ui::Code::f10));
    ought(pressed(*scribe, U'N'));

    same(program.screens().many(), std::size_t{1});
    ought(term.shown() == &panels);
}

// A stopped exit really stops: the editor announces a `StayEvent` and the program stops exiting.
// Without it, an ordinary close of the editor a moment later would carry the program's exit on and
// remove the preview, which nobody asked for.
TRIAL("Program: a stopped exit does not resume on an ordinary close of the editor") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    // The editor first, with unsaved changes; the preview second.
    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    typed(*scribe, "X");

    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    same(program.screens().many(), std::size_t{3});

    // The exit asks the editor; Cancel stops it.
    ought(pressed(panels, talcite::ui::Code::f10));
    ought(term.shown() == scribe);
    ought(pressed(*scribe, U'C'));

    same(program.screens().many(), std::size_t{3});

    // An ordinary close of the editor: F10 in the editor and No. Only the editor leaves; the
    // preview stays.
    ought(pressed(*scribe, talcite::ui::Code::f10));
    ought(pressed(*scribe, U'N'));

    same(program.screens().many(), std::size_t{2});
}

// A screen with nothing to ask about (the preview, an editor without changes) leaves on exit by
// itself, one after another, until only the panels remain.
TRIAL("Program: exiting removes the screens without questions one by one") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    // The preview first, the editor second: the exit goes through the list from its start, so the
    // second leaves only if the first really carried the exit on.
    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);

    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    same(program.screens().many(), std::size_t{3});

    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    ought(pressed(panels, talcite::ui::Code::f10));

    // Both left without a single question; only the panels remain on the list.
    same(program.screens().many(), std::size_t{1});
    ought(panels.modals()->current() == nullptr);
}

// Two departures in one go: No in the editor removes the editor, and the exit goes on and removes
// the preview, all inside the handler of the editor's button. The editor must survive until that
// handler ends, even though a second screen is removed after it.
TRIAL("Program: a chain of departures does not destroy the editor inside its own handler") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    panels.left()->table()->which(2);

    // The editor first, with unsaved changes, the preview after it.
    ought(pressed(panels, talcite::ui::Code::f4));

    auto* scribe = dynamic_cast<twa::ui::EditScreen*>(term.shown());

    ought(scribe != nullptr);
    ought(awaited(loop, [scribe] {
        (void)scribe->render({{0, 0}, {80, 24}});

        return !scribe->draft()->awaiting();
    }));

    typed(*scribe, "X");

    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));

    same(program.screens().many(), std::size_t{3});

    const std::weak_ptr<talcite::ui::Node> written = scribe->weak_from_this();
    const std::weak_ptr<talcite::ui::Node> seen = glance->weak_from_this();

    ought(pressed(panels, talcite::ui::Code::f10));
    ought(term.shown() == scribe);
    ought(pressed(*scribe, U'N'));

    same(program.screens().many(), std::size_t{1});
    ought(term.shown() == &panels);

    // Both are removed, but they live until the next turn of the loop.
    ought(!written.expired());
    ought(!seen.expired());

    (void)loop.turn();

    ought(written.expired());
    ought(seen.expired());
}

namespace {

// Writes the settings file by hand, as the program's start would find it.
void planted_settings(twa::Settings& settings, const std::string& text) {
    std::error_code why;

    stdfs::create_directories(settings.where().parent_path(), why);

    std::ofstream{settings.where(), std::ios::binary | std::ios::trunc} << text;
}

// The whole content of the file.
std::string settings_text(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Where repairing keeps the original of a broken settings file: next to it, with .broken appended.
stdfs::path settings_broken(const twa::Settings& settings) {
    stdfs::path made = settings.where();

    made += ".broken";

    return made;
}

// Removes the settings file and its kept original.
void settings_cleared(twa::Settings& settings) {
    std::error_code why;

    stdfs::remove(settings.where(), why);
    stdfs::remove(settings_broken(settings), why);
}

// Sends a letter, or the given key code, to the screen shown on the terminal; true when it was
// handled.
bool sent(talcite::Term& term, char32_t letter, talcite::ui::Code code = talcite::ui::Code::none) {
    talcite::ui::KeyEvent what{code == talcite::ui::Code::none ? talcite::ui::Key{letter} : talcite::ui::Key{code}};

    return term.shown()->dispatch(what);
}

}

// A damaged settings file: a question comes before any screen. Skip starts on the built-in values
// and resolves nothing: the file stays untouched, and so does the damage mark. Esc does the same as
// Skip.
TRIAL("Program: damaged settings ask before the screens, Skip and Esc start on the built-in values") {
    twa::Settings settings{aside()};

    for (const bool escaped : {false, true}) {
        talcite::Loop loop;

        const stdfs::path where = nook();

        Here here{where};

        const std::string broken = R"({"panel": {"hidden": true,}, "keys": {"tmdb": "tajne"})";

        planted_settings(settings, broken);

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        ought(awaited(loop, [&term] { return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be read"); }));
        ought(settings.damaged());

        threw((void)program.panels());
        threw((void)program.screens());

        ought(term.shown() != nullptr);
        ought(anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be read"));

        if (escaped) ought(sent(term, 0, talcite::ui::Code::escape));
        else ought(sent(term, U'S'));

        // After the question the language and the skin are read again, so the panels appear after
        // turns of the loop.
        (void)begun(loop, term, program);
        same(program.screens().many(), std::size_t{1});
        ought(settings.damaged());
        ought(!program.panels().left()->hidden());
        same(settings_text(settings.where()), broken);

        settings_cleared(settings);
    }
}

// Repair: the file becomes readable again, the original lies next to it, and the screens are born
// from the repaired settings.
TRIAL("Program: Repair at startup brings the screens up with the repaired settings") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    const std::string broken = R"({"panel": {"hidden": true,}, // ukryte widać
    })";

    planted_settings(settings, broken);

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    ought(awaited(loop, [&term] { return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be read"); }));

    ought(sent(term, U'p'));
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    ought(!settings.damaged());
    ought(program.panels().left()->hidden());
    same(settings_text(settings_broken(settings)), broken);

    settings_cleared(settings);
}

// The file may name another language, so after a repair the language is read again before the
// screens appear.
TRIAL("Program: after a repair at startup the language follows the repaired file") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    const stdfs::path polish = twa::Lang::where() / "pl-PL.json";

    std::ofstream{polish, std::ios::binary} << R"({"screens": {"panels": "Panele"}})";

    planted_settings(settings, R"({"appearance": {"language": "pl-PL",},})");

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    ought(awaited(loop, [&term] { return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be read"); }));

    ought(sent(term, U'p'));
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    same(twa::Lang::instance().code(), std::string{"pl-PL"});

    std::error_code why;

    stdfs::remove(polish, why);

    settings_cleared(settings);

    (void)outcome(loop, twa::Lang::instance().read("en-US"));
}

// A repair that failed returns to the question with a note; Restore defaults starts afresh.
TRIAL("Program: a failed repair returns to the question, Restore defaults starts on the built-in values") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    const std::string broken = "to nie jest JSON";

    planted_settings(settings, broken);

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    ought(awaited(loop, [&term] { return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be read"); }));

    talcite::ui::Root* asking = term.shown();

    ought(sent(term, U'p'));
    ought(awaited(loop, [&term] { return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "cannot be repaired"); }));

    ought(term.shown() == asking);
    threw((void)program.panels());
    ought(settings.damaged());

    ought(sent(term, U'd'));
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    ought(!settings.damaged());
    same(settings_text(settings_broken(settings)), broken);

    settings_cleared(settings);
}

namespace {

// Presses every enabled field of the key bar directly and returns how many `PickEvent`s reached the
// screen's root, that is, how many fields nobody took. `enabled` counts the fields pressed, so the
// trial cannot pass on an empty bar. The root listens only while the fields are pressed: the hook
// goes at the end of the call.
std::size_t unclaimed(talcite::ui::Root& top, const talcite::ui::Legend& legend, std::size_t& enabled) {
    std::size_t reached = 0;

    const talcite::ui::Hook hook = top.on<talcite::ui::PickEvent>([&reached](talcite::ui::PickEvent&) {
        ++reached;

        return true;
    });

    const std::vector<std::shared_ptr<talcite::ui::LegendItem>> items = legend.items();

    for (const std::shared_ptr<talcite::ui::LegendItem>& item : items) {
        if (!item->enabled()) continue;

        ++enabled;

        item->pick();
    }

    return reached;
}

}

// An enabled key bar field without an action lights up as active, while its key does nothing.
// `lively` enables a field and the caller hangs the action on it separately, so this trial guards
// the pair: in every bar of every screen someone takes every enabled field, and no `PickEvent`
// reaches the root.
TRIAL("Bar: someone takes every enabled field on every screen") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    std::size_t enabled = 0;

    twa::ui::Panels panels{settings};

    (void)panels.render({{0, 0}, {80, 24}});

    same(unclaimed(panels, *panels.legend(), enabled), std::size_t{0});
    same(enabled, std::size_t{10});

    twa::ui::EditScreen scribe{settings};

    (void)scribe.render({{0, 0}, {80, 24}});

    enabled = 0;

    same(unclaimed(scribe, *scribe.legend(), enabled), std::size_t{0});
    same(enabled, std::size_t{10});

    twa::ui::ViewScreen framed{{}};

    enabled = 0;

    same(unclaimed(framed, *framed.legend(), enabled), std::size_t{0});
    same(enabled, std::size_t{3});

    twa::ui::ViewScreen text{{}};

    text.show("notes", talcite::Bytes{std::byte{'a'}});

    enabled = 0;

    same(unclaimed(text, *text.legend(), enabled), std::size_t{0});
    same(enabled, std::size_t{3});

    settled(loop);
}

// Without English the program has nothing to speak with: the start ends with a message that does
// not use `Lang`, in the built-in skin, and the program ends with code 1. There are no screens, and
// Esc stops the terminal.
TRIAL("Program: without English the start ends with a message and code 1") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path english = twa::Lang::where() / "en-US.json";

    stdfs::path moved = english;

    moved += ".odlozony";

    std::error_code why;

    stdfs::rename(english, moved, why);

    {

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        ought(awaited(loop, [&term] {
            return anywhere(term.shown()->render({{0, 0}, {80, 24}}), "Cannot load the language file");
        }));

        same(program.exit_code(), 1);
        threw((void)program.panels());
        ought(sent(term, 0, talcite::ui::Code::escape));
    }

    stdfs::rename(moved, english, why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
