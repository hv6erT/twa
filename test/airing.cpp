#include "twa/plan.hpp"

#include <algorithm>
#include <regex>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/plandialog.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Seriale z dysku** (L9a): rozpoznanie odcinków luzem, paczek sezonów i plików z kilkoma
// odcinkami; plan, który składa serial z kilku miejsc w jedną pozycję i układa go w katalogi
// sezonów; kolizje pojedynczych odcinków; wykonanie z cofnięciem; wrzucenie serialu z zewnątrz.
// Plan biegnie na puli i nie wraca na pętlę, więc próby czekają na obietnice wprost (`await`).

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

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

bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(root / pathed(relative), why));
}

Library film(const stdfs::path& root, Layout layout = Layout::jellyfin) { return Library{root, layout, Realm::film}; }

Plan plan(const Library& on) { return planned(on, coded()).await(); }

History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

Identity guess(const stdfs::path& path, const Library& on) {
    const std::optional<Identity> made = guessed(path, on);

    ought(made.has_value());

    return made.value_or(Identity{});
}

std::string told(const std::vector<Step>& steps, const stdfs::path& outside = {}) {
    std::string made;

    const auto side = [&outside](const stdfs::path& one) {
        return outside.empty() || !one.is_absolute() ? slashed(one) : "@/" + slashed(one.lexically_relative(outside));
    };

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trashed " + slashed(trashed->from);
        else if (const auto* brought = std::get_if<Brought>(&one)) made += side(brought->origin) + " => " + slashed(brought->at);
        else if (const auto* wrote = std::get_if<Wrote>(&one)) made += (wrote->fresh ? "nfo " : "nfo+ ") + slashed(wrote->at);
        else made += "?";
    }

    return made;
}

const Placement* at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return &one;

    return nullptr;
}

std::string froms(const Plan& from) {
    std::string made;

    for (const Placement& one : from.placements) made += (made.empty() ? "" : " | ") + slashed(one.from);

    return made;
}

// Spis drzewa bez `.twa`: ścieżka, czy katalog, i treść pliku.
using Survey = std::map<std::string, std::tuple<bool, std::string>>;

Survey surveyed(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (auto at = stdfs::recursive_directory_iterator{root, why}; at != stdfs::recursive_directory_iterator{};
         at.increment(why)) {
        const stdfs::path relative = at->path().lexically_relative(root);

        if (*relative.begin() == ".twa") {
            at.disable_recursion_pending();

            continue;
        }

        const bool folder = at->is_directory(why);

        made[slashed(relative)] = {folder, folder ? std::string{} : inside(at->path())};
    }

    return made;
}

// Tak oddaje plan okno: zaznaczone jako pewne.
Plan ticked(Plan plan) {
    for (Placement& one : plan.placements)
        if (one.standing != Standing::clashing && one.standing != Standing::tidy) one.standing = Standing::certain;

    plan.clashes.clear();

    return plan;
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

class Counted : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "atrapa"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        calls.fetch_add(1);

        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    std::atomic<int> calls{0};
};

// Atrapa źródła seriali: kandydaci na każdy serial, szczegóły z zakresem lat i językiem oryginału,
// odcinki sezonów z tytułem w języku i oryginalnym. Liczy pytania; `failing` każe szczegółom
// odmówić.
class Showing : public Source {
public:
    explicit Showing(std::vector<Candidate> found, std::string id = "tvmaze") : found_(std::move(found)), id_(std::move(id)) {}

    [[nodiscard]] std::string_view name() const override { return "TVmaze"; }

    [[nodiscard]] std::string_view id() const override { return id_; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::series; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        sought.fetch_add(1);

        return talcite::Promise<std::vector<Candidate>>{[found = found_](auto resolve, auto) { resolve(found); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        detailed.fetch_add(1);

        const bool refusing = failing;
        const bool running = ongoing;

        return talcite::Promise<Card>{[one, refusing, running](auto resolve, auto reject) {
            if (refusing) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa milczy."}));

                return;
            }

            Card made = one.card;

            made.identity.years = Years{2008, running ? std::nullopt : std::optional<int>{2013}};
            made.description.set(Trait::language, std::string{"en"});

            resolve(made);
        }};
    }

    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate show, int season, Tongue tongue) override {
        aired.fetch_add(1);

        if (stopping) stopping->halted.store(true);

        const bool knew = show.card.description.has(Trait::language);

        return talcite::Promise<std::vector<Card>>{[season, tongue, knew](auto resolve, auto) {
            std::vector<Card> made;

            // Trzeci odcinek każdego sezonu źródło zna, ale bez tytułu.
            for (int number = 1; number <= 3; ++number) {
                Card one;

                one.identity.kind = Kind::episode;
                one.identity.number = number;

                if (number == 3) {
                    made.push_back(std::move(one));

                    continue;
                }

                one.identity.title = "Odcinek " + std::to_string(season) + "-" + std::to_string(number) + " (" + tongue.language + ")";

                if (knew) one.description.set(Trait::original, "Episode " + std::to_string(season) + "x" + std::to_string(number));

                made.push_back(std::move(one));
            }

            resolve(made);
        }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    std::atomic<int> sought{0};
    std::atomic<int> detailed{0};
    std::atomic<int> aired{0};
    bool failing = false;
    bool ongoing = false;
    std::shared_ptr<Tally> stopping;

private:
    std::vector<Candidate> found_;
    std::string id_;
};

Candidate show_candidate(std::string id, std::string title, int year) {
    Candidate made;

    made.source = "tvmaze";
    made.id = std::move(id);
    made.card.identity.kind = Kind::series;
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

Search shown(const std::shared_ptr<Showing>& source) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{source});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

struct Shown : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    explicit Shown(Plan plan, std::optional<Search> search = std::nullopt)
        : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan), std::move(search))) {
        children().add(modals);
        (void)render({{0, 0}, {120, 30}});
        modals->open(window);
        (void)render({{0, 0}, {120, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {120, 30}}); }
};

}

// --- Rozpoznanie ----------------------------------------------------------------------------------

// Odcinek luzem w korzeniu niesie serial z nazwy przed kodem — z rokiem, gdy nazwa go ma — a tytuł
// z nazwy z bałaganu traci ogon wydania. Nazwa porządna zostaje, jak jest: „Into the Web" to tytuł.
// Sam kod bez nazwy przed nim serialu nie daje — to dalej film; `S1m0ne` też.
TRIAL("Seriale: odcinek luzem niesie serial z nazwy przed kodem, a tytuł traci ogon wydania") {
    const stdfs::path root = nooked("twa-seriale-luzem");
    const Library on = film(root);

    const Identity pilot = guess(put(root, "Breaking.Bad.S01E01.Pilot.720p.HDTV.x264-GRP.mkv"), on);

    same(pilot.kind, Kind::episode);
    same(pilot.title, std::string{"Pilot"});
    same(pilot.number, std::optional<int>{1});
    ought(!pilot.through.has_value());
    same(pilot.parent->kind, Kind::season);
    same(pilot.parent->number, std::optional<int>{1});
    same(pilot.parent->parent->kind, Kind::series);
    same(pilot.parent->parent->title, std::string{"Breaking Bad"});
    ought(!pilot.parent->parent->years.from.has_value());

    const Identity who = guess(put(root, "Doctor.Who.2005.S02E03.720p.WEB-DL.mkv"), on);

    same(who.parent->parent->title, std::string{"Doctor Who"});
    same(who.parent->parent->years.from, std::optional<int>{2005});
    same(who.parent->number, std::optional<int>{2});
    same(who.title, std::string{});

    same(guess(put(root, "Show S01E08 - Into the Web.mkv"), on).title, std::string{"Into the Web"});
    same(guess(put(root, "Show.S01E03.Title.-.720p.mkv"), on).title, std::string{"Title"});

    const Identity dashed = guess(put(root, "Show.S01E05-.mkv"), on);

    same(dashed.number, std::optional<int>{5});
    ought(!dashed.through.has_value());
    same(guess(put(root, "show.s01e09.the_end.mkv"), on).title, std::string{"the end"});

    const Identity bare = guess(put(root, "S01E01.mkv"), on);

    same(bare.kind, Kind::movie);

    const Identity simone = guess(put(root, "S1m0ne (2002).mkv"), on);

    same(simone.kind, Kind::movie);
    same(simone.title, std::string{"S1m0ne"});

    put(root, "The.S.Word.2010/the.s.word.mkv");
    put(root, "Bugs3 (2005)/bugs3.mkv");

    same(guess(root / "The.S.Word.2010", on).kind, Kind::movie);
    same(guess(root / "Bugs3 (2005)", on).kind, Kind::movie);
}

