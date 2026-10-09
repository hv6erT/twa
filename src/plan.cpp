#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "albums.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "serials.hpp"
#include "twa/match.hpp"
#include "text.hpp"
#include "unicode.hpp"

// **Plan porządkowania filmów** — co trzeba zrobić, żeby biblioteka stała tak, jak chce jej układ,
// i nic poza tym: plan niczego nie pisze. Wykonanie przyjdzie osobno, a kroki planu są tymi samymi
// krokami, które potem staną we wpisie historii.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

}

// Film to wideo, które nie jest dodatkiem — zwiastun i próbka idą z filmem, ale filmem nie są.
bool film(const stdfs::path& one) { return media(one) == Media::video && !extra(one); }

// **Spis katalogu, raz.** Dawniej każdy film luzem czytał swój katalog od nowa, żeby znaleźć pliki
// towarzyszące — w korzeniu z tysiącem filmów to tysiąc odczytów tysiąca wpisów — a o rodzaj wpisu
// pytał dysk drugi raz. Dziś katalog czyta się raz, z rodzajem z samego odczytu, a towarzyszące
// szuka się binarnie w kluczach nazw bez wielkości liter (`unicode::caseless`).
Folder listed(const stdfs::path& folder) {
    Folder made;

    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why}) {
        if (one.is_symlink(why)) continue;

        Listed each;
        each.path = one.path();
        each.low = unicode::caseless(text(each.path.filename()));
        each.folder = one.is_directory(why);
        each.file = one.is_regular_file(why);

        made.all.push_back(std::move(each));
    }

    std::sort(made.all.begin(), made.all.end(),
              [](const Listed& left, const Listed& right) { return text(left.path.filename()) < text(right.path.filename()); });

    made.lows.resize(made.all.size());

    for (std::size_t at = 0; at < made.lows.size(); ++at) made.lows[at] = at;

    std::sort(made.lows.begin(), made.lows.end(), [&made](std::size_t left, std::size_t right) {
        return std::tie(made.all[left].low, left) < std::tie(made.all[right].low, right);
    });

    return made;
}

// Filmy w spisie katalogu, w jego porządku.
std::vector<stdfs::path> films_in(const Folder& folder) {
    std::vector<stdfs::path> made;

    for (const Listed& one : folder.all)
        if (one.file && film(one.path)) made.push_back(one.path);

    return made;
}

// **Pliki towarzyszące**: obok filmu, o tym samym trzonie i z dowolnym dalszym ciągiem po kropce albo
// myślniku — `film.srt`, `film.pl.forced.srt`, `film.nfo`, `film-poster.jpg`, `film-trailer.mkv`.
// Trzon porównujemy bez wielkości liter i bez różnicy postaci Unicode, bo `Film.srt` przy `film.mkv`
// to ten sam komplet, a `Żywot.pl.srt` przy `żywot.mkv` i „Amélie" rozłożone przez macOS przy
// złożonym — też. Dawniej porównanie znało tylko ASCII. Klucz nazwy zaczyna się od klucza trzonu, bo
// kropka i myślnik są bazami, przy których nic się nie składa ani nie rozkłada. Inny film
// o dłuższym trzonie (`film-2.mkv`) nie jest towarzyszącym. Nazwy zaczynające się od trzonu leżą
// w spisie małymi literami jedna przy drugiej, więc wystarcza ich przedział; oddajemy je w porządku
// nazw, jak dawniej.
std::vector<stdfs::path> companions(const stdfs::path& video, const Folder& around) {
    const std::string stem = unicode::caseless(text(video.stem()));

    const auto first = std::lower_bound(around.lows.begin(), around.lows.end(), stem,
                                        [&around](std::size_t at, const std::string& wanted) { return around.all[at].low < wanted; });

    std::vector<std::size_t> found;

    for (auto at = first; at != around.lows.end() && around.all[*at].low.starts_with(stem); ++at) {
        const Listed& one = around.all[*at];

        if (one.path == video || !one.file || film(one.path)) continue;

        if (one.low.size() > stem.size() && (one.low[stem.size()] == '.' || one.low[stem.size()] == '-')) found.push_back(*at);
    }

    std::sort(found.begin(), found.end());

    std::vector<stdfs::path> made;

    for (const std::size_t at : found) made.push_back(around.all[at].path);

    return made;
}

// Nowa nazwa towarzyszącego: nowy trzon i ten sam dalszy ciąg — `film.pl.srt` → `Heat (1995).pl.srt`.
// Dalszy ciąg zaczyna się na pierwszej kropce albo myślniku, przed którymi stoi trzon wideo co do
// klucza — nie po tylu bajtach, ile ma trzon wideo, bo „é" złożone i rozłożone ma ich różnie.
stdfs::path renamed(const stdfs::path& companion, const stdfs::path& video, const std::string& stem) {
    const std::string name = text(companion.filename());
    const std::string wanted = unicode::caseless(text(video.stem()));

    for (std::size_t at = name.find_first_of(".-"); at != std::string::npos; at = name.find_first_of(".-", at + 1))
        if (unicode::caseless(std::string_view{name}.substr(0, at)) == wanted) return talcite::fs::from_string(stem + name.substr(at));

    return talcite::fs::from_string(stem + name.substr(std::min(name.size(), text(video.stem()).size())));
}

// Cel zajęty przez coś innego niż samo źródło. „To samo" rozstrzyga system plików (`equivalent`),
// nie napis: na Windows `heat (1995)` i `Heat (1995)` to jeden katalog i zmiana samej wielkości liter
// nie jest kolizją.
bool occupied(const stdfs::path& root, const stdfs::path& from, const stdfs::path& to) {
    std::error_code why;

    const stdfs::path there = root / to;

    if (!stdfs::exists(there, why)) return false;

    return !stdfs::equivalent(root / from, there, why);
}

