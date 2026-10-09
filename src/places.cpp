#include "twa/places.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/share.hpp"
#include "twa/lang.hpp"

namespace twa {

namespace stdfs = std::filesystem;

namespace {

// Foldery znane w porządku, w jakim człowiek ich szuka: dom, pulpit, dokumenty, pobrane, potem
// wideo przed muzyką i obrazami — bo twa zaczyna od filmów.
constexpr std::array<talcite::fs::Known, 7> folders{talcite::fs::Known::home,      talcite::fs::Known::desktop,
                                                    talcite::fs::Known::documents, talcite::fs::Known::downloads,
                                                    talcite::fs::Known::videos,    talcite::fs::Known::music,
                                                    talcite::fs::Known::pictures};

bool separator(char one) { return one == '/' || one == '\\'; }

// Porównanie członów: na Windows bez wielkości liter, bo tak porównuje system plików — `c:\filmy`
// i `C:\Filmy` to jedno miejsce.
std::string folded(std::string made) {
#ifdef _WIN32
    std::replace(made.begin(), made.end(), '/', '\\');

    for (char& each : made)
        if (each >= 'A' && each <= 'Z') each = static_cast<char>(each - 'A' + 'a');
#endif

    return made;
}

// **Ścieżka jako człony**: na czele korzeń (`/`, `C:\`, a na udziale `\\serwer`), potem kolejne
// nazwy, bez pustego członu z ukośnika na końcu. Udział Windows (`\\serwer\zasób\…`) liczymy
// z napisu, bo jego korzenia biblioteki standardowe nie czytają jednakowo: MSVC widzi w `\\serwer`
// nazwę korzenia, a libstdc++ z MinGW — nie. Na POSIX-ie dwa ukośniki na początku to zwykły korzeń.
std::vector<std::string> pieces(const stdfs::path& where) {
    std::vector<std::string> made;

#ifdef _WIN32
    const std::string text = talcite::fs::to_string(where);

    if (text.size() > 2 && separator(text[0]) && separator(text[1]) && !separator(text[2]) && text[2] != '?') {
        std::string one;

        for (std::size_t at = 2; at <= text.size(); ++at) {
            if (at < text.size() && !separator(text[at])) {
                one += text[at];

                continue;
            }

            if (!one.empty()) made.push_back(made.empty() ? "\\\\" + one : one);

            one.clear();
        }

        return made;
    }
#endif

    made.push_back(talcite::fs::to_string(where.root_path()));

    for (const stdfs::path& one : where.relative_path())
        if (!one.empty() && one != ".") made.push_back(talcite::fs::to_string(one));

    return made;
}

// Udział: pierwszy człon to `\\serwer`, a nazwa zasobu za nim należy jeszcze do korzenia.
bool unc(const std::vector<std::string>& inside) { return !inside.empty() && inside.front().starts_with("\\\\"); }

// Ile członów stanowi korzeń: zwykle jeden, na udziale dwa — serwer i zasób.
std::size_t root_span(const std::vector<std::string>& inside) { return unc(inside) ? 2 : 1; }

// Ścieżka z pierwszych `many` członów.
stdfs::path joined(const std::vector<std::string>& inside, std::size_t many) {
    if (many == 0 || inside.empty()) return {};

    stdfs::path made = talcite::fs::from_string(inside.front());

    for (std::size_t at = 1; at < many && at < inside.size(); ++at)
        made = at == 1 && unc(inside) ? talcite::fs::from_string(inside.front() + "\\" + inside[1])
                                      : made / talcite::fs::from_string(inside[at]);

    return made;
}

}

// **Miejsce, nad którym nie ma już czego czytać.** Korzeń systemu plików, litera dysku i — na
// Windows — udział `\\serwer\zasób`: katalogu `\\serwer` nie da się wyliczyć, więc wyjście z udziału
// w górę prowadzi tam, gdzie z litery dysku — na „Ten komputer".
bool topmost(const stdfs::path& where) {
    const std::vector<std::string> inside = pieces(where);

    return inside.size() <= root_span(inside);
}

// Katalog nad podanym, a nad najwyższym — pusta ścieżka, czyli „Ten komputer".
stdfs::path above(const stdfs::path& where) {
    if (topmost(where)) return {};

    const std::vector<std::string> inside = pieces(where);

    return joined(inside, inside.size() - 1);
}

// Udział, na którym leży ścieżka: `\\serwer\zasób` bez dalszych członów; poza udziałem pusto.
// Na Linuksie udział zamontowany przez GVfs leży w katalogu GVfs (U6) — pamiętamy go adresem
// `smb://serwer/zasób`, tym samym, który wpisuje się w „Przejdź do…", a Enter na nim idzie drogą
// udziału: zamontowanie, a przy odmowie logowanie.
stdfs::path share_of(const stdfs::path& where) {
    const std::vector<std::string> inside = pieces(where);

    if (unc(inside) && inside.size() >= 2) return joined(inside, 2);

    if (unc(inside)) return {};

    std::optional<talcite::fs::Share> mounted = talcite::fs::shared(where);

    if (!mounted) return {};

    mounted->rest.clear();

    return talcite::fs::from_string(talcite::fs::written(*mounted));
}

// Czy `inner` leży w `outer` albo nim jest — po członach, nie po napisie: `C:\Filmy2` nie leży
// w `C:\Filmy`.
bool within(const stdfs::path& inner, const stdfs::path& outer) {
    if (outer.empty()) return false;

    const std::vector<std::string> mine = pieces(inner);
    const std::vector<std::string> theirs = pieces(outer);

    if (theirs.size() > mine.size()) return false;

    for (std::size_t at = 0; at < theirs.size(); ++at)
        if (folded(mine[at]) != folded(theirs[at])) return false;

    return true;
}

// **„Ten komputer": foldery znane, nośniki, odwiedzone udziały i biblioteki.** Wykaz staje od razu:
// foldery i korzenie to pytania, które nie czekają na nośniki (`fs::roots`), a szczegóły każdego
// nośnika i dostępność bibliotek dochodzą potem, po jednym (`detailed`) — wolny NAS spowalnia wtedy
// swój wiersz, nie cały widok. Udział, który już stoi w wykazie, nie powtarza się; biblioteki idą
// w porządku spisu z ustawień, bo to porządek człowieka.
talcite::Promise<std::vector<Place>> places(std::vector<shelf::Library> known, std::vector<stdfs::path> shares) {
    const auto made = std::make_shared<std::vector<Place>>();

    talcite::Promise<void> chain{[](auto resolve, auto) { resolve(); }};

    for (const talcite::fs::Known one : folders)
        chain = chain.then([one] { return talcite::fs::folder(one); }).then([made, one](std::optional<stdfs::path> got) {
            if (!got) return;

            Place place;

            place.group = Place::Group::folder;
            place.where = std::move(*got);
            place.known = one;

            made->push_back(std::move(place));
        });

    return chain.then([] { return talcite::fs::roots(); })
        .then([made, known = std::move(known), shares = std::move(shares)](std::vector<stdfs::path> roots) {
            for (stdfs::path& one : roots) {
                Place place;

                place.group = Place::Group::volume;
                place.where = std::move(one);

                made->push_back(std::move(place));
            }

            for (const stdfs::path& one : shares) {
                const bool listed = std::any_of(made->begin(), made->end(), [&one](const Place& mine) {
                    return mine.group == Place::Group::share &&
                           folded(talcite::fs::to_string(mine.where)) == folded(talcite::fs::to_string(one));
                });

                if (listed || one.empty()) continue;

                Place place;

                place.group = Place::Group::share;
                place.where = one;

                made->push_back(std::move(place));
            }

            for (const shelf::Library& one : known) {
                Place place;

                place.group = Place::Group::library;
                place.where = one.root;
                place.realm = one.realm;

                made->push_back(std::move(place));
            }

            return std::move(*made);
        });
}

// Najbliższy istniejący katalog: podany, a gdy go nie ma — kolejno wyżej, aż do korzenia nośnika.
// Nośnik, którego nie ma wcale (odłączony udział, wyjęty pendrive), daje pustą ścieżkę, czyli
// „Ten komputer". Dowiązanie liczy się jak katalog — dokąd prowadzi, powie dopiero odczyt.
talcite::Promise<stdfs::path> reached(stdfs::path where) {
    if (where.empty()) return talcite::Promise<stdfs::path>{[](auto resolve, auto) { resolve(stdfs::path{}); }};

    return talcite::fs::kind(where).then([where](talcite::fs::Kind told) {
        if (told == talcite::fs::Kind::folder || told == talcite::fs::Kind::link)
            return talcite::Promise<stdfs::path>{[where](auto resolve, auto) { resolve(where); }};

        return reached(above(where));
    });
}

// Szczegóły jednego miejsca, na puli: nośnik i udział — etykieta, system plików, miejsce i to, co
// stoi za literą; biblioteka — czy jej korzeń jest. Nośnik, o którym system nie powiedział nic
// (odłączony dysk sieciowy, pusty czytnik kart), jest niedostępny. Folder znany jest już sprawdzony.
talcite::Promise<Place> detailed(Place one) {
    if (one.group == Place::Group::folder)
        return talcite::Promise<Place>{[one = std::move(one)](auto resolve, auto) mutable { resolve(std::move(one)); }};

    if (one.group == Place::Group::library)
        return talcite::fs::kind(one.where).then([one](talcite::fs::Kind told) mutable {
            one.reachable = told == talcite::fs::Kind::folder || told == talcite::fs::Kind::link;

            return one;
        });

    return talcite::fs::volume(one.where).then([one](talcite::fs::Volume told) mutable {
        one.reachable = !told.format.empty() || told.space.total > 0;
        one.volume = std::move(told);

        return one;
    });
}

// **Odmowa udziału jednym zdaniem** (U4), w języku programu. Adres w zapisie systemu, bez reszty
// ścieżki: odmawia udział, nie katalog w nim. Przy kolizji poświadczeń (Windows, błąd 1219) mowa
// o serwerze, bo jedno konto obowiązuje cały serwer. Odmowa bez nazwy dostaje zdanie systemu.
std::string refusal(talcite::fs::Refused why, const talcite::fs::Share& one, const std::string& told) {
    const Lang& said = Lang::instance();

    talcite::fs::Share root = one;

    root.rest.clear();

    if (why == talcite::fs::Refused::conflict) root.name.clear();

    const std::string address = talcite::fs::written(root);

    switch (why) {
        case talcite::fs::Refused::login: return filled(said.get("share", "refused", "login"), {address});
        case talcite::fs::Refused::missing: return filled(said.get("share", "refused", "missing"), {address});
        case talcite::fs::Refused::network: return filled(said.get("share", "refused", "network"), {address});
        case talcite::fs::Refused::conflict: return filled(said.get("share", "refused", "conflict"), {address});
        case talcite::fs::Refused::unsupported: return filled(said.get("share", "refused", "unsupported"), {address});
        case talcite::fs::Refused::none:
        case talcite::fs::Refused::other: break;
    }

    return filled(said.get("share", "refused", "other"), {address, told});
}

}
