#include "twa/plan.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/plan.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Rozpoznanie z pewnością i plan porządkowania filmów. Plan biegnie na puli i nie wraca na pętlę,
// więc próby czekają na obietnicę wprost (`await`). Kroki porównujemy jako napis — przy pomyłce widać
// cały plan, a nie tylko to, że się różni.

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

Library film(const stdfs::path& root, Layout layout = Layout::jellyfin) { return Library{root, layout, Realm::film}; }

Plan plan(const Library& on) { return planned(on, coded()).await(); }

std::string told(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trash " + slashed(trashed->from);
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

// Spis drzewa: ścieżka, rozmiar i czas zmiany każdego wpisu. Plan, który niczego nie pisze, zostawia
// spis taki sam.
//
// Rozmiar i czas pytane o ścieżkę, a nie wzięte z wpisu katalogu: na Windows wpis niesie kopię
// z indeksu katalogu nadrzędnego, którą NTFS odświeża leniwie — czas podkatalogu, do którego
// właśnie doszły pliki, bywał tam stary, dopóki ktoś katalogu nie otworzył. Plan go otwiera,
// więc drugi spis widział „zmianę", której nikt nie zrobił.
using Survey = std::map<std::string, std::tuple<bool, std::uintmax_t, std::int64_t>>;

Survey surveyed(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::recursive_directory_iterator{root, why}) {
        const bool folder = one.is_directory(why);
        const std::uintmax_t size = folder ? 0 : stdfs::file_size(one.path(), why);
        const std::int64_t when = stdfs::last_write_time(one.path(), why).time_since_epoch().count();

        made[slashed(one.path().lexically_relative(root))] = {folder, size, when};
    }

    return made;
}

// Różnica dwóch spisów słowami — co znikło, co doszło, co się zmieniło — żeby porażka mówiła,
// który wpis, a nie tylko że jakiś.
std::string differed(const Survey& before, const Survey& after) {
    std::string made;

    const auto noted = [&made](const std::string& path, const char* what) {
        made += (made.empty() ? "" : " | ") + path + ' ' + what;
    };

    for (const auto& [path, was] : before) {
        const auto now = after.find(path);

        if (now == after.end()) noted(path, "gone");
        else if (std::get<1>(now->second) != std::get<1>(was)) noted(path, "resized");
        else if (now->second != was) noted(path, "touched");
    }

    for (const auto& one : after)
        if (!before.contains(one.first)) noted(one.first, "new");

    return made;
}

Recognition known(const stdfs::path& path, const Library& on) {
    const std::optional<Recognition> made = recognition(path, on, coded());

    ought(made.has_value());

    return made.value_or(Recognition{});
}

constexpr const char* heated =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<movie><title>Gorączka</title><originaltitle>Heat</originaltitle><year>1995</year></movie>\n";

}

// --- Rozpoznanie ----------------------------------------------------------------------------------

// Nazwa porządna to człowiek, który już nazwał rzecz — pewna. Nazwa z bałaganu z rokiem to dobre
// zgadnięcie. Sam tytuł, bez roku — słabe.
TRIAL("Rozpoznanie: porządna nazwa pewna, bałagan z rokiem dobry, sam tytuł słaby") {
    const stdfs::path root = nooked("twa-rozpoznanie-pewnosc");
    const Library on = film(root);

    const Recognition tidy = known(put(root, "Heat (1995).mkv"), on);
    const Recognition scene = known(put(root, "Alien.1979.1080p.BluRay.x264-GRP.mkv"), on);
    const Recognition bare = known(put(root, "rocky.mkv"), on);

    same(tidy.certainty, Certainty::high);
    same(tidy.identity.title, std::string{"Heat"});
    same(tidy.identity.years.from, std::optional<int>{1995});
    ought(tidy.evidence == std::vector<Evidence>{Evidence::name});

    same(scene.certainty, Certainty::fair);
    same(scene.identity.title, std::string{"Alien"});
    same(scene.identity.years.from, std::optional<int>{1979});

    same(bare.certainty, Certainty::low);
    same(bare.identity.title, std::string{"rocky"});
    ought(!bare.identity.years.from.has_value());
}

// Rok to ostatnie czterocyfrowe słowo przed ogonem wydania, ale nie pierwsze słowo — tytuł może
// być liczbą. Ogon tnie nazwę przy pierwszym znanym słowie, bez względu na wielkość liter.
TRIAL("Rozpoznanie: nazwy z bałaganu — tytuł z liczbą, sequel, podkreślniki, odstępy i nawias") {
    const stdfs::path root = nooked("twa-rozpoznanie-scena");
    const Library on = film(root);

    const std::vector<std::tuple<std::string, std::string, int>> table = {
        {"1917.2019.1080p.WEB-DL.mkv", "1917", 2019},
        {"2001.A.Space.Odyssey.1968.2160p.UHD.mkv", "2001 A Space Odyssey", 1968},
        {"Rocky.II.1979.720p.mkv", "Rocky II", 1979},
        {"The.Thing.1982.REMASTERED.1080p.mkv", "The Thing", 1982},
        {"Blade_Runner_2049_(2017)_1080p.mkv", "Blade Runner 2049", 2017},
        {"Dune Part Two 2024 2160p HDR.mkv", "Dune Part Two", 2024},
        {"Suspiria.2018.PROPER.mkv", "Suspiria", 2018},
        {"Nosferatu.1922.mkv", "Nosferatu", 1922},
        {"Seven.1995.DVDRip.XviD-GRP.avi", "Seven", 1995},
        {"Ronin.1998.dubbing.pl.mkv", "Ronin", 1998},
        {"Heat - 1995 - 1080p.mkv", "Heat", 1995},
    };

    for (const auto& [name, title, year] : table) {
        const Recognition one = known(put(root, name), on);

        same(one.identity.title, title);
        same(one.identity.years.from, std::optional<int>{year});
        same(one.certainty, Certainty::fair);
    }
}

// Bez roku tytuł kończy się na pierwszym znaczniku wydania, także zlepionym z grupą. Liczba na początku
// i liczba sprzed 1900 to część tytułu. Nazwa, z której po obcięciu ogona nic nie zostaje, jest
// tytułem w całości. Porządna nazwa jest brana dosłownie — słowo, które w bałaganie byłoby ogonem,
// w niej zostaje w tytule.
TRIAL("Rozpoznanie: bez roku, z liczbą w tytule, z samego ogona i z porządnej nazwy") {
    const stdfs::path root = nooked("twa-rozpoznanie-bez-roku");
    const Library on = film(root);

    const std::vector<std::pair<std::string, std::string>> table = {
        {"Heat.DVDRip-GRP.mkv", "Heat"},
        {"1917.1080p.BluRay.mkv", "1917"},
        {"Overture.1812.mkv", "Overture 1812"},
        {"1080p.mkv", "1080p"},
    };

    for (const auto& [name, title] : table) {
        const Recognition one = known(put(root, name), on);

        same(one.identity.title, title);
        ought(!one.identity.years.from.has_value());
        same(one.certainty, Certainty::low);
    }

    const Recognition tidy = known(put(root, "Beyond the Web (2011).mkv"), on);

    same(tidy.identity.title, std::string{"Beyond the Web"});
    same(tidy.identity.years.from, std::optional<int>{2011});
    same(tidy.certainty, Certainty::high);
}

// Plik w katalogu filmu mówi nazwą katalogu. Plik w worku z kilkoma filmami mówi własną nazwą.
TRIAL("Rozpoznanie: plik w katalogu filmu mówi katalogiem, w worku — sobą") {
    const stdfs::path root = nooked("twa-rozpoznanie-katalog");
    const Library on = film(root);

    const Recognition boxed = known(put(root, "Heat (1995)/whatever.mkv"), on);

    same(boxed.identity.title, std::string{"Heat"});
    same(boxed.certainty, Certainty::high);
    ought(boxed.evidence == std::vector<Evidence>{Evidence::folder});

    put(root, "Kolekcja/Aliens.1986.mkv");
    put(root, "Kolekcja/Alien-trailer.mkv");

    const Recognition bagged = known(put(root, "Kolekcja/Alien.1979.mkv"), on);

    same(bagged.identity.title, std::string{"Alien"});
    same(bagged.identity.years.from, std::optional<int>{1979});
    same(bagged.certainty, Certainty::fair);
    ought(bagged.evidence == std::vector<Evidence>{Evidence::name});

    put(root, "Samotny/Alien.1979.mkv");
    put(root, "Samotny/Alien-sample.mkv");

    const Recognition alone = known(root / "Samotny" / "Alien.1979.mkv", on);

    same(alone.identity.title, std::string{"Samotny"});
    ought(alone.evidence == std::vector<Evidence>{Evidence::folder});
}

// NFO z tytułem i rokiem albo z identyfikatorem bazy to już ktoś sprawdził — pewne. Oryginalny
// tytuł wygrywa z przetłumaczonym, bo z rozpoznania powstaje nazwa na dysku. Rok, którego nazwa nie
// ma, przychodzi z premiery. Bez dostawcy XML NFO się nie liczy.
TRIAL("Rozpoznanie: NFO daje pewność, oryginalny tytuł, rok z premiery i identyfikatory") {
    const stdfs::path root = nooked("twa-rozpoznanie-nfo");
    const Library on = film(root);

    const stdfs::path heat = put(root, "heat.1995.720p/heat.1995.720p.mkv").parent_path();
    put(root, "heat.1995.720p/heat.1995.720p.nfo", heated);

    const Recognition read = known(heat, on);

    same(read.identity.title, std::string{"Heat"});
    same(read.certainty, Certainty::high);
    ought(read.evidence == (std::vector<Evidence>{Evidence::name, Evidence::nfo}));

    const std::optional<Recognition> blind = recognition(heat, on, {});

    ought(blind.has_value());
    same(blind->certainty, Certainty::fair);
    ought(blind->evidence == std::vector<Evidence>{Evidence::name});

    const stdfs::path polish = put(root, "Gorączka.mkv");
    put(root, "Gorączka.nfo", "<movie><title>Gorączka</title><premiered>1995-12-15</premiered></movie>");

    const Recognition dated = known(polish, on);

    same(dated.identity.title, std::string{"Gorączka"});
    same(dated.identity.years.from, std::optional<int>{1995});
    same(dated.certainty, Certainty::high);

    const stdfs::path named = put(root, "Heat.1995.mkv");
    put(root, "Heat.1995.nfo", "<movie><title>Heat</title><premiered>1996-02-01</premiered></movie>");

    same(known(named, on).identity.years.from, std::optional<int>{1995});

    const stdfs::path alien = put(root, "Alien/Alien.mkv").parent_path();
    put(root, "Alien/movie.nfo", "<movie><uniqueid type=\"tmdb\">348</uniqueid></movie>");

    const Recognition ided = known(alien, on);

    same(ided.certainty, Certainty::high);
    ought(ided.evidence == (std::vector<Evidence>{Evidence::name, Evidence::ids}));
    ought(!ided.identity.years.from.has_value());

    const stdfs::path titled = put(root, "Rocky/Rocky.mkv").parent_path();
    put(root, "Rocky/movie.nfo", "<movie><title>Rocky</title></movie>");

    const Recognition yearless = known(titled, on);

    same(yearless.certainty, Certainty::low);
    ought(yearless.evidence == (std::vector<Evidence>{Evidence::name, Evidence::nfo}));

    const stdfs::path broken = put(root, "Ronin/Ronin.mkv").parent_path();
    put(root, "Ronin/movie.nfo", "this is not xml <");

    same(known(broken, on).certainty, Certainty::low);
}