// Plik z kilkoma odcinkami (`S01E01E02`, `S01E01-E02`, `S01E01-02`) ma ostatni w `through`; zakres
// malejący albo cztery cyfry po myślniku zakresem nie są. Nazwa z układu niesie zakres, a tożsamość
// pilnuje, żeby `through` miał tylko odcinek i to za swoim pierwszym.
TRIAL("Seriale: plik z kilkoma odcinkami ma ostatni w through, a nazwa niesie zakres") {
    const stdfs::path root = nooked("twa-seriale-podwojne");
    const Library on = film(root);

    same(guess(put(root, "Show.S01E01E02.mkv"), on).through, std::optional<int>{2});

    const Identity twin = guess(put(root, "Show S01E03-E04 - Twin.mkv"), on);

    same(twin.number, std::optional<int>{3});
    same(twin.through, std::optional<int>{4});
    same(twin.title, std::string{"Twin"});

    same(guess(put(root, "Show.S01E05-06.720p.mkv"), on).through, std::optional<int>{6});
    same(guess(put(root, "Show.1x07-08.mkv"), on).through, std::optional<int>{8});
    const Identity backwards = guess(put(root, "Show.S01E09-05.mkv"), on);

    same(backwards.kind, Kind::episode);
    ought(!backwards.through.has_value());
    ought(!guess(put(root, "Show.S01E10-2010.mkv"), on).through.has_value());
    ought(!guess(put(root, "Show.S01E11E11.mkv"), on).through.has_value());

    same(named(twin, on, ".mkv"), std::string{"Show S01E03-E04 - Twin.mkv"});
    same(slashed(placed(twin, on)), std::string{"Show/Season 01"});

    Identity film_ = twin;

    film_.kind = Kind::movie;
    film_.number.reset();
    film_.parent.reset();

    ought(!valid(film_));

    Identity same_ = twin;

    same_.through = 3;

    ought(!valid(same_));
    ought(valid(twin));

    Identity album;

    album.kind = Kind::album;
    album.title = "Album";

    Identity track;

    track.kind = Kind::track;
    track.title = "Song";
    track.number = 1;
    track.parent = std::make_shared<const Identity>(album);

    ought(valid(track));

    track.through = 2;

    ought(!valid(track));

    Identity single = twin;

    single.through.reset();

    ought(!(single == twin));
    same(named(single, on, ".mkv"), std::string{"Show S01E03 - Twin.mkv"});
}

// **Paczka sezonu** (`The.Office.US.S02.1080p.WEB`) to sezon pod serialem z jej nazwy, a odcinki w niej
// — odcinki tego sezonu. Zakres sezonów (`S01-S03`) paczką nie jest, tylko serialem. W katalogu
// serialu sezonem jest też `S02` i paczka wstawiona, jak przyszła; katalog filmu zostaje filmem.
TRIAL("Seriale: paczka sezonu to sezon pod serialem z jej nazwy, w serialu S02 to sezon") {
    const stdfs::path root = nooked("twa-seriale-paczki");
    const Library on = film(root);

    const stdfs::path pack = root / "The.Office.US.S02.1080p.WEB";

    put(pack, "The.Office.US.S02E01.The.Dundies.mkv");

    const Identity season = guess(pack, on);

    same(season.kind, Kind::season);
    same(season.number, std::optional<int>{2});
    same(season.parent->title, std::string{"The Office US"});

    const Identity first = guess(pack / "The.Office.US.S02E01.The.Dundies.mkv", on);

    same(first.kind, Kind::episode);
    same(first.title, std::string{"The Dundies"});
    same(first.parent->number, std::optional<int>{2});

    put(root, "Show.S01-S03/Show.S01E01.mkv");

    same(guess(root / "Show.S01-S03", on).kind, Kind::series);

    put(root, "Show (2005)/S02/Show.S02E01.mkv");
    put(root, "Show (2005)/Show.S03.720p/Show.S03E01.mkv");
    put(root, "Show (2005)/Season 1/Show.S01E01.mkv");

    same(guess(root / "Show (2005)", on).kind, Kind::series);
    same(guess(root / "Show (2005)" / "S02", on).number, std::optional<int>{2});
    same(guess(root / "Show (2005)" / "Show.S03.720p", on).number, std::optional<int>{3});

    put(root, "Alien (1979)/alien.mkv");

    same(guess(root / "Alien (1979)", on).kind, Kind::movie);

    // „Season 2" słowem, zakres tylko wtedy, gdy za myślnikiem stoi drugi sezon, wydanie jednego
    // odcinka w katalogu; katalog z samymi napisami ani paczką, ani wydaniem nie jest. Serial poznaje
    // się też po katalogu `S01` w środku.
    put(root, "Show Season 2/Show S02E01.mkv");
    put(root, "Show.S04-1080p/Show.S04E01.mkv");
    put(root, "Show.S05E03.720p/Show.S05E03.720p.mkv");
    put(root, "Show.S02.Subs/Show.S02E01.srt");
    put(root, "Show.S02E07.Subs/Show.S02E07.srt");
    put(root, "Other (2001)/S01/Other.S01E01.mkv");

    same(guess(root / "Show Season 2", on).number, std::optional<int>{2});
    same(guess(root / "Show.S04-1080p", on).number, std::optional<int>{4});

    const Identity single = guess(root / "Show.S05E03.720p", on);

    same(single.kind, Kind::season);
    same(single.number, std::optional<int>{5});
    same(single.parent->title, std::string{"Show"});

    ought(!guessed(root / "Show.S02.Subs", on).has_value());
    ought(!guessed(root / "Show.S02E07.Subs", on).has_value());
    same(guess(root / "Other (2001)", on).kind, Kind::series);
}

// --- Plan -----------------------------------------------------------------------------------------

// **Serial z kilku miejsc to jedna pozycja.** Katalog serialu, który już stoi pod swoją nazwą (także
// bez myślnika, którego chce układ z zakresem lat), przyjmuje paczkę drugiego sezonu w całości,
// odcinek luzem z napisami do istniejącego sezonu i odcinek specjalny do nowego katalogu sezonu
// zerowego. Odcinek, który już stoi na swoim miejscu, nie rusza się; plik ukryty (`._` z macOS)
// i odcinek zerowy odcinkami nie są. Rok z nazwy katalogu czyni rozpoznanie pewnym.
TRIAL("Seriale: katalog serialu, paczka i odcinki luzem składają się w jedną pozycję") {
    const stdfs::path root = nooked("twa-seriale-plan");

    put(root, "Breaking Bad (2008)/Season 01/Breaking Bad S01E01 - Pilot.mkv");
    put(root, "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv");
    put(root, "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.en.srt");
    put(root, "Breaking.Bad.S02.1080p/Breaking.Bad.S02E01.Seven.Thirty-Seven.1080p.mkv");
    put(root, "Breaking.Bad.S02.1080p/Breaking.Bad.S02E02.Grilled.1080p.mkv");
    put(root, "Breaking.Bad.S02.1080p/RARBG.txt");
    put(root, "Breaking.Bad.S02.1080p/._Breaking.Bad.S02E03.mkv");
    put(root, "Breaking Bad (2008)/Season 01/Breaking.Bad.S01E00.mkv");
    put(root, "breaking.bad.s00e01.minisode.mkv");
    put(root, "Heat (1995)/Heat (1995).mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Breaking Bad (2008) | Heat (1995)"});

    const Placement* show = at(made, "Breaking Bad (2008)");

    same(slashed(show->to), std::string{"Breaking Bad (2008)"});
    same(show->standing, Standing::certain);
    same(show->parts.size(), std::size_t{5});
    same(show->recognition->identity.kind, Kind::series);
    same(show->recognition->identity.title, std::string{"Breaking Bad"});
    same(show->recognition->certainty, Certainty::high);
    ought(show->recognition->evidence == std::vector<Evidence>{Evidence::folder});
    same(told(show->steps),
         std::string{"Breaking.Bad.S02.1080p -> Breaking Bad (2008)/Season 02"
                     " | made Breaking Bad (2008)/Season 00"
                     " | breaking.bad.s00e01.minisode.mkv -> Breaking Bad (2008)/Season 00/Breaking Bad S00E01 - minisode.mkv"
                     " | Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv -> Breaking Bad (2008)/Season 01/Breaking Bad S01E02 - Cats in the Bag.mkv"
                     " | Breaking.Bad.S01E02.Cats.in.the.Bag.720p.en.srt -> Breaking Bad (2008)/Season 01/Breaking Bad S01E02 - Cats in the Bag.en.srt"
                     " | Breaking Bad (2008)/Season 02/Breaking.Bad.S02E01.Seven.Thirty-Seven.1080p.mkv -> Breaking Bad (2008)/Season 02/Breaking Bad S02E01 - Seven Thirty-Seven.mkv"
                     " | Breaking Bad (2008)/Season 02/Breaking.Bad.S02E02.Grilled.1080p.mkv -> Breaking Bad (2008)/Season 02/Breaking Bad S02E02 - Grilled.mkv"});
    ought(made.clashes.empty());
}

