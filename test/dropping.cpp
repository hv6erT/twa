#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/order.hpp"
#include "twa/panels.hpp"
#include "twa/plandialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Wrzucanie z zewnątrz** (L8): plan dla rzeczy spoza biblioteki — na miejsce z układu albo tak,
// jak są — jego wykonanie plik po pliku (`Brought`), F6 z pustym katalogiem źródłowym, cofnięcie do
// kosza, dopasowanie bez pamięci biblioteki i droga przez F5 na ekranie.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool there(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// Biblioteka w katalogu prób, z `.twa`, i obok niej katalog „pobranych".
struct Ground {
    stdfs::path root;
    stdfs::path down;
    Library on;

    explicit Ground(std::string_view name)
        : root(nooked(std::string{name} + "-lib")), down(nooked(std::string{name} + "-dl")),
          on{root, Layout::jellyfin, Realm::film, true} {
        founded(on, twa::codecs::json()).await();
    }
};

const Placement& from(const Plan& plan, const stdfs::path& origin) {
    for (const Placement& one : plan.placements)
        if (one.from == origin) return one;

    throw std::runtime_error{"Nie ma pozycji " + talcite::fs::to_string(origin) + "."};
}

bool has(const std::vector<Step>& steps, const Step& wanted) {
    return std::find(steps.begin(), steps.end(), wanted) != steps.end();
}

std::size_t place_of(const std::vector<Step>& steps, const Step& wanted) {
    return static_cast<std::size_t>(std::find(steps.begin(), steps.end(), wanted) - steps.begin());
}

// Tak oddaje plan okno: zaznaczone jako pewne.
Plan ticked(Plan plan) {
    for (Placement& one : plan.placements)
        if (one.standing != Standing::clashing) one.standing = Standing::certain;

    plan.clashes.clear();

    return plan;
}

History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

Candidate heat() {
    Candidate made;

    made.source = "tmdb";
    made.id = "949";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Gorączka";
    made.card.identity.years.from = 1995;
    made.card.description.set(Trait::original, Value{std::string{"Heat"}});

    return made;
}

// Atrapa źródła: szuka zawsze tego samego kandydata.
class Answering : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{heat()}); }};
    }

    // Szczegóły dokładają zarys — po nim widać, że przed wykonaniem przyszły (`readied`).
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) {
            Card made = one.card;

            made.description.set(Trait::outline, Value{std::string{"Ze szczegółów."}});

            resolve(made);
        }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }
};

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

}

// Film o porządnej nazwie jest pewny i idzie na miejsce z układu: katalog powstaje, wideo i napisy
// przychodzą pod nowymi nazwami. Plan pamięta, dokąd wskazano i czy to F6.
TRIAL("Wrzucenie: film o porządnej nazwie idzie na miejsce z układu, z napisami") {
    const Ground ground{"twa-wrzut-uklad"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv");
    const stdfs::path subs = put(ground.down, "Heat (1995).pl.srt");

    const Plan plan = dropped(ground.on, {video}, ground.root, true, coded()).await();

    ought(plan.cause == Cause::drop);
    ought(plan.moving);
    ought(plan.into.empty());
    same(plan.placements.size(), std::size_t{1});

    const Placement& one = plan.placements.front();

    ought(one.standing == Standing::certain);
    same(one.from, video);
    same(one.to, pathed("Heat (1995)"));
    same(one.steps.front(), Step{Made{pathed("Heat (1995)")}});
    ought(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), true}));
    ought(has(one.steps, Brought{subs, pathed("Heat (1995)/Heat (1995).pl.srt"), true}));
    same(one.steps.size(), std::size_t{3});
}