// --- Plan -----------------------------------------------------------------------------------------

// Film luzem w korzeniu dostaje katalog z układu, a pliki towarzyszące — napisy w kilku językach,
// NFO, plakat, próbka o tym samym trzonie — idą z nim pod nowym trzonem. Trzon porównuje się bez
// wielkości liter; plik o dłuższym trzonie bez kropki ani myślnika nie jest towarzyszącym.
TRIAL("Plan: film luzem w korzeniu idzie do własnego katalogu z towarzyszącymi") {
    const stdfs::path root = nooked("twa-plan-luzem");

    put(root, "Heat.1995.1080p.BluRay.x264-GRP.mkv");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP.nfo", heated);
    put(root, "Heat.1995.1080p.BluRay.x264-GRP.en.srt");
    put(root, "heat.1995.1080p.bluray.x264-grp.pl.forced.srt");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP-poster.jpg");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP-sample.mkv");
    put(root, "Heat.1995.1080p.BluRay.x264-GRPS.txt");
    put(root, "readme.txt");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Heat.1995.1080p.BluRay.x264-GRP.mkv"});

    const Placement& one = made.placements.front();

    same(slashed(one.to), std::string{"Heat (1995)"});
    same(one.standing, Standing::certain);
    ought(one.recognition.has_value());
    same(told(one.steps), std::string{"made Heat (1995)"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.mkv -> Heat (1995)/Heat (1995).mkv"
                                      " | Heat.1995.1080p.BluRay.x264-GRP-poster.jpg -> Heat (1995)/Heat (1995)-poster.jpg"
                                      " | Heat.1995.1080p.BluRay.x264-GRP-sample.mkv -> Heat (1995)/Heat (1995)-sample.mkv"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.en.srt -> Heat (1995)/Heat (1995).en.srt"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.nfo -> Heat (1995)/Heat (1995).nfo"
                                      " | heat.1995.1080p.bluray.x264-grp.pl.forced.srt -> Heat (1995)/Heat (1995).pl.forced.srt"});
    ought(made.clashes.empty());
}

// Źle nazwany katalog z jednym filmem idzie w całości; w nim wideo i towarzyszące dostają nazwy
// z układu, a kroki w środku mówią już o nowym miejscu. Próbka o innym trzonie zostaje, jak jest.
TRIAL("Plan: źle nazwany katalog idzie w całości, a w nim zmieniają się nazwy") {
    const stdfs::path root = nooked("twa-plan-katalog");

    put(root, "heat.1995.720p/heat.1995.720p.mkv");
    put(root, "heat.1995.720p/heat.1995.720p.en.srt");
    put(root, "heat.1995.720p/sample.mkv");
    put(root, "heat.1995.720p/poster.jpg");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"heat.1995.720p"});

    const Placement& one = made.placements.front();

    same(slashed(one.to), std::string{"heat (1995)"});
    same(one.standing, Standing::doubtful);
    same(told(one.steps), std::string{"heat.1995.720p -> heat (1995)"
                                      " | heat (1995)/heat.1995.720p.mkv -> heat (1995)/heat (1995).mkv"
                                      " | heat (1995)/heat.1995.720p.en.srt -> heat (1995)/heat (1995).en.srt"});
}

// Katalog z dobrą nazwą i źle nazwanym wideo zostaje; zmienia się tylko to, co w środku.
TRIAL("Plan: dobry katalog zostaje, a złe nazwy w środku się zmieniają") {
    const stdfs::path root = nooked("twa-plan-srodek");

    put(root, "Heat (1995)/heat.mkv");
    put(root, "Heat (1995)/heat.pl.srt");

    const Plan made = plan(film(root));

    const Placement& one = made.placements.front();

    same(one.standing, Standing::certain);
    same(told(one.steps), std::string{"Heat (1995)/heat.mkv -> Heat (1995)/Heat (1995).mkv"
                                      " | Heat (1995)/heat.pl.srt -> Heat (1995)/Heat (1995).pl.srt"});
    ought(made.clashes.empty());
}

// Katalog z dwoma filmami to worek: każdy film idzie osobno, do własnego katalogu, a zwiastun
// jednego z nich idzie z nim.
TRIAL("Plan: worek z dwoma filmami rozchodzi się na dwa katalogi") {
    const stdfs::path root = nooked("twa-plan-worek");

    put(root, "Kolekcja/Alien.1979.mkv");
    put(root, "Kolekcja/Alien.1979-trailer.mkv");
    put(root, "Kolekcja/Aliens.1986.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Kolekcja/Alien.1979.mkv | Kolekcja/Aliens.1986.mkv"});

    same(told(at(made, "Kolekcja/Alien.1979.mkv")->steps),
         std::string{"made Alien (1979)"
                     " | Kolekcja/Alien.1979.mkv -> Alien (1979)/Alien (1979).mkv"
                     " | Kolekcja/Alien.1979-trailer.mkv -> Alien (1979)/Alien (1979)-trailer.mkv"});
    same(told(at(made, "Kolekcja/Aliens.1986.mkv")->steps),
         std::string{"made Aliens (1986)"
                     " | Kolekcja/Aliens.1986.mkv -> Aliens (1986)/Aliens (1986).mkv"});
    same(at(made, "Kolekcja/Aliens.1986.mkv")->standing, Standing::doubtful);
    ought(made.clashes.empty());
}

// Film o krótszym trzonie nie bierze drugiego filmu za swój towarzyszący. Film, który w worku już
// leży tam, gdzie chce układ, jest porządny. Film, którego katalog to worek, w którym leży, nie
// zakłada katalogu i nie koliduje z samym sobą — zmienia tylko nazwę.
TRIAL("Plan: w worku film nie zabiera drugiego, a we własnym katalogu tylko zmienia nazwę") {
    const stdfs::path root = nooked("twa-plan-worek-trzon");

    put(root, "Sylwester/Rocky.mkv");
    put(root, "Sylwester/Rocky.II.1979.mkv");
    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Rocky.III.1982.mkv");
    put(root, "Heat (1995)/Heat.1995.720p.mkv");
    put(root, "Heat (1995)/Alien.1979.mkv");

    const Plan made = plan(film(root));

    same(told(at(made, "Sylwester/Rocky.mkv")->steps), std::string{"made Rocky | Sylwester/Rocky.mkv -> Rocky/Rocky.mkv"});
    same(at(made, "Rocky (1976)/Rocky (1976).mkv")->standing, Standing::tidy);
    same(told(at(made, "Heat (1995)/Heat.1995.720p.mkv")->steps),
         std::string{"Heat (1995)/Heat.1995.720p.mkv -> Heat (1995)/Heat (1995).mkv"});
    same(at(made, "Heat (1995)/Heat.1995.720p.mkv")->standing, Standing::doubtful);
    ought(made.clashes.empty());
}

// Film w porządku jest w planie — z pustymi krokami i jako porządny — żeby było widać, że go
// obejrzano; serial w porządku też (L9a). Katalog bez filmu i bez NFO to rzecz nieznana:
// w planie jest, bez rozpoznania i bez kroków. Ukryte (`.twa`) i luźne pliki, które nie są filmem,
// planu nie obchodzą.
TRIAL("Plan: porządny film i serial bez kroków, obcy katalog nieznany") {
    const stdfs::path root = nooked("twa-plan-porzadek");

    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Rocky (1976).nfo", "<movie><title>Rocky</title><year>1976</year></movie>");
    put(root, "Show (2001)/Season 01/Show S01E01.mkv");
    put(root, "Notatki/lista.txt");
    put(root, ".twa/library.json", "{}");
    put(root, "okładka.jpg");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Notatki | Rocky (1976) | Show (2001)"});

    const Placement* show = at(made, "Show (2001)");

    same(show->standing, Standing::tidy);
    ought(show->steps.empty());
    same(show->parts.size(), std::size_t{1});

    const Placement* notes = at(made, "Notatki");

    same(notes->standing, Standing::unknown);
    ought(!notes->recognition.has_value());
    ought(notes->steps.empty());

    const Placement* rocky = at(made, "Rocky (1976)");

    same(rocky->standing, Standing::tidy);
    ought(rocky->steps.empty());
    same(slashed(rocky->to), std::string{"Rocky (1976)"});
    ought(made.clashes.empty());
}

