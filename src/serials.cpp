#include "serials.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "twa/convention.hpp"
#include "unicode.hpp"

// **Seriale w planie** (L9a): serial z dysku jest jedną pozycją planu, choćby leżał w kilku
// miejscach — katalog serialu, paczki sezonów (`Show.S02.1080p`) i odcinki luzem
// (`Show.S03E01.mkv`) o tym samym tytule składają się w jedno (`gathered`). Pozycja niesie swoje
// odcinki (`Part`), a kroki liczy `shelved`: katalog serialu pod nazwą z układu, sezony w katalogach
// sezonów, odcinki pod nazwą z kodem, z napisami i resztą towarzyszących. Dokładanie do katalogu,
// który już stoi, kolizją nie jest; kolizją jest dopiero zajęty plik — wtedy ten jeden odcinek zostaje,
// a reszta idzie. Plan czyta dysk wyłącznie w puli, jak reszta planu.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// Ścieżka wewnątrz katalogu, gdy `one` w nim leży albo nim jest.
std::optional<stdfs::path> inside(const stdfs::path& one, const stdfs::path& folder) {
    const stdfs::path inner = one.lexically_normal().lexically_relative(folder.lexically_normal());

    if (inner.empty() || *inner.begin() == "..") return std::nullopt;

    return inner;
}

// Numer sezonu z nazwy katalogu w serialu: `Season 02`, `Specials`, `S02` albo paczka wstawiona
// do serialu, jak przyszła.
std::optional<int> season_of(std::string_view name, const Library& on) {
    if (const std::optional<int> count = seasoned(name, convention(on.layout))) return count;

    if (const std::optional<Packed> pack = packed(name)) return pack->season;

    return std::nullopt;
}

Identity season_under(const Identity& show, std::optional<int> number) {
    Identity made;

    made.kind = Kind::season;
    made.number = number;
    made.parent = std::make_shared<const Identity>(show);

    return made;
}

// Ten sam odcinek pod serialem, za którym idzie pozycja — numer sezonu zostaje.
Identity reparented(const Identity& episode, const Identity& show) {
    Identity made = episode;

    made.parent = std::make_shared<const Identity>(season_under(show, episode.parent->number));

    return made;
}

// Odcinki w katalogu — pliki wideo z kodem w nazwie, każdy pod sezonem ze swojego kodu.
void collected(const stdfs::path& folder, const Identity& show, std::vector<Part>& into) {
    for (const Listed& one : listed(folder).all) {
        if (!one.file || unseen(one.path) || !film(one.path)) continue;

        const std::optional<Episodic> coded = episodic(text(one.path.stem()));

        if (!coded) continue;

        Identity episode;

        episode.kind = Kind::episode;
        episode.title = coded->title;
        episode.number = coded->number;
        episode.through = coded->through;
        episode.parent = std::make_shared<const Identity>(season_under(show, coded->season));

        if (valid(episode)) into.push_back(Part{one.path, std::move(episode)});
    }
}

// Klucz tytułu do składania: litery i cyfry bez wielkości, bez znaków ASCII między nimi —
// `The.Office.US` i `The Office (US)` to ten sam serial. Poza ASCII klucz bez wielkości liter
// i bez różnicy postaci Unicode (`unicode::caseless`), więc `Świat.według.Kiepskich` z macOS
// spotyka `świat według kiepskich` spisany gdzie indziej.
std::string keyed(std::string_view title) {
    std::string made;

    for (const char sign : unicode::caseless(title)) {
        const auto byte = static_cast<unsigned char>(sign);

        if (byte >= 0x80) made += sign;
        else if (std::isalnum(byte) != 0) made += static_cast<char>(std::tolower(byte));
    }

    return made;
}

// Ten sam serial: ten sam klucz tytułu, a rok — gdy znają go obie strony — ten sam.
bool akin(const Identity& one, const Identity& two) {
    return keyed(one.title) == keyed(two.title) &&
           (!one.years.from || !two.years.from || *one.years.from == *two.years.from);
}

// Odcinek z części ma zawsze sezon z numerem — tak go składa `collected` i rozpoznanie, a `valid` pilnuje.
int season_number(const Part& one) { return *one.identity.parent->number; }

std::vector<const Part*> ordered(const std::vector<Part>& parts) {
    std::vector<const Part*> made;

    for (const Part& one : parts) made.push_back(&one);

    std::sort(made.begin(), made.end(), [](const Part* left, const Part* right) {
        return std::tuple{season_number(*left), left->identity.number, left->from} <
               std::tuple{season_number(*right), right->identity.number, right->from};
    });

    return made;
}