// Katalog z jednym filmem idzie cały, ale plik po pliku: wideo i jego towarzyszące pod nazwą
// z układu, reszta pod swoją, podkatalog powstaje przed swoimi plikami.
TRIAL("Wrzucenie: katalog z jednym filmem przychodzi plik po pliku, podkatalog przed swoimi plikami") {
    const Ground ground{"twa-wrzut-katalog"};

    const stdfs::path folder = ground.down / "Alien (1979)";
    const stdfs::path video = put(folder, "Alien.1979.mkv");
    const stdfs::path subs = put(folder, "Alien.1979.srt");
    const stdfs::path inner = put(folder, "Subs/en.srt");
    const stdfs::path cover = put(folder, "cover.jpg");

    const Plan plan = dropped(ground.on, {folder}, ground.root, false, coded()).await();

    const Placement& one = from(plan, folder);

    ought(one.standing == Standing::certain);
    same(one.to, pathed("Alien (1979)"));
    same(one.steps.front(), Step{Made{pathed("Alien (1979)")}});
    ought(has(one.steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), false}));
    ought(has(one.steps, Brought{subs, pathed("Alien (1979)/Alien (1979).srt"), false}));
    ought(has(one.steps, Brought{cover, pathed("Alien (1979)/cover.jpg"), false}));

    const Step made_subs = Made{pathed("Alien (1979)/Subs")};
    const Step file_subs = Brought{inner, pathed("Alien (1979)/Subs/en.srt"), false};

    ought(has(one.steps, made_subs));
    ought(place_of(one.steps, made_subs) < place_of(one.steps, file_subs));
}

// Katalog z płytami w podkatalogach (L11d przy wrzucaniu, U6): części ` - partN` w katalogu filmu
// z układu, napisy płyty z nią, okładka na wierzchu na swoim miejscu, próbka w swoim podkatalogu,
// a płyta, z której wyjechało wszystko, nie zostawia pustego katalogu.
TRIAL("Wrzucenie: płyty CD1 i CD2 składają się w części filmu") {
    const Ground ground{"twa-wrzut-plyty"};

    const stdfs::path folder = ground.down / "Heat (1995)";
    const stdfs::path first = put(folder, "CD1/heat-a.avi");
    const stdfs::path subs = put(folder, "CD1/heat-a.srt");
    const stdfs::path second = put(folder, "CD2/heat-b.avi");
    const stdfs::path sample = put(folder, "CD2/proba.txt");
    const stdfs::path cover = put(folder, "folder.jpg");

    const Plan plan = dropped(ground.on, {folder}, ground.root, false, coded()).await();

    const Placement& one = from(plan, folder);

    ought(one.standing == Standing::certain);
    same(one.to, pathed("Heat (1995)"));
    same(one.steps.front(), Step{Made{pathed("Heat (1995)")}});
    ought(has(one.steps, Brought{first, pathed("Heat (1995)/Heat (1995) - part1.avi"), false}));
    ought(has(one.steps, Brought{subs, pathed("Heat (1995)/Heat (1995) - part1.srt"), false}));
    ought(has(one.steps, Brought{second, pathed("Heat (1995)/Heat (1995) - part2.avi"), false}));
    ought(has(one.steps, Brought{cover, pathed("Heat (1995)/folder.jpg"), false}));
    ought(has(one.steps, Made{pathed("Heat (1995)/CD2")}));
    ought(has(one.steps, Brought{sample, pathed("Heat (1995)/CD2/proba.txt"), false}));
    ought(!has(one.steps, Made{pathed("Heat (1995)/CD1")}));
    ought(place_of(one.steps, Made{pathed("Heat (1995)/CD2")}) <
          place_of(one.steps, Brought{sample, pathed("Heat (1995)/CD2/proba.txt"), false}));
}

