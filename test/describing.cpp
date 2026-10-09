#include "twa/carddialog.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "xml.hpp"
#include "talcite/button.hpp"
#include "talcite/editor.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::shelf::Actor;
using twa::shelf::Item;
using twa::shelf::Cut;
using twa::shelf::Extra;
using twa::shelf::Bonus;
using twa::shelf::Kind;
using twa::shelf::Layout;
using twa::shelf::Library;
using twa::shelf::Trait;
using twa::shelf::Value;

namespace {

namespace stdfs = std::filesystem;

twa::codecs::Xml codec() {
    return twa::codecs::Xml{talcite::adapters::pugixml::codec()};
}

// Katalog tymczasowy na pozycję i jej NFO, świeży przy każdej próbie.
struct Tree {
    stdfs::path root;

    Tree() {
        static std::atomic<int> counted{0};

        root = stdfs::temp_directory_path() / ("twa-karta-" + std::to_string(counted.fetch_add(1)));

        std::error_code why;

        stdfs::remove_all(root, why);
        stdfs::create_directories(root, why);
    }

    ~Tree() {
        std::error_code why;

        stdfs::remove_all(root, why);
    }

    void planted(const stdfs::path& where, const std::string& text) const {
        std::ofstream{where, std::ios::binary} << text;
    }

    [[nodiscard]] std::string slurped(const stdfs::path& where) const {
        std::ifstream input{where, std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

// Film z pełną kartą: każdy typ wartości po jednym, żeby pola i ich odwrotność sprawdziły się
// na wszystkim, co tabela reguł zna.
Item filmed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Heat";
    made.card.identity.years = {1995, std::nullopt};
    made.path = tree.root / "Heat (1995)";
    made.content = made.path / "Heat (1995).mkv";
    made.nfo = made.path / "movie.nfo";

    made.card.description.set(Trait::plot, Value{std::string{"Miasto.\nDwie strony."}});
    made.card.description.set(Trait::runtime, Value{std::chrono::minutes{170}});
    made.card.description.set(Trait::premiered, Value{std::chrono::year_month_day{
                                                    std::chrono::year{1995}, std::chrono::month{12}, std::chrono::day{15}}});
    made.card.description.set(Trait::genre, Value{std::vector<std::string>{"Crime", "Drama"}});
    made.card.description.set(Trait::cast, Value{std::vector<Actor>{{"Al Pacino", "Vincent Hanna", "pacino.jpg"},
                                                                     {"Robert De Niro", "Neil McCauley", ""}}});
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"imdb", "tt0113277"}, {"tmdb", "949"}}});
    made.card.description.set(Trait::rated, Value{std::string{"R"}});

    return made;
}

Item albumed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::album;
    made.card.identity.title = "Album";
    made.card.identity.by = "Band";
    made.card.identity.years = {1999, std::nullopt};
    made.path = tree.root / "Band" / "Album (1999)";
    made.nfo = made.path / "album.nfo";

    made.card.description.set(Trait::compilation, Value{true});

    return made;
}

Library shelved(const Tree& tree) { return Library{tree.root, Layout::jellyfin, twa::shelf::Realm::film}; }

// Okno żyje w zasłonach nad korzeniem, jak w programie — inaczej nie ma ogniska ani klawiszy.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::CardDialog> window;

    Stage(Item item, Library on, twa::codecs::Xml with = codec())
        : window(std::make_shared<twa::ui::CardDialog>(std::move(item), std::move(on), std::move(with))) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }
};

// Węzły danego typu w porządku drzewa — tak, jak widzi je człowiek na stronie.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return one;

    return nullptr;
}

// Zapis idzie przez pulę i pętlę: obracamy, aż okno przestanie pisać.
bool idled(talcite::Loop& loop, const twa::ui::CardDialog& one) {
    return awaited(loop, [&one] { return !one.busy(); });
}

}