stdfs::path joined(const stdfs::path& folder, const stdfs::path& inner) { return inner == "." ? folder : folder / inner; }

// Przeniesienia katalogów zaplanowane wcześniej: `earlier` cofa ścieżkę z chwili kroku na dzisiejszy
// dysk, `later` niesie dzisiejszą ścieżkę na miejsce w chwili kroku. Sam przeniesiony katalog wychodzi
// pod nową nazwą bez dodatków — tak porównuje się go z katalogiem serialu.
stdfs::path earlier(stdfs::path relative, const std::vector<Moved>& shifts) {
    for (auto one = shifts.rbegin(); one != shifts.rend(); ++one)
        if (const std::optional<stdfs::path> inner = inside(relative, one->to)) relative = joined(one->from, *inner);

    return relative;
}

stdfs::path later(stdfs::path relative, const std::vector<Moved>& shifts) {
    for (const Moved& one : shifts)
        if (const std::optional<stdfs::path> inner = inside(relative, one.from)) relative = joined(one.to, *inner);

    return relative;
}

// Rodzaj katalogu w korzeniu biblioteki według rozpoznania.
std::optional<Kind> kind_at(const stdfs::path& folder, const Library& on) {
    const std::optional<Identity> known = guessed(folder, on);

    return known ? std::optional{known->kind} : std::nullopt;
}

// **Katalog serialu w bibliotece.** Nazwa z układu — a gdy pod inną pisownią tych samych lat stoi
// serial, to ten katalog: sam rok przy układzie z zakresem (`Show (2008)` dla zakończonego
// `Show (2008-2013)`), zakres przy układzie bez zakresu albo otwarty zakres `Show (2008-)`, który
// pisaliśmy przed L9b. Wszystkie mówią o tym samym serialu, a człowiek już jedną wybrał, więc
// serial nie zmienia nazwy dla samej pisowni lat. Film pod inną pisownią serialem nie jest.
stdfs::path homed(const Identity& show, const Library& on) {
    const stdfs::path wanted = placed(show, on);

    std::error_code why;

    if (stdfs::is_directory(on.root / wanted, why)) return wanted;

    std::vector<std::string> spellings;

    for (const Layout other : {Layout::neutral, Layout::jellyfin}) {
        Library spelled = on;

        spelled.layout = other;

        spellings.push_back(text(placed(show, spelled)));
    }

    if (show.years.from) {
        std::string open = spellings.front();

        open.insert(open.size() - 1, "-");
        spellings.push_back(std::move(open));
    }

    for (const std::string& one : spellings) {
        const stdfs::path path = talcite::fs::from_string(one);

        if (path != wanted && kind_at(on.root / path, on) == Kind::series) return path;
    }

    // Katalog serialu ze znacznikami (`Show (2008) [tvdbid-81189]`) to ten sam serial pod tą samą
    // nazwą — znaczniki zostają, a serial się do niego dokłada. Nazwy bez nawiasów odpadają, zanim
    // ktokolwiek zapyta dysk o rodzaj.
    spellings.push_back(text(wanted));

    std::error_code trouble;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{on.root, trouble}) {
        const std::string name = text(one.path().filename());

        if (name.find_first_of("{[") == std::string::npos) continue;

        const std::string bare = unmarked(name);

        if (bare == name || std::find(spellings.begin(), spellings.end(), bare) == spellings.end()) continue;

        if (kind_at(one.path(), on) == Kind::series) return one.path().filename();
    }

    return wanted;
}

// Katalog sezonu pod katalogiem serialu, nazwą z układu.
stdfs::path season_at(const stdfs::path& to, const Identity& show, std::optional<int> number, const Library& on) {
    return to / placed(season_under(show, number), on).filename();
}

// Katalog serialu w bibliotece: pozycja, która się zaczyna od katalogu rozpoznanego jako serial.
bool home_at(const stdfs::path& folder, const Library& on) {
    std::error_code why;

    if (!stdfs::is_directory(folder, why)) return false;

    const std::optional<Identity> known = guessed(folder, on);

    return known && known->kind == Kind::series;
}