// Do potwierdzenia i nieznane lądują tak, jak są, w katalogu, który wskazano — film z napisami spod
// swojego katalogu. Wskazany obok filmu plik napisów nie jest osobną pozycją, bo jedzie z filmem.
TRIAL("Wrzucenie: do potwierdzenia i nieznane lądują tak, jak są, napisy jadą z filmem") {
    const Ground ground{"twa-wrzut-jak-sa"};

    std::error_code why;

    stdfs::create_directories(ground.root / "Nowe", why);

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");
    const stdfs::path subs = put(ground.down, "heat.1995.1080p.srt");
    const stdfs::path notes = put(ground.down, "notes.txt");
    const stdfs::path odd = ground.down / "Dziwny.mkv";

    put(odd, "w.txt");
    put(ground.down, "notes.md");
    put(ground.down, "Dziwny.srt");

    const Plan plan = dropped(ground.on, {video, subs, notes, odd}, ground.root / "Nowe", false, coded()).await();

    same(plan.into, pathed("Nowe"));
    same(plan.placements.size(), std::size_t{3});

    // Katalog nazwany jak film i zwykły plik nie biorą ze sobą imienników — to nie są filmy.
    same(from(plan, odd).steps,
         (std::vector<Step>{Made{pathed("Nowe/Dziwny.mkv")}, Brought{odd / "w.txt", pathed("Nowe/Dziwny.mkv/w.txt"), false}}));

    const Placement& film = from(plan, video);

    ought(film.standing == Standing::doubtful);
    ought(film.recognition.has_value());
    same(film.to, pathed("Nowe/heat.1995.1080p.mkv"));
    same(film.steps, (std::vector<Step>{Brought{video, pathed("Nowe/heat.1995.1080p.mkv"), false},
                                        Brought{subs, pathed("Nowe/heat.1995.1080p.srt"), false}}));

    const Placement& other = from(plan, notes);

    ought(other.standing == Standing::unknown);
    same(other.steps, (std::vector<Step>{Brought{notes, pathed("Nowe/notes.txt"), false}}));

    // Katalog z dwoma filmami nie jest filmem — to worek; leci tak, jak jest, bez rozpoznania.
    const stdfs::path bag = ground.down / "Kolekcja (2001)";

    put(bag, "a.mkv");
    put(bag, "b.mkv");

    const Plan bagged = dropped(ground.on, {bag}, ground.root, false, coded()).await();

    ought(bagged.placements.front().standing == Standing::unknown);
    ought(!bagged.placements.front().recognition.has_value());
    same(bagged.placements.front().to, pathed("Kolekcja (2001)"));

    // Wskazane oba imienniki zwykłego pliku to dwie pozycje — żaden nie jedzie z drugim.
    const stdfs::path note = put(ground.down, "list.txt");
    const stdfs::path twin = put(ground.down, "list.md");

    same(dropped(ground.on, {note, twin}, ground.root, false, coded()).await().placements.size(), std::size_t{2});

    // Katalog serialu bez roku, którego biblioteka nie ma, to serial do potwierdzenia (L9a): leci tak,
    // jak jest, ale z rozpoznaniem i swoimi odcinkami.
    const stdfs::path episode = put(ground.down, "Serial/Serial.S01E01.mkv").parent_path();

    const Plan series = dropped(ground.on, {episode}, ground.root, false, coded()).await();

    same(series.placements.front().standing, Standing::doubtful);
    same(series.placements.front().recognition->identity.kind, Kind::series);
    same(series.placements.front().parts.size(), std::size_t{1});
    same(series.placements.front().to, pathed("Serial"));
}

// Kolizja: cel z układu już stoi albo dwie rzeczy celują w to samo miejsce — obie pozycje stają
// w kolizji i każda ma swój wpis.
TRIAL("Wrzucenie: zajęty cel i dwa takie same cele to kolizje") {
    const Ground ground{"twa-wrzut-kolizja"};

    std::error_code why;

    stdfs::create_directories(ground.root / "Heat (1995)", why);

    const stdfs::path video = put(ground.down, "Heat (1995).mkv");
    const stdfs::path one = put(ground.down, "a/x.txt");
    const stdfs::path two = put(ground.down, "b/x.txt");

    const Plan plan = dropped(ground.on, {video, one, two}, ground.root, false, coded()).await();

    ought(from(plan, video).standing == Standing::clashing);
    ought(from(plan, one).standing == Standing::clashing);
    ought(from(plan, two).standing == Standing::clashing);
    same(plan.clashes.size(), std::size_t{3});

    // Pozycja z kilkoma zajętymi celami to jedna kolizja, nie kilka.
    put(ground.root, "Stary/a.txt");

    const stdfs::path old = put(ground.down, "Stary/a.txt").parent_path();

    const Plan twice = dropped(ground.on, {old}, ground.root, false, coded()).await();

    ought(twice.placements.front().standing == Standing::clashing);
    same(twice.clashes.size(), std::size_t{1});

    const Plan clear = dropped(ground.on, {one}, ground.root, false, coded()).await();

    ought(clear.placements.front().standing == Standing::unknown);
    ought(clear.clashes.empty());
}

