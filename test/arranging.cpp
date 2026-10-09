#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "pictures.hpp"
#include "tagger.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Plan muzyki** (L12d): album w korzeniu i pod katalogiem wykonawcy jest pozycją, utwory w nim idą
// pod nazwy z układu, płyty pod Pleksem wychodzą do katalogu albumu, zderzenia zostawiają plik przy
// jego nazwie, a wątpliwości ze znaczników robią z pozycji pozycję do potwierdzenia. Za kandydatem —
// nowe miejsce z tymi samymi nazwami utworów, `album.nfo` i okładka `folder`. Znaczniki daje
// udawany dostawca szwu, więc plan idzie prawdziwą drogą przez dysk.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / talcite::fs::from_string(relative), why);
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

Library music(const stdfs::path& root, Layout layout = Layout::plex) { return Library{root, layout, Realm::music}; }

Plan drawn(const Library& on) { return planned(on, faked(coded())).await(); }

const Placement& at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return one;

    throw std::runtime_error{"Nie ma pozycji " + relative + "."};
}

std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"Nie ma pozycji " + relative + "."};
}

// Kroki pozycji napisami, wiersz na krok: „made X", „moved X > Y", „trashed X", „wrote X (fresh|filled)".
std::vector<std::string> steps_of(const Placement& one) {
    std::vector<std::string> made;

    for (const Step& step : one.steps) {
        if (const auto* each = std::get_if<Made>(&step)) made.push_back("made " + slashed(each->at));
        else if (const auto* each = std::get_if<Moved>(&step)) made.push_back("moved " + slashed(each->from) + " > " + slashed(each->to));
        else if (const auto* each = std::get_if<Trashed>(&step)) made.push_back("trashed " + slashed(each->from));
        else if (const auto* each = std::get_if<Wrote>(&step))
            made.push_back("wrote " + slashed(each->at) + (each->fresh ? " fresh" : " filled"));
        else if (const auto* each = std::get_if<Brought>(&step))
            made.push_back("brought " + slashed(each->origin.parent_path().filename() / each->origin.filename()) + " > " + slashed(each->at));
    }

    return made;
}

std::string lines(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

std::string told(const Placement& one) { return lines(steps_of(one)); }

std::string tagged(const std::string& album, const std::string& artist, const std::string& track, const std::string& title,
                   const std::string& more = {}) {
    return id3(album, artist, track, title, "id3v2|TDRC|1979\n" + more);
}

// Kandydat z MusicBrainz: grupa wydań z wykonawcą i rokiem pierwszego wydania.
Candidate group(std::string title, std::string by, int year) {
    Candidate made;

    made.source = "musicbrainz";
    made.id = "f2026101";
    made.card.identity.kind = Kind::album;
    made.card.identity.title = std::move(title);
    made.card.identity.by = std::move(by);
    made.card.identity.years.from = year;
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "f2026101"}}});

    return made;
}

Plan chose(const Library& on, const std::string& relative, Candidate one) {
    Plan made = drawn(on);

    const std::size_t which = index_of(made, relative);

    made.placements[which].candidates = {Ranked{std::move(one), 1.0}};

    return chosen(std::move(made), which, 0).await();
}

}

// Katalogi w próbach różnią się od nazw z układu nie samą wielkością liter: na Windows `pink floyd`
// i `Pink Floyd` to jeden katalog, więc katalog wykonawcy by nie powstał.
TRIAL("Plan muzyki: album pod katalogiem wykonawcy idzie pod Wykonawca/Album (rok), utwory pod numer i tytuł") {
    const stdfs::path root = nooked("twa-l12d-album");

    put(root, "floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/26", "In the Flesh"));
    put(root, "floyd/the wall/a.lrc", "[00:00] tekst");
    put(root, "floyd/the wall/b.mp3", tagged("The Wall", "Pink Floyd", "2/26", "The Thin Ice"));
    put(root, "floyd/the wall/folder.jpg");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{1});

    const Placement& one = at(plan, "floyd/the wall");

    same(slashed(one.to), std::string{"Pink Floyd/The Wall (1979)"});
    same(told(one), lines({"made Pink Floyd", "moved floyd/the wall > Pink Floyd/The Wall (1979)",
                                              "moved Pink Floyd/The Wall (1979)/a.mp3 > Pink Floyd/The Wall (1979)/01 - In the Flesh.mp3",
                                              "moved Pink Floyd/The Wall (1979)/a.lrc > Pink Floyd/The Wall (1979)/01 - In the Flesh.lrc",
                                              "moved Pink Floyd/The Wall (1979)/b.mp3 > Pink Floyd/The Wall (1979)/02 - The Thin Ice.mp3"}));

    // Zgodne znaczniki bez identyfikatora MusicBrainz to pewność średnia — do potwierdzenia, bez wątpliwości.
    same(static_cast<int>(one.standing), static_cast<int>(Standing::doubtful));
    ought(one.doubts.empty());
}