// **Serial w bibliotece.** Katalog serialu, który nie stoi pod nazwą z układu, zmienia nazwę — chyba
// że ta nazwa jest zajęta, a wtedy jego treść dokłada się do tamtego katalogu. Katalog z odcinkami
// jednego sezonu — w serialu albo paczka w korzeniu — idzie w całości na miejsce sezonu, gdy go nie
// ma; inaczej jego odcinki idą po jednym. Odcinek bierze swoje towarzyszące; jego cel albo cel
// któregoś z nich zajęty przez coś innego to kolizja tego odcinka. Katalog, z którego wyszło
// wszystko, idzie do kosza — wraz z pustymi podkatalogami, od najgłębszych.
Laid tidied(const Library& on, const Placement& one, const Identity& show) {
    const stdfs::path root = on.root;

    Laid made;
    made.to = homed(show, on);

    const stdfs::path& to = made.to;

    std::error_code why;

    std::vector<Moved> shifts;
    std::set<stdfs::path> claimed;
    std::set<stdfs::path> sources;
    std::set<stdfs::path> whole;

    const auto stands = [&](const stdfs::path& at) {
        return stdfs::exists(stdfs::symlink_status(root / earlier(at, shifts), why));
    };
    const auto folder_at = [&](const stdfs::path& at) {
        return stdfs::is_directory(stdfs::symlink_status(root / earlier(at, shifts), why));
    };
    const auto same = [&](const stdfs::path& left, const stdfs::path& right) {
        return stdfs::equivalent(root / earlier(left, shifts), root / earlier(right, shifts), why);
    };

    const bool standing = stands(to);

    std::optional<stdfs::path> home;

    if (!one.from.empty() && home_at(root / one.from, on)) home = one.from;

    if (home && *home != to && (!standing || same(*home, to))) {
        shifts.push_back(Moved{*home, to});
        whole.insert(*home);
    }

    const bool renamed_home = !shifts.empty();

    // Plik albo film w miejscu katalogu serialu blokuje cały serial — do filmu sezonów się nie dokłada.
    if (standing && !renamed_home && (!folder_at(to) || kind_at(root / to, on) == Kind::movie)) {
        made.clashes.push_back(Clash{to, {one.from}});

        return made;
    }

    std::map<stdfs::path, std::vector<const Part*>> held;

    for (const Part& part : one.parts) held[part.from.parent_path()].push_back(&part);

    for (const auto& [folder, parts] : held) {
        if (folder.empty() || (home && folder == *home) || folder == to) continue;

        // W całości idzie tylko katalog, który nazwą mówi, że jest sezonem — drugi katalog tego samego
        // serialu nie jest sezonem, choćby miał odcinki jednego.
        const stdfs::path above = folder.parent_path();
        const bool fitting = ((home && above == *home) || above == to || above.empty()) &&
                             season_of(text(folder.filename()), on).has_value();
        const int season = season_number(*parts.front());
        const bool single = std::all_of(parts.begin(), parts.end(), [season](const Part* each) { return season_number(*each) == season; });

        if (!fitting || !single) continue;

        const stdfs::path target = season_at(to, show, season, on);
        const stdfs::path current = later(folder, shifts);

        if (current == target) continue;

        if (!stands(target) || same(current, target)) {
            shifts.push_back(Moved{current, target});
            whole.insert(folder);
        }
    }

    std::map<stdfs::path, Folder> listings;

    const auto around = [&](const stdfs::path& folder) -> const Folder& {
        auto found = listings.find(folder);

        if (found == listings.end()) found = listings.emplace(folder, listed(root / folder)).first;

        return found->second;
    };

    std::vector<Step> moves;
    std::set<stdfs::path> needed;
    std::set<stdfs::path> gone;

    for (const Part* part : ordered(one.parts)) {
        const Identity episode = reparented(part->identity, show);
        const stdfs::path season = season_at(to, show, season_number(*part), on);
        const stdfs::path current = later(part->from, shifts);
        const stdfs::path target =
            season / talcite::fs::from_string(named(episode, on, text(part->from.extension())));

        if (current == target) continue;

        const auto free = [&](const stdfs::path& from, const stdfs::path& at) {
            return !claimed.contains(at) && (!stands(at) || same(from, at));
        };

        bool clear = free(current, target) && (!stands(season) || folder_at(season));

        const stdfs::path video = root / part->from;
        const std::string stem = text(target.stem());

        std::vector<Moved> riding;
        std::vector<stdfs::path> origins{part->from};

        for (const stdfs::path& companion : companions(video, around(part->from.parent_path()))) {
            const stdfs::path from = later(companion.lexically_relative(root), shifts);
            const stdfs::path at = season / renamed(companion, video, stem);

            clear = clear && free(from, at);
            riding.push_back(Moved{from, at});
            origins.push_back(companion.lexically_relative(root));
        }

        if (!clear) {
            made.clashes.push_back(Clash{target, {part->from}});

            continue;
        }

        if (!stands(season)) needed.insert(season);

        claimed.insert(target);
        moves.push_back(Moved{current, target});

        for (Moved& each : riding) {
            claimed.insert(each.to);
            moves.push_back(std::move(each));
        }

        if (target.parent_path() != current.parent_path())
            for (const stdfs::path& each : origins) gone.insert(each);
    }

    // Katalog opróżniony do końca: każdy plik w nim wyjeżdża, każdy podkatalog jedzie w całości albo
    // też zostaje pusty. Zwraca puste podkatalogi do kosza, od najgłębszych. Dowiązanie zostaje, więc
    // katalog z nim pusty nie będzie.
    const auto emptied = [&](const auto& self, const stdfs::path& folder, std::vector<stdfs::path>& trash) -> bool {
        for (const stdfs::directory_entry& each : stdfs::directory_iterator{root / folder, why}) {
            const stdfs::path relative = each.path().lexically_relative(root);

            if (each.is_symlink(why)) return false;

            if (each.is_directory(why)) {
                if (whole.contains(relative)) continue;
                if (!self(self, relative, trash)) return false;
            } else if (!gone.contains(relative)) {
                return false;
            }
        }

        trash.push_back(folder);

        return true;
    };

    // Opróżniane są katalogi, z których coś wyjechało, i katalogi w korzeniu, w których leżą odcinki —
    // drugi katalog tego samego serialu idzie do kosza w całości, gdy nic w nim nie zostaje. Katalog
    // serialu, w którym wszystko się dzieje, kandydatem nie jest.
    for (const stdfs::path& each : gone)
        if (const stdfs::path folder = each.parent_path(); !folder.empty()) sources.insert(folder);

    for (const Part& part : one.parts)
        if (const stdfs::path top = *part.from.begin(); top != part.from) sources.insert(top);

    std::vector<stdfs::path> trash;

    for (const stdfs::path& folder : sources) {
        if (later(folder, shifts) == to) continue;

        std::vector<stdfs::path> some;

        if (emptied(emptied, folder, some))
            for (const stdfs::path& each : some)
                if (std::find(trash.begin(), trash.end(), each) == trash.end()) trash.push_back(each);
    }

    if (!standing && !renamed_home) made.steps.push_back(Made{to});

    for (const Moved& each : shifts) made.steps.push_back(each);

    for (const stdfs::path& each : needed) made.steps.push_back(Made{each});

    for (Step& each : moves) made.steps.push_back(std::move(each));

    for (const stdfs::path& each : trash) made.steps.push_back(Trashed{later(each, shifts)});

    return made;
}

