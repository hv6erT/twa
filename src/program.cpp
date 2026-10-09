#include "twa/program.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <system_error>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/child.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/event.hpp"
#include "talcite/modals.hpp"
#include "talcite/setup.hpp"
#include "talcite/time.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/viewscreen.hpp"
#include "bars.hpp"
#include "twa/skins.hpp"
#include "twa/mend.hpp"
#include "twa/roster.hpp"
#include "twa/editscreen.hpp"
#include "twa/screen.hpp"
#include "twa/session.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

// **Złożenie aplikacji.** `Program` jest jedynym miejscem, które zna wszystkie ekrany naraz i wie,
// co znaczy to, co mówią: F4 rodzi edytor, F3 podgląd, `DoneEvent` je odsyła, zapis odświeża
// panele, zatwierdzone opcje stroją wszystkich. Zna też `Term`, ale tylko po to, żeby powiedzieć
// mu `show`, `stop` albo `reconfigure` — rysowania i klawiszy nie dotyka.
//
// **Program nie ma własnego interfejsu**: ani widżetu, ani napisu, ani klawisza z własnej głowy.
// Cokolwiek takiego urośnie, należy do ekranu. Dawniej to wszystko leżało luzem w `app/twa.cpp`,
// więc nie miało właściciela i nie dawało się sprawdzić próbą; `Term` da się postawić bez
// terminala, więc teraz daje się.
//
// Granica z `Term` przebiega tak: `Term` to urządzenie (tryb surowy, dekoder, klatki, pętla)
// i wie, **który** korzeń rysuje; `Program` wie, **jakie** korzenie w ogóle są i który powinien
// być pokazany po czym. Talcite nie zna ani paneli, ani edytora — i tak zostaje.

namespace {

// Ustawienia `appearance.colors` i `appearance.glyphs` idą do `Setup` biblioteki. `auto` znaczy
// „nie mów nic" — wtedy `Term` sam rozpoznaje terminal; każda inna wartość jest życzeniem, które
// `Term` spełnia, a `Root` przekazuje skórce jako fakt.
[[nodiscard]] std::optional<talcite::Colors> wished(const std::string& said) {
    if (said == "mono") return talcite::Colors::mono;
    if (said == "16") return talcite::Colors::ansi;
    if (said == "256") return talcite::Colors::palette;
    if (said == "rgb") return talcite::Colors::rgb;

    return std::nullopt;
}

[[nodiscard]] std::optional<bool> lettered(const std::string& said) {
    if (said == "ascii") return false;
    if (said == "unicode") return true;

    return std::nullopt;
}

// **Obrazy** (`appearance.pictures`, G1). `pixels` — domyślnie — nie mówi terminalowi nic o grafice:
// piksele są, gdy sonda talcite znajdzie sixel i wymiar kratki, a znaki obrazu (gdy obraz zasłonięty
// albo pikseli brak) to sekstanty. `sextants` i `blocks` wyłączają piksele jawnie i wybierają znaki.
// Sekstanty są zawsze tylko życzeniem: sonda bierze mniejsze z życzenia i sufitu terminala, a mierzy
// szerokość znaku, nie to, czy font go ma — `blocks` zostaje dla fontu bez sekstantów.
void pictured(const std::string& said, talcite::Setup& into) {
    into.blocks = said == "blocks" ? talcite::ui::Blocks::basic : talcite::ui::Blocks::sextants;

    if (said == "sextants" || said == "blocks") into.graphics = talcite::Graphics::none;
}

[[nodiscard]] talcite::Setup told(const Settings& settings) {
    talcite::Setup made;

    made.colors = wished(settings.get<std::string>("appearance", "colors"));
    made.unicode = lettered(settings.get<std::string>("appearance", "glyphs"));
    pictured(settings.get<std::string>("appearance", "pictures"), made);

    return made;
}

}

struct Program::Held {
    talcite::Term& term;
    Settings& settings;
    codecs::Readers readers;
    talcite::Seam<talcite::ImageProvider> images;
    talcite::Seam<talcite::Clipboard> clipboard;
    std::vector<talcite::Seam<shelf::Source>> sources;

