#include "twa/preferences.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::Preferences;

namespace {

// Okno żyje w zasłonach nad korzeniem, jak w programie — inaczej nie ma ogniska ani klawiszy.
// Korzeń robi to, co ekran: po zamknięciu przez OK nakłada zmiany do swojego `Settings&`, a gdy
// strona bibliotek prosiła o okno `Library settings` (`shelved`), zapamiętuje korzeń.
struct Stage : talcite::ui::Root {
    twa::Settings& settings;
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<Preferences> window;
    std::vector<std::filesystem::path> asked;

    explicit Stage(twa::Settings& given)
        : settings(given),
          window(std::make_shared<Preferences>(given, twa::ui::Offers{twa::skins::all().await(), twa::Lang::named().await()})) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});

        (void)window->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
            if (!window->changed()) return false;

            window->apply(settings);

            if (window->shelved().has_value()) asked.push_back(*window->shelved());

            return false;
        });
    }
};

// Przycisk po napisie, gdziekolwiek w drzewie — strona bibliotek ma ich po dwa na wiersz i nie
// da się ich wskazać inaczej niż tak, jak widzi je człowiek.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text)
        return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Ile wyborów z listy stoi pod węzłem — pole tekstowe i wybór wyglądają na ekranie podobnie, a różnią
// się klasą.
std::size_t choices(talcite::ui::Node& under) {
    std::size_t made = dynamic_cast<talcite::ui::Select*>(&under) != nullptr ? 1 : 0;

    for (std::size_t at = 0; at < under.children().many(); ++at) made += choices(*under.children()[at]);

    return made;
}

// Naciśnięcie tak, jak robi to człowiek: ognisko na przycisk i Enter przez korzeń. `Root` trzyma
// wtedy zdjęte węzły do końca zdarzenia, a Forget przebudowuje stronę we własnym uchwycie — razem
// z wierszem, w którym sam stoi. Gołe `pick()` omijało korzeń i zdarzenie szło w górę przez
// zwolniony wiersz.
void pressed(Stage& stage, talcite::ui::Button& one) {
    one.focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)stage.dispatch(enter);
}

void pressed(Stage& stage, talcite::ui::Code code) {
    talcite::ui::KeyEvent one{talcite::ui::Key{code}};

    (void)stage.dispatch(one);
}

// Napis w jednym wierszu, który się nie mieści, ucina się bez wielokropka i bez śladu — tak znikała
// wbudowana w wierszu ustawienia (`domyś`). Szukamy węzłów, które chcą więcej, niż dostały.
std::string clipped(const talcite::ui::Node& under) {
    if (const auto* one = dynamic_cast<const talcite::ui::Span*>(&under); one != nullptr && !one->wrapped()) {
        const talcite::ui::Size has = one->area().size;

        if (has.wide > 0 && has.high > 0 && talcite::measured(one->text()).wide > has.wide) return one->text();
    }

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (std::string found = clipped(*under.children()[at]); !found.empty()) return found;

    return {};
}

}

TRIAL("Opcje: sekcje w porządku pliku, otwarte na wyglądzie") {
    twa::Settings settings;

    Stage stage{settings};

    const std::vector<std::string> sections = stage.window->sections();

    same(sections.size(), std::size_t{8});
    same(sections.front(), std::string{"appearance"});
    same(sections[2], std::string{"editor"});
    same(sections[6], std::string{"share"});
    same(sections.back(), std::string{"keys"});
    same(stage.window->shown(), std::string{"appearance"});

    const View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Options"));
    ought(anywhere(shown, "Skin"));
    ought(anywhere(shown, "Keys"));
    ought(anywhere(shown, "Sharing"));
    ought(!anywhere(shown, "Log"));
    ought(anywhere(shown, "Ctrl+D"));
}

// Strzałka w polu Find przełącza stronę, `show()` robi to samo z programu; nieznana sekcja nic
// nie zmienia. Tytuł strony zmienia się razem z nią.
TRIAL("Opcje: strzałki i show przełączają stronę") {
    twa::Settings settings;

    Stage stage{settings};

    pressed(stage, talcite::ui::Code::down);

    same(stage.window->shown(), std::string{"panel"});
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Show hidden files"));

    pressed(stage, talcite::ui::Code::up);

    same(stage.window->shown(), std::string{"appearance"});

    pressed(stage, talcite::ui::Code::up);

    same(stage.window->shown(), std::string{"keys"});

    stage.window->show("metadata");

    same(stage.window->shown(), std::string{"metadata"});
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Results shown"));

    // Strony bez funkcji nie ma (U2) — dziennik (`log`) — więc `show` traktuje ją jak każdą nieznaną
    // sekcję. Udostępnianie ma już stronę.
    stage.window->show("share");

    same(stage.window->shown(), std::string{"share"});

    stage.window->show("log");

    same(stage.window->shown(), std::string{"share"});

    stage.window->show("nonsense");

    same(stage.window->shown(), std::string{"share"});
}