// Dwa źródła do jednego celu to kolizja: obie pozycje stają jako kolidujące, kolizja zna cel i oba
// źródła. Remake o innym roku to inny cel i kolizji nie ma.
TRIAL("Plan: dwa źródła do jednego celu kolidują, remake nie") {
    const stdfs::path root = nooked("twa-plan-kolizja");

    put(root, "Heat.1995.720p.mkv");
    put(root, "Heat.1995.1080p.mkv");
    put(root, "Suspiria.1977.mkv");
    put(root, "Suspiria.2018.mkv");

    const Plan made = plan(film(root));

    same(made.clashes.size(), std::size_t{1});
    same(slashed(made.clashes.front().at), std::string{"Heat (1995)"});
    same(made.clashes.front().from.size(), std::size_t{2});

    same(at(made, "Heat.1995.720p.mkv")->standing, Standing::clashing);
    same(at(made, "Heat.1995.1080p.mkv")->standing, Standing::clashing);
    same(at(made, "Suspiria.1977.mkv")->standing, Standing::doubtful);
    same(at(made, "Suspiria.2018.mkv")->standing, Standing::doubtful);
}

// Cel zajęty przez coś innego: film luzem, którego katalog już stoi, i katalog, którego nowa nazwa
// jest zajęta — każdy sam i oba razem. Porządny film, który tam stoi, porządnym zostaje, a w kolizji
// są tylko przybysze. Cudzy katalog jest zajęty, choć pliku o tej nazwie w nim nie ma — dwa filmy
// w jednym katalogu to worek.
TRIAL("Plan: zajęty cel to kolizja przybyszów, nie gospodarza") {
    const auto clashed = [](const Plan& made) {
        std::vector<std::string> these;

        for (const Clash& one : made.clashes)
            for (const stdfs::path& from : one.from) these.push_back(slashed(one.at) + " <- " + slashed(from));

        return these;
    };

    const stdfs::path loose = nooked("twa-plan-zajete-luzem");

    put(loose, "Heat (1995)/Heat (1995).mkv");
    put(loose, "Heat.1995.2160p.mkv");

    const Plan one = plan(film(loose));

    same(at(one, "Heat (1995)")->standing, Standing::tidy);
    same(at(one, "Heat.1995.2160p.mkv")->standing, Standing::clashing);
    ought(clashed(one) == std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv"});

    const stdfs::path boxed = nooked("twa-plan-zajete-katalog");

    put(boxed, "Heat (1995)/Heat (1995).mkv");
    put(boxed, "Heat.1995.DVDRip/Heat.1995.DVDRip.avi");

    const Plan two = plan(film(boxed));

    same(at(two, "Heat (1995)")->standing, Standing::tidy);
    same(at(two, "Heat.1995.DVDRip")->standing, Standing::clashing);
    ought(clashed(two) == std::vector<std::string>{"Heat (1995) <- Heat.1995.DVDRip"});

    const stdfs::path both = nooked("twa-plan-zajete-oba");

    put(both, "Heat (1995)/Heat (1995).mkv");
    put(both, "Heat.1995.2160p.mkv");
    put(both, "Heat.1995.DVDRip/Heat.1995.DVDRip.avi");

    ought(clashed(plan(film(both))) ==
          (std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv", "Heat (1995) <- Heat.1995.DVDRip"}));

    const stdfs::path other = nooked("twa-plan-zajete-inne");

    put(other, "Heat (1995)/Heat (1995).avi");
    put(other, "Heat.1995.2160p.mkv");

    ought(clashed(plan(film(other))) == std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv"});
}

// Zmiana samej wielkości liter nie jest kolizją. Na systemie plików bez wielkości liter (Windows,
// macOS) `Heat (1995)` już „istnieje", bo to ten sam katalog — rozstrzyga `equivalent`, nie napis;
// na Linuksie celu po prostu nie ma.
TRIAL("Plan: zmiana samej wielkości liter nie jest kolizją") {
    const stdfs::path root = nooked("twa-plan-wielkosc");

    put(root, "heat (1995)/heat (1995).mkv");
    put(root, "heat (1995)/heat (1995).nfo", "<movie><title>Heat</title><year>1995</year></movie>");

    const Plan made = plan(film(root));
    const Placement* one = at(made, "heat (1995)");

    ought(one != nullptr);
    same(one->standing, Standing::certain);
    same(told(one->steps), std::string{"heat (1995) -> Heat (1995)"
                                       " | Heat (1995)/heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                       " | Heat (1995)/heat (1995).nfo -> Heat (1995)/Heat (1995).nfo"});
    ought(made.clashes.empty());
}

// Dowiązanie w korzeniu nie jest filmem biblioteki — plan go nie rusza. Gdzie system nie daje założyć
// dowiązania (Windows bez uprawnień), próba nie ma czego sprawdzić.
TRIAL("Plan: dowiązanie w korzeniu pominięte") {
    const stdfs::path root = nooked("twa-plan-dowiazanie");
    const stdfs::path away = nooked("twa-plan-dowiazanie-cel");

    put(away, "Heat.1995.mkv");

    std::error_code why;

    stdfs::create_symlink(away / "Heat.1995.mkv", root / "Heat.1995.mkv", why);

    if (why) return;

    ought(plan(film(root)).placements.empty());
}

// Zmiana w środku, której cel jest zajęty: dwa pliki w jednym katalogu chcą tej samej nazwy.
TRIAL("Plan: zajęta nazwa w środku katalogu to kolizja") {
    const stdfs::path root = nooked("twa-plan-srodek-zajety");

    put(root, "Heat (1995)/heat.mkv");
    put(root, "Heat (1995)/Heat (1995).pl.srt");
    put(root, "Heat (1995)/heat.pl.srt");

    const Plan made = plan(film(root));

    same(at(made, "Heat (1995)")->standing, Standing::clashing);
    same(made.clashes.size(), std::size_t{1});
}

// Plan niczego nie pisze: spis drzewa przed i po jest ten sam — z czasami zmian.
TRIAL("Plan: niczego nie pisze") {
    const stdfs::path root = nooked("twa-plan-nic");

    put(root, "Heat.1995.1080p.mkv");
    put(root, "Heat.1995.1080p.en.srt");
    put(root, "heat.1995.720p/heat.1995.720p.mkv");
    put(root, "Kolekcja/Alien.1979.mkv");
    put(root, "Kolekcja/Aliens.1986.mkv");
    put(root, "Notatki/lista.txt");

    const auto before = surveyed(root);

    const Plan made = plan(film(root));

    ought(!made.placements.empty());
    same(differed(before, surveyed(root)), std::string{});
    same(made.library.root, root);
}

// Plan idzie za układem biblioteki: ten sam bałagan w układzie Plex i Kodi daje nazwy tych układów.
TRIAL("Plan: nazwy idą za układem biblioteki") {
    const stdfs::path root = nooked("twa-plan-uklad");

    put(root, "Heat.1995.1080p.mkv");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::kodi, Layout::emby, Layout::neutral}) {
        const Library on = film(root, layout);
        const Plan made = plan(on);
        const Placement& one = made.placements.front();

        same(one.to, placed(one.recognition->identity, on));
        same(slashed(std::get<Moved>(one.steps.back()).to),
             slashed(one.to / pathed(named(one.recognition->identity, on, ".mkv"))));
    }
}

// Korzeń z trzystoma filmami luzem, każdy z napisami: każdy film dostaje swoje, a katalog czyta się
// raz — dawniej każdy film czytał go od nowa, żeby znaleźć towarzyszące, czyli kwadrat odczytów.
TRIAL("Plan: trzysta filmów luzem, każdy ze swoimi napisami") {
    const stdfs::path root = nooked("twa-plan-trzysta");

    for (int at = 0; at < 300; ++at) {
        const std::string name = "Film" + std::to_string(at) + ".1990";

        put(root, name + ".mkv");
        put(root, name + ".pl.srt");
    }

    const Plan made = plan(film(root));

    same(made.placements.size(), std::size_t{300});

    same(told(at(made, "Film7.1990.mkv")->steps),
         std::string{"made Film7 (1990) | Film7.1990.mkv -> Film7 (1990)/Film7 (1990).mkv"
                     " | Film7.1990.pl.srt -> Film7 (1990)/Film7 (1990).pl.srt"});

    for (const Placement& one : made.placements) same(one.steps.size(), std::size_t{3});
}

// Towarzyszące idą w porządku nazw, a nie nazw małymi literami — `PL` stoi przed `en`, bo wielka
// litera ma mniejszy bajt.
TRIAL("Plan: towarzyszące w porządku nazw, nie małych liter") {
    const stdfs::path root = nooked("twa-plan-porzadek-nazw");

    put(root, "Heat (1995).mkv");
    put(root, "Heat (1995).en.srt");
    put(root, "Heat (1995).PL.srt");

    const Plan made = plan(film(root));

    same(told(made.placements.front().steps),
         std::string{"made Heat (1995) | Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                     " | Heat (1995).PL.srt -> Heat (1995)/Heat (1995).PL.srt"
                     " | Heat (1995).en.srt -> Heat (1995)/Heat (1995).en.srt"});
}

// --- Unicode i znaczniki ----------------------------------------------------------------------------

// Towarzyszące poznaje się po kluczu nazwy bez wielkości liter Unicode i bez różnicy postaci: napisy
// `żywot…` przy `Żywot…`, „Amélie" rozłożone (jak oddaje macOS) przy złożonym, Hangul rozłożony na
// głoski przy sylabach i znaki łączące w innej kolejności (kropka pod i akcent nad literą, akcent
// i ypogegrammeni) — to ten sam komplet. Dalszy ciąg nazwy zaczyna się po trzonie towarzyszącego,
// choćby trzon miał w bajtach inną długość niż trzon wideo.
TRIAL("Plan: towarzyszące bez wielkości liter Unicode i bez różnicy postaci") {
    const stdfs::path root = nooked("twa-plan-unicode");

    put(root, "Żywot.Briana.1979.mkv");
    put(root, "żywot.briana.1979.pl.srt");
    put(root, "Ame\xCC\x81lie.2001.mkv");
    put(root, "Am\xC3\xA9lie.2001.en.srt");
    put(root, "\xED\x95\x9C\xEA\xB5\xAD.2002.mkv");
    put(root, "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB\xE1\x84\x80\xE1\x85\xAE\xE1\x86\xA8.2002.ko.srt");
    put(root, "Za\xCC\x81\xCC\xA3.2003.mkv");
    put(root, "Za\xCC\xA3\xCC\x81.2003.pl.srt");
    put(root, "Zb\xCC\xA3.2003.de.srt");
    put(root, "\xCE\x92\xCE\xB1\xCD\x85\xCC\x81.2004.mkv");
    put(root, "\xCE\x92\xCE\xB1\xCC\x81\xCD\x85.2004.el.srt");

    const Plan made = plan(film(root));

    same(told(at(made, "Żywot.Briana.1979.mkv")->steps),
         std::string{"made Żywot Briana (1979) | Żywot.Briana.1979.mkv -> Żywot Briana (1979)/Żywot Briana (1979).mkv"
                     " | żywot.briana.1979.pl.srt -> Żywot Briana (1979)/Żywot Briana (1979).pl.srt"});
    same(told(at(made, "Ame\xCC\x81lie.2001.mkv")->steps),
         std::string{"made Ame\xCC\x81lie (2001) | Ame\xCC\x81lie.2001.mkv -> Ame\xCC\x81lie (2001)/Ame\xCC\x81lie (2001).mkv"
                     " | Am\xC3\xA9lie.2001.en.srt -> Ame\xCC\x81lie (2001)/Ame\xCC\x81lie (2001).en.srt"});
    same(told(at(made, "\xED\x95\x9C\xEA\xB5\xAD.2002.mkv")->steps).find(".2002.ko.srt -> \xED\x95\x9C\xEA\xB5\xAD (2002)/"
                                                                       "\xED\x95\x9C\xEA\xB5\xAD (2002).ko.srt") != std::string::npos,
         true);
    same(told(at(made, "Za\xCC\x81\xCC\xA3.2003.mkv")->steps),
         std::string{"made Za\xCC\x81\xCC\xA3 (2003) | Za\xCC\x81\xCC\xA3.2003.mkv -> Za\xCC\x81\xCC\xA3 (2003)/Za\xCC\x81\xCC\xA3 (2003).mkv"
                     " | Za\xCC\xA3\xCC\x81.2003.pl.srt -> Za\xCC\x81\xCC\xA3 (2003)/Za\xCC\x81\xCC\xA3 (2003).pl.srt"});

    // Ypogegrammeni jest znakiem łączącym, a jego mała litera — bazą: klucz sortuje znaki łączące,
    // zanim złoży wielkość, więc obie kolejności akcentów dają jeden trzon.
    ought(told(at(made, "\xCE\x92\xCE\xB1\xCD\x85\xCC\x81.2004.mkv")->steps).find(".2004.el.srt") != std::string::npos);
}

// Znak spoza przedziałów klas łączenia jest bazą, choćby stał tuż za przedziałem: „а" (cyrylica)
// po znaku łączącym nie przeskakuje go przy sortowaniu, więc `Fͅа` i `Fаͅ` to dwa różne trzony.
TRIAL("Plan: litera za przedziałem klas łączenia nie jest znakiem łączącym") {
    const stdfs::path root = nooked("twa-plan-klasy");

    put(root, "F\xCD\x85\xD0\xB0.1990.mkv");
    put(root, "F\xCD\x85\xD0\xB0.1990.pl.srt");
    put(root, "F\xD0\xB0\xCD\x85.1990.en.srt");

    const std::string steps = told(at(plan(film(root)), "F\xCD\x85\xD0\xB0.1990.mkv")->steps);

    ought(steps.find("F\xCD\x85\xD0\xB0.1990.pl.srt ->") != std::string::npos);
    ought(steps.find("F\xD0\xB0\xCD\x85") == std::string::npos);
}

#ifndef _WIN32

// Nazwa, która nie jest UTF-8 — na Linuksie dowolne bajty — ma swój klucz bajt w bajt: jej
// towarzyszący to ten z tymi samymi bajtami, a nie każdy inny „nieczytelny".
TRIAL("Plan: nazwy spoza UTF-8 nie zlewają się w jedną") {
    const stdfs::path root = nooked("twa-plan-bajty");

    put(root, "Film\xFF.1999.mkv");
    put(root, "Film\xFF.1999.pl.srt");
    put(root, "Film\xFE.1999.en.srt");
    put(root, "Kino\xC3(.1999.mkv");
    put(root, "Kino\xC3(.1999.pl.srt");
    put(root, "Kino\xC3\xA8.1999.en.srt");

    const Plan made = plan(film(root));
    const std::string steps = told(at(made, "Film\xFF.1999.mkv")->steps);

    ought(steps.find("Film\xFF.1999.pl.srt ->") != std::string::npos);
    ought(steps.find("Film\xFE") == std::string::npos);

    // Bajt prowadzący bez bajtu ciągu (`\xC3(`) to nie „è" — nawet jeśli bity dałyby się tak złożyć.
    const std::string kino = told(at(made, "Kino\xC3(.1999.mkv")->steps);

    ought(kino.find("Kino\xC3(.1999.pl.srt ->") != std::string::npos);
    ought(kino.find("Kino\xC3\xA8") == std::string::npos);
}

#endif

// Dwa cele różne tylko wielkością liter albo postacią Unicode to jedno miejsce na Windows i macOS,
// a biblioteka bywa dzielona z nimi przez sieć — więc to kolizja także na Linuksie.
TRIAL("Plan: cele różne tylko wielkością liter kolidują") {
    const stdfs::path root = nooked("twa-plan-kolizja-wielkosc");

    put(root, "heat.1995.720p.mkv");
    put(root, "Heat.1995.1080p.mkv");
    put(root, "Ame\xCC\x81lie.2001.mkv");
    put(root, "Am\xC3\xA9lie.2001.DVDRip/Am\xC3\xA9lie.2001.DVDRip.avi");

    const Plan made = plan(film(root));

    same(made.clashes.size(), std::size_t{2});
    same(at(made, "heat.1995.720p.mkv")->standing, Standing::clashing);
    same(at(made, "Heat.1995.1080p.mkv")->standing, Standing::clashing);
    same(at(made, "Ame\xCC\x81lie.2001.mkv")->standing, Standing::clashing);
    same(at(made, "Am\xC3\xA9lie.2001.DVDRip")->standing, Standing::clashing);
}

// Znaczniki dla Plexa i Jellyfina zostają w nazwie z układu: katalog i wideo niosą swoje, a obce
// nawiasy (`[1080p]`) odpadają jak dawniej. Katalog, który ma już nazwę z układu i znacznik, jest
// porządny — dawniej czekałby wiecznie na zmianę nazwy, która zgubiłaby identyfikator.
TRIAL("Plan: znaczniki Plexa i Jellyfina zostają w nazwie") {
    const stdfs::path root = nooked("twa-plan-znaczniki");

    put(root, "heat.1995 [tmdbid-949] [1080p]/heat.mkv");
    put(root, "heat.1995 [tmdbid-949] [1080p]/heat.nfo", heated);
    put(root, "Alien (1979) {tmdb-348}/Alien (1979) {tmdb-348}.mkv");
    put(root, "Alien (1979) {tmdb-348}/Alien (1979) {tmdb-348}.pl.srt");
    put(root, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv");
    put(root, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.en.srt");

    const Plan made = plan(film(root));

    const Placement* heat = at(made, "heat.1995 [tmdbid-949] [1080p]");

    same(slashed(heat->to), std::string{"Heat (1995) [tmdbid-949]"});
    same(told(heat->steps), std::string{"heat.1995 [tmdbid-949] [1080p] -> Heat (1995) [tmdbid-949]"
                                        " | Heat (1995) [tmdbid-949]/heat.mkv -> Heat (1995) [tmdbid-949]/Heat (1995).mkv"
                                        " | Heat (1995) [tmdbid-949]/heat.nfo -> Heat (1995) [tmdbid-949]/Heat (1995).nfo"});

    const Placement* alien = at(made, "Alien (1979) {tmdb-348}");

    same(alien->standing, Standing::tidy);
    ought(alien->steps.empty());

    // Wydanie Plexa to etykieta wersji (L11): w układzie Jellyfina idzie po myślniku, za identyfikatorem.
    same(told(at(made, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv")->steps),
         std::string{"made Rocky (1976)"
                     " | Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv -> Rocky (1976)/Rocky (1976) {imdb-tt0075148} - Director's Cut.mkv"
                     " | Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.en.srt -> Rocky (1976)/Rocky (1976) {imdb-tt0075148} - Director's Cut.en.srt"});
}

// --- Wersje, części i dodatki (L11) -----------------------------------------------------------------

namespace {

std::string clashes_of(const Plan& one) {
    std::string made;

    for (const Clash& each : one.clashes) made += (made.empty() ? "" : " | ") + slashed(each.at);

    return made;
}

}

// **Wersje w jednym katalogu to jeden film.** Dawniej kilka wideo robiło z katalogu worek: wersja
// z etykietą czytała się jako ten sam film i celowała w zajęty plik — kolizja. Katalog z wersjami,
// częścią z napisami, zwiastunem z przyrostkiem i dodatkami w podkatalogach, nazwany jak chce
// Jellyfin, jest porządny.
TRIAL("Plan: wersje w katalogu Jellyfina to jeden porządny film") {
    const stdfs::path root = nooked("twa-plan-wersje");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.pl.srt");
    put(root, "Heat (1995)/Heat (1995) - 2160p.mkv");
    put(root, "Heat (1995)/Heat (1995)-trailer.mkv");
    put(root, "Heat (1995)/Trailers/Teaser.mkv");
    put(root, "Heat (1995)/Featurettes/Making of.mkv");
    put(root, "Heat (1995)/Making of-behindthescenes.mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Heat (1995)"});
    same(at(made, "Heat (1995)")->standing, Standing::tidy);
    ought(made.clashes.empty());
}

// Etykieta przechodzi między zapisami: w Pleksie `{edition-…}` przed rozszerzeniem, gdzie indziej po
// myślniku — a towarzyszące jadą za swoją wersją, nie za główną, choć zaczynają się i od niej.
TRIAL("Plan: etykieta wersji według układu, towarzyszące za swoją wersją") {
    const stdfs::path root = nooked("twa-plan-wydania");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995).pl.srt");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.pl.srt");

    const Plan plex = plan(film(root, Layout::plex));

    same(told(at(plex, "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) - Director's Cut.mkv -> Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv"
                     " | Heat (1995)/Heat (1995) - Director's Cut.pl.srt -> Heat (1995)/Heat (1995) {edition-Director's Cut}.pl.srt"});

    const stdfs::path back = nooked("twa-plan-wydania-plex");

    put(back, "Heat (1995)/Heat (1995).mkv");
    put(back, "Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv");

    same(told(at(plan(film(back)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});

    ought(plan(film(back, Layout::plex)).placements.front().steps.empty());
}

// Katalog z bałaganu z wersjami: podstawą jest nazwa katalogu (każda wersja się nią zaczyna, jak każe
// Jellyfin), więc katalog i obie wersje dostają nazwy z układu, a etykieta zostaje.
TRIAL("Plan: wersje w źle nazwanym katalogu idą razem pod nazwę z układu") {
    const stdfs::path root = nooked("twa-plan-wersje-balagan");

    put(root, "Heat 1995 [1080p]/Heat 1995 [1080p].mkv");
    put(root, "Heat 1995 [1080p]/Heat 1995 [1080p] - Directors Cut.mkv");

    const Plan made = plan(film(root));

    same(told(at(made, "Heat 1995 [1080p]")->steps),
         std::string{"Heat 1995 [1080p] -> Heat (1995)"
                     " | Heat (1995)/Heat 1995 [1080p].mkv -> Heat (1995)/Heat (1995).mkv"
                     " | Heat (1995)/Heat 1995 [1080p] - Directors Cut.mkv -> Heat (1995)/Heat (1995) - Directors Cut.mkv"});
    ought(made.clashes.empty());
}

// Części: `cd1`, `.pt2`, `disc a` — w każdym układzie ` - partN`, z napisami za swoją częścią.
// Wersja z częściami zostaje przy swoich nazwach, bo żaden serwer nie mówi, jak je razem zapisać.
TRIAL("Plan: części dostają ` - partN`, wersja z częściami zostaje") {
    const stdfs::path root = nooked("twa-plan-czesci");

    put(root, "Heat (1995)/Heat (1995)-cd1.mkv");
    put(root, "Heat (1995)/Heat (1995)-cd1.pl.srt");
    put(root, "Heat (1995)/Heat (1995)-cd2.mkv");
    put(root, "Heat (1995)/Heat (1995) - DC - part1.mkv");
    put(root, "Heat (1995)/Heat (1995) - DC - part2.mkv");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::kodi}) {
        const Plan made = plan(film(root, layout));

        same(told(at(made, "Heat (1995)")->steps),
             std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                         " | Heat (1995)/Heat (1995)-cd1.pl.srt -> Heat (1995)/Heat (1995) - part1.pl.srt"
                         " | Heat (1995)/Heat (1995)-cd2.mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
        ought(made.clashes.empty());
    }

    const stdfs::path letters = nooked("twa-plan-czesci-litery");

    put(letters, "Alien (1979)/Alien (1979).disc a.mkv");
    put(letters, "Alien (1979)/Alien (1979).disc b.mkv");

    same(told(at(plan(film(letters)), "Alien (1979)")->steps),
         std::string{"Alien (1979)/Alien (1979).disc a.mkv -> Alien (1979)/Alien (1979) - part1.mkv"
                     " | Alien (1979)/Alien (1979).disc b.mkv -> Alien (1979)/Alien (1979) - part2.mkv"});
}

// **Część robi rodzeństwo.** „…Part 2 (2011)" to tytuł; `cd1` i `cd3` bez `cd2` to nie części, tylko
// dwie wersje pod swoimi etykietami; samotne `Part 2` luzem jest kawałkiem tytułu.
TRIAL("Plan: część bez rodzeństwa albo z dziurą zostaje w nazwie") {
    const stdfs::path root = nooked("twa-plan-czesci-pulapki");

    put(root, "Harry Potter and the Deathly Hallows Part 2 (2011)/Harry Potter and the Deathly Hallows Part 2 (2011).mkv");
    put(root, "Heat (1995)/Heat (1995) - cd1.mkv");
    put(root, "Heat (1995)/Heat (1995) - cd3.mkv");
    put(root, "Kill.Bill.Vol.2.2004.Part.2.mkv");

    const Plan made = plan(film(root));

    same(at(made, "Harry Potter and the Deathly Hallows Part 2 (2011)")->standing, Standing::tidy);
    same(at(made, "Heat (1995)")->standing, Standing::tidy);
    ought(made.clashes.empty());

    const Placement* bill = at(made, "Kill.Bill.Vol.2.2004.Part.2.mkv");

    ought(bill != nullptr && bill->recognition.has_value());

    if (bill != nullptr && bill->recognition) same(bill->recognition->identity.title, std::string{"Kill Bill Vol 2"});
}

// Wersje w worku i luzem w korzeniu to jedna pozycja: źródłem pierwsze wideo, reszta w `along`,
// i wszystko jedzie do jednego katalogu — bez kolizji między wersjami. Soczewka widzi każde wideo.
TRIAL("Plan: wersje w worku i w korzeniu jadą razem") {
    const stdfs::path root = nooked("twa-plan-wersje-worek");

    put(root, "Filmy/Heat (1995).mkv");
    put(root, "Filmy/Heat (1995) - Director's Cut.mkv");
    put(root, "Filmy/Alien (1979).mkv");
    put(root, "Rocky (1976) - pt1.avi");
    put(root, "Rocky (1976) - pt2.avi");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"Filmy/Alien (1979).mkv | Filmy/Heat (1995).mkv | Rocky (1976) - pt1.avi"});
    ought(made.clashes.empty());

    const Placement* heat = at(made, "Filmy/Heat (1995).mkv");

    same(told(heat->steps), std::string{"made Heat (1995)"
                                        " | Filmy/Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                        " | Filmy/Heat (1995) - Director's Cut.mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});
    same(heat->along.size(), std::size_t{1});

    same(told(at(made, "Rocky (1976) - pt1.avi")->steps),
         std::string{"made Rocky (1976)"
                     " | Rocky (1976) - pt1.avi -> Rocky (1976)/Rocky (1976) - part1.avi"
                     " | Rocky (1976) - pt2.avi -> Rocky (1976)/Rocky (1976) - part2.avi"});

    std::string seen;

    for (const Judgment& one : judged(made)) seen += (seen.empty() ? "" : " | ") + slashed(one.from);

    same(seen, std::string{"Filmy/Alien (1979).mkv | Filmy/Heat (1995).mkv | Filmy/Heat (1995) - Director's Cut.mkv"
                           " | Rocky (1976) - pt1.avi | Rocky (1976) - pt2.avi"});
}

// Dodatki z przyrostkiem nie są drugim filmem, a grupa wydająca za znacznikiem wydania (`x264-SHORT`)
// dodatkiem nie jest. Dwa wideo, które dostałyby tę samą nazwę, idą osobno — kolizją, jak dawniej.
TRIAL("Plan: przyrostki dodatków, grupa wydająca i nierozróżnialne wideo") {
    const stdfs::path root = nooked("twa-plan-dodatki");

    put(root, "Alien (1979)/Alien (1979).mkv");
    put(root, "Alien (1979)/Alien (1979)-featurette.mkv");
    put(root, "Alien (1979)/Ridley-interview.mkv");
    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Scene.mkv");
    put(root, "Some.Movie.2010.1080p.x264-SHORT.mkv");
    put(root, "Heat (1995)/Heat.1995.mkv");
    put(root, "Heat (1995)/Heat.1995.DVDRip.mkv");

    const Plan made = plan(film(root));

    same(at(made, "Alien (1979)")->standing, Standing::tidy);
    ought(at(made, "Some.Movie.2010.1080p.x264-SHORT.mkv") != nullptr);

    // Samą nazwą dodatkiem są tylko zwiastun i próbka — `Scene.mkv` to film, więc katalog jest workiem.
    ought(at(made, "Rocky (1976)/Scene.mkv") != nullptr);
    ought(at(made, "Heat (1995)/Heat.1995.mkv") != nullptr);
    ought(at(made, "Heat (1995)/Heat.1995.DVDRip.mkv") != nullptr);
    same(clashes_of(made), std::string{"Heat (1995)"});
}

// Skan oddaje wersje i dodatki filmu w katalogu: główna pierwsza, dalej po etykiecie, części po kolei;
// dodatki z przyrostków i z katalogów dodatków, z rodzajem.
TRIAL("Skan: wersje, części i dodatki filmu") {
    const stdfs::path root = nooked("twa-skan-wersje");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut - part2.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut - part1.mkv");
    put(root, "Heat (1995)/Heat (1995) - 2160p.mkv");
    put(root, "Heat (1995)/Heat (1995)-trailer.mkv");
    put(root, "Heat (1995)/Trailers/Teaser.mkv");
    put(root, "Heat (1995)/Featurettes/Making of.mkv");
    put(root, "Heat (1995)/Featurettes/notes.txt");
    put(root, "Heat (1995)/Shortsighted/Other film.mkv");

    const std::vector<Item> items = scanned(root, film(root), coded());

    same(items.size(), std::size_t{1});

    if (items.size() != 1) return;

    const Item& heat = items.front();

    same(slashed(heat.content.lexically_relative(root)), std::string{"Heat (1995)/Heat (1995).mkv"});
    same(heat.cuts.size(), std::size_t{3});

    if (heat.cuts.size() == 3) {
        same(heat.cuts[0].label, std::string{});
        same(heat.cuts[1].label, std::string{"2160p"});
        same(heat.cuts[2].label, std::string{"Director's Cut"});
        same(heat.cuts[2].parts.size(), std::size_t{2});

        if (heat.cuts[2].parts.size() == 2)
            same(slashed(heat.cuts[2].parts[0].filename()), std::string{"Heat (1995) - Director's Cut - part1.mkv"});
    }

    same(heat.extras.size(), std::size_t{3});

    if (heat.extras.size() == 3) {
        same(slashed(heat.extras[0].path.lexically_relative(root)), std::string{"Heat (1995)/Featurettes/Making of.mkv"});
        ought(heat.extras[0].kind == Bonus::featurette);
        ought(heat.extras[1].kind == Bonus::trailer);
        ought(heat.extras[2].kind == Bonus::trailer);
    }
}

// **Granice rozbioru**, każda ze swoim powodem: numer części ma do trzech cyfr (`part01`); przed słowem
// części nie stoi litera (`Concept1` to etykieta, nie część), ale może nie stać nic (`CD1.avi`,
// `CD2.avi` — sam numer części); litery części to a–d (`disc e` zostaje etykietą); sama spacja nie
// oddziela etykiety (`Heat (1995) Director's Cut` to inny film w worku); etykieta w nawiasie
// kwadratowym traci nawias.
TRIAL("Plan: granice rozbioru nazwy wersji i części") {
    const auto steps_of = [](const std::vector<std::string>& files) {
        const stdfs::path root = nooked("twa-plan-granice");

        for (const std::string& one : files) put(root, "Heat (1995)/" + one);

        const Plan made = plan(film(root));

        std::string all = clashes_of(made).empty() ? "" : "clash " + clashes_of(made);

        for (const Placement& one : made.placements)
            if (!one.steps.empty()) all += (all.empty() ? "" : " | ") + told(one.steps);

        return all;
    };

    same(steps_of({"Heat (1995) - part01.mkv", "Heat (1995) - part02.mkv"}),
         std::string{"Heat (1995)/Heat (1995) - part01.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995)/Heat (1995) - part02.mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
    same(steps_of({"Heat (1995) - Concept1.mkv"}), std::string{});
    same(steps_of({"CD1.avi", "CD2.avi"}), std::string{"Heat (1995)/CD1.avi -> Heat (1995)/Heat (1995) - part1.avi"
                                                       " | Heat (1995)/CD2.avi -> Heat (1995)/Heat (1995) - part2.avi"});
    same(steps_of({"Heat (1995).disc a.mkv", "Heat (1995).disc b.mkv", "Heat (1995).disc e.mkv"}),
         std::string{"Heat (1995)/Heat (1995).disc a.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995)/Heat (1995).disc b.mkv -> Heat (1995)/Heat (1995) - part2.mkv"
                     " | Heat (1995)/Heat (1995).disc e.mkv -> Heat (1995)/Heat (1995) - disc e.mkv"});
    same(steps_of({"Heat (1995).mkv", "Heat (1995) Director's Cut.mkv"}),
         std::string{"clash Heat (1995) | Heat (1995)/Heat (1995) Director's Cut.mkv -> Heat (1995)/Heat (1995).mkv"});
    same(steps_of({"Heat (1995) [Director's Cut].mkv"}),
         std::string{"Heat (1995)/Heat (1995) [Director's Cut].mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});
}

// **Rodzeństwo części, liczone uczciwie**: samotne `cd1` to etykieta; części obok wersji bez numeru
// też — rząd 1…n musi być cały. Etykieta po kropce to wersja (tak czyta ją Jellyfin), a przyrostek
// dodatku po kropce działa tylko dla zwiastuna i próbki.
TRIAL("Plan: samotna część, część obok całości i etykieta po kropce") {
    const auto steps_of = [](const std::vector<std::string>& files) {
        const stdfs::path root = nooked("twa-plan-rodzenstwo");

        for (const std::string& one : files) put(root, "Heat (1995)/" + one);

        std::string all;

        for (const Placement& one : plan(film(root)).placements)
            if (!one.steps.empty()) all += (all.empty() ? "" : " | ") + told(one.steps);

        return all;
    };

    same(steps_of({"Heat (1995)-cd1.mkv"}), std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - cd1.mkv"});
    same(steps_of({"Heat (1995).mkv", "Heat (1995)-cd1.mkv", "Heat (1995)-cd2.mkv"}),
         std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - cd1.mkv"
                     " | Heat (1995)/Heat (1995)-cd2.mkv -> Heat (1995)/Heat (1995) - cd2.mkv"});
    same(steps_of({"Heat (1995).mkv", "Heat (1995).featurette.mkv"}),
         std::string{"Heat (1995)/Heat (1995).featurette.mkv -> Heat (1995)/Heat (1995) - featurette.mkv"});
}

// Dwie wersje, którym zostałaby jedna nazwa, idą osobno — inaczej jedna nadpisałaby drugą bez
// kolizji. Towarzyszący pasujący do wideo o równym trzonie jedzie raz, z pierwszym; pasujący do
// dłuższego — z nim. Tytuł spoza wersji przy zgadniętej podstawie zostaje osobnym filmem.
TRIAL("Plan: nierozróżnialne wersje, towarzyszące przy równych trzonach, podstawa zgadnięta") {
    const stdfs::path same_name = nooked("twa-plan-jedna-nazwa");

    put(same_name, "Heat (1995)/Heat (1995) - DC.mkv");
    put(same_name, "Heat (1995)/Heat (1995).DC.mkv");

    same(clashes_of(plan(film(same_name))), std::string{"Heat (1995)"});

    // Luzem w korzeniu cel jeszcze nie istnieje, więc tylko rozdzielenie chroni przed nadpisaniem.
    const stdfs::path loose_name = nooked("twa-plan-jedna-nazwa-luzem");

    put(loose_name, "Heat (1995) - DC.mkv");
    put(loose_name, "Heat (1995) [DC].mkv");

    same(clashes_of(plan(film(loose_name))), std::string{"Heat (1995)"});

    const stdfs::path equal = nooked("twa-plan-rowne-trzony");

    put(equal, "Heat 1995/Heat 1995.mkv");
    put(equal, "Heat 1995/Heat 1995.avi");
    put(equal, "Heat 1995/Heat 1995.srt");

    same(told(at(plan(film(equal)), "Heat 1995")->steps),
         std::string{"Heat 1995 -> Heat (1995)"
                     " | Heat (1995)/Heat 1995.avi -> Heat (1995)/Heat (1995).avi"
                     " | Heat (1995)/Heat 1995.srt -> Heat (1995)/Heat (1995).srt"
                     " | Heat (1995)/Heat 1995.mkv -> Heat (1995)/Heat (1995).mkv"});

    const stdfs::path dashed = nooked("twa-plan-wersja-myslnik");

    put(dashed, "Heat (1995)/Heat (1995).mkv");
    put(dashed, "Heat (1995)/Heat (1995)-DC.mkv");
    put(dashed, "Heat (1995)/Heat (1995)-DC.pl.srt");

    same(told(at(plan(film(dashed)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995)-DC.mkv -> Heat (1995)/Heat (1995) - DC.mkv"
                     " | Heat (1995)/Heat (1995)-DC.pl.srt -> Heat (1995)/Heat (1995) - DC.pl.srt"});

    const stdfs::path guessed = nooked("twa-plan-podstawa-zgadnieta");

    put(guessed, "Kill Bill/Kill.Bill.Vol.2.2004.Part.2.mkv");
    put(guessed, "Kill Bill/Kill.Bill.Vol.2.2004.avi");

    same(froms(plan(film(guessed))), std::string{"Kill Bill/Kill.Bill.Vol.2.2004.Part.2.mkv | Kill Bill/Kill.Bill.Vol.2.2004.avi"});
}

// Rozpoznanie wersji: w katalogu filmu wersja mówi katalogiem; w worku — swoją podstawą, bez etykiety,
// więc rok w etykiecie (`2009 Remaster`) nie udaje roku filmu, a pewność jest jak dla nazwy porządnej.
TRIAL("Rozpoznanie: wersja w katalogu filmu i w worku") {
    const stdfs::path root = nooked("twa-rozpoznanie-wersje");

    const stdfs::path inside = put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");

    put(root, "Heat (1995)/Heat (1995).mkv");

    const Recognition one = known(inside, film(root));

    ought(one.evidence == std::vector<Evidence>{Evidence::folder});

    const stdfs::path bagged = put(root, "Filmy/Heat (1995) - 2009 Remaster.mkv");

    put(root, "Filmy/Alien (1979).mkv");

    const Recognition two = known(bagged, film(root));

    same(two.identity.title, std::string{"Heat"});
    ought(two.identity.years.from == std::optional<int>{1995});
    ought(two.certainty == Certainty::high);
}

// --- Dodatki i zatory według układu (L11c) ----------------------------------------------------------

namespace {

std::string extras_steps(const std::vector<std::string>& files, Layout layout) {
    const stdfs::path root = nooked("twa-plan-dodatki-uklad");

    for (const std::string& one : files) put(root, "Heat (1995)/" + one);

    const Plan made = plan(film(root, layout));
    const Placement* heat = at(made, "Heat (1995)");

    return heat == nullptr ? std::string{"?"} : told(heat->steps);
}

}

// **Dodatki idą tam, gdzie serwer z układu je zobaczy — i tylko te** (decyzja Huberta). Plex zna
// osiem przyrostków po myślniku: `-deletedscene` staje się `-deleted`, klip i `extras` idą do „inne",
// zwiastun po kropce dostaje myślnik. Jellyfin widzi wszystko. Próbki zostają zawsze.
TRIAL("Plan: dodatki w Pleksie i w Jellyfinie") {
    // Napisy zwiastuna jadą za nim; sam `trailer.mkv` Plex zna tylko w katalogu; theme-music to nie dodatek.
    const std::vector<std::string> files{"Heat (1995).mkv", "Heat (1995).trailer.mkv", "Heat (1995).trailer.srt",
                                         "Making of-deletedscene.mkv", "Teaser-clip.mkv", "trailer.mkv", "extras/x.mkv",
                                         "Samples/s.mkv", "theme-music/t.mp3"};

    same(extras_steps(files, Layout::plex),
         std::string{"made Heat (1995)/Trailers"
                     " | Heat (1995)/Heat (1995).trailer.mkv -> Heat (1995)/Heat (1995)-trailer.mkv"
                     " | Heat (1995)/Heat (1995).trailer.srt -> Heat (1995)/Heat (1995)-trailer.srt"
                     " | Heat (1995)/Making of-deletedscene.mkv -> Heat (1995)/Making of-deleted.mkv"
                     " | Heat (1995)/Teaser-clip.mkv -> Heat (1995)/Teaser-other.mkv"
                     " | Heat (1995)/trailer.mkv -> Heat (1995)/Trailers/trailer.mkv"
                     " | Heat (1995)/extras -> Heat (1995)/Other"});
    same(extras_steps(files, Layout::jellyfin), std::string{});
    same(extras_steps({"Heat (1995).mkv", "theme-music/t.mp3", "backdrops/b.mkv"}, Layout::plex), std::string{});
    same(extras_steps(files, Layout::neutral), std::string{});

    // Katalog docelowy, który już stoi, zostaje nietknięty: scalanie to nie przemianowanie.
    same(extras_steps({"Heat (1995).mkv", "extras/x.mkv", "Other/y.mkv"}, Layout::plex), std::string{});
}

// Kodi widzi tylko `Extras`: katalogi dodatków idą do środka pod własnymi nazwami, a dodatki
// z przyrostkiem — bez niego; zwiastun po myślniku Kodi zna. Istniejące `extras` bierzemy, jakie jest.
TRIAL("Plan: dodatki w Kodi i w Emby") {
    same(extras_steps({"Heat (1995).mkv", "Heat (1995)-trailer.mkv", "Trailers/t.mkv", "Featurettes/f.mkv",
                       "Making of-featurette.mkv"},
                      Layout::kodi),
         std::string{"made Heat (1995)/Extras"
                     " | Heat (1995)/Making of-featurette.mkv -> Heat (1995)/Extras/Making of.mkv"
                     " | Heat (1995)/Featurettes -> Heat (1995)/Extras/Featurettes"
                     " | Heat (1995)/Trailers -> Heat (1995)/Extras/Trailers"});
    same(extras_steps({"Heat (1995).mkv", "Making of-featurette.mkv", "extras/x.mkv"}, Layout::kodi),
         std::string{"Heat (1995)/Making of-featurette.mkv -> Heat (1995)/extras/Making of.mkv"});

    // Próbki zostają, obrazek z przyrostkiem dodatku to nie dodatek, a katalog idzie do istniejącego `extras`.
    same(extras_steps({"Heat (1995).mkv", "Heat (1995)-featurette.jpg", "Samples/s.mkv", "extras/x.mkv", "Trailers/t.mkv"},
                      Layout::kodi),
         std::string{"Heat (1995)/Trailers -> Heat (1995)/extras/Trailers"});

    // Emby zna katalogi i zwiastun po myślniku: `Other` idzie do `Extras`, featurette — do swojego katalogu.
    same(extras_steps({"Heat (1995).mkv", "Heat (1995)-trailer.mkv", "Other/o.mkv", "Making of-featurette.mkv"}, Layout::emby),
         std::string{"made Heat (1995)/Featurettes"
                     " | Heat (1995)/Making of-featurette.mkv -> Heat (1995)/Featurettes/Making of.mkv"
                     " | Heat (1995)/Other -> Heat (1995)/Extras"});

    // Zwiastun po kropce dostaje myślnik; klip idzie do `Extras`; nowy katalog powstaje raz.
    same(extras_steps({"Heat (1995).mkv", "Heat (1995).trailer.mkv", "A-featurette.mkv", "B-featurette.mkv", "Teaser-clip.mkv"},
                      Layout::emby),
         std::string{"made Heat (1995)/Featurettes | made Heat (1995)/Extras"
                     " | Heat (1995)/Heat (1995).trailer.mkv -> Heat (1995)/Heat (1995)-trailer.mkv"
                     " | Heat (1995)/A-featurette.mkv -> Heat (1995)/Featurettes/A.mkv"
                     " | Heat (1995)/B-featurette.mkv -> Heat (1995)/Featurettes/B.mkv"
                     " | Heat (1995)/Teaser-clip.mkv -> Heat (1995)/Extras/Teaser.mkv"});
}

// **Zatory Pleksa**: więcej niż osiem części albo części w różnych formatach — pozycja jest wątpliwa,
// także gdy nazwy są już dobre. W Jellyfinie tych granic nie ma.
TRIAL("Plan: zatory Pleksa przy częściach") {
    const stdfs::path many = nooked("twa-plan-zatory-wiele");

    for (int at = 1; at <= 9; ++at) put(many, "Heat (1995)/Heat (1995) - part" + std::to_string(at) + ".mkv");

    const Plan plex = plan(film(many, Layout::plex));

    same(at(plex, "Heat (1995)")->standing, Standing::doubtful);
    ought(at(plex, "Heat (1995)")->doubts == std::vector<Doubt>{Doubt::parts_many});
    same(at(plan(film(many)), "Heat (1995)")->standing, Standing::tidy);

    const stdfs::path mixed = nooked("twa-plan-zatory-formaty");

    put(mixed, "Heat (1995)/Heat (1995) - part1.mkv");
    put(mixed, "Heat (1995)/Heat (1995) - part2.avi");

    ought(at(plan(film(mixed, Layout::plex)), "Heat (1995)")->doubts == std::vector<Doubt>{Doubt::parts_mixed});
    ought(at(plan(film(mixed)), "Heat (1995)")->doubts.empty());
}

// **Wrzucanie z wersjami** (L8 z L11c): katalog z wersjami wchodzi pod nazwy z układu, a wersje
// wskazane razem jadą jako jedna pozycja do jednego katalogu.
TRIAL("Plan: wrzucanie wersji katalogiem i luzem") {
    const stdfs::path root = nooked("twa-wrzut-wersje-cel");
    const stdfs::path away = nooked("twa-wrzut-wersje-zrodlo");

    const stdfs::path folder = away / "Heat (1995)";

    put(away, "Heat (1995)/Heat (1995).mkv");
    put(away, "Heat (1995)/Heat (1995).Directors Cut.mkv");

    const stdfs::path main = put(away, "Alien (1979).mkv");
    const stdfs::path cut = put(away, "Alien (1979) - Directors Cut.mkv");

    put(away, "Alien (1979) - Directors Cut.pl.srt");

    const Plan made = dropped(film(root), {folder, main, cut}, root, false, coded()).await();

    same(made.placements.size(), std::size_t{2});

    std::string all;

    for (const Placement& one : made.placements)
        for (const Step& step : one.steps)
            if (const auto* file = std::get_if<Brought>(&step))
                all += (all.empty() ? "" : " | ") + slashed(file->at);

    same(all, std::string{"Alien (1979)/Alien (1979) - Directors Cut.mkv | Alien (1979)/Alien (1979) - Directors Cut.pl.srt"
                          " | Alien (1979)/Alien (1979).mkv"
                          " | Heat (1995)/Heat (1995) - Directors Cut.mkv | Heat (1995)/Heat (1995).mkv"});
    ought(made.clashes.empty());
}

// Wrzucony katalog z dodatkiem, którego serwer nie zobaczy: katalog dodatków powstaje zaraz za
// katalogiem pozycji. Wersje do potwierdzenia, wskazane razem, lądują tak, jak są — obie.
TRIAL("Plan: wrzucanie z dodatkami i wersje tak, jak są") {
    const stdfs::path root = nooked("twa-wrzut-dodatki-cel");
    const stdfs::path away = nooked("twa-wrzut-dodatki-zrodlo");

    const stdfs::path folder = away / "Heat (1995)";

    put(away, "Heat (1995)/Heat (1995).mkv");
    put(away, "Heat (1995)/Making of-featurette.mkv");

    const Plan made = dropped(film(root, Layout::emby), {folder}, root, false, coded()).await();

    same(made.placements.size(), std::size_t{1});

    const std::vector<Step>& steps = made.placements.front().steps;


    ought(steps.size() >= 2 && steps[0] == Step{Made{pathed("Heat (1995)")}} && steps[1] == Step{Made{pathed("Heat (1995)/Featurettes")}});
    ought(std::find(steps.begin(), steps.end(),
                    Step{Brought{folder / "Making of-featurette.mkv", pathed("Heat (1995)/Featurettes/Making of.mkv"), false}}) !=
          steps.end());

    const stdfs::path loose = nooked("twa-wrzut-wersje-jak-sa");

    const stdfs::path main = put(loose, "Heat 1995/Heat 1995.mkv");
    const stdfs::path cut = put(loose, "Heat 1995/Heat 1995 - DC.mkv");

    const Plan asis = dropped(film(root), {main, cut}, root, false, coded()).await();

    same(asis.placements.size(), std::size_t{1});

    std::string all;

    for (const Step& step : asis.placements.front().steps)
        if (const auto* file = std::get_if<Brought>(&step)) all += (all.empty() ? "" : " | ") + slashed(file->at);

    same(all, std::string{"Heat 1995.mkv | Heat 1995 - DC.mkv"});
}

// **Katalogi systemowe NAS-a i systemu** nie są pozycjami: kosze, miniatury i migawki Synology i QNAP,
// kosz i indeks Windows, `lost+found`. Film, którego nazwa zaczyna się od `#`, jest filmem.
TRIAL("Plan: katalogi systemowe NAS-a pomija, film od # nie") {
    const stdfs::path root = nooked("twa-plan-nas");

    put(root, "#recycle/Old (1990)/Old (1990).mkv");
    put(root, "@eaDir/Heat (1995)/SYNOINDEX_MEDIA_INFO");
    put(root, "@Recycle/x.mkv");
    put(root, "#snapshot/y.mkv");
    put(root, "$RECYCLE.BIN/z.mkv");
    put(root, "System Volume Information/w.mkv");
    put(root, "lost+found/v.mkv");
    put(root, "Thumbs.db");
    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/@eaDir/Heat (1995).mkv@SynoEAStream");
    put(root, "#Alive (2020)/#Alive (2020).mkv");

    const Plan made = plan(film(root));

    same(froms(made), std::string{"#Alive (2020) | Heat (1995)"});
    same(at(made, "Heat (1995)")->standing, Standing::tidy);

    const std::vector<Item> items = scanned(root, film(root), coded());

    std::string names;

    for (const Item& one : items) names += (names.empty() ? "" : " | ") + slashed(one.path.filename());

    same(names, std::string{"#Alive (2020) | Heat (1995)"});
}

// --- Płyty w podkatalogach (L11d) ---------------------------------------------------------------

// Układ z czasów CD: film rozbity na podkatalogi płyt. Części idą do katalogu filmu jako ` - partN`
// z napisami swojej płyty; pusty po tym podkatalog do kosza, a ten, w którym coś zostało, stoi.
TRIAL("Plan: płyty w podkatalogach idą do katalogu filmu, puste do kosza") {
    const stdfs::path root = nooked("twa-plan-plyty");

    put(root, "Heat (1995)/CD1/heat-a.avi");
    put(root, "Heat (1995)/CD1/heat-a.srt");
    put(root, "Heat (1995)/CD2/heat-b.avi");
    put(root, "Heat (1995)/CD2/heat-b.srt");
    put(root, "Heat (1995)/CD2/okladka.jpg");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::emby, Layout::kodi}) {
        const Plan made = plan(film(root, layout));
        const Placement* heat = at(made, "Heat (1995)");

        ought(heat != nullptr);

        if (heat == nullptr) continue;

        same(told(heat->steps), std::string{"Heat (1995)/CD1/heat-a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                                            " | Heat (1995)/CD1/heat-a.srt -> Heat (1995)/Heat (1995) - part1.srt"
                                            " | Heat (1995)/CD2/heat-b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                                            " | Heat (1995)/CD2/heat-b.srt -> Heat (1995)/Heat (1995) - part2.srt"
                                            " | trash Heat (1995)/CD1"});
        same(heat->standing, Standing::certain);
        ought(made.clashes.empty());
    }

    // Katalog pod nazwą z układu: kroki w środku mówią już o nowym miejscu.
    const stdfs::path other = nooked("twa-plan-plyty-nazwa");

    put(other, "Heat.1995.dvdrip/Disc 1/a.avi");
    put(other, "Heat.1995.dvdrip/Disc 2/b.avi");

    same(told(at(plan(film(other)), "Heat.1995.dvdrip")->steps),
         std::string{"Heat.1995.dvdrip -> Heat (1995)"
                     " | Heat (1995)/Disc 1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/Disc 2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/Disc 1 | trash Heat (1995)/Disc 2"});
}

// Płyty są płytami tylko w pełnym rzędzie, z jednym filmem w każdej i pod nazwą, która cała jest
// znacznikiem. Inaczej katalog zostaje, jaki był — nieznany, bo filmu na wierzchu nie ma.
TRIAL("Plan: płyty tylko w pełnym rzędzie, po jednym filmie, pod samym znacznikiem") {
    const stdfs::path root = nooked("twa-plan-plyty-nie");

    put(root, "Dziura (1990)/CD1/a.avi");
    put(root, "Dziura (1990)/CD3/c.avi");
    put(root, "Jedna (1991)/CD1/a.avi");
    put(root, "Dwa (1992)/CD1/a.avi");
    put(root, "Dwa (1992)/CD1/b.avi");
    put(root, "Dwa (1992)/CD2/c.avi");
    put(root, "Nazwa (1993)/Nazwa CD1/a.avi");
    put(root, "Nazwa (1993)/Nazwa CD2/b.avi");
    put(root, "Liczby (1994)/1/a.avi");
    put(root, "Liczby (1994)/2/b.avi");
    put(root, "Pusta (1995)/CD1/a.avi");
    put(root, "Pusta (1995)/CD2/okladka.jpg");

    const Plan made = plan(film(root));

    for (const char* name : {"Dziura (1990)", "Jedna (1991)", "Dwa (1992)", "Nazwa (1993)", "Liczby (1994)", "Pusta (1995)"}) {
        const Placement* one = at(made, name);

        ought(one != nullptr);

        if (one != nullptr) {
            same(one->standing, Standing::unknown);
            ought(one->steps.empty());
        }
    }

    // Dodatek w płycie się nie liczy — próbka jedzie z płytą jak towarzyszący. Plik o nazwie płyty
    // płytą nie jest i rzędu nie psuje.
    const stdfs::path extras = nooked("twa-plan-plyty-dodatki");

    put(extras, "Heat (1995)/cd 1/a.avi");
    put(extras, "Heat (1995)/cd 1/a-sample.avi");
    put(extras, "Heat (1995)/cd 2/b.avi");
    put(extras, "Heat (1995)/cd 3");

    same(told(at(plan(film(extras)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/cd 1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/cd 1/a-sample.avi -> Heat (1995)/Heat (1995) - part1-sample.avi"
                     " | Heat (1995)/cd 2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/cd 1 | trash Heat (1995)/cd 2"});
}

// Zatory Pleksa liczą się jak dla części obok siebie: części w różnych formatach to pozycja wątpliwa.
TRIAL("Plan: płyty w różnych formatach są w Pleksie wątpliwe") {
    const stdfs::path root = nooked("twa-plan-plyty-plex");

    put(root, "Heat (1995)/CD1/a.avi");
    put(root, "Heat (1995)/CD2/b.mkv");

    const Plan made = plan(film(root, Layout::plex));

    same(at(made, "Heat (1995)")->standing, Standing::doubtful);
}

// Skan i soczewka: katalog z płytami to film w częściach, treścią jest część pierwsza.
TRIAL("Półka: płyty w podkatalogach to jedna wersja w częściach") {
    const stdfs::path root = nooked("twa-polka-plyty");

    put(root, "Heat (1995)/CD1/a.avi");
    put(root, "Heat (1995)/CD2/b.avi");

    const std::vector<Item> items = scanned(root, film(root), coded());

    same(items.size(), std::size_t{1});

    if (items.size() != 1) return;

    same(items.front().card.identity.title, std::string{"Heat"});
    same(slashed(items.front().content.lexically_relative(root)), std::string{"Heat (1995)/CD1/a.avi"});
    same(items.front().cuts.size(), std::size_t{1});

    if (items.front().cuts.size() == 1) same(items.front().cuts.front().parts.size(), std::size_t{2});
}

// **Obraz płyty**: VIDEO_TS, BDMV i `.iso` — film, do którego środka się nie zagląda; katalog idzie pod
// nazwę z układu w całości.
TRIAL("Plan: VIDEO_TS, BDMV i ISO to film bez zaglądania do środka") {
    const stdfs::path root = nooked("twa-plan-obraz");

    put(root, "Heat.1995.dvd/VIDEO_TS/VTS_01_1.VOB");
    put(root, "Alien 1979 bluray/BDMV/STREAM/00001.m2ts");
    put(root, "Rocky.1976/rocky.iso");

    const Plan made = plan(film(root));

    same(told(at(made, "Heat.1995.dvd")->steps), std::string{"Heat.1995.dvd -> Heat (1995)"});
    same(told(at(made, "Alien 1979 bluray")->steps), std::string{"Alien 1979 bluray -> Alien (1979)"});
    same(told(at(made, "Rocky.1976")->steps), std::string{"Rocky.1976 -> Rocky (1976)"});

    const std::vector<Item> items = scanned(root, film(root), coded());

    same(items.size(), std::size_t{3});
}

// **Dawne formaty napisów** jadą za wideo jak każdy towarzyszący: MicroDVD w `.txt`, para VobSub
// `.sub` i `.idx`.
TRIAL("Plan: napisy MicroDVD i VobSub jadą za filmem") {
    const stdfs::path root = nooked("twa-plan-napisy");

    put(root, "Heat (1995)/heat.dvdrip.avi");
    put(root, "Heat (1995)/heat.dvdrip.txt", "{0}{25}Dzień dobry");
    put(root, "Heat (1995)/heat.dvdrip.sub");
    put(root, "Heat (1995)/heat.dvdrip.idx");

    same(told(at(plan(film(root)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/heat.dvdrip.avi -> Heat (1995)/Heat (1995).avi"
                     " | Heat (1995)/heat.dvdrip.idx -> Heat (1995)/Heat (1995).idx"
                     " | Heat (1995)/heat.dvdrip.sub -> Heat (1995)/Heat (1995).sub"
                     " | Heat (1995)/heat.dvdrip.txt -> Heat (1995)/Heat (1995).txt"});
}

// Kandydat wybrany dla filmu na płytach rysuje kroki od nowa — płyty dalej idą do katalogu filmu,
// pod nazwą kandydata, a za kandydatem jeszcze NFO.
TRIAL("Plan: kandydat dla filmu na płytach zostawia płyty w planie") {
    const stdfs::path root = nooked("twa-plan-plyty-kandydat");

    put(root, "Goraczka/CD1/a.avi");
    put(root, "Goraczka/CD2/b.avi");

    Library on = film(root);

    on.described = false;

    Plan made = plan(on);

    std::size_t which = made.placements.size();

    for (std::size_t one = 0; one < made.placements.size(); ++one)
        if (slashed(made.placements[one].from) == "Goraczka") which = one;

    ought(which < made.placements.size());

    if (which == made.placements.size()) return;

    Candidate heat;

    heat.source = "tmdb";
    heat.id = "949";
    heat.card.identity.kind = Kind::movie;
    heat.card.identity.title = "Heat";
    heat.card.identity.years.from = 1995;

    made.placements[which].candidates = {Ranked{heat, 0.9}};

    const Plan picked = chosen(made, which, 0).await();

    same(told(picked.placements[which].steps),
         std::string{"Goraczka -> Heat (1995)"
                     " | Heat (1995)/CD1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/CD2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/CD1 | trash Heat (1995)/CD2"});

    // Z opisem: na końcu NFO pod nazwą z układu w katalogu filmu, nowe.
    made.library.described = true;

    const Plan noted = chosen(made, which, 0).await();
    const std::vector<Step>& steps = noted.placements[which].steps;

    ought(!steps.empty());

    if (const auto* wrote = steps.empty() ? nullptr : std::get_if<Wrote>(&steps.back()); wrote != nullptr) {
        same(slashed(wrote->at), std::string{"Heat (1995)/Heat (1995).nfo"});
        ought(wrote->fresh);
    } else {
        ought(false);
    }
}

// Katalog z płytami, z którego nazwy nie wychodzi tytuł, jest nieznany — jak każdy taki katalog.
TRIAL("Plan: płyty bez tytułu w nazwie katalogu to pozycja nieznana") {
    const stdfs::path root = nooked("twa-plan-plyty-bez");

    put(root, "(1995)/CD1/a.avi");
    put(root, "(1995)/CD2/b.avi");

    const Plan made = plan(film(root));
    const Placement* one = at(made, "(1995)");

    ought(one != nullptr);

    if (one != nullptr) same(one->standing, Standing::unknown);
}