// Wybór kandydata układa pozycję wrzucaną według niego, z NFO; „żaden z nich" zostawia ją tak, jak
// jest — do potwierdzenia.
TRIAL("Wrzucenie: kandydat układa pozycję, żaden z nich zostawia ją tak, jak jest") {
    const Ground ground{"twa-wrzut-wybor"};

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).await();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan picked = chosen(plan, 0, 0).await();

    const Placement& one = picked.placements.front();

    ought(one.standing == Standing::certain);
    same(one.to, pathed("Heat (1995)"));
    ought(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    ought(std::holds_alternative<Wrote>(one.steps.back()));

    const Plan none = chosen(plan, 0, std::nullopt).await();

    ought(none.placements.front().standing == Standing::doubtful);
    same(none.placements.front().steps,
         (std::vector<Step>{Brought{video, pathed("heat.1995.1080p.mkv"), false}}));

    // Kandydat dla rzeczy, która nie jest filmem, nie ma czego układać: zostaje tak, jak jest.
    const stdfs::path notes = put(ground.down, "notes.txt");

    Plan other = dropped(ground.on, {notes}, ground.root, false, coded()).await();

    other.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan kept = chosen(other, 0, 0).await();

    ought(kept.placements.front().standing == Standing::unknown);
    same(kept.placements.front().steps, (std::vector<Step>{Brought{notes, pathed("notes.txt"), false}}));
}

// F6: pliki przenoszą się po jednym, wpis ma je jako `Brought` z `moved` — także przeczytany na nowo
// z dysku — a pusty katalog źródłowy znika. F5 źródło zostawia.
TRIAL("Wrzucenie: F6 przenosi i usuwa pusty katalog źródłowy, F5 zostawia źródło") {
    const Ground ground{"twa-wrzut-f6"};

    const stdfs::path folder = ground.down / "Alien (1979)";
    const stdfs::path video = put(folder, "Alien.1979.mkv", "wideo");

    put(folder, "Subs/en.srt", "napisy");

    const Plan plan = ticked(dropped(ground.on, {folder}, ground.root, true, coded()).await());

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).await();

    ought(entry.has_value());
    ought(entry->cause == Cause::drop);
    ought(entry->missed.empty());
    ought(has(entry->steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), true}));
    same(inside(ground.root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"wideo"});
    same(inside(ground.root / "Alien (1979)" / "Subs" / "en.srt"), std::string{"napisy"});
    ought(!there(folder));

    const std::vector<Entry> read = chronicle(ground.root).entries().await();

    ought(has(read.back().steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), true}));

    const stdfs::path kept = put(ground.down, "Heat (1995).mkv", "kopia");

    const Plan copy = ticked(dropped(ground.on, {kept}, ground.root, false, coded()).await());

    ought(carried(chronicle(ground.root), copy, {}, coded()).await().has_value());
    same(inside(kept), std::string{"kopia"});

    // F5 pustego katalogu: w bibliotece powstaje, a źródło zostaje — sprzątanie jest tylko po F6.
    std::error_code why;

    stdfs::create_directories(ground.down / "Pusty", why);

    const Plan empty = ticked(dropped(ground.on, {ground.down / "Pusty"}, ground.root, false, coded()).await());

    ought(carried(chronicle(ground.root), empty, {}, coded()).await().has_value());
    ought(there(ground.down / "Pusty"));
    ought(stdfs::is_directory(ground.root / "Pusty"));
    same(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"kopia"});
}

// Cel, który stanął między planem a wykonaniem, jest pominięty, a źródło — także przy F6 — zostaje
// nietknięte. Katalog źródłowy, w którym coś zostało, nie znika.
TRIAL("Wrzucenie: zajęty w chwili wykonania cel to pominięte, źródło zostaje") {
    const Ground ground{"twa-wrzut-wyscig"};

    const stdfs::path video = put(ground.down, "notes.txt", "moje");

    const Plan plan = ticked(dropped(ground.on, {video}, ground.root, true, coded()).await());

    put(ground.root, "notes.txt", "cudze");

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).await();

    ought(entry.has_value());
    ought(entry->steps.empty());
    same(entry->missed, (std::vector<Missed>{Missed{pathed("notes.txt"), Amiss::taken}}));
    same(inside(video), std::string{"moje"});
    same(inside(ground.root / "notes.txt"), std::string{"cudze"});
}