// **Ten sam serial** to ten sam klucz tytułu — bez wielkości liter i bez znaków między literami,
// więc „The.Office.US" i „The Office (US)" to jedno — i zgodny rok. Litery spoza ASCII są częścią
// klucza: „Żmija" i „Ćmija" to dwa seriale. Dwa różne lata to dwa seriale.
TRIAL("Seriale: jeden serial to jeden klucz tytułu i zgodny rok") {
    const stdfs::path root = nooked("twa-seriale-klucz");

    put(root, "The.Office.US.S01E01.mkv");
    put(root, "The Office (US) S01E02.mkv");
    put(root, "Żmija.S01E01.mkv");
    put(root, "Ćmija.S01E01.mkv");
    put(root, "Show.2005.S01E01.mkv");
    put(root, "Show.2010.S01E01.mkv");
    put(root, "Show.S01E02.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Show.2005.S01E01.mkv | Show.2010.S01E01.mkv | The Office (US) S01E02.mkv"
                                  " | Ćmija.S01E01.mkv | Żmija.S01E01.mkv"});
    same(at(made, "Show.2005.S01E01.mkv")->parts.size(), std::size_t{2});
    same(at(made, "Show.2010.S01E01.mkv")->parts.size(), std::size_t{1});

    // Odcinki niosą serial pozycji, nie ten z własnej nazwy.
    const Placement* office = at(made, "The Office (US) S01E02.mkv");

    same(office->parts.size(), std::size_t{2});

    for (const Part& one : office->parts) same(one.identity.parent->parent->title, std::string{"The Office (US)"});
}

// Katalog serialu nadaje tytuł i lata — także zakres — choćby wcześniej w porządku nazw stał odcinek
// luzem; rok z odcinka zostaje, gdy katalog roku nie ma, a późniejszy odcinek zakresu nie skraca.
TRIAL("Seriale: tytuł i lata daje katalog serialu, rok bez katalogu daje odcinek") {
    const stdfs::path root = nooked("twa-seriale-lata");

    put(root, "DARK.2017.S01E01.mkv");
    put(root, "Dark (2017-2020)/Season 01/Dark S01E02.mkv");
    put(root, "Dark.2017.S01E03.mkv");
    put(root, "LOST.2004.S01E01.mkv");
    put(root, "Lost/Lost.S01E02.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Dark (2017-2020) | Lost"});

    const Placement* dark = at(made, "Dark (2017-2020)");

    same(dark->recognition->identity.title, std::string{"Dark"});
    same(dark->recognition->identity.years, (Years{2017, 2020}));
    same(slashed(dark->to), std::string{"Dark (2017-2020)"});
    same(dark->parts.size(), std::size_t{3});

    const Placement* lost = at(made, "Lost");

    same(lost->recognition->identity.title, std::string{"Lost"});
    same(slashed(lost->to), std::string{"Lost (2004)"});

    // Serial pod obiema pisowniami lat: wygrywa pisownia z układu (sam rok — otwartego zakresu już
    // nie piszemy), a katalog z myślnikiem oddaje odcinki.
    const stdfs::path twice = nooked("twa-seriale-lata-dwa");

    put(twice, "Twin (1990)/Season 01/Twin S01E01.mkv");
    put(twice, "Twin (1990-)/Season 01/Twin S01E02.mkv");

    const Plan both = plan(film(twice));

    same(froms(both), std::string{"Twin (1990)"});
    same(told(at(both, "Twin (1990)")->steps),
         std::string{"Twin (1990-)/Season 01/Twin S01E02.mkv -> Twin (1990)/Season 01/Twin S01E02.mkv"
                     " | trashed Twin (1990-)/Season 01 | trashed Twin (1990-)"});

    // Katalog z otwartym zakresem, jaki pisaliśmy przed L9b, sam zostaje pod swoją nazwą.
    const stdfs::path old = nooked("twa-seriale-lata-otwarte");

    put(old, "Old (2008-)/Season 01/Old S01E01.mkv");

    const Plan opened = plan(film(old));
    const Placement* kept = at(opened, "Old (2008-)");

    same(kept->standing, Standing::tidy);
    same(slashed(kept->to), std::string{"Old (2008-)"});
}

// Katalog serialu z bałaganu zmienia nazwę na tę z układu, a kroki w środku mówią już o nowej:
// odcinek z korzenia serialu idzie do nowego katalogu sezonu, `Season 2` dostaje dwie cyfry. Kodi
// nazywa sezon zerowy `Specials`. `tvshow.nfo` jedzie z katalogiem.
TRIAL("Seriale: katalog serialu zmienia nazwę, a odcinki idą do katalogów sezonów") {
    const stdfs::path root = nooked("twa-seriale-nazwa");

    put(root, "The.Wire.2002.720p/tvshow.nfo", "<tvshow><title>The Wire</title></tvshow>");
    put(root, "The.Wire.2002.720p/The.Wire.S01E01.The.Target.mkv");
    put(root, "The.Wire.2002.720p/Season 2/The.Wire.S02E01.mkv");
    put(root, "The.Wire.2002.720p/The.Wire.S00E01.mkv");

    const Plan made = plan(film(root, Layout::kodi));
    const Placement* show = at(made, "The.Wire.2002.720p");

    same(slashed(show->to), std::string{"The Wire (2002)"});
    same(show->standing, Standing::certain);
    same(told(show->steps),
         std::string{"The.Wire.2002.720p -> The Wire (2002)"
                     " | The Wire (2002)/Season 2 -> The Wire (2002)/Season 02"
                     " | made The Wire (2002)/Season 01"
                     " | made The Wire (2002)/Specials"
                     " | The Wire (2002)/The.Wire.S00E01.mkv -> The Wire (2002)/Specials/The Wire S00E01.mkv"
                     " | The Wire (2002)/The.Wire.S01E01.The.Target.mkv -> The Wire (2002)/Season 01/The Wire S01E01 - The Target.mkv"
                     " | The Wire (2002)/Season 02/The.Wire.S02E01.mkv -> The Wire (2002)/Season 02/The Wire S02E01.mkv"});
}

// Bez roku serial jest pewny tylko wtedy, gdy ma już katalog pod nazwą z układu — człowiek go nazwał;
// odcinki luzem bez roku i bez katalogu są do potwierdzenia. Rok z odcinka luzem trafia do serialu,
// a katalog serialu bez roku zmienia nazwę.
TRIAL("Seriale: bez roku pewny tylko serial, który ma już katalog") {
    const stdfs::path root = nooked("twa-seriale-pewnosc");

    put(root, "Lost/Lost.S01E01.mkv");
    put(root, "Lost/Lost.S01E02.mkv");
    put(root, "Fargo.S01E01.mkv");
    put(root, "Dark/Dark.S01E01.mkv");
    put(root, "Dark.2017.S01E02.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Dark | Fargo.S01E01.mkv | Lost"});

    const Placement* lost = at(made, "Lost");

    same(lost->standing, Standing::certain);
    same(told(lost->steps), std::string{"made Lost/Season 01 | Lost/Lost.S01E01.mkv -> Lost/Season 01/Lost S01E01.mkv"
                                        " | Lost/Lost.S01E02.mkv -> Lost/Season 01/Lost S01E02.mkv"});

    const Placement* fargo = at(made, "Fargo.S01E01.mkv");

    same(fargo->standing, Standing::doubtful);
    same(fargo->recognition->certainty, Certainty::fair);
    ought(fargo->recognition->evidence == std::vector<Evidence>{Evidence::name});
    same(told(fargo->steps), std::string{"made Fargo | made Fargo/Season 01 | Fargo.S01E01.mkv -> Fargo/Season 01/Fargo S01E01.mkv"});

    const Placement* dark = at(made, "Dark");

    same(dark->standing, Standing::certain);
    same(slashed(dark->to), std::string{"Dark (2017)"});
    same(told(dark->steps), std::string{"Dark -> Dark (2017)"
                                        " | made Dark (2017)/Season 01"
                                        " | Dark (2017)/Dark.S01E01.mkv -> Dark (2017)/Season 01/Dark S01E01.mkv"
                                        " | Dark.2017.S01E02.mkv -> Dark (2017)/Season 01/Dark S01E02.mkv"});
}