// **Serial spoza biblioteki** (L8 dla seriali): każdy odcinek przychodzi na swoje miejsce
// (`Brought`) z towarzyszącymi; katalog serialu przynosi jeszcze swoje pliki (`tvshow.nfo`, plakaty)
// i pliki swoich katalogów sezonów. Katalogi, których w bibliotece nie ma, powstają; te, które
// stoją, przyjmują nowe. Zajęty cel odcinka to jego kolizja, a cudzy plik już na miejscu — po prostu
// zostaje.
Laid fetched(const Library& on, const Placement& one, const Identity& show) {
    const stdfs::path root = on.root;

    Laid made;
    made.to = homed(show, on);

    std::error_code why;

    const auto stands = [&](const stdfs::path& at) { return stdfs::exists(stdfs::symlink_status(root / at, why)); };

    if (kind_at(root / made.to, on) == Kind::movie) {
        made.clashes.push_back(Clash{made.to, {one.from}});

        return made;
    }

    std::map<stdfs::path, Folder> listings;

    const auto around = [&](const stdfs::path& folder) -> const Folder& {
        auto found = listings.find(folder);

        if (found == listings.end()) found = listings.emplace(folder, listed(folder)).first;

        return found->second;
    };

    std::set<stdfs::path> claimed;
    std::set<stdfs::path> handled;
    std::vector<Brought> files;

    for (const Part* part : ordered(one.parts)) {
        const Identity episode = reparented(part->identity, show);
        const stdfs::path season = season_at(made.to, show, season_number(*part), on);
        const stdfs::path target =
            season / talcite::fs::from_string(named(episode, on, text(part->from.extension())));
        const std::string stem = text(target.stem());

        const auto free = [&](const stdfs::path& at) { return !claimed.contains(at) && !stands(at); };

        bool clear = free(target) && (!stands(season) || stdfs::is_directory(root / season, why));

        std::vector<Brought> riding{Brought{part->from, target, false}};

        for (const stdfs::path& companion : companions(part->from, around(part->from.parent_path()))) {
            const stdfs::path at = season / renamed(companion, part->from, stem);

            clear = clear && free(at);
            riding.push_back(Brought{companion, at, false});
        }

        for (const Brought& each : riding) handled.insert(each.origin);

        if (!clear) {
            made.clashes.push_back(Clash{target, {part->from}});

            continue;
        }

        for (Brought& each : riding) {
            claimed.insert(each.at);
            files.push_back(std::move(each));
        }
    }

    const auto extras = [&](const stdfs::path& folder, const stdfs::path& into) {
        for (const Listed& each : around(folder).all) {
            if (!each.file || unseen(each.path) || handled.contains(each.path)) continue;

            const stdfs::path at = into / each.path.filename();

            if (claimed.contains(at) || stands(at)) continue;

            claimed.insert(at);
            files.push_back(Brought{each.path, at, false});
        }
    };

    Library beside = on;

    beside.root = one.from.parent_path();

    if (home_at(one.from, beside)) {
        extras(one.from, made.to);

        for (const Listed& each : around(one.from).all)
            if (each.folder && !unseen(each.path))
                if (const std::optional<int> season = season_of(text(each.path.filename()), on))
                    extras(each.path, season_at(made.to, show, season, on));
    }

    std::set<stdfs::path> needed;

    for (const Brought& each : files)
        for (stdfs::path up = each.at.parent_path(); !up.empty() && !stands(up); up = up.parent_path()) needed.insert(up);

    for (const stdfs::path& each : needed) made.steps.push_back(Made{each});

    for (Brought& each : files) made.steps.push_back(std::move(each));

    return made;
}

}