// Cofnięcie wrzucenia to kosz: każdy przyniesiony plik i założony katalog, od końca, a źródło po F5
// zostaje, gdzie było. Wiersze cofnięcia mówią, co znika.
TRIAL("Wrzucenie: cofnięcie wkłada przyniesione do kosza, źródło po F5 zostaje") {
    const Ground ground{"twa-wrzut-cofniecie"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");
    const stdfs::path subs = put(ground.down, "Heat (1995).srt", "napisy");

    const Plan plan = ticked(dropped(ground.on, {video}, ground.root, false, coded()).await());

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).await();

    ought(entry.has_value());

    const Plan back = reversed(chronicle(ground.root), *entry).await();

    same(back.placements.size(), std::size_t{1});

    const Placement& one = back.placements.front();

    ought(one.standing == Standing::certain);
    same(one.from, pathed("Heat (1995)"));
    ought(has(one.steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));
    ought(has(one.steps, Trashed{pathed("Heat (1995)/Heat (1995).srt")}));
    same(one.steps.back(), Step{Trashed{pathed("Heat (1995)")}});

    const std::optional<Entry> undone = carried(chronicle(ground.root), back, {}, coded()).await();

    ought(undone.has_value());
    ought(undone->missed.empty());
    ought(!there(ground.root / "Heat (1995)"));
    same(inside(video), std::string{"wideo"});
    same(inside(subs), std::string{"napisy"});
}

// Dopasowanie wrzucenia nie czyta i nie pisze pamięci biblioteki: jej pozycje leżą w bibliotece,
// a plan wrzucenia zdjąłby wpisy wszystkich, których w nim nie ma.
TRIAL("Wrzucenie: dopasowanie nie dotyka pamięci wyborów biblioteki") {
    const Ground ground{"twa-wrzut-pamiec"};

    const std::string memory = R"({"version": 1, "entries": {"Inny (2000).mkv": {"size": 1, "written": 1, "asked": 1, "candidates": []}}})";

    put(ground.root, ".twa/matches.json", memory);

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");

    Search search;

    search.sources.push_back(talcite::Seam<Source>{std::make_shared<Answering>()});
    search.tongue = Tongue{"pl-PL", "en-US"};

    const Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).await();
    const Plan got = matched(plan, search, twa::codecs::json()).await();

    same(got.placements.front().candidates.size(), std::size_t{1});
    same(inside(ground.root / ".twa" / "matches.json"), memory);
}

// Wpis wrzucenia w oknie historii: przyniesione pliki wierszami, pod nazwą, z której przyszły.
TRIAL("Wrzucenie: okno historii pokazuje przyniesione pliki") {
    Entry one;

    one.number = 3;
    one.cause = Cause::drop;
    one.finished = true;
    one.steps = {Made{pathed("Heat (1995)")},
                 Brought{pathed("/dl/heat.1995.mkv"), pathed("Heat (1995)/Heat (1995).mkv"), true}};
    one.starts = {0};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 30}});

    modals->open(std::make_shared<twa::ui::HistoryDialog>(std::vector<Entry>{one}, pathed("/filmy")));

    (void)top.render({{0, 0}, {100, 30}});

    ought(pressed(top, talcite::ui::Code::tab));
    ought(pressed(top, talcite::ui::Code::right));

    const talcite::View seen = top.render({{0, 0}, {100, 30}});

    ought(anywhere(seen, "Drop in, items: 1"));

    bool folder = false;

    for (int y = 0; y < seen.size().high; ++y)
        folder = folder || (read(seen, y).find(native("Heat (1995)/")) != std::string::npos &&
                            read(seen, y).find(".mkv") == std::string::npos);

    ought(folder);
    ought(anywhere(seen, "heat.1995.mkv"));
    ought(anywhere(seen, native("Heat (1995)/Heat (1995).mkv")));
}

