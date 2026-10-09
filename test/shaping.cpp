#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/view.hpp"
#include "twa/about.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/carddialog.hpp"
#include "twa/codecs.hpp"
#include "twa/help.hpp"
#include "twa/help.hpp"
#include "twa/historydialog.hpp"
#include "twa/lang.hpp"
#include "twa/plandialog.hpp"
#include "twa/preferences.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Kształt okien** (U1): krótka strona nie ma paska, kontrolki opcji stoją jedną kolumną, przyciski
// pośrodku, a podpowiedź nad nimi; „O programie" stoi pośrodku; duże okna zostawiają wiersz menu
// i klawiszy, a okno planu jest tak wysokie jak plan. Próby patrzą na narysowany ekran, bo to jego
// kształt jest tu treścią.

namespace {

namespace stdfs = std::filesystem;

// Okno w zasłonach korzenia o danym rozmiarze.
struct Shown : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    talcite::ui::Size size;

    Shown(std::shared_ptr<talcite::ui::Modal> window, talcite::ui::Size given) : size(given) {
        children().add(modals);
        (void)render({{0, 0}, size});
        modals->open(std::move(window));
        (void)render({{0, 0}, size});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, size}); }
};

std::shared_ptr<twa::ui::Preferences> options(const twa::Settings& settings) {
    return std::make_shared<twa::ui::Preferences>(settings,
                                                  twa::ui::Offers{twa::skins::all().await(), twa::Lang::named().await()});
}

// Kolumny, w których na wierszu stoi znak.
std::vector<int> columns(const talcite::View& seen, int y, char32_t letter) {
    std::vector<int> made;

    for (int x = 0; x < seen.size().wide; ++x)
        if (seen.at({x, y}).letter == letter) made.push_back(x);

    return made;
}

// Pierwszy i ostatni wiersz, na którym stoi znak ramki okna (podwójnej).
std::pair<int, int> framed(const talcite::View& seen) {
    int top = -1;
    int bottom = -1;

    for (int y = 0; y < seen.size().high; ++y)
        if (!columns(seen, y, U'╔').empty()) top = top < 0 ? y : top;

    for (int y = seen.size().high - 1; y >= 0; --y)
        if (!columns(seen, y, U'╚').empty()) bottom = bottom < 0 ? y : bottom;

    return {top, bottom};
}

int line_of(const talcite::View& seen, const std::string& text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// Tekst stoi pośrodku wiersza między krawędziami ramki (║): odstęp z lewej i z prawej różni się
// najwyżej o jedną kratkę.
bool centered(const talcite::View& seen, int y, char32_t first, char32_t last) {
    const std::vector<int> edges = columns(seen, y, U'║');

    if (edges.size() < 2) return false;

    int from = -1;
    int upto = -1;

    for (int x = edges.front() + 1; x < edges.back(); ++x) {
        if (from < 0 && seen.at({x, y}).letter == first) from = x;
        if (seen.at({x, y}).letter == last) upto = x;
    }

    if (from < 0 || upto < 0) return false;

    const int left = from - edges.front() - 1;
    const int right = edges.back() - upto - 1;

    return left - right <= 1 && right - left <= 1;
}

}

// Strona, która się mieści, nie ma paska; wybory mają jedną szerokość, więc ich znaki rozwinięcia
// stoją w jednej kolumnie. Przyciski stoją pośrodku, a podpowiedź Ctrl+D we własnym wierszu nad nimi.
TRIAL("Opcje: krótka strona bez paska, wybory jedną kolumną, przyciski pośrodku") {
    twa::Settings settings;

    Shown stage{options(settings), {100, 30}};

    const talcite::View seen = stage.seen();

    for (int y = 0; y < seen.size().high; ++y) ought(columns(seen, y, U'▲').empty());

    const int skin = line_of(seen, "Skin");
    const int glyphs = line_of(seen, "Characters");

    ought(skin > 0 && glyphs > skin);

    const std::vector<int> marks = columns(seen, skin, U'▼');

    ought(!marks.empty());

    for (int y = skin; y <= glyphs; ++y) same(columns(seen, y, U'▼'), marks);

    const int buttons = line_of(seen, "[< OK >]");
    const int hint = line_of(seen, "Ctrl+D restores the default");

    ought(buttons > 0);
    same(hint, buttons - 2);
    ought(read(seen, buttons).find("Ctrl+D") == std::string::npos);
    ought(centered(seen, buttons, U'[', U']'));
}