// Czy katalog z tym spisem warto pytać o serial: katalog sezonu w środku, `tvshow.nfo` albo odcinek
// z kodem. Tani przesiew przed rozpoznaniem, bo rozpoznanie czyta katalog drugi raz — film go nie
// przejdzie, a paczka bez odcinków i tak nie jest pozycją.
bool serialish(const Folder& inner, const Library& on) {
    for (const Listed& one : inner.all) {
        if (one.folder && season_of(text(one.path.filename()), on)) return true;
        if (one.file && (one.low == "tvshow.nfo" || (film(one.path) && episodic(text(one.path.stem()))))) return true;
    }

    return false;
}

// Rzecz serialowa pod ścieżką: katalog serialu z odcinkami w nim i w jego katalogach sezonów,
// paczka sezonu z odcinkami albo odcinek luzem. Serial każda mówi swoją nazwą; złożenie przyjdzie
// w `gathered`. Rozpoznanie jak w skanie — dla rzeczy spoza biblioteki wołający podaje korzeń nad nią.
std::optional<Serial> serial(const stdfs::path& path, const Library& on) {
    const std::optional<Identity> found = guessed(path, on);

    if (!found) return std::nullopt;

    Serial made;
    made.path = path;

    switch (found->kind) {
        case Kind::series:
            made.show = *found;
            made.home = true;

            collected(path, made.show, made.parts);

            for (const Listed& one : listed(path).all)
                if (one.folder && !unseen(one.path) && season_of(text(one.path.filename()), on))
                    collected(one.path, made.show, made.parts);

            return made;
        case Kind::season:
            made.show = *found->parent;

            collected(path, made.show, made.parts);

            if (made.parts.empty()) return std::nullopt;

            return made;
        case Kind::episode:
            made.show = *found->parent->parent;
            made.parts.push_back(Part{path, *found});

            return made;
        default:
            return std::nullopt;
    }
}