TRIAL("Plan muzyki: album w korzeniu dostaje katalog wykonawcy, katalog, który stoi, nie powstaje drugi raz") {
    const stdfs::path root = nooked("twa-l12d-korzen");

    put(root, "Nowy folder/01.mp3", tagged("Animals", "Pink Floyd", "1/5", "Dogs"));
    put(root, "Pink Floyd/Meddle (1971)/01 - Echoes.mp3", "");

    const Plan plan = drawn(music(root));

    same(told(at(plan, "Nowy folder")), lines({"moved Nowy folder > Pink Floyd/Animals (1979)",
                                                                  "moved Pink Floyd/Animals (1979)/01.mp3 > Pink Floyd/Animals (1979)/01 - Dogs.mp3"}));

    // Album z samej nazwy, w porządku: bez kroków, w porządku, bez wątpliwości ze znaczników.
    const Placement& named = at(plan, "Pink Floyd/Meddle (1971)");

    ought(named.steps.empty());
    same(static_cast<int>(named.standing), static_cast<int>(Standing::tidy));
}

TRIAL("Plan muzyki: pod Pleksem utwory z płyt wychodzą do albumu z numerem płyty, pusta płyta idzie do kosza") {
    const stdfs::path root = nooked("twa-l12d-plyty");

    put(root, "Artist/Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/2", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Artist/Album (1979)/CD1/x.cue", "cue");
    put(root, "Artist/Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/2", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "Artist/Album (1979)/CD2/scan.jpg");
    put(root, "Artist/Album (1979)/Scans/front.jpg");
    put(root, "Artist/Album (1979)/Bonus/z.mp3", tagged("Bonus", "Artist", "1/1", "Z"));

    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD1/x.mp3 > Artist/Album (1979)/101 - One.mp3",
                                   "moved Artist/Album (1979)/CD1/x.cue > Artist/Album (1979)/101 - One.cue",
                                   "moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/201 - Two.mp3",
                                   "trashed Artist/Album (1979)/CD1"}));

    // Jellyfin czyta płyty z podkatalogów — zostają, a utwory zmieniają nazwy w środku.
    same(told(at(drawn(music(root, Layout::jellyfin)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD1/x.mp3 > Artist/Album (1979)/CD1/101 - One.mp3",
                                   "moved Artist/Album (1979)/CD1/x.cue > Artist/Album (1979)/CD1/101 - One.cue",
                                   "moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3"}));
}

TRIAL("Plan muzyki: album w korzeniu z samymi płytami albo z ukrytym katalogiem jest albumem, nie wykonawcą") {
    const stdfs::path root = nooked("twa-l12d-plyty-korzen");

    put(root, "Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/1", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/1", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "Other/01.mp3", tagged("Other", "Artist", "1/1", "One"));
    put(root, "Other/.AppleDouble/01.mp3", "");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{2});
    same(slashed(at(plan, "Album (1979)").to), std::string{"Artist/Album (1979)"});
    same(slashed(at(plan, "Other").to), std::string{"Artist/Other (1979)"});
}