// Listy słów na stronach: kolumny panelu i półki — pole po przecinku z wartością z magazynu; OK
// zapisuje wektor. Kolumny mają słownik z panelu, więc obce słowo nie idzie do pliku.
TRIAL("Opcje: listy słów stoją na stronach, apply zapisuje wektor, słownik pilnuje kolumn") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "name, size, written"));

    stage.window->show("shelf");

    // Długa etykieta obok zostawia polu kilkanaście kratek; pokazuje początek listy, nie ogon.
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "state, name"));

    // Wrzucanie do biblioteki (L8) stoi na tej samej stronie, wyborem.
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Copying into a library"));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Put in place"));

    settings.set("panel", "columns", std::vector<std::string>{"name", "sise", "year"});

    stage.window->revert();
    settings.reset();
    stage.window->apply(settings);

    same(settings.get<std::vector<std::string>>("panel", "columns"),
         (std::vector<std::string>{"name", "year"}));

}

// Liczba z tabeli stron dostaje zakres z tej samej tabeli: liczba wyników spoza zakresu, wczytana
// z magazynu, wraca przy zatwierdzeniu przycięta do 50 — jak przy wpisaniu w pole.
TRIAL("Opcje: liczby z tabeli stron mają swój zakres") {
    twa::Settings settings;

    Stage stage{settings};

    settings.set("metadata", "results", 999);

    stage.window->revert();
    settings.reset();
    stage.window->apply(settings);

    same(settings.get<int>("metadata", "results"), 50);

}

// Wpisany tekst zamienia prawą część w wykaz trafień ze wszystkich sekcji — po etykiecie
// i po kluczu, bez wielkości liter — z przedrostkiem sekcji. Esc czyści filtr, drugi Esc zamyka.
TRIAL("Opcje: Find pokazuje trafienia ze wszystkich sekcji, Esc czyści, potem zamyka") {
    twa::Settings settings;

    Stage stage{settings};

    typed(stage, "lang");

    same(stage.window->found(), std::string{"lang"});

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Matches"));
    ought(anywhere(shown, "Appearance ·"));
    ought(anywhere(shown, "Metadata ·"));
    ought(!anywhere(shown, "Skin"));

    // Po kluczu, nie tylko po etykiecie: `metadata.results` trafia „results" — i etykieta też.
    stage.window->find("METADATA.RES");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Metadata ·"));
    ought(anywhere(shown, "Results shown"));

    // Strona bibliotek nie ma etykiety, więc w wykazie trafień nie staje — także po kluczu sekcji.
    stage.window->find("librar");

    ought(!anywhere(stage.render({{0, 0}, {80, 24}}), "Add..."));

    stage.window->find("METADATA.RES");

    shown = stage.render({{0, 0}, {80, 24}});

    pressed(stage, talcite::ui::Code::escape);

    same(stage.window->found(), std::string{});
    ought(stage.modals->current() != nullptr);
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Skin"));

    pressed(stage, talcite::ui::Code::escape);

    ought(stage.modals->current() == nullptr);
}

// Klucze mają własną stronę, a klucz stoi na niej w kropkach. Szukanie idzie po etykietach i kluczach
// ustawień, nigdy po wartościach — wpisanie kawałka klucza w Find niczego nie znajduje.
TRIAL("Opcje: klucz na stronie kluczy w kropkach, Find go nie zdradza") {
    twa::Settings settings;

    settings.set("keys", "tmdb", "sekretny123");

    Stage stage{settings};

    stage.window->show("keys");

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Keys"));
    ought(anywhere(shown, "TMDB"));
    ought(anywhere(shown, "•••••••••••"));
    ought(!anywhere(shown, "sekretny"));

    stage.window->find("sekretny");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "TMDB"));
    ought(!anywhere(shown, "sekretny123"));

    stage.window->find("tmdb");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Keys ·"));
    ought(!anywhere(shown, "sekretny"));
}