namespace {

// **Znaczniki z nazwy źródła zostają** (`marks`): katalog `Heat {tmdb-949}` idzie pod `Heat (1995)
// {tmdb-949}`, a nie pod gołą nazwę z układu — inaczej porządkowanie kasowałoby identyfikator, który
// człowiek wpisał dla Plexa albo Jellyfina, a katalog, który już ma dobrą nazwę i znacznik, wiecznie
// czekałby na zmianę nazwy.
stdfs::path marked(const stdfs::path& to, const stdfs::path& from) {
    const std::string kept = marks(text(from.filename()));

    return kept.empty() ? to : to.parent_path() / talcite::fs::from_string(text(to.filename()) + kept);
}

// To samo dla nazwy pliku wideo: znaczniki z trzonu źródła wchodzą przed rozszerzenie.
std::string marked_file(const std::string& wanted, const stdfs::path& video) {
    const std::string kept = marks(text(video.stem()));

    if (kept.empty()) return wanted;

    const stdfs::path name = talcite::fs::from_string(wanted);

    return text(name.stem()) + kept + text(name.extension());
}

// **Nazwa wideo pozycji według układu** (L11). Film bez etykiety i części — jak dotąd: nazwa z układu
// ze znacznikami źródła. Wersja niesie etykietę tak, jak czyta ją serwer z układu: `{edition-…}`
// w Pleksie, po myślniku wszędzie indziej (Jellyfin, Emby, Kodi, bez systemu) — z identyfikatorami
// przed nią, jak w przykładach Jellyfina. Część to ` - partN` w każdym układzie, bo ten zapis czytają
// wszystkie cztery serwery. Wersja z częściami zostaje przy swojej nazwie (pustka): ani Plex, ani
// Jellyfin nie mówią, jak je razem zapisać.
std::optional<std::string> member_name(const Member& one, const Identity& identity, const Library& on) {
    const std::string ending = text(one.video.extension());

    if (one.label.empty() && !one.part) return marked_file(named(identity, on, ending), one.video);

    if (!one.label.empty() && one.part) return std::nullopt;

    const std::string full = named(identity, on, ending);
    const std::string stem = full.substr(0, full.size() - ending.size()) + identifiers(text(one.video.stem()));

    if (one.part) return stem + " - part" + std::to_string(*one.part) + ending;

    return on.layout == Layout::plex ? stem + " {edition-" + one.label + "}" + ending : stem + " - " + one.label + ending;
}

// --- Dodatki według układu (L11c) ----------------------------------------------------------------

// Katalog dodatków, który serwer z układu zna, dla rodzaju; pustka — rodzaju nie przenosimy. Próbek
// nie pokazuje żaden serwer, więc zostają, gdzie są; bez systemu nic się nie przenosi. Kodi widzi
// tylko `Extras`. Plex nie ma osobnego miejsca na klipy i resztę — idą do `Other`; Emby — do `Extras`.
std::string_view home_of(Layout layout, Bonus kind) {
    if (kind == Bonus::sample || layout == Layout::neutral) return {};

    if (layout == Layout::kodi) return "Extras";

    if (kind == Bonus::clip) return layout == Layout::jellyfin ? "Clips" : layout == Layout::plex ? "Other" : "Extras";

    if (kind == Bonus::other) return layout == Layout::emby ? "Extras" : "Other";

    switch (kind) {
        case Bonus::trailer: return "Trailers";
        case Bonus::behind: return "Behind The Scenes";
        case Bonus::deleted: return "Deleted Scenes";
        case Bonus::featurette: return "Featurettes";
        case Bonus::interview: return "Interviews";
        case Bonus::scene: return "Scenes";
        case Bonus::shorts: return "Shorts";
        default: return {};
    }
}

// Katalogi dodatków, które serwer z układu widzi — według jego dokumentacji, bez wielkości liter.
bool seen_folder(Layout layout, std::string_view name) {
    const std::string low = lowered(std::string{name});

    const auto among = [&low](std::initializer_list<std::string_view> these) {
        return std::find(these.begin(), these.end(), low) != these.end();
    };

    switch (layout) {
        case Layout::plex:
            return among({"behind the scenes", "deleted scenes", "featurettes", "interviews", "scenes", "shorts", "trailers", "other"});
        case Layout::jellyfin:
            return among({"behind the scenes", "deleted scenes", "interviews", "scenes", "samples", "shorts", "featurettes", "clips",
                          "other", "extras", "trailers", "theme-music", "backdrops"});
        case Layout::emby:
            return among({"extras", "specials", "shorts", "scenes", "featurettes", "behind the scenes", "deleted scenes", "interviews",
                          "trailers"});
        case Layout::kodi: return low == "extras";
        case Layout::neutral: return true;
    }

    return true;
}

// Przyrostek, który serwer z układu zna w nazwie pliku: Jellyfin wszystkie, Plex osiem po myślniku.
// Emby i Kodi znają tylko zwiastun po myślniku — a ten `inline_for` pisze tak samo, jak stoi, więc
// tu nie trzeba go wymieniać. Próbka zostaje zawsze.
bool seen_inline(Layout layout, const Suffix& one) {
    if (one.kind == Bonus::sample || layout == Layout::neutral || layout == Layout::jellyfin) return true;

    if (layout != Layout::plex || one.separator != '-') return false;

    const std::string_view known[]{"behindthescenes", "deleted", "featurette", "interview", "scene", "short", "trailer", "other"};

    return std::find(std::begin(known), std::end(known), one.mark) != std::end(known);
}

// Przyrostek dla układu, gdy serwer zna rodzaj w nazwie, a obca jest tylko pisownia — Plex nie zna
// `-deletedscene`, `-extra`, `-clip` ani zwiastuna po kropce; Emby i Kodi znają tylko `-trailer`.
std::optional<std::string> inline_for(Layout layout, const Suffix& one) {
    if (one.head.empty()) return std::nullopt;

    if (layout == Layout::plex) {
        switch (one.kind) {
            case Bonus::trailer: return "trailer";
            case Bonus::behind: return "behindthescenes";
            case Bonus::deleted: return "deleted";
            case Bonus::featurette: return "featurette";
            case Bonus::interview: return "interview";
            case Bonus::scene: return "scene";
            case Bonus::shorts: return "short";
            case Bonus::clip:
            case Bonus::other: return "other";
            default: return std::nullopt;
        }
    }

    if ((layout == Layout::emby || layout == Layout::kodi) && one.kind == Bonus::trailer) return "trailer";

    return std::nullopt;
}

// **Dodatek w nazwie pliku, którego serwer z układu nie zobaczy** (decyzja Huberta: poprawiamy tylko
// to): najpierw pisownia, którą serwer zna (`-deletedscene` → `-deleted` w Pleksie), a gdy rodzaju
// w nazwie nie zna wcale — do katalogu dodatków, już bez przyrostku, jak w przykładach Pleksa
// (`Trailers/Teaser.mkv`). Ścieżka względem katalogu pozycji; pustka — zostaje, jak jest.
std::optional<stdfs::path> rehomed(const stdfs::path& name, Layout layout) {
    const std::optional<Suffix> found = suffixed(name);

    if (!found || seen_inline(layout, *found)) return std::nullopt;

    const std::string ending = text(name.extension());

    if (const std::optional<std::string> mark = inline_for(layout, *found))
        return talcite::fs::from_string(found->head + "-" + *mark + ending);

    const std::string_view home = home_of(layout, found->kind);

    if (home.empty()) return std::nullopt;

    return talcite::fs::from_string(std::string{home}) /
           (found->head.empty() ? name.filename() : talcite::fs::from_string(found->head + ending));
}

// Towarzyszące każdego wideo pozycji. Plik, który pasuje do kilku — `Heat (1995)-DC.pl.srt` zaczyna
// się i od `Heat (1995)`, i od `Heat (1995)-DC` — należy do wideo o najdłuższym trzonie, a przy równych
// (`Heat (1995).mkv` i `Heat (1995).avi`) do pierwszego, żeby nie jechał dwa razy.
std::vector<std::vector<stdfs::path>> owned(const std::vector<Member>& members, const Folder& around) {
    std::vector<std::vector<stdfs::path>> made;

    for (const Member& one : members) made.push_back(companions(one.video, around));

    for (std::size_t at = 0; at < members.size(); ++at) {
        const std::size_t mine = text(members[at].video.stem()).size();

        std::erase_if(made[at], [&](const stdfs::path& file) {
            for (std::size_t other = 0; other < members.size(); ++other)
                if (const std::size_t theirs = text(members[other].video.stem()).size();
                    other != at && (theirs > mine || (theirs == mine && other < at)) &&
                    std::find(made[other].begin(), made[other].end(), file) != made[other].end())
                    return true;

            return false;
        });
    }

    return made;
}

// Nowe nazwy plików pozycji, po kolei: każde wideo i za nim jego towarzyszące. Wideo, które zostaje
// przy swojej nazwie, zostawia przy swoich i towarzyszące.
std::vector<std::pair<stdfs::path, stdfs::path>> renames(const std::vector<Member>& members, const Folder& around,
                                                        const Identity& identity, const Library& on) {
    std::vector<std::pair<stdfs::path, stdfs::path>> made;

    const std::vector<std::vector<stdfs::path>> riding = owned(members, around);

    for (std::size_t at = 0; at < members.size(); ++at) {
        const Member& one = members[at];
        const std::optional<std::string> wanted = member_name(one, identity, on);
        const stdfs::path name = wanted ? talcite::fs::from_string(*wanted) : one.video.filename();
        const std::string stem = text(name.stem());

        made.emplace_back(one.video, name);

        for (const stdfs::path& companion : riding[at]) {
            const stdfs::path to = wanted ? renamed(companion, one.video, stem) : companion.filename();

            const Media kind = media(companion);

            made.emplace_back(companion, kind == Media::video || kind == Media::subtitle ? rehomed(to, on.layout).value_or(to) : to);
        }
    }

    return made;
}

// Dodatki z przyrostkiem, które nie towarzyszą żadnemu wideo (`Making of-featurette.mkv`, z napisami),
// też idą tam, gdzie serwer je zobaczy — w katalogu pozycji i w katalogu wrzucanym.
void unowned(std::vector<std::pair<stdfs::path, stdfs::path>>& names, const Folder& around, Layout layout) {
    for (const Listed& one : around.all) {
        if (!one.file || (media(one.path) != Media::video && media(one.path) != Media::subtitle) || !extra(one.path)) continue;

        if (std::any_of(names.begin(), names.end(), [&one](const auto& name) { return name.first == one.path; })) continue;

        if (const std::optional<stdfs::path> moved = rehomed(one.path.filename(), layout)) names.emplace_back(one.path, *moved);
    }
}

// Katalogi, które trzeba założyć w katalogu pozycji, zanim pliki do nich pojadą — po kolei, raz.
// Katalog, który już stoi pod inną wielkością liter (`extras` wobec `Extras`), bierzemy taki, jaki
// jest: na Linuksie to byłyby dwa katalogi, a serwer i tak czyta je bez wielkości liter.
void homes(std::vector<std::pair<stdfs::path, stdfs::path>>& names, const stdfs::path& to, const Folder& around,
           std::vector<Step>& into) {
    std::vector<std::string> made;

    for (auto& [from, name] : names) {
        if (!name.has_parent_path()) continue;

        const std::string low = unicode::caseless(text(name.parent_path()));

        const auto there = std::find_if(around.all.begin(), around.all.end(),
                                        [&low](const Listed& one) { return one.folder && one.low == low; });

        if (there != around.all.end()) {
            name = there->path.filename() / name.filename();

            continue;
        }

        if (std::find(made.begin(), made.end(), low) != made.end()) continue;

        made.push_back(low);
        into.push_back(Made{to / name.parent_path()});
    }
}
// **Zatory z dokumentacji Pleksa** (L11c): najwyżej osiem części i wszystkie w jednym formacie.
// Pozycja z zatorem jest co najwyżej wątpliwa — plan nic tu nie naprawi, ale człowiek ma wiedzieć.
std::vector<Doubt> doubted(const std::vector<Member>& members, const Library& on) {
    std::vector<Doubt> made;

    if (on.layout != Layout::plex) return made;

    const Group whole{{}, true, members};

    for (const Cut& one : cut(whole)) {
        if (one.parts.size() > 8 && std::find(made.begin(), made.end(), Doubt::parts_many) == made.end())
            made.push_back(Doubt::parts_many);

        const bool mixed = std::any_of(one.parts.begin(), one.parts.end(), [&one](const stdfs::path& part) {
            return unicode::caseless(text(part.extension())) != unicode::caseless(text(one.parts.front().extension()));
        });

        if (one.parts.size() > 1 && mixed && std::find(made.begin(), made.end(), Doubt::parts_mixed) == made.end())
            made.push_back(Doubt::parts_mixed);
    }

    return made;
}

// Film w katalogu, w którym jest jedynym filmem — jedną wersją albo kilkoma, w częściach albo nie
// (L11): katalog idzie w całości pod nazwą z układu, a w nim wideo i towarzyszące dostają nazwy
// z układu. Kroki w środku mówią już o nowym miejscu katalogu. Pozycja dostaje miejsce i kroki;
// rozpoznanie i stan dokłada wołający.
Placement boxed(const stdfs::path& root, const stdfs::path& folder, const std::vector<Member>& members,
                const Folder& around, const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = folder.lexically_relative(root);
    placement.to = marked(placed(identity, on), folder);

    if (placement.from != placement.to) placement.steps.push_back(Moved{placement.from, placement.to});

    std::vector<std::pair<stdfs::path, stdfs::path>> names = renames(members, around, identity, on);

    unowned(names, around, on.layout);

    std::erase_if(names, [](const auto& one) { return one.second == one.first.filename(); });

    homes(names, placement.to, around, placement.steps);

    for (const auto& [from, name] : names) placement.steps.push_back(Moved{placement.to / from.filename(), placement.to / name});

    placement.doubts = doubted(members, on);

    // Katalogi dodatków, których serwer z układu nie zna: w Kodi pod `Extras` z własną nazwą, gdzie
    // indziej pod katalog, który serwer zna dla tego rodzaju. Katalog docelowy, który już stoi, i drugi
    // katalog do tego samego celu zostają — scalanie katalogów to nie przemianowanie.
    std::vector<std::string> aimed;
    bool extras = false;

    for (const Listed& one : around.all) {
        if (!one.folder) continue;

        const std::string name = text(one.path.filename());
        const std::optional<Bonus> kind = bonus_folder(name);

        if (!kind || seen_folder(on.layout, name)) continue;

        const std::string low = lowered(name);

        if (low == "theme-music" || low == "backdrops" || low == "backdrop") continue;

        const std::string_view home = home_of(on.layout, *kind);

        if (home.empty()) continue;

        const auto standing = std::find_if(around.all.begin(), around.all.end(), [](const Listed& other) {
            return other.folder && other.low == "extras";
        });
        const stdfs::path extras_name = standing != around.all.end() ? standing->path.filename() : stdfs::path{"Extras"};
        const stdfs::path target = on.layout == Layout::kodi ? extras_name / one.path.filename()
                                                             : talcite::fs::from_string(std::string{home});
        const std::string key = unicode::caseless(text(target));

        const bool taken = std::find(aimed.begin(), aimed.end(), key) != aimed.end() ||
                           std::any_of(around.all.begin(), around.all.end(), [&key](const Listed& other) { return other.low == key; });

        if (taken) continue;

        aimed.push_back(key);

        if (on.layout == Layout::kodi && !extras) {
            extras = true;

            const bool there = std::any_of(around.all.begin(), around.all.end(),
                                           [](const Listed& other) { return other.folder && other.low == "extras"; });

            if (!there && std::none_of(placement.steps.begin(), placement.steps.end(), [&placement](const Step& step) {
                    const auto* made = std::get_if<Made>(&step);

                    return made != nullptr && made->at == placement.to / "Extras";
                }))
                placement.steps.push_back(Made{placement.to / "Extras"});
        }

        placement.steps.push_back(Moved{placement.to / one.path.filename(), placement.to / target});
    }

    return placement;
}

// **Film na płytach w podkatalogach** (L11d): katalog idzie pod nazwę z układu jak każdy katalog
// filmu, a każda płyta oddaje swoje wideo do katalogu filmu jako ` - partN` — z towarzyszącymi ze
// swojego podkatalogu (`heat-a.srt` → `Heat (1995) - part1.srt`). Podkatalog, w którym po tym nic nie
// zostaje, idzie do kosza (`Trashed`, cofalne jak każdy krok historii); taki, w którym coś zostaje
// (próbka, okładka płyty, plik tekstowy), stoi dalej. Zatory Pleksa liczą się jak dla części obok
// siebie.
Placement disced(const stdfs::path& root, const stdfs::path& folder, const std::vector<Disc>& found,
                 const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = folder.lexically_relative(root);
    placement.to = marked(placed(identity, on), folder);

    if (placement.from != placement.to) placement.steps.push_back(Moved{placement.from, placement.to});

    std::vector<Member> members;
    std::vector<stdfs::path> emptied;

    for (const Disc& disc : found) {
        const Member member{disc.video, {}, disc.number};
        const Folder inner = listed(disc.folder);
        const stdfs::path inside = placement.to / disc.folder.filename();
        const stdfs::path name = talcite::fs::from_string(member_name(member, identity, on).value_or(text(disc.video.filename())));
        const std::vector<stdfs::path> riding = companions(disc.video, inner);

        placement.steps.push_back(Moved{inside / disc.video.filename(), placement.to / name});

        for (const stdfs::path& companion : riding)
            placement.steps.push_back(Moved{inside / companion.filename(), placement.to / renamed(companion, disc.video, text(name.stem()))});

        if (inner.all.size() == riding.size() + 1) emptied.push_back(inside);

        members.push_back(member);
    }

    for (const stdfs::path& one : emptied) placement.steps.push_back(Trashed{one});

    placement.doubts = doubted(members, on);

    return placement;
}

// Film luzem — w korzeniu albo w katalogu z kilkoma filmami: dostaje własny katalog z układu,
// a towarzyszące idą z nim. Wersje i części jednego filmu (L11) idą razem, jako jedna pozycja:
// źródłem jest pierwsze wideo, reszta stoi w `along`.
Placement loose(const stdfs::path& root, const std::vector<Member>& members, const Folder& around,
                const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = members.front().video.lexically_relative(root);
    placement.to = placed(identity, on);

    for (std::size_t at = 1; at < members.size(); ++at) placement.along.push_back(members[at].video.lexically_relative(root));

    placement.doubts = doubted(members, on);

    std::vector<std::pair<stdfs::path, stdfs::path>> names = renames(members, around, identity, on);

    if (std::all_of(names.begin(), names.end(), [&](const auto& one) {
            return one.first.lexically_relative(root) == placement.to / one.second;
        }))
        return placement;

    std::error_code why;

    if (!stdfs::exists(root / placement.to, why)) placement.steps.push_back(Made{placement.to});

    homes(names, placement.to, stdfs::exists(root / placement.to, why) ? listed(root / placement.to) : Folder{}, placement.steps);

    for (const auto& [from, name] : names) placement.steps.push_back(Moved{from.lexically_relative(root), placement.to / name});

    return placement;
}

// **NFO filmu po wykonaniu** — ostatni krok pozycji, po przenosinach, bo stare NFO jedzie z wideo
// jako plik towarzyszący i dopiero na nowym miejscu da się je uzupełnić. `movie.nfo`, które już leży
// w katalogu filmu, zostaje sobą; inaczej NFO pod nową nazwą wideo — to, które przyjechało, albo nowe
// (`fresh`). Film luzem nie ma katalogu, więc cudze `movie.nfo` obok go nie dotyczy.
Wrote noted(const Placement& placement, const stdfs::path& video, const Folder& around, bool folder,
            const Identity& identity, const Library& on) {
    if (folder)
        for (const Listed& one : around.all)
            if (one.file && one.low == "movie.nfo") return Wrote{placement.to / one.path.filename(), false};

    const std::string wanted = named(identity, on, ".nfo");
    const std::string low = unicode::caseless(text(video.stem())) + ".nfo";

    bool there = false;

    for (const stdfs::path& one : companions(video, around)) there = there || unicode::caseless(text(one.filename())) == low;

    return Wrote{placement.to / talcite::fs::from_string(wanted), !there};
}

// Tożsamość, za którą pozycja dziś idzie: wybranego kandydata albo rozpoznania.
std::optional<Identity> followed(const Placement& one) {
    if (one.chosen && *one.chosen < one.candidates.size()) return adopted(one.candidates[*one.chosen].candidate);

    if (one.recognition) return one.recognition->identity;

    return std::nullopt;
}

bool serialized(const Placement& one) {
    const std::optional<Identity> show = followed(one);

    return show && show->kind == Kind::series;
}

Standing standing_of(const Recognition& known) {
    switch (known.certainty) {
        case Certainty::high: return Standing::certain;
        case Certainty::fair:
        case Certainty::low: return Standing::doubtful;
    }

    return Standing::doubtful;
}

// Katalog przenoszony w całości sprawdza tylko swój cel — w nowym miejscu nic jeszcze nie leży.
// Katalog, który zostaje, sprawdza zmiany nazw w środku. Film luzem, który zakłada katalog, nie ma
// z czym się zderzyć; który go nie zakłada, trafia do katalogu, który już jest — i to jest kolizja,
// chyba że to jego własny katalog, a wtedy liczą się same nazwy plików.
bool taken(const stdfs::path& root, const Placement& placement, bool boxed) {
    if (boxed && placement.from != placement.to) return occupied(root, placement.from, placement.to);

    if (!boxed) {
        for (const Step& step : placement.steps)
            if (std::holds_alternative<Made>(step)) return false;

        if (placement.from.parent_path() != placement.to) return true;
    }

    for (const Step& step : placement.steps)
        if (const Moved* moved = std::get_if<Moved>(&step); moved != nullptr && occupied(root, moved->from, moved->to))
            return true;

    return false;
}

// --- Wrzucanie z zewnątrz (L8) -------------------------------------------------------------------
//
// Rzecz spoza biblioteki przychodzi **plik po pliku** (`Brought`): katalog to jego założenie
// (`Made`) i każdy plik w nim osobno, podkatalogi przed swoimi plikami. Dzięki temu wpis historii
// zna każdy przyniesiony plik, a cofnięcie wkłada do kosza dokładnie je — i katalog tylko wtedy, gdy
// nic innego w nim nie przybyło, jak przy `Made` z porządkowania. Nazwy z układu dostają wideo
// i jego towarzyszące (`names`); reszta idzie pod swoją. Flagę `moved` stawia `settle` z planu.
void itemized(const stdfs::path& origin, const stdfs::path& to, const std::map<stdfs::path, stdfs::path>& names,
              std::vector<Step>& into) {
    std::error_code why;

    if (!stdfs::is_directory(origin, why)) {
        into.push_back(Brought{origin, to, false});

        return;
    }

    into.push_back(Made{to});

    for (const Listed& one : listed(origin).all) {
        const auto renamed_as = names.find(one.path);
        const stdfs::path at = to / (renamed_as != names.end() ? renamed_as->second : one.path.filename());

        if (one.folder) itemized(one.path, at, {}, into);
        else if (one.file) into.push_back(Brought{one.path, at, false});
    }
}

// Wideo pozycji wrzucanej (L8, z wersjami od L11c): katalog, którego filmy składają się w jeden
// film, albo plik razem z wersjami i częściami wskazanymi obok niego (`along`).
std::vector<Member> members_of(const stdfs::path& origin, const std::vector<stdfs::path>& along) {
    std::error_code why;

    if (stdfs::is_directory(origin, why)) {
        const std::vector<Group> groups = grouped(films_in(listed(origin)), text(origin.filename()));

        return groups.size() == 1 ? groups.front().members : std::vector<Member>{};
    }

    if (!film(origin)) return {};

    std::vector<stdfs::path> films{origin};

    films.insert(films.end(), along.begin(), along.end());

    for (const Group& group : grouped(films, text(origin.parent_path().filename())))
        if (std::any_of(group.members.begin(), group.members.end(), [&origin](const Member& one) { return one.video == origin; }))
            return group.members;

    return {};
}

// Wideo pozycji wrzucanej: ona sama, gdy jest filmem, albo jedyny film w jej katalogu.
std::optional<stdfs::path> video_of(const stdfs::path& origin) {
    const std::vector<Member> found = members_of(origin, {});

    return found.empty() ? std::nullopt : std::optional{found.front().video};
}

// Miejsce i kroki z układu dla rzeczy wrzucanej: katalog z jednym filmem idzie pod katalog z układu
// razem z resztą swojej treści, film luzem — do własnego katalogu z towarzyszącymi spod tego samego
// katalogu źródłowego. Katalog z układu zawsze powstaje: taki, który już stoi, jest kolizją, jak
// przy filmie luzem w porządkowaniu.
Placement laid(const stdfs::path& origin, const std::vector<Member>& members, const Folder& around,
               const Identity& identity, const Library& on) {
    std::error_code why;

    const bool folder = stdfs::is_directory(origin, why);

    Placement made;
    made.from = origin;
    made.to = folder ? marked(placed(identity, on), origin) : placed(identity, on);

    std::vector<std::pair<stdfs::path, stdfs::path>> listed_names = renames(members, around, identity, on);

    if (folder) unowned(listed_names, around, on.layout);

    // Katalogi dodatków, których jeszcze nie ma, powstają zaraz za katalogiem pozycji (L11c).
    std::vector<Step> homed;

    homes(listed_names, made.to, folder ? around : Folder{}, homed);

    const std::map<stdfs::path, stdfs::path> names(listed_names.begin(), listed_names.end());

    if (folder) {
        itemized(origin, made.to, names, made.steps);

        made.steps.insert(made.steps.begin() + 1, homed.begin(), homed.end());

        return made;
    }

    made.steps.push_back(Made{made.to});

    for (Step& one : homed) made.steps.push_back(std::move(one));

    for (const auto& [from, name] : names) made.steps.push_back(Brought{from, made.to / name, false});

    made.doubts = doubted(members, on);

    return made;
}

// Reszta katalogu płyty przy wrzucaniu: to, czego nie wzięły płyty, w tym samym układzie
// podkatalogów. Katalog powstaje tylko wtedy, gdy coś do niego przychodzi — płyta, z której wyjechało
// wszystko, po drugiej stronie nie zostawia pustego `CD1`.
void remainder_of(const stdfs::path& origin, const stdfs::path& to, const std::vector<stdfs::path>& taken,
                  std::vector<Step>& into) {
    std::vector<Step> mine;

    for (const Listed& one : listed(origin).all) {
        if (std::find(taken.begin(), taken.end(), one.path) != taken.end()) continue;

        if (one.folder) remainder_of(one.path, to / one.path.filename(), taken, mine);
        else if (one.file) mine.push_back(Brought{one.path, to / one.path.filename(), false});
    }

    if (mine.empty()) return;

    into.push_back(Made{to});

    for (Step& one : mine) into.push_back(std::move(one));
}

// **Film na płytach wrzucany z zewnątrz** (L11d przy L8, U6): ta sama robota co `disced`
// w porządkowaniu, tylko krokami przyniesienia. Katalog filmu z układu, w nim wideo każdej płyty jako
// ` - partN` z towarzyszącymi z jej podkatalogu; reszta treści (okładka, NFO, próbka w podkatalogu
// płyty) jedzie pod swoją nazwą i na swoje miejsce.
Placement brought_discs(const stdfs::path& origin, const std::vector<Disc>& found, const Identity& identity,
                        const Library& on) {
    Placement made;
    made.from = origin;
    made.to = marked(placed(identity, on), origin);

    made.steps.push_back(Made{made.to});

    std::vector<stdfs::path> taken;
    std::vector<Member> members;

    for (const Disc& disc : found) {
        const Member member{disc.video, {}, disc.number};
        const stdfs::path name = talcite::fs::from_string(member_name(member, identity, on).value_or(text(disc.video.filename())));

        made.steps.push_back(Brought{disc.video, made.to / name, false});
        taken.push_back(disc.video);

        for (const stdfs::path& companion : companions(disc.video, listed(disc.folder))) {
            made.steps.push_back(Brought{companion, made.to / renamed(companion, disc.video, text(name.stem())), false});
            taken.push_back(companion);
        }

        members.push_back(member);
    }

    for (const Listed& one : listed(origin).all) {
        if (one.folder) remainder_of(one.path, made.to / one.path.filename(), taken, made.steps);
        else if (one.file) made.steps.push_back(Brought{one.path, made.to / one.path.filename(), false});
    }

    made.doubts = doubted(members, on);

    return made;
}

// Tak, jak jest: pod swoją nazwą w katalogu, który wskazał człowiek. Film luzem bierze ze sobą
// towarzyszące spod swojego katalogu — pod ich własnymi nazwami, obok siebie — bo wskazany jako
// osobna pozycja towarzyszący jedzie z filmem (`dropped`).
void as_is(Placement& one, const stdfs::path& into) {
    one.to = into / one.from.filename();
    one.steps.clear();

    itemized(one.from, one.to, {}, one.steps);

    std::error_code why;

    if (!film(one.from) || stdfs::is_directory(one.from, why)) return;

    // Wersje i części wskazane razem (L11c) jadą obok, każda z własnymi towarzyszącymi (`owned`).
    std::vector<Member> members{Member{one.from, {}, std::nullopt}};

    for (const stdfs::path& also : one.along) members.push_back(Member{also, {}, std::nullopt});

    const std::vector<std::vector<stdfs::path>> riding = owned(members, listed(one.from.parent_path()));

    for (std::size_t at = 0; at < members.size(); ++at) {
        if (at > 0) one.steps.push_back(Brought{members[at].video, into / members[at].video.filename(), false});

        for (const stdfs::path& companion : riding[at]) one.steps.push_back(Brought{companion, into / companion.filename(), false});
    }
}

// Gdzie wrzucana pozycja kładzie cokolwiek — katalogi i pliki.
std::vector<stdfs::path> targets(const Placement& one) {
    std::vector<stdfs::path> made;

    for (const Step& step : one.steps) {
        if (const auto* folder = std::get_if<Made>(&step)) made.push_back(folder->at);
        else if (const auto* file = std::get_if<Brought>(&step)) made.push_back(file->at);
    }

    return made;
}

// Cel planu i pozycje, które w niego celują — pod kluczem bez wielkości liter; `where` to pisownia
// pierwszej z nich.
struct Aimed {
    stdfs::path where;
    std::vector<std::size_t> which;
};

// **Stany wrzucenia.** Pewna — za kandydatem albo z rozpoznania pewnego — idzie na miejsce z układu;
// do potwierdzenia i nieznana idą tak, jak są, do wskazanego katalogu, dopóki człowiek nie wybierze
// kandydata. Kolizja: którykolwiek cel już stoi na dysku albo dwie pozycje celują w to samo.
void settle_dropped(Plan& plan) {
    const stdfs::path root = plan.library.root;

    std::vector<Standing> wanted(plan.placements.size(), Standing::unknown);
    std::vector<std::vector<Clash>> own(plan.placements.size());

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        Placement& one = plan.placements[at];

        if (one.chosen && !one.steps.empty()) wanted[at] = Standing::certain;
        else if (one.recognition) wanted[at] = standing_of(*one.recognition);

        // Serial pewny (L9a) zna kolizje swoich odcinków; kroki ma już z `redrawn`.
        if (wanted[at] == Standing::certain && serialized(one)) own[at] = shelved(plan.library, one, *followed(one)).clashes;

        if (wanted[at] != Standing::certain) as_is(one, plan.into);

        for (Step& step : one.steps)
            if (auto* file = std::get_if<Brought>(&step)) file->moved = plan.moving;
    }