    // Ekrany rodzą się dopiero z rozstrzygniętymi ustawieniami (`started`) — przy uszkodzonym pliku
    // najpierw stoi ekran pytania (`Mend`), a panele przestrajane po naprawie byłyby drugą drogą do
    // tego samego, co daje zwykły start. Ekran pytania zostaje w pamięci do końca programu: mówi
    // `DoneEvent` z własnego uchwytu, a korzeń nie może zginąć w środku swojego `dispatch`.
    std::shared_ptr<Panels> panels;
    std::optional<Screens> screens;

    std::shared_ptr<Mend> mend;

    // Do końca startu terminal pokazuje pusty korzeń — `Term::run` bez korzenia rzuca, a pętla musi
    // chodzić, żeby obietnice startu wróciły. Awaria bez angielskiego stawia własny korzeń z samym
    // komunikatem (`fatal`); oba żyją tyle co program.
    talcite::ui::Root blank;
    std::shared_ptr<talcite::ui::Root> fallen;
    std::optional<talcite::Promise<void>> starting;
    int code = 0;

    // Po jednym, leniwie: edytor rodzi się przy pierwszym F4, podgląd przy pierwszym F3. Po
    // odejściu giną — zdjęty z listy żyje jeszcze do najbliższego obrotu pętli, bo mówi o odejściu
    // z własnego uchwytu.
    std::shared_ptr<EditScreen> edit_screen;
    std::shared_ptr<ViewScreen> view_screen;

    // Program wychodzi przez ekrany (`leaving`). Stan trwa od prośby o koniec do chwili, gdy zostaną
    // same panele — albo gdy któryś ekran powie, że zostaje (`StayEvent`).
    bool quitting = false;

    // **Stan programu** (`state.json` obok pliku ustawień): gdzie stały panele, ślady, „Przejdź do…"
    // i odwiedzone udziały.
    // Panele mówią `PlacedEvent`, a zapis idzie sekundę później — po serii wejść jeden, nie kilka —
    // i jeszcze raz przy wyjściu. Ścieżki podane przy uruchomieniu (`asked`) wygrywają ze wszystkim.
    Session session;
    std::vector<std::filesystem::path> asked;
    std::optional<talcite::Promise<void>> noted;
    bool due = false;

    Held(talcite::Term& given, Settings& kept, codecs::Readers made, talcite::Seam<talcite::ImageProvider> seen,
         talcite::Seam<talcite::Clipboard> copied, std::vector<talcite::Seam<shelf::Source>> told,
         std::vector<std::filesystem::path> wanted)
        : term(given), settings(kept), readers(std::move(made)), images(std::move(seen)), clipboard(std::move(copied)),
          sources(std::move(told)), session(kept.where().parent_path() / "state.json"), asked(std::move(wanted)) {}

    // Skórka z ustawień, a gdy tej nie da się wczytać — wbudowana. Jedyne miejsce, które to
    // niepowodzenie łyka, i jedyne, które ma do tego prawo: startu nie ma komu przerwać. Nazwy
    // w ustawieniach nie ruszamy — to, że plik skórki zniknął, nie jest powodem, żeby zapomnieć,
    // którą człowiek wybrał. Obietnica spełnia się zawsze: `all_settled` czeka na odczyt, jakkolwiek
    // się skończy, a skórka wbudowana stoi w zapasie od początku.
    [[nodiscard]] talcite::Promise<talcite::ui::Skin> worn() const {
        const auto made = std::make_shared<talcite::ui::Skin>(skins::plain());

        talcite::Promise<void> reading = skins::read(settings.get<std::string>("appearance", "skin"))
                                             .then([made](talcite::ui::Skin got) { *made = std::move(got); });

        return talcite::Promise<void>::all_settled(std::move(reading)).then([made] { return *made; });
    }

    // **Start jako łańcuch obietnic**: plik ustawień, język z ustawień, skórka z ustawień — dysk
    // czyta pula, a wątek główny nie czeka na nic; do tego czasu terminal pokazuje pusty korzeń.
    // Przy uszkodzonym pliku najpierw pytanie (`Mend`), a po nim ten sam łańcuch od języka, bo plik
    // mógł mówić o innym. Brak angielskiego — i każdy wyjątek ze składania ekranów — kończy się
    // komunikatem bez `Lang` (`fatal`).
    void begun() {
        starting.emplace(settings.read()
                             .then([this] { return session.read(); })
                             .then([this] { return dressed(); })
                             .here()
                             .then([this](talcite::ui::Skin skin) {
                                 if (settings.damaged()) mended(std::move(skin));
                                 else started(std::move(skin));
                             })
                             .fail([this](const std::exception& why) { fatal(why.what()); }));

        starting->start();
    }