// **Kolizja to zajęty plik, nie zajęty katalog.** Odcinek, którego miejsce zajmuje inny plik — tu ten
// sam odcinek w innym wydaniu, już na swoim miejscu — zostaje i staje w kolizjach planu; reszta
// serialu idzie. Serial, z którego nie idzie nic, bo każdy odcinek ma zajęte miejsce, jest kolizją.
// Plik albo film zamiast katalogu serialu blokuje cały serial (Kodi pisze rok bez myślnika).
TRIAL("Seriale: zajęty plik odcinka to jego kolizja, reszta serialu idzie") {
    const stdfs::path root = nooked("twa-seriale-kolizja");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv", "stary");
    put(root, "Show.2005.S01E01.1080p.mkv", "nowy");
    put(root, "Show.2005.S01E02.1080p.mkv");
    put(root, "Show.2005.S01E03.1080p.mkv");
    put(root, "Show.2005.S01E03.720p.mkv");
    put(root, "Show (2005)/Season 01/Show S01E04.srt", "sierota");
    put(root, "Show.2005.S01E04.mkv");
    put(root, "Show.2005.S01E04.srt");
    put(root, "Show (2005)/Season 02", "plik, nie katalog");
    put(root, "Show.2005.S02E01.mkv");

    const Plan made = plan(film(root));
    const Placement* show = at(made, "Show (2005)");

    // Ten sam odcinek w dwóch wydaniach: pierwszy w porządku idzie, drugi ma zajęte. Napisy, których
    // miejsce zajmują inne, zatrzymują cały odcinek; plik w miejscu katalogu sezonu — jego odcinki.
    same(show->standing, Standing::certain);
    same(told(show->steps), std::string{"Show.2005.S01E02.1080p.mkv -> Show (2005)/Season 01/Show S01E02.mkv"
                                        " | Show.2005.S01E03.1080p.mkv -> Show (2005)/Season 01/Show S01E03.mkv"});
    same(made.clashes.size(), std::size_t{4});
    same(slashed(made.clashes.front().at), std::string{"Show (2005)/Season 01/Show S01E01.mkv"});
    ought(made.clashes.front().from == std::vector<stdfs::path>{pathed("Show.2005.S01E01.1080p.mkv")});
    ought(made.clashes[1].from == std::vector<stdfs::path>{pathed("Show.2005.S01E03.720p.mkv")});
    ought(made.clashes[2].from == std::vector<stdfs::path>{pathed("Show.2005.S01E04.mkv")});
    ought(made.clashes[3].from == std::vector<stdfs::path>{pathed("Show.2005.S02E01.mkv")});

    const stdfs::path other = nooked("twa-seriale-kolizja-cala");

    put(other, "Show (2005)/Season 01/Show S01E01.mkv");
    put(other, "Show.2005.S01E01.1080p.mkv");

    const Plan whole = plan(film(other));

    same(at(whole, "Show (2005)")->standing, Standing::clashing);
    ought(at(whole, "Show (2005)")->steps.empty());

    const stdfs::path blocked = nooked("twa-seriale-kolizja-plik");

    put(blocked, "Show (2005)", "plik, nie katalog");
    put(blocked, "Show.2005.S01E01.mkv");

    const Plan file = plan(film(blocked, Layout::kodi));

    same(at(file, "Show.2005.S01E01.mkv")->standing, Standing::clashing);
    same(slashed(file.clashes.front().at), std::string{"Show (2005)"});

    // Film pod nazwą serialu też go blokuje: sezonów do katalogu filmu się nie dokłada.
    const stdfs::path movie = nooked("twa-seriale-kolizja-film");

    put(movie, "Fargo (2014)/Fargo (2014).mkv");
    put(movie, "Fargo.2014.S01E01.mkv");

    const Plan filmed = plan(film(movie, Layout::kodi));

    same(at(filmed, "Fargo.2014.S01E01.mkv")->standing, Standing::clashing);
    same(slashed(filmed.clashes.front().at), std::string{"Fargo (2014)"});
}

// Z paczki, której sezon już stoi, odcinki idą po jednym, a opróżniona do końca paczka idzie do kosza
// razem z pustym podkatalogiem; paczka z czymś jeszcze w środku — plikiem, podkatalogiem z czymś,
// dowiązaniem — zostaje. Katalog wydania jednego
// odcinka nie jest katalogiem sezonu z nazwy, więc nie idzie w całości, tylko jego odcinek. Drugi katalog tego samego
// serialu (bez roku) nie jest sezonem: jego odcinki idą do sezonów, a on sam — opróżniony — do kosza.
TRIAL("Seriale: opróżniona paczka i drugi katalog serialu idą do kosza, niepusta paczka zostaje") {
    const stdfs::path root = nooked("twa-seriale-kosz");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv");
    put(root, "Show.S01.720p/Show.S01E02.mkv");
    put(root, "Show.S01.720p/Show.S01E02.srt");
    put(root, "Show.S01.1080p/Show.S01E03.mkv");
    put(root, "Show.S01.1080p/RARBG.txt");
    put(root, "Show/Season 1/Show.S01E04.mkv");
    put(root, "Show.S03E01.720p/Show.S03E01.720p.mkv");
    put(root, "Show.S01.WEB/Show.S01E06.mkv");
    put(root, "Show.S01.WEB/Sample/show.s01e06.sample.mkv");
    put(root, "Show.S01.LNK/Show.S01E07.mkv");

    // Dowiązanie zostaje w katalogu, więc katalog nie będzie pusty — także dowiązanie do pustego
    // katalogu. Gdzie dowiązań zakładać nie wolno (Windows bez uprawnień), katalog opróżnia się jak każdy.
    stdfs::create_directories(root / ".pusty");

    const bool linked = symlinked(root / "Show.S01.LNK" / "link", root / ".pusty", true);

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Show (2005)"});
    same(told(at(made, "Show (2005)")->steps),
         std::string{"made Show (2005)/Season 03"
                     " | Show.S01.720p/Show.S01E02.mkv -> Show (2005)/Season 01/Show S01E02.mkv"
                     " | Show.S01.720p/Show.S01E02.srt -> Show (2005)/Season 01/Show S01E02.srt"
                     " | Show.S01.1080p/Show.S01E03.mkv -> Show (2005)/Season 01/Show S01E03.mkv"
                     " | Show/Season 1/Show.S01E04.mkv -> Show (2005)/Season 01/Show S01E04.mkv"
                     " | Show.S01.WEB/Show.S01E06.mkv -> Show (2005)/Season 01/Show S01E06.mkv"
                     " | Show.S01.LNK/Show.S01E07.mkv -> Show (2005)/Season 01/Show S01E07.mkv"
                     " | Show.S03E01.720p/Show.S03E01.720p.mkv -> Show (2005)/Season 03/Show S03E01.mkv"
                     " | trashed Show/Season 1"
                     " | trashed Show"
                     " | trashed Show.S01.720p" +
                     std::string{linked ? "" : " | trashed Show.S01.LNK"} +
                     " | trashed Show.S03E01.720p"});
}