// Obrazy (G1): domyślnie piksele, i to jest wybór z listy z własnym napisem, a nie słowo z pliku.
// Napis mieści się w polu wyboru w całości — dłuższy („…, if the terminal allows") był ucięty.
TRIAL("Opcje: obrazy domyślnie w pikselach, z napisem z języka") {
    twa::Settings settings;

    Stage stage{settings};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Pixels if possible"));
}

// Języki opisów to wybór z listy w zapisie źródeł („pl-PL"), z „Systemowym" na czele — wbudowany
// język opisów to język systemu; stara wartość spoza listy dochodzi do niej, zamiast zniknąć.
TRIAL("Opcje: języki opisów to wybór, a stara wartość zostaje na liście") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("metadata");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "System"));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "en-US"));

    // Język i zapasowy to wybory, a nie pola.
    same(choices(*stage.window), std::size_t{2});

    settings.set("metadata", "language", "xx-XX");

    Stage older{settings};

    older.window->show("metadata");

    ought(anywhere(older.render({{0, 0}, {80, 24}}), "xx-XX"));

    settings.reset();
    older.window->apply(settings);

    same(settings.get<std::string>("metadata", "language"), std::string{"xx-XX"});
}

// Brudnopis mieszka w węzłach: `revert()` stawia w nich wartości z magazynu, `apply()` wpisuje
// wszystkie do magazynu — a wartość równa wbudowanej znika z niego. Plik zapisuje ekran, bo
// obietnica zapisu musi przeżyć zamknięte okno.
TRIAL("Opcje: apply zapisuje wszystkie strony, revert cofa do magazynu") {
    twa::Settings settings;

    Stage stage{settings};

    settings.set("metadata", "results", 17);
    settings.set("panel", "hidden", true);

    stage.window->revert();

    settings.reset();

    ought(!settings.changed("metadata", "results"));

    stage.window->apply(settings);

    same(settings.get<int>("metadata", "results"), 17);
    same(settings.get<bool>("panel", "hidden"), true);

    // `apply` woła ekran i okna nie zamyka; `changed` mówi tylko o zamknięciu przez OK.
    ought(!stage.window->changed());

    settings.reset();
    stage.window->revert();
    stage.window->apply(settings);

    ought(!settings.changed("metadata", "results"));
    ought(!settings.changed("panel", "hidden"));
}

TRIAL("Opcje: strona bibliotek pokazuje wykaz, a bez bibliotek mówi o tym") {
    twa::Settings settings;

    {
        Stage stage{settings};

        stage.window->show("libraries");

        const View shown = stage.render({{0, 0}, {80, 24}});

        ought(anywhere(shown, "No libraries yet"));
        ought(anywhere(shown, "Add..."));
        ought(button(stage, "Edit...") == nullptr);
    }

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set(
        "libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}}});

    Stage stage{settings};

    stage.window->show("appearance");
    stage.window->show("libraries");

    const View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "/media/films"));
    ought(anywhere(shown, "Jellyfin"));
    ought(anywhere(shown, "Edit..."));
    ought(anywhere(shown, "Forget"));

}

// `Forget` działa na brudnopisie jak każde ustawienie: widać od razu, do magazynu idzie z OK,
// a Cancel (revert) przywraca wykaz z magazynu.
TRIAL("Opcje: Forget zdejmuje bibliotekę z brudnopisu, OK zapisuje, revert przywraca") {
    twa::Settings settings;

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set(
        "libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}},
                            {{"root", "/media/music"}, {"layout", "neutral"}, {"realm", "music"}}});

    Stage stage{settings};

    stage.window->show("libraries");

    talcite::ui::Button* forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "/media/films"));
    ought(anywhere(shown, "/media/music"));
    same(settings.get<Listed>("libraries").size(), std::size_t{2});

    stage.window->revert();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "/media/films"));
    same(settings.get<Listed>("libraries").size(), std::size_t{2});

    forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);
    stage.window->apply(settings);

    const Listed kept = settings.get<Listed>("libraries");

    same(kept.size(), std::size_t{1});
    same(kept.front().at("root"), std::string{"/media/music"});
    ought(!stage.window->changed());

    // Ostatnia zapomniana: lista wraca do wbudowanej, a wpis schodzi z magazynu — nie `[]` w pliku.
    forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);
    stage.window->apply(settings);

    ought(settings.get<Listed>("libraries").empty());
    ought(!settings.changed("libraries"));

}