    // Język i skórka z bieżących ustawień — na starcie i po naprawie pliku.
    [[nodiscard]] talcite::Promise<talcite::ui::Skin> dressed() {
        return Lang::instance()
            .read(settings.get<std::string>("appearance", "language"))
            .then([this] { return worn(); });
    }

    // Ekran pytania o uszkodzony plik. Po rozstrzygnięciu język i skórka czytają się na nowo — plik
    // mógł mówić o innych — i dopiero wtedy stają ekrany.
    void mended(talcite::ui::Skin skin) {
        mend = std::make_shared<Mend>(settings, skin);

        (void)mend->on<DoneEvent>([this](DoneEvent&) {
            starting.emplace(dressed()
                                 .here()
                                 .then([this](talcite::ui::Skin again) { started(std::move(again)); })
                                 .fail([this](const std::exception& why) { fatal(why.what()); }));

            starting->start();

            return true;
        });

        term.show(*mend);
    }

    // Komunikat, zanim program ma czym mówić, i po awarii z pętli: skórka wbudowana, po angielsku
    // i **bez `Lang`** — bo to `Lang` mógł zawieść. Nie `std::cerr`: terminal jest w trybie
    // programu, a napis na surowym wyjściu ginąłby pod nim. Kończy przycisk, Enter i Esc; program
    // kończy się wtedy kodem 1.
    void fatal(const std::string& said) {
        code = 1;

        fallen = std::make_shared<talcite::ui::Root>();

        const auto modals = std::make_shared<talcite::ui::Modals>();
        const auto one = std::make_shared<talcite::ui::Message>("Error", said);

        one->role("talcite.error");

        (void)one->buttons().add("OK")->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            term.stop();

            return true;
        });

        (void)one->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            term.stop();

            return true;
        });

        fallen->children().add(modals);
        fallen->skin(skins::plain());

        modals->open(one);

        term.show(*fallen);
    }

    // Napis ekranu na liście, jak w MC: `Panels`, `Edit: <plik>`, `View: <plik>`. Zna je ten, kto
    // te ekrany tworzył — okno listy dostaje same napisy.
    [[nodiscard]] std::string titled(const talcite::ui::Root& one) const {
        const Lang& said = Lang::instance();

        if (&one == edit_screen.get())
            return filled(said.get("screens", "edit"), {talcite::fs::to_string(edit_screen->draft()->where())});

        if (&one == view_screen.get())
            return filled(said.get("screens", "view"), {talcite::fs::to_string(view_screen->preview()->where())});

        return said.get("screens", "panels");
    }

    // Alt+` — okno listy ekranów w zasłonach tego ekranu, który widać. Okno oddaje numer, a tu
    // wiadomo, co ten numer znaczy.
    void rostered(talcite::ui::Modals& modals) {
        std::vector<std::string> these;
        std::size_t shown = 0;

        for (std::size_t at = 0; at < screens->many(); ++at) {
            these.push_back(titled((*screens)[at]));

            if (&(*screens)[at] == term.shown()) shown = at;
        }

        const auto made = std::make_shared<Roster>(std::move(these), shown);
        const std::weak_ptr<Roster> weak = made;

        (void)made->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept) return false;

            if (const std::optional<std::size_t> which = kept->which(); which.has_value())
                term.show((*screens)[*which]);

            return false;
        });

        modals.open(made);
    }

    // Alt+}, Alt+{ i Alt+` na każdym ekranie, który dochodzi do listy. Klawisz dochodzi do korzenia
    // dopiero wtedy, gdy nikt niżej go nie wziął — tak samo jak Tab w panelach.
    void switching(talcite::ui::Root& one, talcite::ui::Modals& modals) {
        (void)one.on<talcite::ui::KeyEvent>([this, &one, &modals](talcite::ui::KeyEvent& what) {
            if (!what.mods().alt || what.mods().ctrl) return false;

            switch (what.key().letter()) {
                case U'}': term.show(screens->next(one)); return true;
                case U'{': term.show(screens->previous(one)); return true;
                case U'`': rostered(modals); return true;
                default: return false;
            }
        });
    }

    // **Wyjście z programu po kolei przez ekrany**, jak w MC: panele proszą o koniec, a każdy
    // otwarty ekran dostaje szansę odejść po swojemu — edytor pyta o niezapisane pliki własnym
    // oknem. Gdy zostaną same panele, terminal się zatrzymuje.
    //
    // **Ekrany mówią zdarzeniami**, nie wołają podanej funkcji: każde `leave()` kończy się dokładnie
    // jednym z dwóch — `DoneEvent` (odszedł; program idzie do następnego) albo `StayEvent` (zostaje;
    // „Cancel" w pytaniu albo nieudany zapis — wychodzenie się kończy). Program rejestruje się na oba
    // przy narodzinach ekranu i pamięta tylko, że wychodzi (`quitting`). Dawniej `leave` brało
    // funkcję `after`, a „Cancel" przerywał wychodzenie tym, że jej nie wołał.
    //
    // Ekran, którego się pyta, najpierw staje na terminalu — inaczej pytanie wisiałoby tam, gdzie
    // nikt go nie widzi.
    void leaving() {
        if (screens->many() == 1) {
            quitting = false;

            // Stan przy wyjściu czekamy do końca: pula po zatrzymaniu pętli może nie zdążyć z zapisem,
            // a to ostatni moment, kiedy wiadomo, gdzie panele stały. Kłopot z dyskiem nie zatrzymuje
            // wyjścia — stan to wygoda, nie dane człowieka.
            try {
                kept().await();
            } catch (const std::exception&) {
            }

            term.stop();

            return;
        }

        quitting = true;

        talcite::ui::Root& one = (*screens)[1];

        term.show(one);

        // Drugi na liście nigdy nie jest panelami — te stoją pierwsze od urodzenia — więc to ekran,
        // który umie odejść po swojemu. Dawniej wybór szedł po adresie: edytor albo podgląd.
        if (auto* screen = dynamic_cast<Screen*>(&one)) screen->leave();
    }

    // Ekran odszedł: zdjęty z listy, a przy wychodzeniu program idzie do następnego.
    void gone(talcite::ui::Root& one) {
        term.show(screens->remove(one));

        if (quitting) leaving();
    }

    // Ekran przyjęty do programu: jego koniec (`DoneEvent` — zdjęty z listy, a przy wychodzeniu
    // następny; `StayEvent` — wychodzenie się kończy) i klawisze listy ekranów. Wspólne dla edytora
    // i podglądu — dawniej dwie kopie. Uchwyt końca zabiera własność z pola programu, zanim ekran
    // zejdzie z listy, a zdjęty ekran ginie po obrocie pętli (`Screens::remove`).
    template <typename Shown>
    void adopted(std::shared_ptr<Shown>& held) {
        (void)held->template on<DoneEvent>([this, &held](DoneEvent&) {
            const std::shared_ptr<Shown> kept = std::move(held);

            gone(*kept);

            return true;
        });

        (void)held->template on<StayEvent>([this](StayEvent&) {
            quitting = false;

            return true;
        });

        switching(*held, *held->modals());
    }

    // Edytor na żądanie: tworzy, zakłada uchwyty, dopisuje do listy i pokazuje.
    EditScreen& opened_edit_screen() {
        if (!edit_screen) {
            edit_screen = std::make_shared<EditScreen>(settings, clipboard);

            // Skórka ta sama, którą noszą panele — edytor jej nie czyta.
            edit_screen->tune(panels->skin());

            adopted(edit_screen);

            // Zapis zmienia rozmiar i czas pliku, a panele leżą w innym korzeniu i o tym nie wiedzą.
            (void)edit_screen->on<SavedEvent>([this](SavedEvent& saved) {
                panels->revisit(saved.where().parent_path());

                return true;
            });
        }

        term.show(screens->add(edit_screen));

        return *edit_screen;
    }

    // Podgląd na żądanie, tą samą drogą. Szew obrazów idzie tutaj, bo tylko podgląd dekoduje.
    ViewScreen& opened_view_screen() {
        if (!view_screen) {
            view_screen = std::make_shared<ViewScreen>(images);

            view_screen->tune(panels->skin());

            adopted(view_screen);
        }

        term.show(screens->add(view_screen));

        return *view_screen;
    }

    // **Zwykły start**: panele, ich uchwyty i terminal nastawiony z ustawień — już rozstrzygniętych.
    void started(talcite::ui::Skin skin) {
        panels = std::make_shared<Panels>(settings, readers, sources, images);
        screens.emplace(panels);

        Panels& one = *panels;

        // Barwność i znaki z ustawień — terminal nastawia się z magazynu, a nie odwrotnie.
        term.reconfigure(told(settings));

        // Ekran mówi, **co się stało**, a nie komu ma to zrobić. Zdarzenia wędrują w górę drzewa, więc
        // wystarczy nasłuchiwać na korzeniu.
        (void)one.on<QuitEvent>([this](QuitEvent&) {
            leaving();

            return true;
        });

        // `Setup` składa się na nowo; przy `auto` `Term` znów rozpoznaje terminal sam. Skórka korzenia
        // zostaje, bo `Term` kładzie na niej tylko fakty o terminalu.
        (void)one.on<SetupEvent>([this](SetupEvent&) {
            term.reconfigure(told(settings));

            return true;
        });

        // F4 na pliku. Ten sam plik tylko wraca do ekranu edytora — rozstrzyga to `EditScreen::edit`.
        (void)one.on<EditEvent>([this](EditEvent& what) {
            opened_edit_screen().edit(what.where());

            return true;
        });

        // F3 na pliku i wyjście polecenia z podręcznika — oba idą do podglądu.
        (void)one.on<ViewEvent>([this](ViewEvent& what) {
            opened_view_screen().view(what.where());

            return true;
        });

        (void)one.on<OutputEvent>([this](OutputEvent& what) {
            opened_view_screen().show(what.title(), what.what());

            return true;
        });

        // Opcje zatwierdzone przy panelach dotyczą też ekranów, które stoją na liście.
        (void)one.on<PreferencesEvent>([this](PreferencesEvent&) {
            if (edit_screen) edit_screen->tune(panels->skin());
            if (view_screen) view_screen->tune(panels->skin());

            return true;
        });

        // Klawisze listy ekranów — na panelach od urodzenia, na pozostałych przy ich urodzeniu.
        switching(one, *one.modals());

        // Polecenie z podręcznika dostaje terminal tą samą drogą: ekran mówi „oddaj" (`HandEvent`),
        // a kto trzyma `Term`, ten oddaje. Wołanie trwa, aż polecenie się skończy — pętla stoi, jak w MC.
        (void)one.on<HandEvent>([this](HandEvent& what) {
            (void)term.execute(what.command());

            return true;
        });

        // Skórka z wariantami; poziom nastawi jej korzeń z faktów, które `Term` położy w `show`.
        one.skin(std::move(skin));

        (void)one.on<PlacedEvent>([this](PlacedEvent&) {
            remembered();

            return true;
        });

        opened(one);

        term.show(one);
    }

    // **Gdzie panele stają na starcie.** Ścieżki podane przy uruchomieniu — lewy, potem prawy; dalej
    // ustawienie `panel.start`: `last` — tam, gdzie były przy wyjściu, ze śladem i czynnym panelem;
    // `here` — katalog bieżący, jak MC; `computer` — „Ten komputer". Za pierwszym razem przy `last`
    // (stanu jeszcze nie ma) lewy w domu, prawy na „Ten komputer": dom to miejsce człowieka, a obok
    // wszystko, do czego może pójść. Wejście idzie przez `arrive`, więc miejsce, którego już nie ma,
    // prowadzi do najbliższego, które jest.
    void opened(Panels& one) {
        const std::string start = settings.get<std::string>("panel", "start");

        const auto pathed = [](const std::vector<std::string>& these) {
            std::vector<std::filesystem::path> made;

            for (const std::string& each : these) made.push_back(talcite::fs::restored(each));

            return made;
        };

        one.shares(pathed(session.get<std::vector<std::string>>("panels", "shares")));
        one.went(pathed(session.get<std::vector<std::string>>("panels", "went")));

        std::error_code why;

        const std::filesystem::path here = std::filesystem::current_path(why);
        const bool first = !session.changed("left", "where") && !session.changed("right", "where");

        std::array<std::filesystem::path, 2> wanted{};

        for (std::size_t at = 0; at < 2; ++at) {
            const std::shared_ptr<Panel>& panel = at == 0 ? one.left() : one.right();
            const char* side = at == 0 ? "left" : "right";

            if (start == "here") wanted[at] = here;
            else if (start == "last" && first) wanted[at] = at == 0 ? talcite::fs::home() : std::filesystem::path{};
            else if (start == "last") {
                wanted[at] = talcite::fs::restored(session.get<std::string>(side, "where"));

                std::vector<std::filesystem::path> trail = pathed(session.get<std::vector<std::string>>(side, "trail"));

                if (!trail.empty()) panel->trail(std::move(trail));

                // Filtr wraca razem z katalogiem (U6) — panel, który przy wyjściu pokazywał same
                // `*.mkv`, nie może po starcie udawać, że w katalogu nic więcej nie ma, ani że jest.
                panel->filter(Filter{session.get<std::string>(side, "filter"), session.get<bool>(side, "files"),
                                     session.get<bool>(side, "exact")});
            }
        }

        for (std::size_t at = 0; at < asked.size() && at < 2; ++at)
            wanted[at] = asked[at].is_absolute() ? asked[at] : (here / asked[at]).lexically_normal();

        one.arrive(one.left(), wanted[0]);
        one.arrive(one.right(), wanted[1]);

        if (start == "last" && asked.empty() && session.get<std::string>("panels", "active") == "right")
            one.right()->table()->focus();
    }

    // Stan z paneli do magazynu stanu i na dysk. Ślad najwyżej trzydzieści miejsc, ostatnich. Ścieżki
    // w postaci przechowanej (`fs::stored`) — nazwa spoza UTF-8 nie wywraca zapisu sesji.
    [[nodiscard]] talcite::Promise<void> kept() {
        if (panels) {
            const Panels& one = *panels;

            const auto texts = [](const auto& these, std::size_t most) {
                std::vector<std::string> made;

                for (const std::filesystem::path& each : these) made.push_back(talcite::fs::stored(each));

                if (made.size() > most) made.erase(made.begin(), made.end() - static_cast<std::ptrdiff_t>(most));

                return made;
            };

            for (const auto& [panel, side] : {std::pair{one.left(), "left"}, std::pair{one.right(), "right"}}) {
                session.set(side, "where", talcite::fs::stored(panel->where()));
                session.set(side, "trail", texts(panel->trail(), 30));
                session.set(side, "filter", panel->filter().pattern);
                session.set(side, "files", panel->filter().only);
                session.set(side, "exact", panel->filter().exact);
            }

            session.set("panels", "active", std::string{one.active() == one.right() ? "right" : "left"});
            session.set("panels", "went", texts(one.went(), 20));
            session.set("panels", "shares", texts(one.shares(), 8));
        }

        return session.write();
    }

    // Zapis stanu sekundę po wejściu; wejścia w tym czasie dołączają do tego samego zapisu.
    void remembered() {
        if (due) return;

        due = true;

        noted.emplace(talcite::Time::later(std::chrono::seconds{1})
                          .here()
                          .then([this] {
                              due = false;

                              return kept();
                          })
                          .fail([](const std::exception&) {}));

        noted->start();
    }
};