TRIAL("Plan muzyki: dźwięk o tym samym trzonie to osobny utwór, nie towarzyszący") {
    const stdfs::path root = nooked("twa-l12d-formaty");

    put(root, "Artist/Album (1979)/a.flac", tagged("Album", "Artist", "2/2", "B"));
    put(root, "Artist/Album (1979)/a.mp3", tagged("Album", "Artist", "1/2", "A"));

    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/a.flac > Artist/Album (1979)/02 - B.flac",
                "moved Artist/Album (1979)/a.mp3 > Artist/Album (1979)/01 - A.mp3"}));
}

TRIAL("Plan muzyki: cel, który zwalnia inny utwór, czeka na niego; zderzenie zostawia utwór z towarzyszącymi") {
    const stdfs::path root = nooked("twa-l12d-zderzenia");

    put(root, "Artist/Album (1979)/02 - B.mp3", tagged("Album", "Artist", "3/9", "B"));
    put(root, "Artist/Album (1979)/a.mp3", tagged("Album", "Artist", "2/9", "B"));
    put(root, "Artist/Album (1979)/c.mp3", tagged("Album", "Artist", "4/9", "C"));
    put(root, "Artist/Album (1979)/c.lrc", "tekst");
    put(root, "Artist/Album (1979)/d.mp3", tagged("Album", "Artist", "4/9", "C"));
    put(root, "Artist/Album (1979)/05 - E.lrc", "cudzy tekst");
    put(root, "Artist/Album (1979)/e.mp3", tagged("Album", "Artist", "5/9", "E"));
    put(root, "Artist/Album (1979)/e.lrc", "tekst");

    // `a` czeka, aż `02 - B` zwolni miejsce; `d` celuje tam, gdzie już `c`; `e` jedzie z tekstem, którego
    // nazwę zajmuje cudzy plik — więc zostaje cały, razem z utworem.
    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/02 - B.mp3 > Artist/Album (1979)/03 - B.mp3",
                                   "moved Artist/Album (1979)/a.mp3 > Artist/Album (1979)/02 - B.mp3",
                                   "moved Artist/Album (1979)/c.mp3 > Artist/Album (1979)/04 - C.mp3",
                                   "moved Artist/Album (1979)/c.lrc > Artist/Album (1979)/04 - C.lrc"}));
}