// Katalog pod nazwą z układu (w Kodi bez myślnika) już stoi, ale serialem nie jest, bo jest pusty:
// katalog serialu z bałaganu nie zmienia nazwy, tylko dokłada do niego swoje sezony — katalog sezonu
// w całości, odcinek z korzenia po jednym — i opróżniony idzie do kosza. Odcinek luzem dokłada się
// tak samo; zajęty katalog nie jest kolizją. Pusty katalog pod drugą pisownią lat (`Show (2005)`
// przy Jellyfinie) kotwicą nie jest — kotwicą jest tylko serial.
TRIAL("Seriale: katalog z nazwą z układu, który już stoi, przyjmuje serial") {
    const stdfs::path root = nooked("twa-seriale-pusty");

    stdfs::create_directories(root / "Show (2005)");
    put(root, "Show.2005.720p/Show.S01E01.mkv");
    put(root, "Show.2005.720p/Season 2/Show.S02E01.mkv");

    const Plan made = plan(film(root, Layout::kodi));

    same(froms(made), std::string{"Show (2005) | Show.2005.720p"});

    const Placement* show = at(made, "Show.2005.720p");

    same(show->standing, Standing::certain);
    same(slashed(show->to), std::string{"Show (2005)"});
    same(told(show->steps), std::string{"Show.2005.720p/Season 2 -> Show (2005)/Season 02"
                                        " | made Show (2005)/Season 01"
                                        " | Show.2005.720p/Show.S01E01.mkv -> Show (2005)/Season 01/Show S01E01.mkv"
                                        " | Show (2005)/Season 02/Show.S02E01.mkv -> Show (2005)/Season 02/Show S02E01.mkv"
                                        " | trashed Show.2005.720p"});

    const stdfs::path loose = nooked("twa-seriale-pusty-luzem");

    stdfs::create_directories(loose / "Show (2005)");
    put(loose, "Show.2005.S01E01.mkv");

    const Plan alone = plan(film(loose, Layout::kodi));
    const Placement* episode = at(alone, "Show.2005.S01E01.mkv");

    same(episode->standing, Standing::certain);
    same(told(episode->steps), std::string{"made Show (2005)/Season 01 | Show.2005.S01E01.mkv -> Show (2005)/Season 01/Show S01E01.mkv"});
}

// Szczegóły kroków: odcinek pod złą nazwą w swoim katalogu sezonu tylko zmienia nazwę, a katalog
// zostaje; `Season 1` obok `Season 01` oddaje odcinki i idzie do kosza — także w katalogu serialu,
// który zmienia nazwę, a kosz dostaje go już pod nową; paczka z dwoma sezonami nie jest katalogiem
// sezonu, więc jej odcinki idą po jednym. `Extras` nie jest sezonem; katalog z samym `tvshow.nfo`
// to serial; paczka bez odcinków z kodem nie jest pozycją.
TRIAL("Seriale: szczegóły kroków") {
    const stdfs::path root = nooked("twa-seriale-szczegoly");

    put(root, "Tale (2010)/Season 01/tale.s01e01.mkv");
    put(root, "Tale (2010)/Season 1/Tale.S01E02.mkv");
    put(root, "Tale (2010)/Extras/Tale.S00E01.mkv");
    put(root, "Myth.2012.720p/S01/Myth.S01E01.mkv");
    put(root, "Myth.2012.720p/Season 1/Myth.S01E02.mkv");
    put(root, "Myth.S03.WEB/Myth.S03E01.mkv");
    put(root, "Myth.S03.WEB/Myth.S04E01.mkv");
    put(root, "Zed.1999.720p/tvshow.nfo");
    put(root, "Zed.1999.720p/poster.jpg");
    put(root, "Quux.S01.Extras/Bonus.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Myth.2012.720p | Tale (2010) | Zed.1999.720p"});

    const Placement* tale = at(made, "Tale (2010)");

    same(tale->parts.size(), std::size_t{2});
    same(told(tale->steps), std::string{"Tale (2010)/Season 01/tale.s01e01.mkv -> Tale (2010)/Season 01/Tale S01E01.mkv"
                                        " | Tale (2010)/Season 1/Tale.S01E02.mkv -> Tale (2010)/Season 01/Tale S01E02.mkv"
                                        " | trashed Tale (2010)/Season 1"});

    same(told(at(made, "Myth.2012.720p")->steps),
         std::string{"Myth.2012.720p -> Myth (2012)"
                     " | Myth (2012)/S01 -> Myth (2012)/Season 01"
                     " | made Myth (2012)/Season 03"
                     " | made Myth (2012)/Season 04"
                     " | Myth (2012)/Season 01/Myth.S01E01.mkv -> Myth (2012)/Season 01/Myth S01E01.mkv"
                     " | Myth (2012)/Season 1/Myth.S01E02.mkv -> Myth (2012)/Season 01/Myth S01E02.mkv"
                     " | Myth.S03.WEB/Myth.S03E01.mkv -> Myth (2012)/Season 03/Myth S03E01.mkv"
                     " | Myth.S03.WEB/Myth.S04E01.mkv -> Myth (2012)/Season 04/Myth S04E01.mkv"
                     " | trashed Myth (2012)/Season 1"
                     " | trashed Myth.S03.WEB"});

    same(told(at(made, "Zed.1999.720p")->steps), std::string{"Zed.1999.720p -> Zed (1999)"});
}

// Plan niczego nie pisze, a wykonany i cofnięty serial wraca co do bajtu — paczka z kosza, katalog
// serialu pod dawną nazwą, odcinki pod dawnymi nazwami w dawnych katalogach.
TRIAL("Seriale: wykonanie i cofnięcie wracają co do bajtu") {
    const stdfs::path root = nooked("twa-seriale-cofniecie");

    put(root, "Show.2005.720p/Show.S01E01.mkv", "jeden");
    put(root, "Show.2005.720p/Season 2/Show.S02E01.mkv", "dwa");
    put(root, "Show.S03.1080p/Show.S03E01.Third.mkv", "trzy");
    put(root, "Show.S03.1080p/Show.S03E01.Third.pl.srt", "napisy");
    put(root, "Show.S01.720p/Show.S01E02.mkv", "cztery");
    put(root, "Show.S04E01E02.mkv", "piec");

    const Survey before = surveyed(root);
    const Plan made = plan(film(root));

    ought(surveyed(root) == before);

    History history = chronicle(root);

    const Entry entry = carried(history, ticked(made)).await().value();

    ought(entry.missed.empty());
    same(entry.starts.size(), std::size_t{1});
    same(inside(root / "Show (2005)" / "Season 01" / "Show S01E01.mkv"), std::string{"jeden"});
    same(inside(root / "Show (2005)" / "Season 01" / "Show S01E02.mkv"), std::string{"cztery"});
    same(inside(root / "Show (2005)" / "Season 02" / "Show S02E01.mkv"), std::string{"dwa"});
    same(inside(root / "Show (2005)" / "Season 03" / "Show S03E01 - Third.mkv"), std::string{"trzy"});
    same(inside(root / "Show (2005)" / "Season 03" / "Show S03E01 - Third.pl.srt"), std::string{"napisy"});
    same(inside(root / "Show (2005)" / "Season 04" / "Show S04E01-E02.mkv"), std::string{"piec"});
    ought(!there(root, "Show.S01.720p"));
    ought(!there(root, "Show.S03.1080p"));

    const Survey after = surveyed(root);

    same(plan(film(root)).placements.front().standing, Standing::tidy);

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    ought(surveyed(root) == before);

    ought(carried(history, reversed(history, undone).await()).await().value().missed.empty());
    ought(surveyed(root) == after);
}

// Dopasowanie nie pyta o serial źródeł, które seriali nie znają, i nie zapisuje pustej odpowiedzi
// w pamięci — źródło seriali dodane później (L9b) zapyta od nowa.
TRIAL("Seriale: dopasowanie nie pyta o serial źródeł filmowych i nie pamięta pustki") {
    const stdfs::path root = nooked("twa-seriale-dopasowanie");

    put(root, "Fargo.S01E01.mkv");
    put(root, "zodiac.mkv");

    const auto source = std::make_shared<Counted>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});

    const auto tally = std::make_shared<Tally>();
    const Plan made = matched(plan(film(root)), search, twa::codecs::json(), tally).await();

    same(source->calls.load(), 1);
    same(tally->done.load(), std::size_t{2});
    same(at(made, "Fargo.S01E01.mkv")->standing, Standing::doubtful);

    const std::string memory = inside(root / ".twa" / "matches.json");

    ought(memory.find("zodiac.mkv") != std::string::npos);
    ought(memory.find("Fargo") == std::string::npos);

    // Źródło filmowe odcinków nie zna: odpowiada pustą listą, nie odmową.
    ought(source->episodes(Candidate{}, 1, Tongue{}).await().empty());
}