// `Add` i `Edit` nie otwierają niczego same: zapisują brudnopis, proszą zdarzeniem o okno
// biblioteki — z pustym korzeniem albo z korzeniem wpisu — i zamykają się.
TRIAL("Opcje: Add i Edit zapisują, proszą o okno biblioteki zdarzeniem i zamykają się") {
    twa::Settings settings;

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set(
        "libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}}});

    {
        Stage stage{settings};

        stage.window->show("libraries");
        typed(stage, "");

        talcite::ui::Button* add = button(stage, "Add...");

        ought(add != nullptr);

        pressed(stage, *add);

        same(stage.asked.size(), std::size_t{1});
        ought(stage.asked.front().empty());
        ought(stage.modals->current() == nullptr);
        ought(stage.window->changed());
    }

    Stage stage{settings};

    stage.window->show("libraries");

    talcite::ui::Button* edit = button(stage, "Edit...");

    ought(edit != nullptr);

    pressed(stage, *edit);

    same(stage.asked.size(), std::size_t{1});
    same(stage.asked.front(), std::filesystem::path{"/media/films"});
    ought(stage.modals->current() == nullptr);

}

// Strona dłuższa niż okno przewija się za polem w ognisku, a przyciski stoją: przewijak siedzi
// w pudełku, które zostawia im dwa wiersze. Wysokość okna nie rośnie ponad pokój. Wykaz trafień
// przewija się tak samo.
TRIAL("Opcje: strona dłuższa niż okno przewija się za ogniskiem, przyciski zostają") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    View shown = stage.render({{0, 0}, {80, 12}});

    ought(anywhere(shown, "Show hidden files"));
    ought(!anywhere(shown, "Executables first"));
    ought(anywhere(shown, "OK"));
    ought(anywhere(shown, "Cancel"));

    for (int tries = 0; tries < 6; ++tries) {
        pressed(stage, talcite::ui::Code::tab);

        shown = stage.render({{0, 0}, {80, 12}});

        if (anywhere(shown, "Executables first")) break;
    }

    ought(anywhere(shown, "Executables first"));
    ought(!anywhere(shown, "Show hidden files"));
    ought(anywhere(shown, "OK"));
    ought(anywhere(shown, "Cancel"));

    // Nic nie wychodzi poza ramkę: ostatni wiersz pokoju jest dolną krawędzią okna albo pustką.
    const std::string last = [&] {
        std::string made;

        for (int x = 0; x < 80; ++x)
            if (const char32_t letter = shown.at({x, 11}).letter; letter != 0) talcite::utf8::encode(letter, made);

        return made;
    }();

    ought(last.find("╚") != std::string::npos || last.find_first_not_of(' ') == std::string::npos);

    stage.window->find("e");

    shown = stage.render({{0, 0}, {80, 12}});

    ought(anywhere(shown, "Matches"));
    ought(anywhere(shown, "OK"));

}


