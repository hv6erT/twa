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
#include "twa/plandialog.hpp"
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

// Katalog z plikiem `plik.txt` (`abc`) i podkatalogiem; program zaczyna w katalogu bieżącym,
// więc próba na czas życia programu do niego wchodzi.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-program");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// Atrapa źródła pod nazwą TMDB: na każde pytanie jeden kandydat.
class Told : public twa::shelf::Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(twa::shelf::Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(twa::shelf::Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<twa::shelf::Candidate>> seek(twa::shelf::Identity,
                                                                           twa::shelf::Tongue) override {
        calls.fetch_add(1);

        twa::shelf::Candidate made;

        made.source = "tmdb";
        made.id = "949";
        made.card.identity.title = "Heat";
        made.card.identity.years.from = 1995;

        return talcite::Promise<std::vector<twa::shelf::Candidate>>{
            [made](auto resolve, auto) { resolve(std::vector<twa::shelf::Candidate>{made}); }};
    }

    [[nodiscard]] talcite::Promise<twa::shelf::Card> detail(twa::shelf::Candidate one, twa::shelf::Tongue) override {
        return talcite::Promise<twa::shelf::Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    std::atomic<int> calls{0};
};

struct Here {
    stdfs::path was;

    explicit Here(const stdfs::path& where) {
        std::error_code why;

        was = stdfs::current_path(why);
        stdfs::current_path(where, why);
    }

    ~Here() {
        std::error_code why;

        stdfs::current_path(was, why);
    }

    Here(const Here&) = delete;
    Here& operator=(const Here&) = delete;
    Here(Here&&) = delete;
    Here& operator=(Here&&) = delete;
};

// Podręcznik pod ścieżką, o którą pyta ekran — w podstawionym katalogu ustawień.
void booked(const std::string& json) {
    std::error_code why;

    stdfs::create_directories(twa::paths::user(), why);

    std::ofstream{twa::Handbook::where(), std::ios::binary} << json;
}

void unbooked() {
    std::error_code why;

    stdfs::remove(twa::Handbook::where(), why);
}

// PNG 1x1 z danymi — prawdziwy dekoder go przyjmie.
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

// Plik ustawień próby — świeży za każdym razem i osobny: program czyta ustawienia sam, a to, co
// zapisała poprzednia próba (OK w opcjach, Alt+kropka), nie ma prawa wejść do następnej. Panele
// stają w katalogu bieżącym (`panel.start = here`), bo próby tego pliku stawiają tam swoje pliki;
// start z pamięci i „Ten komputer" sprawdza `starting.cpp`. Język wprost angielski, bo wbudowany
// `auto` mówiłby językiem systemu, a próby czytają napisy. Stan programu (`state.json`) leży obok
// pliku ustawień, więc też jest świeży.
stdfs::path aside() {
    const stdfs::path made = nooked("twa-program-ustawienia") / "settings.json";

    std::ofstream{made, std::ios::binary} << R"({"appearance": {"language": "en-US"}, "panel": {"start": "here"}})"
                                          << '\n';

    return made;
}

// Start programu to łańcuch obietnic — ustawienia, język, skórka — więc panele stają dopiero po
// obrotach pętli. Próba obraca ją, aż staną na terminalu.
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

// Program składa aplikację: panele są od urodzenia, stoją pierwsze na liście i to je widać.
TRIAL("Program: panele od urodzenia, na liście i na terminalu") {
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

    // Oba panele zaczynają w katalogu bieżącym.
    ought(awaited(loop, [&program, where] {
        return program.panels().left()->where() == where && !program.panels().left()->entries().empty() &&
               program.panels().right()->where() == where;
    }));
}

// F4 na pliku: edytor dochodzi do listy i staje na terminalu, dostaje plik, a F10 odsyła go
// i wraca do paneli. Drugie F4 rodzi go od nowa.
TRIAL("Program: F4 pokazuje edytor, F10 wraca do paneli") {
    twa::Settings settings{aside()};

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    talcite::Term term{{}, muted()};
    Program program{term, settings, {}, {}, pocketed()};

    (void)begun(loop, term, program);

    twa::ui::Panels& panels = program.panels();

    ought(awaited(loop, [&panels] { return !panels.left()->entries().empty(); }));

    // Wiersz 2 to `plik.txt` (po `..` i `podkatalog`).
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

    // F10 bez zmian odchodzi bez pytania.
    ought(pressed(*scribe, talcite::ui::Code::f10));

    same(program.screens().many(), std::size_t{1});
    ought(term.shown() == &panels);

    // Drugie F4: nowy edytor, znów na liście.
    ought(pressed(panels, talcite::ui::Code::f4));

    same(program.screens().many(), std::size_t{2});
    ought(dynamic_cast<twa::ui::EditScreen*>(term.shown()) != nullptr);
    ought(term.shown() != scribe);
}

// F3 na pliku: podgląd dochodzi tą samą drogą, a F3 w nim wraca do paneli. Edytor i podgląd
// stoją na liście razem, a klawisz idzie do tego, który widać.
TRIAL("Program: F3 pokazuje podgląd, a lista trzyma oba ekrany") {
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

    // Teraz jeszcze edytor: trzy ekrany na liście, edytor na terminalu.
    ought(pressed(*glance, talcite::ui::Code::f3));
    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{1});

    ought(pressed(panels, talcite::ui::Code::f4));
    ought(pressed(panels, talcite::ui::Code::f3));

    same(program.screens().many(), std::size_t{3});
    ought(dynamic_cast<twa::ui::ViewScreen*>(term.shown()) != nullptr);
}

// Zapis w edytorze odświeża panele stojące w katalogu pliku — ekrany leżą w osobnych korzeniach
// i mówią sobie o tym tylko przez `Program`.
TRIAL("Program: zapis w edytorze odświeża panele") {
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


// Szew obrazów idzie z `Program` do podglądu: plik z nagłówkiem PNG otwiera się obrazem, a nie
// tekstem. Bez szwu byłby tekstem — to samo rozstrzygnięcie, co w `ViewScreen`, tylko że tu sprawdzamy
// drogę: parser wchodzi w `app/twa.cpp`, a `Program` podaje go dalej.
TRIAL("Program: szew obrazów dochodzi do podglądu") {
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

    // Wiersze: `..`, `podkatalog`, `plik.txt`, `zdjecie.png`.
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

// Źródła i szew obrazów dochodzą od `Program` do paneli: porządkowanie pyta źródło, a „O programie"
// rysuje logo obrazkiem.
TRIAL("Program: źródła dochodzą do porządkowania, a szew obrazów do okna O programie") {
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
    ought(awaited(loop, [&panels] { return dynamic_cast<twa::ui::PlanDialog*>(panels.modals()->current()) != nullptr; }));
    same(source->calls.load(), 1);
    ought(anywhere(panels.render({{0, 0}, {140, 30}}), "— from TMDB, match 85%"));

    panels.modals()->close();

    // Logo w katalogu użytkownika — okno czyta je dopiero przy otwarciu.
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

    const std::function<bool(talcite::ui::Node&)> drawn = [&drawn](talcite::ui::Node& one) {
        if (dynamic_cast<talcite::ui::Image*>(&one) != nullptr) return true;

        for (std::size_t at = 0; at < one.children().many(); ++at)
            if (drawn(*one.children()[at])) return true;

        return false;
    };

    ought(awaited(loop, [&drawn, about] { return drawn(*about); }));

    panels.modals()->close();

    stdfs::remove(logo, why);

    // Porządkowanie zapisało spis bibliotek — czekamy na plik, żeby nie trafił w następną próbę.
    ought(awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    }));
}

// Wyjście polecenia z podręcznika (F2 z `view: true`) idzie do podglądu — panele mówią
// `OutputEvent`, a `Program` woła `ViewScreen::show` pod tytułem polecenia.
TRIAL("Program: wyjście polecenia z F2 pokazuje się w podglądzie") {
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

// Milcząca konsola, która mówi o sobie `xterm-kitty` — sonda bez rozmowy wnioskuje z tego grafikę.
class Kitty : public Mute {
public:
    [[nodiscard]] std::optional<std::string> variable(std::string_view name) const override {
        if (name == "TERM") return std::string{"xterm-kitty"};

        return Mute::variable(name);
    }
};

}

// Skórka i barwność z ustawień: skórkę zakłada `Program` panelom, a barwność oddaje terminalowi
// — `Term` z życzeniem `mono` mówi o sobie `mono`, choćby terminal umiał więcej. Obrazy
// (`appearance.pictures`) też są życzeniem: domyślnie piksele, gdy terminal je ma — grafiki nie
// wyłącza nic, a znaki obrazu to sekstanty, które milcząca konsola próby dopuszcza; `sextants`
// wyłącza piksele, a `blocks` do tego bierze znaki blokowe.
TRIAL("Program: skórka z ustawień na panelach, barwność i obrazy w terminalu") {
    twa::Settings settings{aside()};

    same(settings.get<std::string>("appearance", "pictures"), std::string{"pixels"});

    talcite::Loop loop;

    const stdfs::path where = nook();

    Here here{where};

    std::error_code why;

    stdfs::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-program.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    // Program czyta ustawienia sam, z pliku — tak jak przy starcie — więc próba je tam kładzie.
    settings.set("appearance", "skin", "proba-program");
    settings.set("appearance", "colors", "mono");
    settings.set("panel", "start", "here");
    settings.set("appearance", "language", "en-US");

    same(outcome(loop, settings.write()), std::string{});

    {

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        // `Term::reconfigure` odkłada życzenie na pętlę, więc barwność wchodzi obrót później —
        // w programie dzieje się to przed pierwszą klatką paneli.
        ought(awaited(loop, [&term] { return term.colors() == talcite::Colors::mono; }));
        ought(term.blocks() == talcite::ui::Blocks::sextants);

        const talcite::Style got = program.panels().skin().style("talcite.normal");

        ought(!got.foreground.transparent);
        same(static_cast<int>(got.foreground.red), 255);

        // Podgląd i edytor noszą skórkę paneli — dostają ją od programu, same jej nie czytają.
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

    // Pliku skórki nie ma: program chodzi na wbudowanej, a nazwy w ustawieniach nie rusza — to, że
    // plik zniknął, nie jest powodem, żeby zapomnieć, którą skórkę człowiek wybrał.
    {

        talcite::Term term{{}, muted()};
        Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        ought(program.panels().skin().style("talcite.normal").foreground.transparent);
        same(settings.get<std::string>("appearance", "skin"), std::string{"proba-program"});
        ought(settings.changed("appearance", "skin"));

        // Zaległe przestrojenie terminala trzyma wskaźnik na jego stan — pętla musi je wykonać, zanim
        // terminal zginie, bo dalej próba znów kręci pętlą (ASan złapał to przy dopisaniu znaków).
        settled(loop);
    }

    // Terminal, który przedstawia się jako kitty: sonda mówi „grafika", więc widać, czy życzenie
    // ją wyłączyło. Piksele — domyślne — nie wyłączają; sekstanty i bloki — tak.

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

// Alt+} i Alt+{ chodzą po liście ekranów w kółko, w obie strony, z każdego ekranu — tak jak
// `ScreenNext` i `ScreenPrev` w MC. Ekran zostaje przy tym na liście, więc edytor przeżywa powrót
// do paneli z plikiem, który trzyma.
TRIAL("Program: Alt+} i Alt+{ chodzą po ekranach w kółko") {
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

    // Z edytora do paneli i z powrotem — edytor zostaje na liście z otwartym plikiem.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{2});

    ought(pressed(panels, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == scribe);
    same(scribe->draft()->where(), where / "plik.txt");

    // Sam nawias, bez Alt, nie przełącza niczego.
    ought(pressed(*scribe, U'}'));
    ought(term.shown() == scribe);

    // Edytor jest jeden: F4 z paneli wraca do tego samego ekranu, zamiast rodzić kolejny.
    ought(pressed(*scribe, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    ought(pressed(panels, talcite::ui::Code::f4));
    ought(term.shown() == scribe);
    same(program.screens().many(), std::size_t{2});

    // W drugą stronę tak samo.
    ought(pressed(*scribe, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    // Trzeci ekran: podgląd. Kolejność na liście to kolejność dochodzenia.
    panels.left()->table()->which(2);

    ought(pressed(panels, talcite::ui::Code::f3));

    auto* glance = dynamic_cast<twa::ui::ViewScreen*>(term.shown());

    ought(glance != nullptr);
    same(program.screens().many(), std::size_t{3});

    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    ought(pressed(panels, U'{', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == glance);

    // Podgląd też jest jeden: F3 z paneli wraca do niego.
    ought(pressed(*glance, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);
    ought(pressed(panels, talcite::ui::Code::f3));
    ought(term.shown() == glance);
    same(program.screens().many(), std::size_t{3});
}

// Alt+` otwiera okno listy w zasłonach pokazanego ekranu; Enter na wierszu przełącza, Esc nie
// zmienia niczego. Pozycja `Screen list` w menu `Command` robi to samo.
TRIAL("Program: Alt+` pokazuje listę ekranów, a wybór przełącza") {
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

    // Okno w zasłonach edytora, bo to on stoi na terminalu; wiersze mówią, co jest czym.
    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));

    auto* window = dynamic_cast<twa::ui::Roster*>(scribe->modals()->current());

    ought(window != nullptr);
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "Panels"));
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "Edit: "));

    // Kursor stoi na pokazanym ekranie: Enter bez ruchu niczego nie zmienia.
    ought(pressed(*scribe, talcite::ui::Code::enter));
    ought(scribe->modals()->current() == nullptr);
    ought(term.shown() == scribe);

    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));

    // Esc: nic się nie zmienia.
    ought(pressed(*scribe, talcite::ui::Code::escape));
    ought(scribe->modals()->current() == nullptr);
    ought(term.shown() == scribe);

    // Enter na pierwszym wierszu: panele.
    ought(pressed(*scribe, U'`', talcite::ui::Mods{.alt = true}));
    ought(pressed(*scribe, talcite::ui::Code::up));
    ought(pressed(*scribe, talcite::ui::Code::enter));

    ought(term.shown() == &panels);
    same(program.screens().many(), std::size_t{2});

    // Pozycja `Screen list` w menu `Command` wysyła ten sam klawisz.
    auto* listed = dynamic_cast<talcite::ui::MenuItem*>(panels.menubar()->menus()[2]->children()[12].get());

    ought(listed != nullptr);

    listed->pick();

    ought(dynamic_cast<twa::ui::Roster*>(panels.modals()->current()) != nullptr);
    ought(pressed(panels, talcite::ui::Code::down));
    ought(pressed(panels, talcite::ui::Code::enter));

    ought(term.shown() == scribe);
}

// Opcje zatwierdzone przy panelach stroją ekran, który stoi na liście, choć go nie widać —
// tu edytor, do którego wracamy Alt+}.
TRIAL("Program: OK w opcjach stroi edytor stojący na liście") {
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

    // Do paneli bez zdejmowania edytora.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(panels.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    // Plik skórki leży, zanim okno opcji przeczyta wykaz — inaczej wyboru nie byłoby na liście.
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

    // Nowa skórka, zawijanie i język: edytor dostaje wszystko, choć stoi poza ekranem — skórkę tę
    // samą, którą panele założyły po opcjach, i menu w języku, który panele już przeczytały, więc
    // stroi się dopiero wtedy, gdy oba przyszły.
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

// F10 w panelach kończy program, ale **po kolei przez ekrany**, jak w MC: każdy otwarty dostaje
// szansę odejść po swojemu, a edytor pyta o niezapisane zmiany. „Cancel" przerywa wychodzenie.
TRIAL("Program: wyjście pyta edytor o niezapisane zmiany, Cancel je przerywa") {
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

    // Do paneli; edytor zostaje na liście, brudny.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(term.shown() == &panels);

    // F10 w panelach: pytanie pada **w edytorze**, i to on staje na terminalu.
    ought(pressed(panels, talcite::ui::Code::f10));

    ought(term.shown() == scribe);
    ought(anywhere(scribe->render({{0, 0}, {80, 24}}), "File was modified"));

    // Cancel: nic nie odchodzi, plik na dysku bez zmian.
    ought(pressed(*scribe, U'C'));

    ought(scribe->modals()->current() == nullptr);
    same(program.screens().many(), std::size_t{2});
    ought(term.shown() == scribe);

    // Teraz `No`: edytor odchodzi, zostają panele — wyjście idzie dalej.
    ought(pressed(*scribe, U'}', talcite::ui::Mods{.alt = true}));
    ought(pressed(panels, talcite::ui::Code::f10));
    ought(pressed(*scribe, U'N'));

    same(program.screens().many(), std::size_t{1});
    ought(term.shown() == &panels);
}

// Przerwane wyjście jest przerwane naprawdę: edytor mówi `StayEvent` i program przestaje wychodzić.
// Gdyby o tym nie wiedział, zwykłe zamknięcie edytora chwilę później pociągnęłoby dalej wyjście
// z programu i zdjęło podgląd, o który nikt nie prosił.
TRIAL("Program: przerwane wyjście nie wraca przy zwykłym zamknięciu edytora") {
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

    // Edytor pierwszy, brudny; podgląd drugi.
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

    // Wyjście pyta edytor; Cancel przerywa.
    ought(pressed(panels, talcite::ui::Code::f10));
    ought(term.shown() == scribe);
    ought(pressed(*scribe, U'C'));

    same(program.screens().many(), std::size_t{3});

    // Zwykłe zamknięcie edytora: F10 w edytorze i `No`. Odchodzi sam edytor — podgląd zostaje.
    ought(pressed(*scribe, talcite::ui::Code::f10));
    ought(pressed(*scribe, U'N'));

    same(program.screens().many(), std::size_t{2});
}

// Ekran, który nie ma o co pytać — podgląd i czysty edytor — odchodzi przy wyjściu sam, jeden po
// drugim, aż zostaną panele.
TRIAL("Program: wyjście zdejmuje po kolei ekrany bez pytań") {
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

    // Podgląd pierwszy, edytor drugi — wychodzenie idzie po kolei od początku listy, więc drugi
    // schodzi tylko wtedy, gdy pierwszy naprawdę pociągnął je dalej.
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

    // Oba zeszły bez jednego pytania; na liście zostały same panele.
    same(program.screens().many(), std::size_t{1});
    ought(panels.modals()->current() == nullptr);
}

// Dwa odejścia jednym ciągiem: „No" w edytorze zdejmuje edytor, a wyjście idzie dalej i zdejmuje
// podgląd — wszystko wewnątrz uchwytu przycisku edytora. Edytor musi przeżyć do końca tego
// uchwytu; dawniej drugie zdjęcie wypychało go z jedynego miejsca na zdjęty ekran.
TRIAL("Program: łańcuch odejść nie zabija edytora we własnym uchwycie") {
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

    // Edytor pierwszy i brudny, podgląd za nim.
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

    // Oba zdjęte, ale żyją do najbliższego obrotu pętli.
    ought(!written.expired());
    ought(!seen.expired());

    (void)loop.turn();

    ought(written.expired());
    ought(seen.expired());
}

namespace {

// Plik ustawień podłożony ręcznie i przeczytany — tak, jak zastałby go start programu.
void planted_settings(twa::Settings& settings, const std::string& text) {
    std::error_code why;

    stdfs::create_directories(settings.where().parent_path(), why);

    std::ofstream{settings.where(), std::ios::binary | std::ios::trunc} << text;
}

std::string settings_text(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

stdfs::path settings_broken(const twa::Settings& settings) {
    stdfs::path made = settings.where();

    made += ".broken";

    return made;
}

void settings_cleared(twa::Settings& settings) {
    std::error_code why;

    stdfs::remove(settings.where(), why);
    stdfs::remove(settings_broken(settings), why);
}

bool sent(talcite::Term& term, char32_t letter, talcite::ui::Code code = talcite::ui::Code::none) {
    talcite::ui::KeyEvent what{code == talcite::ui::Code::none ? talcite::ui::Key{letter} : talcite::ui::Key{code}};

    return term.shown()->dispatch(what);
}

}

// Uszkodzony plik ustawień: zanim stanie jakikolwiek ekran, pytanie. Pomiń zaczyna na wbudowanych
// i niczego nie rozwiązuje — plik zostaje nietknięty, znacznik też. Esc to samo co Pomiń.
TRIAL("Program: uszkodzone ustawienia — pytanie przed ekranami, Pomiń i Esc zaczynają na wbudowanych") {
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

        // Po pytaniu język i skórka czytają się na nowo, więc panele stają po obrotach pętli.
        (void)begun(loop, term, program);
        same(program.screens().many(), std::size_t{1});
        ought(settings.damaged());
        ought(!program.panels().left()->hidden());
        same(settings_text(settings.where()), broken);

        settings_cleared(settings);
    }
}

// Napraw: plik wraca czytelny, oryginał leży obok, a ekrany rodzą się już z naprawionych ustawień.
TRIAL("Program: Napraw przy starcie — ekrany stają z naprawionymi ustawieniami") {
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

// Plik mógł mówić o innym języku — po naprawie język czyta się na nowo, zanim staną ekrany.
TRIAL("Program: po naprawie przy starcie język idzie za naprawionym plikiem") {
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

// Naprawa, która się nie udała, wraca do pytania z dopiskiem; Przywróć domyślne zaczyna od czysta.
TRIAL("Program: nieudana naprawa wraca do pytania, Przywróć domyślne zaczyna od wbudowanych") {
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

// Każde włączone pole paska naciśnięte wprost; oddaje, ile `PickEvent` doszło do korzenia ekranu,
// czyli ilu pól nikt nie wziął. `enabled` liczy naciśnięte, żeby próba nie przeszła na pustym pasku.
std::size_t unclaimed(talcite::ui::Root& top, const talcite::ui::Legend& legend, std::size_t& enabled) {
    std::size_t reached = 0;

    talcite::ui::Hook hook = top.on<talcite::ui::PickEvent>([&reached](talcite::ui::PickEvent&) {
        ++reached;

        return true;
    });

    const std::vector<std::shared_ptr<talcite::ui::LegendItem>> items = legend.items();

    for (const std::shared_ptr<talcite::ui::LegendItem>& item : items) {
        if (!item->enabled()) continue;

        ++enabled;

        item->pick();
    }

    top.off(hook);

    return reached;
}

}

// Włączone pole paska bez czynności świeci jak czynne, a klawisz niczego nie robi. Dawniej pilnowała
// tego budowa — jedna funkcja włączała pole i wieszała czynność; od 4e pole włącza `lively`,
// a czynność wiesza wołający osobno, więc pilnuje tego ta próba: w każdym pasku każdego ekranu
// każde włączone pole ktoś bierze i żadne `PickEvent` nie dochodzi do korzenia.
TRIAL("Pasek: każde włączone pole w każdym ekranie ktoś bierze") {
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

// Bez angielskiego program nie ma czym mówić: start kończy się komunikatem bez `Lang`, w skórce
// wbudowanej, a program — kodem 1. Ekranów nie ma, a Esc zatrzymuje terminal.
TRIAL("Program: bez angielskiego start kończy się komunikatem i kodem 1") {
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