// **F5 do biblioteki** otwiera wrzucenie zamiast zwykłego kopiowania; „Drop in" kopiuje na miejsce
// z układu, komunikat mówi wynik, a panel źródła czyta się na nowo bez zaznaczeń.
TRIAL("Wrzucenie: F5 do biblioteki otwiera plan, Drop in kładzie film na miejscu") {
    twa::Settings settings;

    // Pewne same (L10) są tylko dla Alt+U — wrzucenie pokazuje plan i przy nich.
    settings.set("shelf", "tidy", std::string{"certain"});

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-ekran"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    ought(turned(loop, *one.left(), ground.down));
    ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::insert));
    same(one.left()->marked().size(), std::size_t{1});
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "Drop into:"));
    ought(anywhere(plan, "In place (1)"));
    ought(anywhere(plan, "[x] Heat (1995).mkv"));
    ought(button(*one.modals()->current(), "Plain copy") != nullptr);

    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 items."));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "═ Drop into:"));
    ought(button(*one.modals()->current(), "Undo entry") != nullptr);
    same(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    same(inside(video), std::string{"wideo"});
    ought(awaited(loop, [&one] { return one.left()->marked().empty(); }));

    one.modals()->close();
    settled(loop);
}

// Ustawienie „zwykłe kopiowanie" i przycisk o tej nazwie w oknie wrzucenia prowadzą do dawnej
// kolejki: plik ląduje pod swoją nazwą tam, gdzie wskazano.
TRIAL("Wrzucenie: ustawienie copy i przycisk Plain copy kopiują po staremu") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zwykle"};

    put(ground.down, "Heat (1995).mkv", "wideo");

    {
        twa::Settings settings;

        settings.set("shelf", "drop", std::string{"copy"});

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), ground.root);

        ought(turned(loop, *one.left(), ground.down));
        ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

        (void)one.render({{0, 0}, {100, 30}});

        ought(pressed(one, talcite::ui::Code::down));
        ought(pressed(one, talcite::ui::Code::f5));
        ought(pressed(one, talcite::ui::Code::enter));
        ought(awaited(loop, [&ground] { return there(ground.root / "Heat (1995).mkv"); }));
        ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    std::error_code why;

    stdfs::remove(ground.root / "Heat (1995).mkv", why);

    // Cel, który nie jest katalogiem (nowa nazwa w bibliotece), źródło z tej samej biblioteki i cel
    // w bibliotece książek — za każdym razem zwykła kolejka.
    {
        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), ground.root);

        ought(turned(loop, *one.left(), ground.down));
        ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

        (void)one.render({{0, 0}, {100, 30}});

        ought(pressed(one, talcite::ui::Code::down));
        ought(pressed(one, talcite::ui::Code::f5));
        typed(one, "/Inna nazwa.mkv");
        ought(pressed(one, talcite::ui::Code::enter));
        ought(awaited(loop, [&ground] { return there(ground.root / "Inna nazwa.mkv"); }));
        ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    {
        put(ground.root, "Sub/.keep");

        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.root);
        one.visit(one.right(), ground.root / "Sub");

        ought(turned(loop, *one.left(), ground.root));
        ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root / "Sub"; }));

        (void)one.render({{0, 0}, {100, 30}});

        twa::ui::Filter only;

        only.pattern = "Inna nazwa.mkv";
        one.left()->mark(only, true);

        ought(pressed(one, talcite::ui::Code::f5));
        ought(pressed(one, talcite::ui::Code::enter));
        ought(awaited(loop, [&ground] { return there(ground.root / "Sub" / "Inna nazwa.mkv"); }));
        ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    {
        const stdfs::path books = nooked("twa-wrzut-ksiazki");

        founded(Library{books, Layout::neutral, Realm::book, true}, twa::codecs::json()).await();

        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), books);

        ought(turned(loop, *one.left(), ground.down));
        ought(awaited(loop, [&one, &books] { return one.right()->where() == books; }));

        (void)one.render({{0, 0}, {100, 30}});

        ought(pressed(one, talcite::ui::Code::down));
        ought(pressed(one, talcite::ui::Code::f5));
        ought(pressed(one, talcite::ui::Code::enter));
        ought(awaited(loop, [&books] { return there(books / "Heat (1995).mkv"); }));
        ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    twa::Settings settings;

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    ought(turned(loop, *one.left(), ground.down));
    ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, U'l'));
    ought(awaited(loop, [&ground] { return there(ground.root / "Heat (1995).mkv"); }));
    ought(!there(ground.root / "Heat (1995)"));

    settled(loop);
}