// Okno otwiera się z tego, co pozycja ma: jedna strona z tożsamością i cechami rodzaju, pola
// z karty, a `value` bez dotykania pól oddaje tę samą kartę — każdy typ wartości wraca z tekstu
// bez zmiany, miniatura aktora też. Strona jest dłuższa niż okno: ognisko w polu niżej dosuwa
// widok (mechanizm przewijaka z talcite), a przyciski stoją, bo przewijak siedzi w pudełku,
// które zostawia im dwa wiersze.
TRIAL("Karta: jedna strona z kartą, widok idzie za ogniskiem, a chosen bez zmian oddaje tę samą kartę") {
    const Tree tree;
    const Item film = filmed(tree);

    Stage stage{film, shelved(tree)};

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Card"));
    ought(anywhere(shown, "Movie"));
    ought(anywhere(shown, "Heat (1995)"));
    ought(anywhere(shown, "Title"));
    ought(anywhere(shown, "Heat"));
    ought(anywhere(shown, "1995"));
    ought(anywhere(shown, "Miasto."));
    ought(anywhere(shown, "Dwie strony."));
    ought(anywhere(shown, "Write"));
    ought(anywhere(shown, "Cancel"));
    ought(!anywhere(shown, "Crime, Drama"));

    // Edytor stoi pod swoją etykietą, nie obok: fabuła chce całej szerokości.
    ought(!row(shown, "Plot").empty());
    ought(row(shown, "Miasto.").find("Plot") == std::string::npos);

    // Szerokość do osiemdziesięciu kolumn, także na szerokim terminalu.
    const std::string wide = row(stage.render({{0, 0}, {200, 24}}), "Card");

    ought(!wide.empty());
    const std::size_t left = wide.find("╔");
    const std::size_t right = wide.find("╗");

    ought(left != std::string::npos && right != std::string::npos);
    ought(talcite::measured(wide.substr(left, right - left)).wide + 1 <= 80);

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "Crime, Drama") one->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Runtime"));
    ought(anywhere(shown, "170"));
    ought(anywhere(shown, "1995-12-15"));
    ought(anywhere(shown, "Crime, Drama"));
    ought(anywhere(shown, "Write"));
    ought(anywhere(shown, "Cancel"));

    const std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

    same(editors.size(), std::size_t{2});

    editors[1]->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Al Pacino as Vincent Hanna"));
    ought(anywhere(shown, "Robert De Niro as Neil McCauley"));
    ought(anywhere(shown, "Write"));
    ought(!anywhere(shown, "Title "));

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "imdb=tt0113277, tmdb=949") one->focus();

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "imdb=tt0113277, tmdb=949"));

    all<talcite::ui::Field>(*stage.window)[0]->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Title"));
    ought(anywhere(shown, "Heat"));

    ought(stage.window->value() == film.card);

    const Tree other;

    Stage album{albumed(other), shelved(other)};

    shown = album.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Band"));
    ought(!anywhere(shown, "Directors"));
    ought(album.window->value() == albumed(other).card);

    all<talcite::ui::Select>(*album.window)[0]->focus();

    ought(anywhere(album.render({{0, 0}, {80, 24}}), "yes"));
}

// Na małym ekranie okno bierze pokój, a nie więcej: przyciski stoją, treść się przewija, ostatni
// wiersz pokoju jest krawędzią okna albo pustką. Tab idzie przez pola po kolei, a widok za nim.
TRIAL("Karta: na małym ekranie okno mieści się w pokoju, a Tab przewija stronę") {
    const Tree tree;

    Stage stage{filmed(tree), shelved(tree)};

    View shown = stage.render({{0, 0}, {80, 14}});

    ought(anywhere(shown, "Title"));
    ought(anywhere(shown, "Write"));
    ought(anywhere(shown, "Cancel"));

    // Wiersz stanu mieści się nad przyciskami także na małym ekranie.
    Item nowhere = filmed(tree);

    nowhere.nfo.clear();

    Stage without{nowhere, shelved(tree)};

    const View told = without.render({{0, 0}, {80, 14}});

    ought(anywhere(told, "This kind has no NFO file"));
    ought(anywhere(told, "Write"));

    std::string last;

    for (int x = 0; x < 80; ++x)
        if (const char32_t letter = shown.at({x, 13}).letter; letter != 0) talcite::utf8::encode(letter, last);

    ought(last.find_first_not_of(' ') == std::string::npos);

    for (int tries = 0; tries < 12 && !anywhere(shown, "Runtime"); ++tries) {
        pressed(stage, talcite::ui::Code::tab);

        shown = stage.render({{0, 0}, {80, 14}});
    }

    ought(anywhere(shown, "Runtime"));
    ought(!anywhere(shown, "Title "));
    ought(anywhere(shown, "Write"));
    ought(anywhere(shown, "Cancel"));
}