// **Złożenie w pozycje.** Rzeczy o tym samym serialu (`akin`) to jedna pozycja; tytuł daje katalog
// serialu, gdy jest — człowiek już go nazwał — a rok ten, kto go zna. Rzeczy spoza biblioteki szukają
// jeszcze serialu, który w niej stoi pod nazwą z układu, i dokładają się do niego. Pozycja zaczyna
// się od katalogu serialu (najpierw tego, który już stoi na swoim miejscu), a bez niego od pierwszej
// rzeczy. Rozpoznanie jest pewne, gdy znamy rok albo serial ma już katalog pod nazwą z układu;
// inaczej — do potwierdzenia. Wrzucenie niepewne idzie rzecz po rzeczy, bo każda ląduje tak, jak jest.
std::vector<Placement> gathered(std::vector<Serial> found, const Library& on, bool outside) {
    std::sort(found.begin(), found.end(), [](const Serial& left, const Serial& right) { return left.path < right.path; });

    struct Group {
        Identity show;
        bool homed = false;
        std::vector<Serial> members;
    };

    std::vector<Group> groups;

    for (Serial& one : found) {
        auto at = std::find_if(groups.begin(), groups.end(), [&one](const Group& each) { return akin(each.show, one.show); });

        if (at == groups.end()) {
            groups.push_back(Group{one.show, one.home, {}});
            at = std::prev(groups.end());
        } else if (one.home && !at->homed) {
            at->show.title = one.show.title;
            at->homed = true;

            if (one.show.years.from) at->show.years = one.show.years;
        } else if (!at->show.years.from) {
            at->show.years = one.show.years;
        }

        at->members.push_back(std::move(one));
    }

    const stdfs::path root = on.root;

    if (outside) {
        std::vector<Identity> shelved;

        for (const Listed& one : listed(root).all) {
            if (!one.folder) continue;

            const std::optional<Identity> known = guessed(one.path, on);

            if (known && known->kind == Kind::series && homed(*known, on) == one.path.filename()) shelved.push_back(*known);
        }

        for (Group& group : groups)
            for (const Identity& one : shelved)
                if (akin(group.show, one)) {
                    group.show = one;

                    break;
                }
    }

    std::vector<Placement> made;

    for (const Group& group : groups) {
        const stdfs::path to = homed(group.show, on);

        const auto where = [&](const stdfs::path& one) { return outside ? one : one.lexically_relative(root); };

        auto home = std::find_if(group.members.begin(), group.members.end(),
                                 [&](const Serial& one) { return one.home && where(one.path) == to; });

        if (home == group.members.end())
            home = std::find_if(group.members.begin(), group.members.end(), [](const Serial& one) { return one.home; });

        std::error_code why;

        Recognition known;
        known.identity = group.show;
        known.certainty = group.show.years.from || stdfs::is_directory(root / to, why) ? Certainty::high : Certainty::fair;

        // Serial mówi nazwą katalogu, gdy pozycja zaczyna się od katalogu — serialu albo paczki.
        const auto placement = [&](const Serial& first, std::span<const Serial> members) {
            Placement one;
            one.from = where(first.path);
            one.recognition = known;
            one.recognition->evidence.push_back(stdfs::is_directory(first.path, why) ? Evidence::folder : Evidence::name);

            for (const Serial& member : members)
                for (const Part& part : member.parts) one.parts.push_back(Part{where(part.from), reparented(part.identity, group.show)});

            return one;
        };

        if (outside && known.certainty != Certainty::high) {
            for (const Serial& member : group.members) made.push_back(placement(member, std::span{&member, 1}));

            continue;
        }

        made.push_back(placement(home != group.members.end() ? *home : group.members.front(), group.members));
    }

    return made;
}

// Kroki pozycji serialu dla serialu, za którym idzie: w bibliotece przenosiny, spoza niej przyniesienie.
Laid shelved(const Library& on, const Placement& one, const Identity& show) {
    return one.from.is_absolute() ? fetched(on, one, show) : tidied(on, one, show);
}