TRIAL("Plan muzyki: w płycie, która zostaje, cel zajęty przez plik płyty zostawia utwór") {
    const stdfs::path root = nooked("twa-l12d-plyta-zajeta");

    put(root, "Artist/Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/1", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Artist/Album (1979)/CD1/x.lrc", "tekst");
    put(root, "Artist/Album (1979)/CD1/101 - One.lrc", "cudzy tekst");
    put(root, "Artist/Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/1", "Two", "id3v2|TPOS|2/2\n"));

    same(told(at(drawn(music(root, Layout::jellyfin)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3"}));
}

TRIAL("Plan muzyki: katalog wykonawcy w innej wielkości liter zostaje w swojej pisowni") {
    const stdfs::path root = nooked("twa-l12d-pisownia");

    put(root, "pink floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/1", "A"));
    put(root, "Nowy folder/a.mp3", tagged("Animals", "Pink Floyd", "1/1", "Dogs"));

    const Plan plan = drawn(music(root));

    same(told(at(plan, "pink floyd/the wall")),
         lines({"moved pink floyd/the wall > pink floyd/The Wall (1979)",
                "moved pink floyd/The Wall (1979)/a.mp3 > pink floyd/The Wall (1979)/01 - A.mp3"}));
    same(slashed(at(plan, "Nowy folder").to), std::string{"pink floyd/Animals (1979)"});

    // Za kandydatem też: wykonawca kandydata trafia do katalogu, który już stoi.
    same(slashed(at(chose(music(root), "Nowy folder", group("Animals", "Pink Floyd", 1977)), "Nowy folder").to),
         std::string{"pink floyd/Animals (1977)"});
}

TRIAL("Plan muzyki: plik o nazwie wykonawcy nie jest jego katalogiem") {
    const stdfs::path root = nooked("twa-l12d-plik-wykonawcy");

    put(root, "Queen", "to plik");
    put(root, "x/a.mp3", tagged("Album", "queen", "1/1", "A"));

    same(slashed(at(drawn(music(root)), "x").to), std::string{"queen/Album (1979)"});
}

TRIAL("Plan muzyki: koło zamian zostaje na miejscu") {
    const stdfs::path root = nooked("twa-l12d-kolo");

    put(root, "Artist/Album (1979)/01 - A.mp3", tagged("Album", "Artist", "2/2", "B"));
    put(root, "Artist/Album (1979)/02 - B.mp3", tagged("Album", "Artist", "1/2", "A"));

    ought(at(drawn(music(root)), "Artist/Album (1979)").steps.empty());
}

TRIAL("Plan muzyki: znaczniki niezgodne i inne niż nazwa katalogu to wątpliwości") {
    const stdfs::path root = nooked("twa-l12d-watpliwe");

    put(root, "Artist/Whatever/01 - A.mp3", tagged("Real Album", "Artist", "1/2", "A"));
    put(root, "Artist/Whatever/02 - B.mp3", tagged("Real Album", "Artist", "2/2", "B"));
    put(root, "Artist/One (1979)/01 - A.mp3", tagged("One", "Artist", "1/3", "A"));
    put(root, "Artist/One (1979)/02 - B.mp3", tagged("Two", "Artist", "2/3", "B"));
    put(root, "Artist/One (1979)/03 - C.mp3", tagged("One", "Artist", "3/3", "C"));
    put(root, "Artist/Pink Floyd - The Wall/01 - A.mp3", tagged("The Wall", "Artist", "1/1", "A"));

    const Plan plan = drawn(music(root));

    same(at(plan, "Artist/Whatever").doubts, std::vector<Doubt>{Doubt::tags_unlike});
    same(at(plan, "Artist/One (1979)").doubts, std::vector<Doubt>{Doubt::tags_mixed});
    same(static_cast<int>(at(plan, "Artist/One (1979)").standing), static_cast<int>(Standing::doubtful));

    // Tytuł ze znaczników zawiera się w nazwie katalogu — to ten sam album.
    ought(at(plan, "Artist/Pink Floyd - The Wall").doubts.empty());
}

TRIAL("Plan muzyki: utwór luzem jest pozycją nieznaną, katalog bez dźwięku wykonawcą, ukryte nie istnieją") {
    const stdfs::path root = nooked("twa-l12d-luzem");

    put(root, "song.mp3", "");
    put(root, "Artist/loose.mp3", "");
    put(root, "Artist/Album (1979)/01 - A.mp3", "");
    put(root, "Artist/notes.txt", "notatki");
    put(root, "Artist/weak/a.mp3", "");
    put(root, ".hidden/01 - A.mp3", "");
    put(root, "Empty/readme.txt", "nic");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{4});
    ought(!at(plan, "song.mp3").recognition);
    same(static_cast<int>(at(plan, "song.mp3").standing), static_cast<int>(Standing::unknown));
    ought(!at(plan, "Artist/loose.mp3").recognition);

    const Placement& album = at(plan, "Artist/Album (1979)");

    // Album z samej nazwy nie ma wątpliwości ze znaczników, choćby nazwa była słaba.
    ought(at(plan, "Artist/weak").doubts.empty());

    ought(album.recognition.has_value());
    same(album.recognition->identity.by, std::string{"Artist"});
    ought(album.steps.empty());
}

TRIAL("Plan muzyki: kandydat przenosi album pod swoje miejsce z tymi samymi nazwami utworów i dokłada album.nfo") {
    const stdfs::path root = nooked("twa-l12d-kandydat");

    put(root, "floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/26", "In the Flesh"));
    put(root, "floyd/the wall/a.lrc", "tekst");

    const Plan plan = chose(music(root), "floyd/the wall", group("The Wall", "Pink Floyd", 1980));

    same(told(at(plan, "floyd/the wall")),
         lines({"made Pink Floyd", "moved floyd/the wall > Pink Floyd/The Wall (1980)",
                                   "moved Pink Floyd/The Wall (1980)/a.mp3 > Pink Floyd/The Wall (1980)/01 - In the Flesh.mp3",
                                   "moved Pink Floyd/The Wall (1980)/a.lrc > Pink Floyd/The Wall (1980)/01 - In the Flesh.lrc",
                                   "wrote Pink Floyd/The Wall (1980)/album.nfo fresh"}));
    same(static_cast<int>(at(plan, "floyd/the wall").standing), static_cast<int>(Standing::certain));

    // „Żaden z nich": album zostaje na rozpoznaniu ze znaczników, bez NFO.
    {
        Plan made = drawn(music(root));

        const std::size_t which = index_of(made, "floyd/the wall");

        made.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1980), 1.0}};

        const Plan none = chosen(std::move(made), which, std::nullopt).await();

        same(slashed(at(none, "floyd/the wall").to), std::string{"Pink Floyd/The Wall (1979)"});

        for (const std::string& step : steps_of(at(none, "floyd/the wall"))) ought(step.rfind("wrote", 0) == std::string::npos);
    }

    // Krok spoza katalogu albumu, który wpada do środka, nie przechodzi pod nowe miejsce jako krok w albumie.
    {
        Plan made = drawn(music(root));

        const std::size_t which = index_of(made, "floyd/the wall");

        made.placements[which].steps.push_back(Moved{"elsewhere.jpg", made.placements[which].to / "folder.jpg"});
        made.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1980), 1.0}};

        const std::string steps = told(chosen(std::move(made), which, 0).await().placements[which]);

        ought(steps.find("elsewhere.jpg") == std::string::npos);
        ought(steps.find("folder.jpg") == std::string::npos);
    }

    // `album.nfo`, które stoi, uzupełnia się; biblioteka bez NFO nie dostaje kroku.
    put(root, "floyd/the wall/ALBUM.NFO", "<album/>");

    ought(steps_of(at(chose(music(root), "floyd/the wall", group("The Wall", "Pink Floyd", 1980)), "floyd/the wall")).back() ==
          "wrote Pink Floyd/The Wall (1980)/album.nfo filled");

    Library bare = music(root);

    bare.described = false;

    for (const std::string& step : steps_of(at(chose(bare, "floyd/the wall", group("The Wall", "Pink Floyd", 1980)), "floyd/the wall")))
        ought(step.rfind("wrote", 0) == std::string::npos);
}