// Tekst w polach zamienia się w wartości: lista po przecinku, minuty liczbą, data, tak/nie,
// identyfikatory, obsada wiersz na aktora — a puste pole to cecha nieobecna. Zły tekst rzuca
// z nazwą pola, żeby człowiek wiedział, gdzie poprawić.
TRIAL("Karta: pola zamieniają się w wartości, puste pole to brak cechy, zły tekst rzuca z nazwą pola") {
    const Tree tree;

    Stage stage{filmed(tree), shelved(tree)};

    std::vector<talcite::ui::Field*> fields = all<talcite::ui::Field>(*stage.window);

    ought(fields.size() >= 2);

    fields[0]->text("Gorączka");
    fields[1]->text("1996");

    for (talcite::ui::Field* one : fields) {
        if (one->text() == "170") one->text("171");
        if (one->text() == "Crime, Drama") one->text(" Crime , Thriller,, ");
        if (one->text() == "R") one->text("");
        if (one->text() == "imdb=tt0113277, tmdb=949") one->text("tmdb = 949");
    }

    std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

    same(editors.size(), std::size_t{2});

    editors[1]->hold(talcite::Bytes{});
    editors[1]->insert("Al Pacino as Hanna\nVal Kilmer\n");

    twa::shelf::Card made = stage.window->value();

    same(made.identity.title, std::string{"Gorączka"});
    same(made.identity.years.from, 1996);
    same(made.identity.kind, Kind::movie);
    same(made.description.get<std::chrono::minutes>(Trait::runtime)->count(), 171L);
    ought(*made.description.get<std::vector<std::string>>(Trait::genre) == std::vector<std::string>{"Crime", "Thriller"});
    ought(!made.description.has(Trait::rated));
    ought(*made.description.get<std::map<std::string, std::string>>(Trait::ids) ==
          std::map<std::string, std::string>{{"tmdb", "949"}});

    const std::vector<Actor>& cast = *made.description.get<std::vector<Actor>>(Trait::cast);

    same(cast.size(), std::size_t{2});
    same(cast[0].name, std::string{"Al Pacino"});
    same(cast[0].role, std::string{"Hanna"});
    same(cast[0].thumb, std::string{"pacino.jpg"});
    same(cast[1].name, std::string{"Val Kilmer"});
    same(cast[1].role, std::string{});

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "1995-12-15") one->text("1995-02-30");

    bool amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        same(std::string{why.what()}, std::string{"Invalid value in Premiered."});
    }

    ought(amiss);

    stage.window->write();

    ought(!stage.window->busy());
    same(stage.window->status(), std::string{"Invalid value in Premiered."});

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "1995-02-30") one->text("");

    all<talcite::ui::Field>(*stage.window)[1]->text("abc");

    amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        same(std::string{why.what()}, std::string{"Invalid value in Year."});
    }

    ought(amiss);

    all<talcite::ui::Field>(*stage.window)[1]->text("1995");

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "tmdb = 949") one->text("tmdb");

    amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        same(std::string{why.what()}, std::string{"Invalid value in IDs (type=value)."});
    }

    ought(amiss);

    // Serial ma lata jako zakres: domknięcie wraca z pola razem z początkiem.
    Item show;

    show.card.identity.kind = Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = tree.root / "Show (2001-2004)";
    show.nfo = show.path / "tvshow.nfo";

    Stage ranged{show, shelved(tree)};

    ought(anywhere(ranged.render({{0, 0}, {80, 24}}), "2001-2004"));
    ought(ranged.window->value() == show.card);

    all<talcite::ui::Field>(*ranged.window)[1]->text("2001-2005");

    same(ranged.window->value().identity.years.to, std::optional{2005});

    // Zakres otwarty stoi tak jak w nazwie katalogu — `2001-` — i tak wraca.
    Item running = show;

    running.card.identity.years = {2001, std::nullopt};

    Stage open{running, shelved(tree)};

    ought(anywhere(open.render({{0, 0}, {80, 24}}), "2001-"));
    ought(open.window->value() == running.card);

    all<talcite::ui::Field>(*open.window)[1]->text("2003-");

    same(open.window->value().identity.years.from, 2003);
    ought(!open.window->value().identity.years.to.has_value());

    // Wybór tak/nie ma trzecią odpowiedź — pustkę — i ta znaczy brak cechy, nie „nie".
    const Tree other;

    Stage album{albumed(other), shelved(other)};

    const std::vector<talcite::ui::Select*> picks = all<talcite::ui::Select>(*album.window);

    same(picks.size(), std::size_t{1});
    same(picks[0]->value(), std::optional<std::string>{"yes"});

    picks[0]->value("-");

    ought(!album.window->value().description.has(Trait::compilation));

    picks[0]->value("no");

    same(*album.window->value().description.get<bool>(Trait::compilation), false);
}