// **Okno wrzucenia**: swoje nagłówki, zaznaczone wszystko poza kolizjami (nieznane i do potwierdzenia
// też lądują), wiersze „skąd → dokąd" z katalogiem źródłowym po lewej, wiersz stanu z rozpoznaniem,
// pole plakatów przy kandydacie z plakatem i Enter na kandydatów.
TRIAL("Wrzucenie: okno ma swoje sekcje, zaznacza wszystko poza kolizjami, Enter daje kandydatów") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-okno"};

    std::error_code why;

    stdfs::create_directories(ground.root / "Zajety", why);

    const stdfs::path folder = ground.down / "Alien (1979)";

    put(folder, "Alien.1979.mkv");
    put(folder, "Subs/en.srt");

    const stdfs::path doubtful = put(ground.down, "heat.1995.1080p.mkv");
    const stdfs::path notes = put(ground.down, "notes.txt");
    const stdfs::path taken = put(ground.down, "Zajety/a.txt").parent_path();

    Plan plan = dropped(ground.on, {folder, doubtful, notes, taken}, ground.root, false, coded()).await();

    for (Placement& one : plan.placements) {
        // Plakat z `incoming` i nowe NFO przybywają — wierszem z samą prawą stroną.
        if (one.from == folder) {
            one.steps.push_back(Moved{pathed(".twa/incoming/abc.jpg"), pathed("Alien (1979)/poster.jpg")});
            one.steps.push_back(Wrote{pathed("Alien (1979)/Alien (1979).nfo"), true});
        }

        if (one.from == doubtful) {
            Candidate poster = heat();

            poster.poster = "https://obrazy/heat.jpg";
            one.candidates = {Ranked{poster, 0.5}};
        }
    }

    Search search;

    search.sources.push_back(talcite::Seam<Source>{std::make_shared<Answering>()});
    search.tongue = Tongue{"pl-PL", "en-US"};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 40}});

    const auto window = std::make_shared<twa::ui::PlanDialog>(
        plan, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()});

    modals->open(window);

    const talcite::View seen = top.render({{0, 0}, {100, 40}});

    ought(anywhere(seen, "In the library"));
    ought(anywhere(seen, "In place (1)"));
    ought(anywhere(seen, "To confirm (1) — they land as they are until you pick a candidate (Enter)"));
    ought(anywhere(seen, "Unknown (1) — they land as they are"));
    ought(anywhere(seen, "Clashes (1) — something already stands there"));
    ought(anywhere(seen, native("[x] Alien (1979)/")));
    ought(anywhere(seen, "[x] heat.1995.1080p.mkv"));
    ought(anywhere(seen, "[x] notes.txt"));
    ought(anywhere(seen, "[x] notes.txt"));
    ought(!anywhere(seen, native("[ ] Zajety/")) && !anywhere(seen, native("[x] Zajety/")));
    ought(anywhere(seen, "Drop in 3"));
    ought(anywhere(seen, "Posters for the ticked"));
    ought(anywhere(seen, "Alien (1979) · recognized from the file name, certainty high · new NFO: Alien (1979).nfo"));

    // Katalog: po lewej katalog źródłowy, po prawej katalog z układu, pliki pod nimi.
    ought(pressed(top, talcite::ui::Code::right));

    const talcite::View open = top.render({{0, 0}, {100, 40}});

    int both = 0;

    for (int y = 0; y < open.size().high; ++y) {
        const std::string row = read(open, y);

        if (row.find(native("Alien (1979)/ ")) != std::string::npos &&
            row.find(native("│ Alien (1979)/ ")) != std::string::npos)
            ++both;
    }

    same(both, 1);

    // Podkatalog nie ma własnego wiersza — wynika z plików; plakat i NFO przybywają.
    for (int y = 0; y < open.size().high; ++y) ought(read(open, y).find(native("Subs/ ")) == std::string::npos);

    ought(anywhere(open, native("Alien (1979)/Subs/en.srt")));
    ought(anywhere(open, native("│ Alien (1979)/poster.jpg")));
    ought(anywhere(open, native("│ Alien (1979)/Alien (1979).nfo")));
    ought(anywhere(open, native("Alien (1979)/Alien.1979.mkv")));
    ought(anywhere(open, native("Alien (1979)/Alien (1979).mkv")));

    ought(pressed(top, talcite::ui::Code::down));
    ought(anywhere(top.render({{0, 0}, {100, 40}}), "heat (1995) · recognized from the file name, certainty medium"));
    ought(pressed(top, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(modals->current()) != nullptr);
    ought(button(*modals->current(), "Poster") != nullptr);

    settled(loop);
}