    // Cele grupujemy po kluczu bez wielkości liter i postaci Unicode: `Heat (1995)` i `heat (1995)`
    // to na Windows i macOS jeden katalog, a biblioteka bywa dzielona z nimi przez sieć — więc dwa
    // takie cele są kolizją także na Linuksie.
    std::map<std::string, Aimed> aimed;

    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        for (const stdfs::path& one : targets(plan.placements[at])) {
            Aimed& slot = aimed[unicode::caseless(text(one))];

            if (slot.which.empty()) slot.where = one;

            slot.which.push_back(at);
        }

    std::vector<bool> clashing(plan.placements.size(), false);

    plan.clashes.clear();

    for (std::vector<Clash>& some : own)
        for (Clash& one : some) plan.clashes.push_back(std::move(one));

    for (const auto& [key, slot] : aimed) {
        const std::vector<std::size_t>& which = slot.which;

        std::error_code why;

        const bool stood = stdfs::exists(stdfs::symlink_status(root / slot.where, why));

        if (!stood && which.size() < 2) continue;

        for (const std::size_t at : which) {
            if (clashing[at]) continue;

            clashing[at] = true;
            plan.clashes.push_back(Clash{plan.placements[at].to, {plan.placements[at].from}});
        }
    }

    // Serial, z którego nic nie przyjdzie, bo każdy odcinek ma zajęte miejsce, jest kolizją.
    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        plan.placements[at].standing =
            clashing[at] || (plan.placements[at].steps.empty() && !own[at].empty()) ? Standing::clashing : wanted[at];
}

}