TRIAL("Plan muzyki: kandydat dla albumu, którego nikt nie rozpoznał, przenosi sam katalog") {
    Placement unknown;

    unknown.from = "x";

    Placement given = unknown;

    given.candidates = {Ranked{group("The Wall", "Pink Floyd", 1979), 1.0}};
    given.chosen = 0;

    const stdfs::path root = nooked("twa-l12d-nieznany");

    std::error_code why;

    stdfs::create_directories(root / "x", why);

    Plan plan;
    plan.library = music(root);
    plan.placements = {unknown};

    plan.placements.front().candidates = given.candidates;

    const Plan made = chosen(std::move(plan), 0, 0).await();

    same(told(made.placements.front()),
         lines({"made Pink Floyd", "moved x > Pink Floyd/The Wall (1979)", "wrote Pink Floyd/The Wall (1979)/album.nfo fresh"}));
}

TRIAL("Wykonanie muzyki: płyty wychodzą, pusta idzie do kosza, cofnięcie wraca wszystko") {
    const stdfs::path root = nooked("twa-l12d-wykonanie");

    put(root, "band/album/CD1/x.mp3", tagged("Album", "Artist", "1/2", "One", "id3v2|TPOS|1/2\n"));
    put(root, "band/album/CD2/y.mp3", tagged("Album", "Artist", "1/2", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "band/album/CD2/scan.jpg");
    put(root, "band/desktop.ini", "widok");

    Plan plan = drawn(music(root));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).await().value();

    ought(entry.missed.empty());
    ought(there(root, "Artist/Album (1979)/101 - One.mp3"));
    ought(there(root, "Artist/Album (1979)/201 - Two.mp3"));
    ought(!there(root, "Artist/Album (1979)/CD1"));
    ought(there(root, "Artist/Album (1979)/CD2/scan.jpg"));

    // Katalog `band`, z którego wyjechał album, poszedł do kosza razem z ustawieniami Eksploratora.
    ought(!there(root, "band"));

    const Entry undone = carried(history, reversed(history, entry).await()).await().value();

    ought(undone.missed.empty());
    ought(there(root, "band/album/CD1/x.mp3"));
    ought(there(root, "band/album/CD2/y.mp3"));
    ought(there(root, "band/desktop.ini"));
    ought(!there(root, "Artist"));
}