// Wrzucenie ze źródłami: niepewna pozycja idzie do dopasowania, Enter w oknie daje jej kandydatów,
// a wybrany kandydat układa ją z NFO, w którym są już szczegóły ze źródła — przed wykonaniem.
TRIAL("Wrzucenie: ze źródłem Enter daje kandydatów, a NFO ma szczegóły") {
    twa::Settings settings;

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zrodlo"};

    put(ground.down, "heat.1995.1080p.mkv", "wideo");

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{std::make_shared<Answering>()}}};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    ought(turned(loop, *one.left(), ground.down));
    ought(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::CandidatesDialog>(loop, one));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] {
        return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "In place (1)");
    }));

    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    ought(inside(ground.root / "Heat (1995)" / "Heat (1995).nfo").find("Ze szczegółów.") != std::string::npos);

    one.modals()->close();
    settled(loop);
}

// Dwa wrzucane filmy, których cele różnią się tylko wielkością liter, to jedna kolizja — jak przy
// porządkowaniu. Katalog ze znacznikiem dla Jellyfina przychodzi pod nazwą z układu ze znacznikiem,
// a film luzem niesie swój w nazwie pliku.
TRIAL("Wrzucenie: cele różne tylko wielkością liter kolidują, a znaczniki zostają") {
    const Ground ground{"twa-wrzut-unicode"};

    const stdfs::path upper = put(ground.down, "Heat (1995).mkv");
    const stdfs::path lower = put(ground.down, "inne/heat (1995).mkv");

    const Plan both = dropped(ground.on, {upper, lower}, ground.root, false, coded()).await();

    ought(from(both, upper).standing == Standing::clashing);
    ought(from(both, lower).standing == Standing::clashing);

    const stdfs::path folder = ground.down / "Alien (1979) [imdbid=tt0078748]";
    const stdfs::path video = put(folder, "Alien.1979.mkv");
    const stdfs::path loose = put(ground.down, "Rocky (1976) {tmdb-1366}.mkv");

    const Plan marked = dropped(ground.on, {folder, loose}, ground.root, false, coded()).await();

    same(from(marked, folder).to, pathed("Alien (1979) [imdbid=tt0078748]"));
    ought(has(from(marked, folder).steps,
              Brought{video, pathed("Alien (1979) [imdbid=tt0078748]/Alien (1979).mkv"), false}));
    same(from(marked, loose).to, pathed("Rocky (1976)"));
    ought(has(from(marked, loose).steps, Brought{loose, pathed("Rocky (1976)/Rocky (1976) {tmdb-1366}.mkv"), false}));
}

// **F5 do biblioteki muzyki** (L12d) też otwiera wrzucenie: album idzie na miejsce z układu z utworami
// pod nazwami z układu. Panel nie ma szwu znaczników, więc album i utwory mówią nazwami.
TRIAL("Wrzucenie: F5 do biblioteki muzyki kładzie album na miejscu z nazwami utworów") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wrzut-muzyka-lib");
    const stdfs::path down = nooked("twa-wrzut-muzyka-dl");

    founded(Library{root, Layout::jellyfin, Realm::music, true}, twa::codecs::json()).await();

    put(down, "Album (1999)/1 - Song.flac", "dzwiek");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), down);
    one.visit(one.right(), root);

    ought(turned(loop, *one.left(), down));
    ought(awaited(loop, [&one, &root] { return one.right()->where() == root; }));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "In place (1)"));

    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 items."));
    same(inside(root / "Album (1999)" / "01 - Song.flac"), std::string{"dzwiek"});

    one.modals()->close();
    settled(loop);
}