// Kolizje i stany całego planu, od nowa. Pozycja z krokami zderza się z inną, gdy obie celują
// w to samo miejsce, albo gdy jej cel zajmuje coś innego. Katalog w całości od filmu luzem odróżnia
// dysk: pozycja z katalogu ma za źródło katalog.
//
// Stan: bez rozpoznania i bez wybranego kandydata — nieznana; bez kroków — w porządku; w kolizji —
// kolizja; z kandydatem, za którym idzie plan — pewna; inaczej pewność rozpoznania mówi, czy pewna,
// czy do potwierdzenia.
void settle(const Library& on, Plan& plan) {
    if (plan.cause == Cause::drop) {
        settle_dropped(plan);

        return;
    }

    const stdfs::path root = on.root;

    // Serial (L9a) zna kolizje swoich odcinków — kroki ma już z `redrawn`; zajęty katalog serialu
    // kolizją nie jest, bo serial się do niego dokłada.
    std::vector<std::vector<Clash>> own(plan.placements.size());
    std::vector<bool> serials(plan.placements.size(), false);

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        if (!serialized(plan.placements[at])) continue;

        own[at] = shelved(on, plan.placements[at], *followed(plan.placements[at])).clashes;
        serials[at] = true;
    }

    std::map<std::string, Aimed> aimed;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        if (plan.placements[at].steps.empty()) continue;

        Aimed& slot = aimed[unicode::caseless(text(plan.placements[at].to))];

        if (slot.which.empty()) slot.where = plan.placements[at].to;

        slot.which.push_back(at);
    }

    std::vector<bool> clashing(plan.placements.size(), false);

    plan.clashes.clear();

    for (const auto& [key, slot] : aimed) {
        const stdfs::path& to = slot.where;
        const std::vector<std::size_t>& which = slot.which;

        bool crowded = which.size() > 1;

        for (const std::size_t at : which) {
            std::error_code why;

            const Placement& one = plan.placements[at];

            if (!serials[at] && taken(root, one, stdfs::is_directory(root / one.from, why))) crowded = true;
        }

        if (!crowded) continue;

        Clash clash;
        clash.at = to;

        for (const std::size_t at : which) {
            clash.from.push_back(plan.placements[at].from);
            clashing[at] = true;
        }

        plan.clashes.push_back(std::move(clash));
    }

    for (std::vector<Clash>& some : own)
        for (Clash& one : some) plan.clashes.push_back(std::move(one));

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        Placement& one = plan.placements[at];

        if (!one.recognition && !one.chosen) one.standing = Standing::unknown;
        else if (one.steps.empty()) one.standing = own[at].empty() ? Standing::tidy : Standing::clashing;
        else if (clashing[at]) one.standing = Standing::clashing;
        else if (one.chosen) one.standing = Standing::certain;
        else one.standing = standing_of(*one.recognition);

        if (!one.doubts.empty() && (one.standing == Standing::tidy || one.standing == Standing::certain))
            one.standing = Standing::doubtful;
    }
}