// Kosz dla pustych katalogów jest sprawą porządkowania: cofnięcie, które wynosi album z katalogu
// wykonawcy stojącego przed porządkowaniem, zostawia ten katalog tak, jak stał — ze śmieciami.
TRIAL("Wykonanie muzyki: cofnięcie nie wyrzuca katalogu, który stał przed porządkowaniem") {
    const stdfs::path root = nooked("twa-l12d-cofniecie-kosz");

    put(root, "Pink Floyd/desktop.ini", "widok");
    put(root, "Nowy folder/a.mp3", tagged("Animals", "Pink Floyd", "1/1", "Dogs"));

    Plan plan = drawn(music(root));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).await().value();

    ought(there(root, "Pink Floyd/Animals (1979)/01 - Dogs.mp3"));
    ought(!there(root, "Nowy folder"));

    const Entry undone = carried(history, reversed(history, entry).await()).await().value();

    ought(undone.missed.empty());
    ought(there(root, "Nowy folder/a.mp3"));
    ought(there(root, "Pink Floyd/desktop.ini"));
}

TRIAL("Dopasowanie albumu: przy tym samym tytule i roku wygrywa ten sam wykonawca") {
    Recognition ours;

    ours.identity.kind = Kind::album;
    ours.identity.title = "The Wall";
    ours.identity.by = "Pink Floyd";
    ours.identity.years.from = 1979;

    const std::vector<Ranked> made = ranked(ours, {group("The Wall", "Someone Else", 1979), group("The Wall", "Pink Floyd", 1979)});

    same(made.front().candidate.card.identity.by, std::string{"Pink Floyd"});
    ought(made.front().score > made.back().score);

    // Kandydat bez wykonawcy waży sam tytuł, jak film.
    ought(ranked(ours, {group("The Wall", "", 1979)}).front().score > 0.99);

    // Wykonawca idzie z kandydata do tożsamości — stoi w ścieżce nad tytułem.
    same(adopted(group("The Wall", "Pink Floyd", 1979)).by, std::string{"Pink Floyd"});
}

namespace {

// Źródło okładek: nie szuka, zna albumy z numerem grupy wydań i daje dla nich obraz.
class Covers : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "Okładki"; }

    [[nodiscard]] std::string_view id() const override { return "okladki"; }

    [[nodiscard]] bool suits(Kind) const override { return false; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = one.card](auto resolve, auto) { resolve(card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        asked.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(png()); }};
    }

    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    // PNG 1×1.
    static talcite::Bytes png() {
        constexpr unsigned char made[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44,
                                          0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f,
                                          0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8,
                                          0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00,
                                          0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

        talcite::Bytes bytes;

        for (const unsigned char one : made) bytes.push_back(std::byte{one});

        return bytes;
    }

    std::atomic<int> asked{0};
};

}