namespace {

// Dołączone języki, wprost z katalogu projektu — próba pyta o każdy, a nie o te, które akurat leżą
// obok programu.
std::vector<std::string> shipped_tongues() {
    std::vector<std::string> made;

    std::error_code why;

    for (const auto& file : std::filesystem::directory_iterator{
             std::filesystem::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") made.push_back(talcite::fs::to_string(file.path().stem()));

    return made;
}

}

// **Napisy mieszczą się w oknie w każdym języku** (C1, w C2 także wiersz podpowiedzi z wbudowaną
// i każdy napis jednowierszowy, który uciąłby się bez wielokropka). Pole wyboru ma stałą szerokość, a etykiety
// strony stoją jedną kolumną, więc długa etykieta zwęża każde pole na stronie — ucięty napis kończy
// się wielokropkiem. Tak wyszedł za długi wybór obrazów w c78, a ta próba znalazła jeszcze stronę
// półki ściśniętą w każdym języku, także po angielsku i po polsku. Każda strona opcji, każda
// pozycja każdego wyboru, w każdym dołączonym języku, na 80×24.
TRIAL("Opcje: w każdym języku napisy mieszczą się na każdej stronie") {
    talcite::Loop loop;

    const std::vector<std::string> tongues = shipped_tongues();

    ought(tongues.size() >= 14);

    const std::function<void(talcite::ui::Node&, std::vector<talcite::ui::Select*>&)> selects =
        [&selects](talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
            if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(one);

            for (std::size_t at = 0; at < under.children().many(); ++at) selects(*under.children()[at], into);
        };

    for (const std::string& code : tongues) {
        // Angielski leży już na miejscu jako podstawa; podłożony i sprzątnięty zabrałby ją następnym.
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});
        same(twa::Lang::instance().code(), code);

        twa::Settings settings;

        Stage stage{settings};

        for (const std::string& section : stage.window->sections()) {
            stage.window->show(section);

            const View shown = stage.render({{0, 0}, {80, 24}});

            if (anywhere(shown, "…"))
                ::proving::fell(__FILE__, __LINE__, code + ": ucięty napis na stronie " + section + ": " + row(shown, "…"));

            if (const std::string cut = clipped(*stage.window); !cut.empty())
                ::proving::fell(__FILE__, __LINE__, code + ": napis bez miejsca na stronie " + section + ": " + cut);

            std::vector<talcite::ui::Select*> found;

            selects(*stage.window, found);

            // Klawiszami, jak człowiek: wybór zawiadamia ustawienie, a ono wiersz podpowiedzi, który
            // przy wartości innej niż wbudowana mówi wbudowaną — i ten wiersz też ma się zmieścić.
            for (talcite::ui::Select* one : found) {
                if (one->area().size.wide <= 0) continue;

                one->focus();
                pressed(stage, talcite::ui::Code::home);

                for (std::size_t at = 0; at < one->options().many(); ++at) {
                    if (at > 0) pressed(stage, talcite::ui::Code::down);

                    same(one->which(), std::optional<std::size_t>{at});

                    const View picked = stage.render({{0, 0}, {80, 24}});

                    if (anywhere(picked, "…"))
                        ::proving::fell(__FILE__, __LINE__,
                                        code + ": ucięty wybór na stronie " + section + ": " + row(picked, "…"));

                    if (const std::string cut = clipped(*stage.window); !cut.empty())
                        ::proving::fell(__FILE__, __LINE__, code + ": napis bez miejsca na stronie " + section + ": " + cut);
                }
            }
        }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Języki na liście pod własnymi nazwami, z kodem w nawiasie; wybrany zapisuje się kodem.
TRIAL("Opcje: języki na liście pod własnymi nazwami") {
    const Bundled german{"de-DE"};
    const Bundled polish{"pl-PL"};

    twa::Settings settings;

    settings.set("appearance", "language", "de-DE");

    Stage stage{settings};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Deutsch (de-DE)"));

    // Plik podłożony bez nazwy pokazuje sam kod, bez pustych nawiasów.
    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-XX.json", std::ios::binary} << R"({"menu": {"quit": "Raus"}})";

    settings.set("appearance", "language", "xx-XX");

    Stage nameless{settings};

    const View shown = nameless.render({{0, 0}, {80, 24}});

    std::filesystem::remove(twa::Lang::where() / "xx-XX.json", why);

    ought(anywhere(shown, "xx-XX"));
    ought(!anywhere(shown, "(xx-XX)"));
}

// Wbudowaną ustawienia z ogniskiem mówi wiersz podpowiedzi, wiersz ustawienia ma tylko gwiazdkę
// (C2). Ognisko poza ustawieniem i wartość wbudowana — zwykła podpowiedź.
TRIAL("Opcje: wiersz podpowiedzi mówi wbudowaną ustawienia z ogniskiem") {
    twa::Settings settings;

    settings.set("appearance", "glyphs", std::string{"ascii"});

    Stage stage{settings};

    const std::string plain = twa::Lang::instance().get("settings", "hint");

    std::vector<talcite::ui::Select*> found;

    const std::function<void(talcite::ui::Node&)> walked = [&](talcite::ui::Node& under) {
        if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) found.push_back(one);

        for (std::size_t at = 0; at < under.children().many(); ++at) walked(*under.children()[at]);
    };

    walked(*stage.window);

    talcite::ui::Select* glyphs = nullptr;
    talcite::ui::Select* colors = nullptr;

    for (talcite::ui::Select* one : found) {
        if (one->options().find("ASCII").has_value()) glyphs = one;
        if (one->options().find("Monochrome").has_value()) colors = one;
    }

    ought(glyphs != nullptr && colors != nullptr);

    if (glyphs == nullptr || colors == nullptr) return;

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));

    glyphs->focus();
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default: Auto"));
    ought(anywhere(shown, "ASCII"));

    colors->focus();
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));
    ought(!anywhere(shown, "restores the default:"));

    // Zmiana na ustawieniu z ogniskiem przestawia napis od razu, Ctrl+D go zdejmuje.
    pressed(stage, talcite::ui::Code::end);
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default: Auto"));
    ought(anywhere(shown, "16M colors"));

    talcite::ui::KeyEvent back{talcite::ui::Key{U'd', talcite::ui::Mods{.ctrl = true}}};

    (void)stage.dispatch(back);
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));
}