// Miejsce i kroki pozycji od nowa, dla tożsamości, za którą plan dziś idzie: kandydata wybranego
// albo rozpoznania. Dysk mówi, czy źródło to katalog w całości, czy film luzem, i daje spis dla
// towarzyszących. Pozycja bez żadnej tożsamości nie ma dokąd iść.
Placement redrawn(const Library& on, Placement given) {
    const stdfs::path root = on.root;

    const bool candidate = given.chosen && *given.chosen < given.candidates.size();
    const std::optional<Identity> identity = followed(given);

    if (!identity) {
        given.to.clear();
        given.steps.clear();

        return given;
    }

    // Album (L12d) idzie pod nowe miejsce z tymi samymi nazwami utworów, a za kandydatem dokłada
    // `album.nfo` w katalogu albumu — to, które stoi, uzupełnia się, jak NFO filmu.
    if (identity->kind == Kind::album) {
        Placement made = arranged(on, std::move(given), *identity);

        if (candidate && on.described) {
            const Folder around = listed(root / made.from);
            const bool there = std::any_of(around.all.begin(), around.all.end(),
                                           [](const Listed& one) { return one.low == "album.nfo"; });

            made.steps.push_back(Wrote{made.to / "album.nfo", !there});
        }

        return made;
    }

    // Serial (L9a) ma kroki ze swoich odcinków, w bibliotece i spoza niej, a za kandydatem — na końcu
    // kroki NFO serialu, sezonów i odcinków (L9b2), jak film.
    if (identity->kind == Kind::series) {
        Laid laid = shelved(on, given, *identity);

        if (candidate && on.described)
            for (Wrote& one : described(on, given, *identity, laid)) laid.steps.push_back(std::move(one));

        given.to = std::move(laid.to);
        given.steps = std::move(laid.steps);

        return given;
    }

    // Wrzucana pozycja (L8) ma źródło spoza biblioteki, więc ścieżkę bezwzględną. Bez wideo, z którym
    // dałoby się ją ułożyć, zostaje bez kroków — `settle` położy ją tak, jak jest.
    if (given.from.is_absolute()) {
        const std::vector<Member> members = members_of(given.from, given.along);

        given.to.clear();
        given.steps.clear();

        // Katalog z płytami w podkatalogach (L11d) — bez filmu na wierzchu, jak przy porządkowaniu.
        if (std::error_code why; members.empty() && stdfs::is_directory(given.from, why)) {
            const Folder around = listed(given.from);
            const std::vector<Disc> found = films_in(around).empty() ? discs(given.from) : std::vector<Disc>{};

            if (!found.empty() && identity->kind == Kind::movie) {
                Placement fresh = brought_discs(given.from, found, *identity, on);

                given.to = std::move(fresh.to);
                given.steps = std::move(fresh.steps);
                given.doubts = std::move(fresh.doubts);

                if (candidate && on.described)
                    given.steps.push_back(noted(given, found.front().video, around, true, *identity, on));

                return given;
            }
        }

        if (members.empty()) return given;

        std::error_code why;

        const bool folder = stdfs::is_directory(given.from, why);
        const Folder around = folder ? listed(given.from) : listed(given.from.parent_path());

        Placement fresh = laid(given.from, members, around, *identity, on);

        given.to = std::move(fresh.to);
        given.steps = std::move(fresh.steps);
        given.doubts = std::move(fresh.doubts);

        if (candidate && on.described && identity->kind == Kind::movie)
            given.steps.push_back(noted(given, members.front().video, around, folder, *identity, on));

        return given;
    }

    const stdfs::path at = root / given.from;

    std::error_code why;

    const bool folder = stdfs::is_directory(at, why);
    const Folder around = folder ? listed(at) : listed(at.parent_path());

    std::vector<Member> members;

    if (folder) {
        if (const std::vector<Group> groups = grouped(films_in(around), text(at.filename())); groups.size() == 1)
            members = groups.front().members;
    } else {
        std::vector<stdfs::path> films{at};

        for (const stdfs::path& one : given.along) films.push_back(root / one);

        for (const Group& group : grouped(films, text(at.parent_path().filename())))
            if (std::any_of(group.members.begin(), group.members.end(), [&at](const Member& one) { return one.video == at; }))
                members = group.members;
    }

    // Płyty w podkatalogach (L11d) — tylko w katalogu bez filmu na wierzchu, jak przy rysowaniu.
    const std::vector<Disc> found = folder && members.empty() && films_in(around).empty() ? discs(at) : std::vector<Disc>{};

    Placement fresh = !found.empty() ? disced(root, at, found, *identity, on)
                      : folder       ? boxed(root, at, members, around, *identity, on)
                                     : loose(root, members, around, *identity, on);

    given.to = std::move(fresh.to);
    given.steps = std::move(fresh.steps);

    // Opis ze źródła idzie do NFO tylko za kandydatem — rozpoznanie z dysku nie ma czego dopisać.
    // Film na płytach pisze NFO pod nazwą z układu w katalogu filmu, jak każdy.
    const std::optional<stdfs::path> video = !members.empty() ? std::optional{members.front().video}
                                             : !found.empty() ? std::optional{found.front().video}
                                                              : std::nullopt;

    if (candidate && video && on.described && identity->kind == Kind::movie)
        given.steps.push_back(noted(given, *video, around, folder, *identity, on));

    return given;
}