TRIAL("Przed wykonaniem: okładka albumu bez adresu przychodzi od źródła obrazów i staje jako folder") {
    const stdfs::path root = nooked("twa-l12d-okladka");

    put(root, "Artist/Album (1979)/01 - A.mp3", tagged("Album", "Artist", "1/1", "A"));

    const auto covers = std::make_shared<Covers>();

    Search search;

    search.sources = {talcite::Seam<Source>{covers}};

    const Candidate lead = group("Album", "Artist", 1979);

    ought(picturable(search, lead));
    ought(!picturable(Search{}, lead));
    same(std::string{pictured_as(Kind::album)}, std::string{"folder"});
    same(std::string{pictured_as(Kind::movie)}, std::string{"poster"});

    Plan plan = chose(music(root), "Artist/Album (1979)", lead);

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).await();

    same(covers->asked.load(), 1);

    const auto* moved = std::get_if<Moved>(&ready.placements.front().steps.back());

    ought(moved != nullptr);

    if (moved != nullptr) same(slashed(moved->to), std::string{"Artist/Album (1979)/folder.png"});

    // Biblioteka bez NFO też dostaje okładkę — przygotowanie jest wtedy tylko dla niej.
    {
        Library bare = music(root);

        bare.described = false;

        Plan only = chose(bare, "Artist/Album (1979)", lead);

        // Okno planu oddaje wybrane pozycje jako pewne — także tę, której jedynym krokiem będzie okładka.
        only.placements.front().pictured = true;
        only.placements.front().standing = Standing::certain;

        const Plan got = readied(only, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).await();

        same(covers->asked.load(), 2);
        ought(told(got.placements.front()).find("folder.png") != std::string::npos);
    }

    // Album, który okładkę już ma (`cover.*` albo `folder.*`), nie pyta o nią.
    put(root, "Artist/Album (1979)/cover.jpg");

    Plan again = chose(music(root), "Artist/Album (1979)", lead);

    again.placements.front().pictured = true;

    const Plan kept = readied(again, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).await();

    same(covers->asked.load(), 2);
    ought(!kept.placements.front().pictured);
}

// --- Wrzucanie muzyki (L8 przy L12d) ------------------------------------------------------------

namespace {

// Ten sam numer albumu MusicBrainz u każdego utworu — rozpoznanie pewne.
std::string identified(const std::string& track, const std::string& title, const std::string& more = {}) {
    return tagged("Album", "Artist", track, title, "id3v2|TXXX:MusicBrainz Album Id|a1\n" + more);
}

}

TRIAL("Wrzucenie muzyki: album pewny przychodzi pod miejsce z układu plik po pliku, z nazwami utworów") {
    const stdfs::path root = nooked("twa-l12d-wrzut");
    const stdfs::path outside = nooked("twa-l12d-wrzut-zrodlo");

    put(outside, "whatever/CD1/x.mp3", identified("1/1", "One", "id3v2|TPOS|1/2\n"));
    put(outside, "whatever/CD1/x.lrc", "tekst");
    put(outside, "whatever/CD2/y.mp3", identified("1/1", "Two", "id3v2|TPOS|2/2\n"));
    put(outside, "whatever/folder.jpg");

    const Plan plan = dropped(music(root), {outside / "whatever"}, root, false, faked(coded())).await();

    same(plan.placements.size(), std::size_t{1});

    const Placement& one = plan.placements.front();

    same(static_cast<int>(one.standing), static_cast<int>(Standing::certain));
    same(one.parts.size(), std::size_t{2});
    same(told(one), lines({"made Artist", "made Artist/Album (1979)", "brought CD1/x.lrc > Artist/Album (1979)/101 - One.lrc",
                           "brought CD1/x.mp3 > Artist/Album (1979)/101 - One.mp3",
                           "brought CD2/y.mp3 > Artist/Album (1979)/201 - Two.mp3",
                           "brought whatever/folder.jpg > Artist/Album (1979)/folder.jpg"}));

    // Jellyfin: płyty przychodzą jako podkatalogi, każdy założony przed swoimi plikami.
    same(told(dropped(music(root, Layout::jellyfin), {outside / "whatever"}, root, false, faked(coded())).await().placements.front()),
         lines({"made Artist", "made Artist/Album (1979)", "made Artist/Album (1979)/CD1",
                "brought CD1/x.lrc > Artist/Album (1979)/CD1/101 - One.lrc",
                "brought CD1/x.mp3 > Artist/Album (1979)/CD1/101 - One.mp3", "made Artist/Album (1979)/CD2",
                "brought CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3",
                "brought whatever/folder.jpg > Artist/Album (1979)/folder.jpg"}));

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).await().value();

    ought(entry.missed.empty());
    ought(there(root, "Artist/Album (1979)/101 - One.mp3"));
    ought(there(root, "Artist/Album (1979)/201 - Two.mp3"));
    ought(there(outside, "whatever/CD1/x.mp3"));
}