// Pole, którego człowiek nie ruszył, oddaje wartość z otwarcia. Droga przez tekst nie zawsze wraca
// równa: lista idzie do pola po przecinkach i z niego po przecinkach, więc studio z przecinkiem
// w nazwie rozpadało się na dwa po samym „Write".
TRIAL("Karta: nietknięte pole oddaje wartość z otwarcia, także listę z przecinkiem w środku") {
    const Tree tree;

    Item film = filmed(tree);

    const std::vector<std::string> studios{"Universal Pictures, Inc.", "Forward Pass"};

    film.card.description.set(Trait::studio, Value{studios});

    Stage stage{film, shelved(tree)};

    ought(stage.window->value() == film.card);
    ought(*stage.window->value().description.get<std::vector<std::string>>(Trait::studio) == studios);

    // Ruszone pole idzie już drogą tekstu.
    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "Universal Pictures, Inc., Forward Pass") one->text("Universal, Forward Pass");

    ought(*stage.window->value().description.get<std::vector<std::string>>(Trait::studio) ==
          (std::vector<std::string>{"Universal", "Forward Pass"}));
}

// Tożsamość z formularza przechodzi to samo sprawdzenie, co z nazwy pliku (`sound`): film z zakresem
// lat, serial z latami wstecz i film bez tytułu nie dochodzą do NFO. Dawniej okno karty `valid()`
// nie wołało i wszystkie trzy trafiały do pliku.
TRIAL("Karta: tożsamość z pól przechodzi sprawdzenie, zanim cokolwiek pójdzie do NFO") {
    const Tree tree;

    const auto refused = [](const Stage& stage) {
        try {
            (void)stage.window->value();
        } catch (const std::invalid_argument& why) {
            return std::string{why.what()};
        }

        return std::string{};
    };

    Stage stage{filmed(tree), shelved(tree)};

    all<talcite::ui::Field>(*stage.window)[1]->text("1995-2000");

    same(refused(stage), std::string{"The title or the years do not fit this kind."});

    stage.window->write();

    ought(!stage.window->busy());
    same(stage.window->status(), std::string{"The title or the years do not fit this kind."});

    all<talcite::ui::Field>(*stage.window)[1]->text("1995");
    all<talcite::ui::Field>(*stage.window)[0]->text("  ");

    same(refused(stage), std::string{"The title or the years do not fit this kind."});

    all<talcite::ui::Field>(*stage.window)[0]->text("Heat");

    same(refused(stage), std::string{});

    Item show;

    show.card.identity.kind = Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = tree.root / "Show (2001-2004)";
    show.nfo = show.path / "tvshow.nfo";

    Stage ranged{show, shelved(tree)};

    all<talcite::ui::Field>(*ranged.window)[1]->text("2004-2001");

    same(refused(ranged), std::string{"The title or the years do not fit this kind."});
}