// Okno planu mówi o serialu, ile odcinków niesie i ile zostaje przez zajęte miejsce. Serial, którego
// katalog stoi na swoim miejscu, zaczyna się wierszem tego katalogu, a pod nim jadą odcinki.
TRIAL("Seriale: okno planu mówi o odcinkach i kolizjach serialu") {
    const stdfs::path root = nooked("twa-seriale-okno");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv");
    put(root, "Show.2005.S01E01.1080p.mkv");
    put(root, "Show.2005.S01E02.1080p.mkv");

    Shown stage{plan(film(root))};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Certain (1)"));
    ought(anywhere(seen, native("[x] Show (2005)/")));
    ought(pressed(stage, talcite::ui::Code::right));
    ought(anywhere(stage.seen(), "Show.2005.S01E02.1080p.mkv"));
    ought(anywhere(stage.seen(), native("Show (2005)/Season 01/Show S01E02.mkv")));
    ought(anywhere(seen, "Show (2005) · recognized from the folder name, certainty high · 3 episodes · stay put, their target is taken: 1"));

    // Serial bez kolizji o nich nie mówi — także gdy w planie koliduje film. Serial, z którego nie idzie
    // nic, mówi tym samym zdaniem, a nie „cel zajęty".
    const stdfs::path other = nooked("twa-seriale-okno-czysto");

    put(other, "Show.2005.S01E01.mkv");
    put(other, "Show.2005.S01E02.mkv");
    put(other, "Heat.1995.720p.mkv");
    put(other, "Heat.1995.1080p.mkv");

    Shown clean{plan(film(other))};

    ought(anywhere(clean.seen(), "Clashes (2)"));
    ought(anywhere(clean.seen(), "Show (2005) · recognized from the file name, certainty high · 2 episodes"));
    ought(!anywhere(clean.seen(), "stay put"));

    const stdfs::path full = nooked("twa-seriale-okno-pelno");

    put(full, "Show (2005)/Season 01/Show S01E01.mkv");
    put(full, "Show.2005.S01E01.1080p.mkv");

    Shown blocked{plan(film(full))};

    ought(anywhere(blocked.seen(), "Show (2005) · recognized from the folder name, certainty high · 2 episodes · stay put, their target is taken: 1"));
}

// --- Wrzucenie -------------------------------------------------------------------------------------