TRIAL("Wrzucenie muzyki: album niepewny ląduje tak, jak jest, a kandydat układa go z nazwami utworów") {
    const stdfs::path root = nooked("twa-l12d-wrzut-niepewny");
    const stdfs::path outside = nooked("twa-l12d-wrzut-niepewny-zrodlo");

    put(outside, "whatever/a.mp3", tagged("Album", "Artist", "1/1", "A"));
    put(outside, "song.mp3", "");

    put(outside, "Artist/loose.mp3", "");
    put(outside, "Artist/Other/b.mp3", tagged("Other", "Artist", "1/1", "B"));

    // Wskazane w dowolnej kolejności, w planie po kolei; katalog wykonawcy z utworem luzem albumem nie jest.
    Plan plan = dropped(music(root), {outside / "whatever", outside / "song.mp3", outside / "Artist"}, root, false,
                        faked(coded())).await();

    same(plan.placements.size(), std::size_t{3});
    same(slashed(plan.placements[0].from.filename()), std::string{"Artist"});
    ought(!plan.placements[0].recognition);

    const std::size_t which = 2;

    same(static_cast<int>(plan.placements[which].standing), static_cast<int>(Standing::doubtful));
    same(told(plan.placements[which]), lines({"made whatever", "brought whatever/a.mp3 > whatever/a.mp3"}));
    same(told(plan.placements[1]), lines({"brought " + slashed(outside.filename() / "song.mp3") + " > song.mp3"}));

    plan.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1979), 1.0}};

    const Plan made = chosen(std::move(plan), which, 0).await();

    same(told(made.placements[which]),
         lines({"made Pink Floyd", "made Pink Floyd/The Wall (1979)", "brought whatever/a.mp3 > Pink Floyd/The Wall (1979)/01 - A.mp3",
                "wrote Pink Floyd/The Wall (1979)/album.nfo fresh"}));
    same(static_cast<int>(made.placements[which].standing), static_cast<int>(Standing::certain));
}

TRIAL("Wykonanie muzyki: album.nfo za kandydatem mówi o albumie, a nie o odcinkach") {
    const stdfs::path root = nooked("twa-l12d-nfo");

    put(root, "x/a.mp3", tagged("Album", "Artist", "1/1", "A"));
    put(root, "x/b.mp3", tagged("Album", "Artist", "2/2", "B"));

    Plan plan = chose(music(root), "x", group("The Wall", "Pink Floyd", 1979));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).await().value();

    ought(entry.missed.empty());

    std::ifstream input{root / "Pink Floyd" / "The Wall (1979)" / "album.nfo", std::ios::binary};

    const std::string nfo{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    ought(nfo.find("<album>") != std::string::npos);
    ought(nfo.find("The Wall") != std::string::npos);
    ought(nfo.find("Pink Floyd") != std::string::npos);
}


namespace {

// Źródło kandydata albumu, które liczy pytania o odcinki — album ich nie ma.
class Counting : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = one.card](auto resolve, auto) { resolve(card); }};
    }

    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate, int, Tongue) override {
        asked.fetch_add(1);

        return talcite::Promise<std::vector<Card>>{[](auto resolve, auto) { resolve(std::vector<Card>{}); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    std::atomic<int> asked{0};
};

}

TRIAL("Przed wykonaniem: album z utworami dostaje szczegóły, ale nikt nie pyta o jego odcinki") {
    const stdfs::path root = nooked("twa-l12d-bez-odcinkow");

    put(root, "x/a.mp3", tagged("Album", "Artist", "1/2", "A"));
    put(root, "x/b.mp3", tagged("Album", "Artist", "2/2", "B"));

    const auto source = std::make_shared<Counting>();

    Search search;

    search.sources = {talcite::Seam<Source>{source}};

    Plan plan = chose(music(root), "x", group("The Wall", "Pink Floyd", 1979));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    const Plan ready = readied(plan, search, {}).await();

    ought(ready.placements.front().described.has_value());
    same(source->asked.load(), 0);
}