// Strona dłuższa niż okno ma pasek — przy prawej krawędzi ramki, nie tuż za najszerszym polem;
// strona edytora ma pola wąskie, a pasek i tak stoi przy ramce.
TRIAL("Opcje: długa strona na małym ekranie ma pasek przy ramce") {
    twa::Settings settings;

    const auto window = options(settings);

    window->show("editor");

    Shown stage{window, {80, 12}};

    const talcite::View seen = stage.seen();

    int bar = -1;

    for (int y = 0; y < seen.size().high && bar < 0; ++y)
        if (const std::vector<int> up = columns(seen, y, U'▲'); !up.empty()) bar = y;

    ought(bar > 0);

    const std::vector<int> edges = columns(seen, bar, U'║');

    ought(edges.size() >= 2);
    same(columns(seen, bar, U'▲').front(), edges.back() - 1);
}

// „O programie" stoi pośrodku: nazwa, zdanie, adres. Nagłówek źródeł to rozdzielnik z kreską po obu
// stronach, a zdanie TMDB — jeden wiersz.
TRIAL("O programie: wiersze pośrodku, nagłówek źródeł rozdzielnikiem") {
    Shown stage{std::make_shared<twa::ui::About>(), {100, 30}};

    const talcite::View seen = stage.seen();

    ought(centered(seen, line_of(seen, "Twilight Archivist"), U'T', U't'));
    ought(centered(seen, line_of(seen, "https://www.themoviedb.org"), U'h', U'g'));

    const std::string heading = read(seen, line_of(seen, "Metadata sources"));

    ought(heading.find("─ Metadata sources ─") != std::string::npos);
    ought(heading.find("──") < heading.find("Metadata"));
    ought(line_of(seen, "This product uses the TMDB API but is not endorsed or certified by TMDB.") > 0);
}