// Paczka sezonu wrzucona na bibliotekę, która ma już ten serial, dokłada odcinki do jego katalogu
// sezonu — choć paczka roku nie zna, a katalog go ma. Śmieci paczki zostają w pobranych.
TRIAL("Seriale: wrzucona paczka dokłada odcinki do serialu, który już stoi") {
    const Ground ground{"twa-seriale-wrzut-paczka"};

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv");

    const stdfs::path pack = ground.down / "Show.S01.720p";

    put(pack, "Show.S01E02.720p.mkv");
    put(pack, "Show.S01E02.720p.en.srt");
    put(pack, "RARBG.txt");

    const Plan made = dropped(ground.on, {pack}, ground.root, false, coded()).await();

    same(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    same(one.standing, Standing::certain);
    same(one.recognition->identity.years.from, std::optional<int>{2005});
    ought(one.recognition->evidence == std::vector<Evidence>{Evidence::folder});
    same(told(one.steps, ground.down),
         std::string{"@/Show.S01.720p/Show.S01E02.720p.mkv => Show (2005)/Season 01/Show S01E02.mkv"
                     " | @/Show.S01.720p/Show.S01E02.720p.en.srt => Show (2005)/Season 01/Show S01E02.en.srt"});
}

// Katalog serialu i odcinek luzem wrzucone razem to jedna pozycja: katalogi powstają, odcinki idą do
// sezonów, a katalog serialu przynosi swoje pliki i pliki swoich sezonów. Wykonanie przez F6
// przenosi, a cofnięcie kładzie przyniesione do kosza.
// Wrzucenie za kandydatem (L9b2): tvshow.nfo, które przychodzi z wrzucanym katalogiem, uzupełnia się,
// a NFO odcinka powstaje nowe.
TRIAL("Seriale: wrzucenie za kandydatem uzupełnia przyniesione tvshow.nfo") {
    const Ground ground{"twa-seriale-wrzut-nfo"};

    const stdfs::path home = ground.down / "Firefly (2002-2003)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, "Season 1/Firefly S01E01 - Serenity.mkv", "pierwszy");

    Plan made = dropped(ground.on, {home}, ground.root, true, coded()).await();

    Candidate firefly = show_candidate("1", "Firefly", 2002);

    firefly.card.identity.years.to = 2003;

    made.placements.front().candidates = {Ranked{firefly, 1.0}};

    const std::string steps = told(chosen(std::move(made), 0, 0).await().placements.front().steps, ground.down);

    ought(steps.find("nfo+ Firefly (2002-2003)/tvshow.nfo") != std::string::npos);
    ought(steps.find("nfo Firefly (2002-2003)/Season 01/Firefly S01E01 - Serenity.nfo") != std::string::npos);
}

TRIAL("Seriale: wrzucony katalog serialu z odcinkiem luzem to jedna pozycja") {
    const Ground ground{"twa-seriale-wrzut-katalog"};

    const stdfs::path home = ground.down / "Firefly (2002-2003)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, "Season 1/Firefly S01E01 - Serenity.mkv", "pierwszy");
    put(home, "Season 1/poster.jpg", "plakat");

    const stdfs::path loose = put(ground.down, "Firefly.S01E02.mkv", "drugi");

    const Survey before = surveyed(ground.root);
    const Plan made = dropped(ground.on, {home, loose}, ground.root, true, coded()).await();

    same(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    ought(one.from == home);
    same(one.standing, Standing::certain);
    same(one.parts.size(), std::size_t{2});
    same(told(one.steps, ground.down),
         std::string{"made Firefly (2002-2003)"
                     " | made Firefly (2002-2003)/Season 01"
                     " | @/Firefly (2002-2003)/Season 1/Firefly S01E01 - Serenity.mkv => Firefly (2002-2003)/Season 01/Firefly S01E01 - Serenity.mkv"
                     " | @/Firefly.S01E02.mkv => Firefly (2002-2003)/Season 01/Firefly S01E02.mkv"
                     " | @/Firefly (2002-2003)/tvshow.nfo => Firefly (2002-2003)/tvshow.nfo"
                     " | @/Firefly (2002-2003)/Season 1/poster.jpg => Firefly (2002-2003)/Season 01/poster.jpg"});

    History history = chronicle(ground.root);

    const Entry entry = carried(history, made).await().value();

    ought(entry.missed.empty());
    same(inside(ground.root / "Firefly (2002-2003)" / "Season 01" / "Firefly S01E02.mkv"), std::string{"drugi"});
    ought(!stdfs::exists(home));
    ought(!stdfs::exists(loose));

    ought(carried(history, reversed(history, entry).await()).await().value().missed.empty());
    ought(surveyed(ground.root) == before);
}

// Wrzucenie serialu bez roku, którego biblioteka nie ma, jest do potwierdzenia: każda rzecz leci tak,
// jak jest, osobno. Odcinek z zajętym miejscem w serialu pewnym staje w kolizjach, reszta idzie.
TRIAL("Seriale: wrzucenie niepewne leci tak, jak jest, a zajęty odcinek staje w kolizjach") {
    const Ground ground{"twa-seriale-wrzut-niepewne"};

    const stdfs::path first = put(ground.down, "Lost.S01E01.mkv");
    const stdfs::path second = put(ground.down, "Lost.S01E02.mkv");

    const Plan doubtful = dropped(ground.on, {first, second}, ground.root, false, coded()).await();

    same(doubtful.placements.size(), std::size_t{2});

    for (const Placement& one : doubtful.placements) {
        same(one.standing, Standing::doubtful);
        same(one.steps.size(), std::size_t{1});
        ought(std::holds_alternative<Brought>(one.steps.front()));
    }

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv");

    const stdfs::path taken = put(ground.down, "Show.2005.S01E01.mkv");
    const stdfs::path free = put(ground.down, "Show.2005.S01E03.mkv");

    const Plan clashing = dropped(ground.on, {taken, free}, ground.root, false, coded()).await();

    same(clashing.placements.size(), std::size_t{1});
    same(clashing.placements.front().standing, Standing::certain);
    same(told(clashing.placements.front().steps, ground.down),
         std::string{"@/Show.2005.S01E03.mkv => Show (2005)/Season 01/Show S01E03.mkv"});
    same(clashing.clashes.size(), std::size_t{1});
    ought(clashing.clashes.front().from == std::vector<stdfs::path>{taken});
}

// Szczegóły wrzucenia: dwa wydania tego samego odcinka — pierwsze idzie, drugie ma zajęte; napisy
// z zajętym miejscem zatrzymują odcinek; plik w miejscu katalogu sezonu też. Katalog serialu przynosi
// swoje pliki, ale nie ukryte, nie te, które w bibliotece już są, i nie odcinek ze swojego korzenia
// drugi raz; z dwóch katalogów pierwszego sezonu plik o tej samej nazwie przychodzi raz.
TRIAL("Seriale: szczegóły wrzucenia") {
    const Ground ground{"twa-seriale-wrzut-szczegoly"};

    put(ground.root, "Show (2005)/Season 01/Show S01E05.srt", "sierota");
    put(ground.root, "Show (2005)/Season 03", "plik, nie katalog");
    put(ground.root, "Show (2005)/tvshow.nfo", "<tvshow/>");

    const stdfs::path first = put(ground.down, "Show.2005.S01E04.1080p.mkv");
    const stdfs::path second = put(ground.down, "Show.2005.S01E04.720p.mkv");
    const stdfs::path subtitled = put(ground.down, "Show.2005.S01E05.mkv");

    put(ground.down, "Show.2005.S01E05.srt");

    const stdfs::path third = put(ground.down, "Show.2005.S03E01.mkv");

    const Plan made = dropped(ground.on, {first, second, subtitled, third}, ground.root, false, coded()).await();

    same(made.placements.size(), std::size_t{1});
    same(told(made.placements.front().steps, ground.down),
         std::string{"@/Show.2005.S01E04.1080p.mkv => Show (2005)/Season 01/Show S01E04.mkv"});
    same(made.clashes.size(), std::size_t{3});
    ought(made.clashes[0].from == std::vector<stdfs::path>{second});
    ought(made.clashes[1].from == std::vector<stdfs::path>{subtitled});
    ought(made.clashes[2].from == std::vector<stdfs::path>{third});

    const stdfs::path home = ground.down / "Show (2005)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, ".DS_Store");
    put(home, "Show.S01E06.mkv");
    put(home, "S01/folder.jpg", "pierwszy");
    put(home, "Season 1/folder.jpg", "drugi");

    const Plan folder = dropped(ground.on, {home}, ground.root, false, coded()).await();

    same(told(folder.placements.front().steps, ground.down),
         std::string{"@/Show (2005)/Show.S01E06.mkv => Show (2005)/Season 01/Show S01E06.mkv"
                     " | @/Show (2005)/S01/folder.jpg => Show (2005)/Season 01/folder.jpg"});
}

// Wrzucenie, z którego nie przyjdzie nic, bo każdy odcinek ma zajęte miejsce, jest kolizją. Serial
// niepewny leci tak, jak jest, i nie zbiera kolizji odcinków. Serial z biblioteki jest kotwicą tylko
// wtedy, gdy jest serialem pod nazwą z układu: film o tym samym tytule nią nie jest, katalog serialu
// z bałaganu też nie. Paczka bez odcinków z kodem nie jest serialem.
TRIAL("Seriale: kolizja całego wrzucenia, kotwice i paczka bez odcinków") {
    const Ground ground{"twa-seriale-wrzut-kotwice"};

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv");

    const stdfs::path taken = put(ground.down, "Show.2005.S01E01.mkv");
    const Plan blocked = dropped(ground.on, {taken}, ground.root, false, coded()).await();

    same(blocked.placements.front().standing, Standing::clashing);

    const stdfs::path pack = ground.down / "Lost.S01.Mix";

    put(pack, "Lost.S01E01.720p.mkv");
    put(pack, "Lost.S01E01.1080p.mkv");

    const Plan doubtful = dropped(ground.on, {pack}, ground.root, false, coded()).await();

    same(doubtful.placements.front().standing, Standing::doubtful);
    ought(doubtful.clashes.empty());

    put(ground.root, "Fargo (2014)/Fargo (2014).mkv");
    put(ground.root, "Breaking.Bad.2008.720p/Breaking.Bad.S01E01.mkv");

    const stdfs::path fargo = put(ground.down, "Fargo.2014.S01E01.mkv");
    const Plan movie = dropped(ground.on, {fargo}, ground.root, false, coded()).await();

    same(movie.placements.front().recognition->identity.kind, Kind::series);
    same(movie.placements.front().standing, Standing::clashing);

    const stdfs::path bad = put(ground.down, "Breaking.Bad.S03E01.mkv");
    const Plan unkempt = dropped(ground.on, {bad}, ground.root, false, coded()).await();

    same(unkempt.placements.front().standing, Standing::doubtful);

    const stdfs::path extras = ground.down / "Quux.S01.Extras";

    put(extras, "Bonus.mkv");

    const Plan bonus = dropped(ground.on, {extras}, ground.root, false, coded()).await();

    same(bonus.placements.front().standing, Standing::unknown);
    ought(!bonus.placements.front().recognition.has_value());
}

// --- Odcinki ze źródła (L9b) --------------------------------------------------------------------

// Serial za kandydatem bierze ze źródła zakres lat zakończonego serialu i tytuły odcinków w języku
// oryginału; plik z dwoma odcinkami — tytuł pierwszego, odcinek bez tytułu u źródła — tytuł z dysku.
// Postęp liczy pytania. Pamięć odcinków w `.twa/episodes.json` sprawia, że drugie dopasowanie nie
// pyta źródła ani o serial, ani o sezony (i nie przepisuje pamięci); odcinek, którego pamięć nie zna,
// i inny język pytają o swój sezon od nowa, a odcinek, którego nie zna i źródło, zostaje przy nazwie
// z dysku. Kandydat źródła, którego w przebiegu nie ma, bierze to, co pamięć wie, i nikogo nie pyta.
TRIAL("Seriale: kandydat ze źródła daje lata i tytuły odcinków, pamięć oszczędza pytań") {
    const stdfs::path root = nooked("twa-seriale-zrodlo");

    put(root, "Breaking.Bad.S01E01.720p.mkv");
    put(root, "Breaking.Bad.S01E02E03.mkv");
    put(root, "Breaking.Bad.S02E01.mkv");
    put(root, "Breaking.Bad.S02E03.Own.Title.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("169", "Breaking Bad", 2008)});
    const auto counted = std::make_shared<Tally>();

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json(), counted).await();
    const Placement& one = made.placements.front();

    const std::string wanted = "made Breaking Bad (2008-2013)"
                               " | made Breaking Bad (2008-2013)/Season 01"
                               " | made Breaking Bad (2008-2013)/Season 02"
                               " | Breaking.Bad.S01E01.720p.mkv -> Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01 - Episode 1x1.mkv"
                               " | Breaking.Bad.S01E02E03.mkv -> Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03 - Episode 1x2.mkv"
                               " | Breaking.Bad.S02E01.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Episode 2x1.mkv"
                               " | Breaking.Bad.S02E03.Own.Title.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E03 - Own Title.mkv"
                               " | nfo Breaking Bad (2008-2013)/tvshow.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/season.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/season.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01 - Episode 1x1.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03 - Episode 1x2.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Episode 2x1.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E03 - Own Title.nfo";

    same(one.standing, Standing::certain);
    same(slashed(one.to), std::string{"Breaking Bad (2008-2013)"});
    same(told(one.steps), wanted);
    same(source->sought.load(), 1);
    same(source->detailed.load(), 1);
    same(source->aired.load(), 2);
    ought(made.hitches.empty());
    same(counted->whole.load(), std::size_t{4});
    same(counted->done.load(), std::size_t{4});

    const std::string memory = inside(root / ".twa" / "episodes.json");
    const auto written = stdfs::last_write_time(root / ".twa" / "episodes.json");

    ought(memory.find("tvmaze:169") != std::string::npos);
    ought(memory.find("Episode 1x2") != std::string::npos);

    const auto tally = std::make_shared<Tally>();
    const Plan again = matched(plan(film(root)), shown(source), twa::codecs::json(), tally).await();

    same(told(again.placements.front().steps), wanted);
    same(source->sought.load(), 1);
    same(source->detailed.load(), 1);
    same(source->aired.load(), 2);
    ought(stdfs::last_write_time(root / ".twa" / "episodes.json") == written);

    put(root, "Breaking.Bad.S02E07.mkv");

    // Bez sieci (soczewka, L4) nowy odcinek nie pyta o swój sezon — mówi sama pamięć.
    Search quiet = shown(source);

    quiet.offline = true;

    (void)matched(plan(film(root)), quiet, twa::codecs::json()).await();

    same(source->sought.load(), 1);
    same(source->aired.load(), 2);

    // Przebieg bez źródła kandydata — wyłączonego w ustawieniach (L4): jego kandydaci z pamięci nie
    // wracają, więc serial zostaje do potwierdzenia, a pytanie idzie do źródła, które wolno pytać.
    // Odcinków nikt nie pyta.
    const auto other = std::make_shared<Showing>(std::vector<Candidate>{}, "other");
    const Plan without = matched(plan(film(root)), shown(other), twa::codecs::json()).await();

    same(without.placements.front().standing, Standing::doubtful);
    ought(without.placements.front().candidates.empty());
    same(other->sought.load(), 1);
    same(other->detailed.load() + other->aired.load(), 0);
    same(source->aired.load(), 2);

    const Plan grown = matched(plan(film(root)), shown(source), twa::codecs::json()).await();

    same(source->aired.load(), 3);
    ought(told(grown.placements.front().steps).find("Breaking.Bad.S02E07.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E07.mkv") !=
          std::string::npos);

    Search english = shown(source);

    english.tongue = Tongue{"en-US", "en-US"};

    const Plan translated = matched(plan(film(root)), english, twa::codecs::json()).await();

    same(source->aired.load(), 5);
    ought(told(translated.placements.front().steps).find("Breaking Bad S01E01 - Episode 1x1.mkv") != std::string::npos);
}

// Źródło, które o serial odmawia, staje w kłopotach planu, a odcinki i tak przychodzą — bez języka
// oryginału tytułem jest tytuł w języku. Lata zostają z kandydata. Bez szczegółów pamięć pyta znowu.
TRIAL("Seriale: odmowa szczegółów to kłopot, a tytuły odcinków i tak przychodzą") {
    const stdfs::path root = nooked("twa-seriale-zrodlo-odmowa");

    put(root, "Lost.S01E01.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("123", "Lost", 2004)});

    source->failing = true;

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json()).await();

    same(made.hitches.size(), std::size_t{1});
    same(made.hitches.front().source, std::string{"TVmaze"});
    same(told(made.placements.front().steps),
         std::string{"made Lost (2004) | made Lost (2004)/Season 01 | Lost.S01E01.mkv -> Lost (2004)/Season 01/Lost S01E01 - Odcinek 1-1 (pl-PL).mkv"
                     " | nfo Lost (2004)/tvshow.nfo | nfo Lost (2004)/Season 01/season.nfo"
                     " | nfo Lost (2004)/Season 01/Lost S01E01 - Odcinek 1-1 (pl-PL).nfo"});

    (void)matched(plan(film(root)), shown(source), twa::codecs::json()).await();

    same(source->detailed.load(), 2);
}

// Wybór kandydata w oknie planu też bierze ze źródła lata i tytuły odcinków, zanim okno pokaże plan.
TRIAL("Seriale: wybór kandydata w oknie daje tytuły odcinków") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-seriale-zrodlo-okno");

    put(root, "Fargo.S01E01.mkv");

    const auto source = std::make_shared<Showing>(
        std::vector<Candidate>{show_candidate("1", "Fargo", 2014), show_candidate("2", "Fargo", 2014)});

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json()).await();

    ought(!made.placements.front().chosen.has_value());

    Shown stage{made, shown(source)};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (1)"); }));

    same(told(stage.window->plan().placements.front().steps),
         std::string{"made Fargo (2008-2013) | made Fargo (2008-2013)/Season 01"
                     " | Fargo.S01E01.mkv -> Fargo (2008-2013)/Season 01/Fargo S01E01 - Episode 1x1.mkv"
                     " | nfo Fargo (2008-2013)/tvshow.nfo | nfo Fargo (2008-2013)/Season 01/season.nfo"
                     " | nfo Fargo (2008-2013)/Season 01/Fargo S01E01 - Episode 1x1.nfo"});

    // Wiersz stanu mówi o NFO serialu liczbami, a nie wypisuje każdego pliku (L9b2).
    ought(anywhere(stage.seen(), "NFO new: 3, filled in: 0"));
    ought(!anywhere(stage.seen(), "new NFO: tvshow.nfo"));
}