// **Program rozdaje ustawienia.** Dostaje je od `main`, które tworzy je jak `Term`, i podaje w dół
// o jeden krok: `Settings&` ekranowi paneli i ekranowi naprawy — tym, które piszą — a `const
// Settings&` edytorowi. Okna dostają je od ekranu, który je otwiera. `Lang` i skórki ustawień nie
// znają: kod języka i nazwę skórki czyta stąd program i podaje wartość.
Program::Program(talcite::Term& term, Settings& settings, codecs::Readers readers,
                 talcite::Seam<talcite::ImageProvider> images, talcite::Seam<talcite::Clipboard> clipboard,
                 std::vector<talcite::Seam<shelf::Source>> sources, std::vector<std::filesystem::path> asked)
    : kept_(std::make_unique<Held>(term, settings, std::move(readers), std::move(images), std::move(clipboard),
                                   std::move(sources), std::move(asked))) {
    term.show(kept_->blank);

    kept_->begun();
}

Program::~Program() = default;

void Program::fatal(const std::string& said) { kept_->fatal(said); }

int Program::exit_code() const { return kept_->code; }

// Przed rozstrzygnięciem ustawień ekranów jeszcze nie ma — pytanie o nie to pomyłka wołającego.
Panels& Program::panels() const {
    if (!kept_->panels) throw std::logic_error{"Program: the screens start after the settings are settled"};

    return *kept_->panels;
}

const Screens& Program::screens() const {
    if (!kept_->screens) throw std::logic_error{"Program: the screens start after the settings are settled"};

    return *kept_->screens;
}

}