namespace {

Plan drawn(const Library& on, const codecs::Readers& readers) {
    const stdfs::path root = on.root;

    Plan made;
    made.library = on;

    // Muzyka (L12d) ma własne pozycje — albumy — i niczego z filmów nie dzieli poza stanami. Przychodzą
    // w porządku spisu katalogów, piętro po piętrze, więc sortować ich nie trzeba.
    if (on.realm == Realm::music) {
        made.placements = albums(on, readers);

        settle(on, made);

        return made;
    }

    // Worek — katalog z kilkoma filmami — wie o sobie plan, więc rozpoznanie nie liczy go od nowa dla
    // każdego filmu w środku.
    const auto consider = [&](const stdfs::path& video, bool folder, const std::vector<Member>& members,
                              const Folder& around, bool bagged) {
        const std::optional<Recognition> known = recognition(video, on, readers, bagged);

        if (!known) {
            Placement one;
            one.from = video.lexically_relative(root);

            made.placements.push_back(std::move(one));

            return;
        }

        if (known->identity.kind != Kind::movie) return;

        Placement one = folder ? boxed(root, video, members, around, known->identity, on)
                               : loose(root, members, around, known->identity, on);

        one.recognition = known;

        made.placements.push_back(std::move(one));
    };

    const Folder top = listed(root);

    std::vector<Serial> serials;
    std::vector<stdfs::path> loose_films;

    for (const Listed& one : top.all) {
        if (unseen(one.path)) continue;

        if (one.folder) {
            const Folder inner = listed(one.path);

            if (serialish(inner, on))
                if (std::optional<Serial> found = serial(one.path, on)) {
                    serials.push_back(std::move(*found));

                    continue;
                }

            // Wersje i części jednego filmu to jeden film (L11); worek to kilka filmów.
            const std::vector<Group> groups = grouped(films_in(inner), text(one.path.filename()));

            if (groups.size() >= 2) {
                for (const Group& group : groups) consider(group.members.front().video, false, group.members, inner, true);

                continue;
            }

            // Bez filmu w samym katalogu — może płyty w podkatalogach (L11d).
            if (groups.empty())
                if (const std::vector<Disc> found = discs(one.path); !found.empty()) {
                    const std::optional<Recognition> known = recognition(one.path, on, readers, false);

                    if (!known) {
                        Placement unknown;
                        unknown.from = one.path.lexically_relative(root);

                        made.placements.push_back(std::move(unknown));
                    } else if (known->identity.kind == Kind::movie) {
                        Placement placement = disced(root, one.path, found, known->identity, on);

                        placement.recognition = known;

                        made.placements.push_back(std::move(placement));
                    }

                    continue;
                }

            consider(one.path, true, groups.empty() ? std::vector<Member>{} : groups.front().members, inner, false);

            continue;
        }

        if (!one.file || !film(one.path)) continue;

        if (std::optional<Serial> found = serial(one.path, on)) {
            serials.push_back(std::move(*found));

            continue;
        }

        loose_films.push_back(one.path);
    }

    // Filmy luzem w korzeniu, z wersjami i częściami razem — korzeń jest workiem bez nazwy.
    for (const Group& group : grouped(loose_films, {})) consider(group.members.front().video, false, group.members, top, false);

    for (Placement& one : gathered(std::move(serials), on, false)) made.placements.push_back(redrawn(on, std::move(one)));

    // Porządek przed stanami: kolizja wymienia źródła w porządku planu, a filmy luzem z korzenia
    // dochodzą na końcu, po zebraniu ich w wersje (L11).
    std::sort(made.placements.begin(), made.placements.end(),
              [](const Placement& one, const Placement& two) { return one.from < two.from; });

    settle(on, made);

    return made;
}

}