// `Write` przez pętlę: bez pliku powstaje nowy z deklaracją, korzeniem i tym, co w polach;
// okno zamyka się i mówi `changed`. Z istniejącym plikiem scala — cudzy element zostaje, a pole
// wyczyszczone przez człowieka schodzi z pliku (`forget`), bo przy otwarciu miało wartość.
TRIAL("Karta: Write pisze nowy plik, scala z istniejącym i zamyka okno") {
    talcite::Loop loop;

    const Tree tree;
    const Item film = filmed(tree);

    std::error_code why;

    stdfs::create_directories(film.path, why);

    {
        Stage stage{film, shelved(tree)};

        talcite::ui::Button* write = button(*stage.window, "Write");

        ought(write != nullptr);
        ought(write->enabled());

        write->pick();

        ought(stage.window->busy());
        same(stage.window->status(), std::string{"writing…"});

        // W trakcie zapisu Esc i Cancel nie zamykają.
        pressed(stage, talcite::ui::Code::escape);

        ought(stage.modals->current() != nullptr);

        ought(idled(loop, *stage.window));
        ought(stage.window->changed());
        ought(stage.modals->current() == nullptr);
    }

    const std::string made = tree.slurped(film.nfo);

    ought(made.find("<?xml") != std::string::npos);
    ought(made.find("<movie>") != std::string::npos);
    ought(made.find("<title>Heat</title>") != std::string::npos);
    ought(made.find("<year>1995</year>") != std::string::npos);
    ought(made.find("<runtime>170</runtime>") != std::string::npos);
    ought(made.find("<genre>Crime</genre>") != std::string::npos);
    ought(made.find("<role>Vincent Hanna</role>") != std::string::npos);
    ought(made.find("Twilight Archivist for jellyfin") != std::string::npos);
    ought(!stdfs::exists(film.path / "movie.nfo.new"));

    // `tagline` jest w pliku, a karty z panelu nie ma — plik zmienił się, odkąd skan go widział.
    // Puste pole, które nigdy nie miało wartości, to nie „wyczyściłem": element zostaje.
    tree.planted(film.nfo, "<movie><foo>keep me</foo><title>Heat</title><tagline>Stays</tagline>"
                           "<genre>Crime</genre><mpaa>R</mpaa></movie>");

    {
        Stage stage{film, shelved(tree)};

        for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
            if (one->text() == "R") one->text("");

        std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

        editors[0]->hold(talcite::Bytes{});
        editors[0]->insert("Nowa fabuła.");

        stage.window->write();

        ought(idled(loop, *stage.window));
        ought(stage.window->changed());
    }

    const std::string merged = tree.slurped(film.nfo);

    ought(merged.find("<foo>keep me</foo>") != std::string::npos);
    ought(merged.find("<tagline>Stays</tagline>") != std::string::npos);
    ought(merged.find("<plot>Nowa fabuła.</plot>") != std::string::npos);
    ought(merged.find("<genre>Crime</genre>") != std::string::npos);
    ought(merged.find("<mpaa>") == std::string::npos);
}

// Błąd zapisu zostawia okno otwarte z polami i mówi dlaczego; plik obok nie zostaje. Bez
// dostawcy XML i dla rodzaju bez NFO przycisk jest wyłączony, a wiersz stanu mówi, czemu.
TRIAL("Karta: błąd zapisu zostaje w oknie, a bez szwu albo miejsca na NFO zapisu nie ma") {
    talcite::Loop loop;

    const Tree tree;
    Item film = filmed(tree);

    film.nfo = tree.root / "nie ma" / "takiego" / "movie.nfo";

    Stage stage{film, shelved(tree)};

    stage.window->write();

    // W trakcie zapisu Cancel nie zamyka — tak samo jak Esc.
    button(*stage.window, "Cancel")->pick();

    ought(stage.modals->current() != nullptr);

    ought(idled(loop, *stage.window));
    ought(!stage.window->changed());
    ought(stage.modals->current() != nullptr);
    ought(!stage.window->status().empty());
    ought(stage.window->status() != "writing…");
    ought(!stdfs::exists(tree.root / "nie ma"));

    // Cel jest katalogiem: `exists` mówi „jest", odczyt zawodzi, okno zostaje. Sprzątania pliku
    // obok po nieudanej zmianie nazwy ta próba nie sprawdza — na POSIX-ie odczyt pada wcześniej,
    // a zmiana nazwy pliku na plik nie zawodzi; to przypadek Windows z zajętym plikiem.
    Item blocked = filmed(tree);

    std::error_code why;

    stdfs::create_directories(blocked.nfo, why);

    Stage walled{blocked, shelved(tree)};

    walled.window->write();

    ought(idled(loop, *walled.window));
    ought(!walled.window->changed());
    ought(walled.modals->current() != nullptr);
    ought(walled.window->status() != "writing…");
    ought(stdfs::is_directory(blocked.nfo));

    stdfs::path beside = blocked.nfo;

    beside += ".new";

    ought(!stdfs::exists(beside));

    Stage blind{filmed(tree), shelved(tree), twa::codecs::Xml{}};

    ought(!button(*blind.window, "Write")->enabled());
    same(blind.window->status(), std::string{"XML support is not available"});

    blind.window->write();

    ought(!blind.window->busy());

    Item song;

    song.card.identity.kind = Kind::track;
    song.card.identity.title = "Song";
    song.path = tree.root / "01 - Song.mp3";

    Stage track{song, shelved(tree)};

    ought(!button(*track.window, "Write")->enabled());
    same(track.window->status(), std::string{"This kind has no NFO file"});

    // Esc i Cancel poza zapisem zamykają bez śladu.
    pressed(track, talcite::ui::Code::escape);

    ought(track.modals->current() == nullptr);
    ought(!track.window->changed());

    button(*stage.window, "Cancel")->pick();

    ought(stage.modals->current() == nullptr);
}