// Lata trwającego serialu pamięć trzyma tydzień, potem pyta źródło od nowa; zakończonego — nie pyta
// więcej. Pamięć z innej wersji to pamięć pusta. Przerwanie zatrzymuje pytania o odcinki. Dwa pliki tego samego odcinka pod różnymi tytułami
// z dysku dostają od źródła ten sam tytuł — i dopiero wtedy kolidują.
TRIAL("Seriale: pamięć lat trwającego serialu, przerwanie i kolizja z tytułów ze źródła") {
    const auto aged = [](const stdfs::path& root) {
        const stdfs::path where = root / ".twa" / "episodes.json";
        const std::string was = inside(where);

        std::ofstream{where, std::ios::binary} << std::regex_replace(was, std::regex{R"("asked": [0-9]+)"}, R"("asked": 1)");
    };

    const stdfs::path root = nooked("twa-seriale-zrodlo-tydzien");

    put(root, "Dark.S01E01.mkv");

    const auto running = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    running->ongoing = true;

    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).await();
    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).await();

    same(running->detailed.load(), 1);

    aged(root);

    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).await();

    same(running->detailed.load(), 2);

    const stdfs::path ended = nooked("twa-seriale-zrodlo-koniec");

    put(ended, "Dark.S01E01.mkv");

    const auto finished = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).await();

    aged(ended);

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).await();

    same(finished->detailed.load(), 1);

    // Pamięć z innej wersji to pamięć pusta.
    const stdfs::path where = ended / ".twa" / "episodes.json";
    const std::string was = inside(where);

    std::ofstream{where, std::ios::binary} << std::regex_replace(was, std::regex{R"("version": 1)"}, R"("version": 2)");

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).await();

    same(finished->detailed.load(), 2);

    // Przerwanie w trakcie pytań o odcinki: drugi sezon nie idzie.
    const stdfs::path halted = nooked("twa-seriale-zrodlo-przerwane");

    put(halted, "Dark.S01E01.mkv");
    put(halted, "Dark.S02E01.mkv");

    const auto stopped = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});
    const auto tally = std::make_shared<Tally>();

    stopped->stopping = tally;

    (void)matched(plan(film(halted)), shown(stopped), twa::codecs::json(), tally).await();

    same(stopped->aired.load(), 1);

    // Dwa wydania tego samego odcinka z różnymi tytułami z dysku — kolizja dopiero z tytułu ze źródła.
    const stdfs::path twins = nooked("twa-seriale-zrodlo-kolizja");

    put(twins, "Dark.S01E01.Alpha.mkv");
    put(twins, "Dark.S01E01.Beta.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    same(plan(film(twins)).clashes.size(), std::size_t{0});

    const Plan clashing = matched(plan(film(twins)), shown(source), twa::codecs::json()).await();

    same(clashing.clashes.size(), std::size_t{1});
}

// Katalog serialu ze znacznikiem Jellyfina albo Plexa (`[tvdbid-…]`, `{tvdb-…}`) to katalog z układu:
// nie zmienia nazwy, a odcinek luzem dokłada się do niego, zamiast zakładać obok drugi katalog bez
// znacznika.
TRIAL("Seriale: katalog serialu ze znacznikiem zostaje i przyjmuje odcinki") {
    const stdfs::path root = nooked("twa-seriale-znacznik");

    put(root, "Show (2005) [tvdbid-1]/Season 01/Show S01E01.mkv");
    put(root, "Show.2005.S01E02.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Show (2005) [tvdbid-1]"});

    const Placement* show = at(made, "Show (2005) [tvdbid-1]");

    same(slashed(show->to), std::string{"Show (2005) [tvdbid-1]"});
    same(told(show->steps), std::string{"Show.2005.S01E02.mkv -> Show (2005) [tvdbid-1]/Season 01/Show S01E02.mkv"});

    // Znacznik w środku nazwy też: bez niego i bez odstępu przed nim zostaje nazwa z układu.
    const stdfs::path middle = nooked("twa-seriale-znacznik-srodek");

    put(middle, "Show {tvdb-1} (2005)/Season 01/Show S01E01.mkv");
    put(middle, "Show.2005.S01E02.mkv");

    const Plan inner = plan(film(middle));

    same(froms(inner), std::string{"Show {tvdb-1} (2005)"});
    same(slashed(at(inner, "Show {tvdb-1} (2005)")->to), std::string{"Show {tvdb-1} (2005)"});
}

// Klucz tytułu serialu jest bez wielkości liter także poza ASCII: `ŚWIAT…` i `Świat…` to jeden serial.
TRIAL("Seriale: klucz tytułu bez wielkości liter Unicode") {
    const stdfs::path root = nooked("twa-seriale-unicode");

    put(root, "Świat.według.Kiepskich.S01E01.mkv");
    put(root, "ŚWIAT.WEDŁUG.KIEPSKICH.S01E02.mkv");

    const Plan made = plan(film(root));

    same(made.placements.size(), std::size_t{1});
    same(made.placements.front().parts.size(), std::size_t{2});
}