// **Plan wrzucenia** (L8) na puli: każda wskazana rzecz z rozpoznaniem — film luzem albo katalog
// z jednym filmem — i miejscem z układu albo tak, jak jest. Plik, który jest towarzyszącym innego
// wskazanego filmu z tego samego katalogu, jedzie z nim i nie jest osobną pozycją. Niczego nie pisze.
talcite::Promise<Plan> dropped(Library on, std::vector<stdfs::path> these, stdfs::path into, bool moving,
                               codecs::Readers readers) {
    return talcite::Promise<Plan>{[on = std::move(on), these = std::move(these), into = std::move(into), moving,
                                   readers = std::move(readers)](auto resolve, auto) {
        Plan made;
        made.library = on;
        made.cause = Cause::drop;
        made.moving = moving;

        const stdfs::path relative = into.lexically_normal().lexically_relative(on.root.lexically_normal());

        made.into = relative == "." ? stdfs::path{} : relative;

        // Muzyka (L12d): każdy wskazany katalog, który jest albumem, idzie pod miejsce z układu ze swoimi
        // utworami; reszta — utwór luzem, katalog wykonawcy — tak, jak jest, do wskazanego katalogu.
        if (on.realm == Realm::music) {
            for (const stdfs::path& one : these) {
                std::optional<Placement> album = dropped_album(one, on, readers);

                if (!album) {
                    Placement placement;
                    placement.from = one;

                    album = std::move(placement);
                }

                made.placements.push_back(redrawn(on, std::move(*album)));
            }

            std::sort(made.placements.begin(), made.placements.end(),
                      [](const Placement& left, const Placement& right) { return left.from < right.from; });

            settle(on, made);

            resolve(std::move(made));

            return;
        }

        std::map<stdfs::path, Folder> folders;

        const auto around = [&folders](const stdfs::path& folder) -> const Folder& {
            auto found = folders.find(folder);

            if (found == folders.end()) found = folders.emplace(folder, listed(folder)).first;

            return found->second;
        };

        std::vector<stdfs::path> sorted = these;

        std::sort(sorted.begin(), sorted.end());

        std::vector<stdfs::path> riding;
        std::map<stdfs::path, std::vector<stdfs::path>> along;

        for (const stdfs::path& one : sorted)
            if (film(one))
                for (const stdfs::path& companion : companions(one, around(one.parent_path()))) riding.push_back(companion);

        // Wskazane razem wersje i części jednego filmu (L11c) jadą jako jedna pozycja: pierwsza niesie
        // resztę, a reszta nie jest osobną pozycją.
        std::map<stdfs::path, std::vector<stdfs::path>> beside;

        for (const stdfs::path& one : sorted)
            if (film(one) && std::find(riding.begin(), riding.end(), one) == riding.end()) beside[one.parent_path()].push_back(one);

        for (const auto& [folder, films] : beside)
            for (const Group& group : grouped(films, text(folder.filename()))) {
                for (std::size_t at = 1; at < group.members.size(); ++at) {
                    along[group.members.front().video].push_back(group.members[at].video);
                    riding.push_back(group.members[at].video);

                    for (const stdfs::path& companion : companions(group.members[at].video, around(folder))) riding.push_back(companion);
                }
            }

        std::vector<Serial> serials;

        for (const stdfs::path& one : sorted) {
            if (std::find(riding.begin(), riding.end(), one) != riding.end()) continue;

            // Serial (L9a) — katalog serialu, paczka sezonu albo odcinek — rozpoznaje się tak samo, jakby
            // leżał w korzeniu, a składa w pozycje dopiero razem z resztą.
            Library above = on;

            above.root = one.parent_path();

            if (std::optional<Serial> found = serial(one, above)) {
                serials.push_back(std::move(*found));

                continue;
            }

            Placement placement;
            placement.from = one;

            if (const auto found = along.find(one); found != along.end()) placement.along = found->second;

            // Rozpoznanie tak, jakby rzecz leżała już w korzeniu biblioteki: nazwa i NFO mówią o niej
            // to samo, a głębokość wobec korzenia — prawdziwego, poza nią — nic by nie znaczyła.
            // Katalog z płytami (L11d) rozpoznaje się po swojej nazwie, jak przy porządkowaniu.
            std::error_code why;

            const bool disced_folder = !video_of(one) && stdfs::is_directory(one, why) &&
                                       films_in(listed(one)).empty() && !discs(one).empty();

            if (video_of(one) || disced_folder) {
                Library beside = on;

                beside.root = one.parent_path();

                const std::optional<Recognition> known = recognition(one, beside, readers, false);

                if (known && known->identity.kind == Kind::movie) placement.recognition = known;
            }

            made.placements.push_back(redrawn(on, std::move(placement)));
        }

        for (Placement& one : gathered(std::move(serials), on, true)) made.placements.push_back(redrawn(on, std::move(one)));

        settle(on, made);

        resolve(std::move(made));
    }};
}