// **Z czego film się składa** (L11c): wiersz pod nagłówkiem — wersje (główna słowem z języka, przy
// części ich liczba) i liczba dodatków. Na małym ekranie wiersz stanu dalej mieści się nad przyciskami.
// Film z jednym plikiem i bez dodatków wiersza nie ma.
TRIAL("Karta: wiersz wersji, części i dodatków") {
    const Tree tree;

    Item item = filmed(tree);

    item.cuts = {Cut{"", {item.path / "Heat (1995).mkv"}},
                 Cut{"Director's Cut", {item.path / "Heat (1995) - Director's Cut - part1.mkv",
                                        item.path / "Heat (1995) - Director's Cut - part2.mkv"}}};
    item.extras = {Extra{item.path / "Trailers" / "Teaser.mkv", Bonus::trailer},
                   Extra{item.path / "Heat (1995)-trailer.mkv", Bonus::trailer},
                   Extra{item.path / "Featurettes" / "Making of.mkv", Bonus::featurette}};

    Stage stage{item, shelved(tree)};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Versions: main, Director's Cut (parts: 2) · Extras: 3"));

    item.nfo.clear();

    Stage small{item, shelved(tree)};

    const View told = small.render({{0, 0}, {80, 14}});

    ought(anywhere(told, "Extras: 3"));
    ought(anywhere(told, "This kind has no NFO file"));
    ought(anywhere(told, "Write"));

    Stage plain{filmed(tree), shelved(tree)};

    const View bare = plain.render({{0, 0}, {80, 24}});

    ought(!anywhere(bare, "Versions:"));
    ought(!anywhere(bare, "Extras:"));

    // Dwie wersje bez części, jedna wersja w częściach — obie to „z czego się składa"; same dodatki —
    // bez wersji.
    Item two = filmed(tree);

    two.cuts = {Cut{"", {two.path / "Heat (1995).mkv"}}, Cut{"Director's Cut", {two.path / "Heat (1995) - Director's Cut.mkv"}}};

    Stage both{two, shelved(tree)};

    ought(anywhere(both.render({{0, 0}, {80, 24}}), "Versions: main, Director's Cut"));

    Item parted = filmed(tree);

    parted.cuts = {Cut{"", {parted.path / "Heat (1995) - part1.mkv", parted.path / "Heat (1995) - part2.mkv"}}};

    Stage halves{parted, shelved(tree)};

    ought(anywhere(halves.render({{0, 0}, {80, 24}}), "Versions: main (parts: 2)"));

    Item extra = filmed(tree);

    extra.cuts = {Cut{"", {extra.path / "Heat (1995).mkv"}}};
    extra.extras = {Extra{extra.path / "Heat (1995)-trailer.mkv", Bonus::trailer}};

    Stage single{extra, shelved(tree)};

    const View one = single.render({{0, 0}, {80, 24}});

    ought(anywhere(one, "Extras: 1"));
    ought(!anywhere(one, "Versions:"));

    // Na bardzo małym ekranie wiersz stanu i przyciski zostają w ramce także z wierszem składu —
    // formularz odkłada je sam, więc strona nie potrzebuje osobnego zapasu na ten wiersz.
    item.nfo.clear();

    Stage tiny{item, shelved(tree)};

    const View cramped = tiny.render({{0, 0}, {80, 11}});


    ought(anywhere(cramped, "This kind has no NFO file"));
    ought(anywhere(cramped, "Write"));
}