// **Opisy serialu do NFO** (L9b2): pliki i karty, które do nich idą. `tvshow.nfo` w katalogu
// serialu z kartą serialu, `season.nfo` w katalogu każdego sezonu — tylko w układach, które trzymają
// rzeczy sezonu w jego katalogu (Jellyfin, Emby, neutralny; Kodi i Plex opisują sezony w NFO serialu)
// — i NFO każdego odcinka obok jego wideo, pod tym samym trzonem. Plik z kilkoma odcinkami dostaje
// kartę na każdy odcinek ze szczegółów (`Part::described`), bo Kodi czyta je jako kolejne korzenie
// jednego pliku; odcinek bez szczegółów — kartę z samą tożsamością. Ścieżki liczy to samo, co kroki:
// plan stawia z nich kroki NFO, a wykonanie odnajduje po nich karty.
std::vector<Caption> captions(const Library& on, const Placement& one, const Identity& show, const Card& card) {
    std::vector<Caption> made;

    const stdfs::path to = homed(show, on);

    Card whole = card;
    whole.identity = show;

    made.push_back(Caption{to / "tvshow.nfo", {std::move(whole)}});

    if (convention(on.layout).seasons == Seasoned::inside) {
        std::set<int> seasons;

        for (const Part& part : one.parts) seasons.insert(season_number(part));

        for (const int season : seasons) {
            Card made_season;
            made_season.identity = season_under(show, season);
            made_season.identity.title = season == 0 ? "Specials" : "Season " + std::to_string(season);

            made.push_back(Caption{season_at(to, show, season, on) / "season.nfo", {std::move(made_season)}});
        }
    }

    for (const Part& part : one.parts) {
        const Identity episode = reparented(part.identity, show);

        stdfs::path at = season_at(to, show, season_number(part), on) /
                         talcite::fs::from_string(named(episode, on, text(part.from.extension())));

        at.replace_extension(".nfo");

        std::vector<Card> cards;

        for (const Card& each : part.described) {
            Card mine = each;

            mine.identity = episode;
            mine.identity.number = each.identity.number;

            if (!each.identity.title.empty()) mine.identity.title = each.identity.title;

            cards.push_back(std::move(mine));
        }

        if (cards.empty()) {
            Card bare;

            bare.identity = episode;

            cards.push_back(std::move(bare));
        }

        made.push_back(Caption{std::move(at), std::move(cards)});
    }

    return made;
}

// **Kroki NFO serialu.** Serial zablokowany w całości (plik albo film w miejscu katalogu) nie ma ich
// wcale; odcinek, który zostaje przez kolizję, nie ma swojego NFO, a sezon — gdy żaden jego odcinek
// nie idzie. NFO jest nowe (`fresh`), gdy nic nie leży pod jego ścieżką ani nie przyjeżdża tam
// krokiem. Pod ścieżką, która leży w przenoszonym katalogu, dysk pyta się w miejscu sprzed przenosin.
std::vector<Wrote> described(const Library& on, const Placement& one, const Identity& show, const Laid& laid) {
    std::vector<Wrote> made;

    for (const Clash& clash : laid.clashes)
        if (clash.at == laid.to) return made;

    std::set<stdfs::path> stuck;

    for (const Clash& clash : laid.clashes) {
        stdfs::path nfo = clash.at;

        nfo.replace_extension(".nfo");
        stuck.insert(nfo);
    }

    const auto arrives = [&laid](const stdfs::path& at) {
        for (const Step& step : laid.steps) {
            if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && moved->to == at) return true;
            if (const auto* brought = std::get_if<Brought>(&step); brought != nullptr && brought->at == at) return true;
        }

        return false;
    };

    const auto stands = [&on, &laid](stdfs::path at) {
        for (auto step = laid.steps.rbegin(); step != laid.steps.rend(); ++step)
            if (const auto* moved = std::get_if<Moved>(&*step)) {
                const stdfs::path inner = at.lexically_relative(moved->to);

                if (!inner.empty() && *inner.begin() != ".." && inner != ".") at = moved->from / inner;
            }

        std::error_code why;

        return stdfs::exists(stdfs::symlink_status(on.root / at, why));
    };

    const std::vector<Caption> all = captions(on, one, show, Card{});

    std::set<stdfs::path> going;

    for (const Caption& each : all)
        if (each.cards.front().identity.kind == Kind::episode && !stuck.contains(each.at)) going.insert(each.at.parent_path());

    for (const Caption& each : all) {
        const Kind kind = each.cards.front().identity.kind;

        if (kind == Kind::episode && stuck.contains(each.at)) continue;
        if (kind == Kind::season && !going.contains(each.at.parent_path())) continue;

        made.push_back(Wrote{each.at, !arrives(each.at) && !stands(each.at)});
    }

    return made;
}

// Części pozycji to odcinki serialu — a nie utwory albumu (L12d), które też są częściami, ale nie mają
// sezonów, pamięci odcinków ani własnych NFO.
bool episodic(const Placement& one) { return !one.parts.empty() && one.parts.front().identity.kind == Kind::episode; }

}