// Plan całej biblioteki na puli. **Nie pisze niczego** — to jest sprawdzane wprost, spisem przed i po.
talcite::Promise<Plan> planned(Library on, codecs::Readers readers) {
    return talcite::Promise<Plan>{[on = std::move(on), readers = std::move(readers)](auto resolve, auto) {
        resolve(drawn(on, readers));
    }};
}

// **Pewne same** (L10): ile pozycji wykonałoby się bez okna planu i ile czeka na człowieka — do
// potwierdzenia, kolizje i nieznane, bo wszystkie trzy idą potem do okna planu. Te w porządku nie
// liczą się nigdzie: nie ma przy nich czego robić.
std::size_t certain(const Plan& plan) {
    return static_cast<std::size_t>(std::count_if(plan.placements.begin(), plan.placements.end(),
                                                  [](const Placement& one) { return one.standing == Standing::certain; }));
}

std::size_t undecided(const Plan& plan) {
    return static_cast<std::size_t>(std::count_if(plan.placements.begin(), plan.placements.end(), [](const Placement& one) {
        return one.standing != Standing::certain && one.standing != Standing::tidy;
    }));
}

// Kłopot ze źródłem w planie raz na źródło i powód. Powodem jest odmowa źródła, a przy uścisku TLS,
// któremu przejściówka podała powód, także ten powód — razem z nazwą serwera, bo okno mówi o niej.
void hindered(Plan& plan, std::string source, const std::exception& why) {
    const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);

    Hitch made{std::move(source), trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken, why.what()};

    if (const talcite::net::TlsTrouble* tls = insecure(why)) {
        made.secure = tls->why();
        made.host = tls->host();
    }

    for (const Hitch& one : plan.hitches)
        if (one.source == made.source && one.why == made.why && one.secure == made.secure) return;

    plan.hitches.push_back(std::move(made));
}

}