// Karta i plan z treścią na cały ekran nie zasłaniają wiersza menu ani wiersza klawiszy — na dużym
// ekranie. Na bardzo małym treść wygrywa z odstępem.
TRIAL("Duże okna zostawiają wiersz menu i wiersz klawiszy") {
    const stdfs::path root = nooked("twa-ksztalt-duze");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    for (const talcite::ui::Size size : {talcite::ui::Size{80, 24}, talcite::ui::Size{100, 30}}) {
        Shown card{std::make_shared<twa::ui::CardDialog>(item, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
                   size};

        const auto [top, bottom] = framed(card.seen());

        ought(top >= 1);
        ought(bottom >= 0 && bottom <= size.high - 2);
    }

    twa::shelf::Plan plan;

    plan.library = on;

    for (int one = 0; one < 60; ++one) {
        twa::shelf::Placement placement;

        placement.from = "film" + std::to_string(one) + ".mkv";
        placement.to = "Film " + std::to_string(one) + " (2000)";
        placement.steps = {twa::shelf::Moved{placement.from, placement.to / placement.from}};
        placement.standing = twa::shelf::Standing::certain;

        plan.placements.push_back(placement);
    }

    Shown many{std::make_shared<twa::ui::PlanDialog>(plan), {100, 30}};

    const auto [top, bottom] = framed(many.seen());

    ought(top >= 1);
    ought(bottom <= 28);

    // Mały ekran: odstępu nie ma, a treść dostaje wiersze.
    Shown small{std::make_shared<twa::ui::CardDialog>(item, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
                {80, 14}};

    ought(anywhere(small.seen(), "Title"));
}

// Okno planu jest tak wysokie jak plan: krótki plan to niskie okno bez paska, długi — okno do granicy
// ekranu z paskiem. Rozwinięcie kawałka okno podnosi.
TRIAL("Plan: okno tak wysokie jak plan, pasek tylko przy długim") {
    const stdfs::path root = nooked("twa-ksztalt-plan");

    twa::shelf::Plan plan;

    plan.library = twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    const auto placed = [](int one, int companions) {
        twa::shelf::Placement placement;

        placement.from = "film" + std::to_string(one);
        placement.to = "Film " + std::to_string(one) + " (2000)";
        placement.steps = {twa::shelf::Moved{placement.from, placement.to}};

        for (int more = 0; more < companions; ++more)
            placement.steps.push_back(twa::shelf::Moved{placement.to / ("a" + std::to_string(more) + ".srt"),
                                                        placement.to / ("b" + std::to_string(more) + ".srt")});

        placement.standing = twa::shelf::Standing::certain;

        return placement;
    };

    plan.placements = {placed(1, 12), placed(2, 0)};

    Shown stage{std::make_shared<twa::ui::PlanDialog>(plan), {100, 30}};

    talcite::View seen = stage.seen();

    const auto [top, bottom] = framed(seen);

    ought(bottom - top < 20);

    for (int y = 0; y < seen.size().high; ++y) ought(columns(seen, y, U'▲').empty());

    ought(pressed(stage, talcite::ui::Code::right));

    seen = stage.seen();

    const auto [higher, lower] = framed(seen);

    ought(lower - higher > bottom - top);

    for (int one = 3; one < 40; ++one) plan.placements.push_back(placed(one, 0));

    Shown long_plan{std::make_shared<twa::ui::PlanDialog>(plan), {100, 30}};

    const talcite::View full = long_plan.seen();

    bool bar = false;

    for (int y = 0; y < full.size().high; ++y) bar = bar || !columns(full, y, U'▲').empty();

    ought(bar);
}

// Historia też jest dużym oknem — zostawia wiersz menu i klawiszy. Pomoc ma pasek tylko wtedy, gdy
// wykaz się nie mieści: na bardzo wysokim ekranie mieści się cały.
TRIAL("Historia zostawia wiersz menu i klawiszy, pomoc ma pasek tylko przy długim wykazie") {
    std::vector<twa::shelf::Entry> entries;

    for (std::uint64_t one = 1; one <= 3; ++one) {
        twa::shelf::Entry entry;

        entry.number = one;
        entry.finished = true;
        entry.steps = {twa::shelf::Moved{"a" + std::to_string(one), "b" + std::to_string(one)}};
        entry.starts = {0};

        entries.push_back(entry);
    }

    Shown history{std::make_shared<twa::ui::HistoryDialog>(entries, nooked("twa-ksztalt-historia")), {100, 30}};

    const auto [top, bottom] = framed(history.seen());

    ought(top >= 1);
    ought(bottom >= 0 && bottom <= 28);

    const auto barred = [](int high) {
        Shown help{std::make_shared<twa::ui::Help>(), {100, high}};

        const talcite::View seen = help.seen();

        for (int y = 0; y < seen.size().high; ++y)
            if (!columns(seen, y, U'▲').empty()) return true;

        return false;
    };

    ought(barred(30));
    ought(!barred(400));
}

namespace {

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

}

// Przycisk „Add..." na stronie bibliotek jest tak szeroki jak jego napis, a nie jak strona.
TRIAL("Opcje: przycisk dodania biblioteki tak szeroki jak napis") {
    twa::Settings settings;

    const auto window = options(settings);

    window->show("libraries");

    Shown stage{window, {100, 30}};

    (void)stage.seen();

    std::vector<talcite::ui::Button*> buttons;

    gathered(*window, buttons);

    bool found = false;

    for (talcite::ui::Button* one : buttons)
        if (one->text() == "Add...") {
            found = true;

            ought(one->area().size.wide < 20);
        }

    ought(found);
}

// Karta na bardzo małym ekranie bierze cały pokój — odstęp od menu zabrałby jej jedyny wiersz treści.
// Na bardzo wysokim ekranie strona karty mieści się cała i nie ma paska.
TRIAL("Karta: mały ekran daje treść, wysoki — stronę bez paska") {
    const stdfs::path root = nooked("twa-ksztalt-karta");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown tiny{std::make_shared<twa::ui::CardDialog>(item, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
               {80, 11}};

    ought(anywhere(tiny.seen(), "Title"));

    Shown tall{std::make_shared<twa::ui::CardDialog>(item, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
               {100, 80}};

    const talcite::View seen = tall.seen();

    for (int y = 0; y < seen.size().high; ++y) ought(columns(seen, y, U'▲').empty());

    ought(anywhere(seen, "IDs (type=value)"));
}

// **Karta w działach** (U2): rozdzielniki Tożsamość, Opis, Ludzie i Identyfikatory, w tej kolejności;
// tytuł oryginalny stoi w tożsamości, reżyseria wśród ludzi.
TRIAL("Karta: cechy stoją w działach pod rozdzielnikami") {
    const stdfs::path root = nooked("twa-ksztalt-dzialy");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown card{std::make_shared<twa::ui::CardDialog>(item, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
               {100, 120}};

    const talcite::View seen = card.seen();

    const int identity = line_of(seen, "─ Identity ─");
    const int original = line_of(seen, "Original title");
    const int description = line_of(seen, "─ Description ─");
    const int people = line_of(seen, "─ People ─");
    const int tagline = line_of(seen, "Tagline");
    const int director = line_of(seen, "Directors");
    const int writer = line_of(seen, "Writers");
    const int cast = line_of(seen, "Cast (Name as Role)");
    const int ids = line_of(seen, "─ Identifiers ─");
    const int pairs = line_of(seen, "IDs (type=value)");

    ought(identity > 0);
    ought(identity < original && original < description && description < tagline);
    ought(tagline < people && people < director && people < writer && people < cast);
    ought(director < ids && writer < ids && cast < ids && ids < pairs);

    // Dział bez żadnej cechy rodzaju nie dostaje rozdzielnika: album nie ma ludzi.
    twa::shelf::Item album;

    album.card.identity.kind = twa::shelf::Kind::album;
    album.card.identity.title = "Album";
    album.path = root / "Album (1999)";
    album.nfo = album.path / "album.nfo";

    Shown other{std::make_shared<twa::ui::CardDialog>(album, on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
                {100, 120}};

    ought(line_of(other.seen(), "─ Description ─") > 0);
    ought(line_of(other.seen(), "─ People ─") < 0);
}

// **Zdanie nad stroną opcji** (U2) mówi, do czego sekcja służy, zamiast powtarzać jej nazwę.
TRIAL("Opcje: nad stroną stoi zdanie o sekcji") {
    twa::Settings settings;

    const auto window = options(settings);

    Shown stage{window, {100, 30}};

    ought(line_of(stage.seen(), "How the program looks and speaks") > 0);

    window->show("keys");

    ought(line_of(stage.seen(), "Keys to metadata services") > 0);
}

// **F1 w oknie** (U2) otwiera pomoc na rozdziale tego okna, nad nim; nieznany rozdział to początek.
TRIAL("F1: pomoc staje na rozdziale okna, z którego ją wołano") {
    twa::Settings settings;

    Shown stage{options(settings), {100, 30}};

    ought(pressed(stage, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(stage.modals->current()) != nullptr);

    const talcite::View seen = stage.seen();

    ought(line_of(seen, "Restore the default of the setting") > 0);
    ought(line_of(seen, "Function keys") < 0);

    twa::shelf::Plan plan;

    plan.library = twa::shelf::Library{nooked("twa-ksztalt-f1"), twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown planned{std::make_shared<twa::ui::PlanDialog>(plan), {100, 30}};

    ought(pressed(planned, talcite::ui::Code::f1));
    ought(line_of(planned.seen(), "Plan window") > 0);
    ought(line_of(planned.seen(), "Function keys") < 0);

    const stdfs::path root = nooked("twa-ksztalt-f1-karta");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.path = root / "Heat (1995)";
    item.nfo = item.path / "movie.nfo";

    Shown card{std::make_shared<twa::ui::CardDialog>(
                   item, twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                   twa::codecs::Xml{talcite::adapters::pugixml::codec()}),
               {100, 30}};

    ought(pressed(card, talcite::ui::Code::f1));
    ought(line_of(card.seen(), "Next field or button") > 0);
    ought(line_of(card.seen(), "Function keys") < 0);

    Shown chosen{std::make_shared<twa::ui::CandidatesDialog>(twa::shelf::Identity{}, std::vector<twa::shelf::Ranked>{},
                                                             twa::shelf::Search{}),
                 {100, 30}};

    ought(pressed(chosen, talcite::ui::Code::f1));
    ought(line_of(chosen.seen(), "Pick the candidate") > 0);
    ought(line_of(chosen.seen(), "Function keys") < 0);

    Shown whole{std::make_shared<twa::ui::Help>("nonsense"), {100, 30}};

    ought(line_of(whole.seen(), "Function keys") > 0);
}
