#include "albums.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "twa/convention.hpp"
#include "unicode.hpp"

// **Albumy w planie** (L12d). Półka z muzyką ma dwa kształty, które serwery czytają tak samo:
// `Wykonawca/Album (rok)/utwory` i album prosto w korzeniu; plan bierze oba, a katalog w korzeniu bez
// dźwięku albo z albumami w środku traktuje jak katalog wykonawcy i patrzy piętro niżej. Album jest
// pozycją: idzie pod `Wykonawca/Album (rok)` z układu, a utwory w nim — pod `NN - Tytuł`, z numerem
// płyty przed numerem przy albumie na kilku płytach. Towarzyszące utworu (tekst `.lrc`, opis) jadą
// z nim pod nowy trzon. Utwór luzem — w korzeniu albo przy albumach wykonawcy — jest pozycją nieznaną.
//
// Płyty w podkatalogach (`CD1`, `Disc 2`) zostają w Jellyfinie, Emby, Kodi i bez systemu, bo ci
// czytają płyty ze znaczników i z podkatalogów; Plex chce wszystkich utworów w katalogu albumu,
// z numerem płyty w nazwie, więc pod jego układem utwory wychodzą piętro wyżej, a płyta, z której
// wyjechało wszystko, idzie do kosza. Utwór, którego nazwa zderzyłaby się z innym plikiem, zostaje
// przy swojej — razem z towarzyszącymi.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

std::string key(const stdfs::path& one) { return unicode::caseless(text(one)); }

bool sound(const Listed& one) { return one.file && media(one.path) == Media::audio; }

bool disc(const Listed& one) { return one.folder && disc_of(text(one.path.filename())).has_value(); }

// Album: dźwięk w katalogu albo w którejś z jego płyt.
bool sounding(const Folder& folder) {
    for (const Listed& one : folder.all) {
        if (sound(one)) return true;

        if (disc(one)) {
            const Folder inner = listed(one.path);

            if (std::any_of(inner.all.begin(), inner.all.end(), sound)) return true;
        }
    }

    return false;
}

// Katalog wykonawcy z utworem luzem: dźwięk ma, ale pod nim stoją albumy — wtedy albumem nie jest.
bool holding(const Folder& folder) {
    return std::any_of(folder.all.begin(), folder.all.end(), [](const Listed& one) {
        return one.folder && !disc(one) && !unseen(one.path) && sounding(listed(one.path));
    });
}

// Ścieżka w `base` albo pod nią.
bool beneath(const stdfs::path& one, const stdfs::path& base) {
    return std::mismatch(base.begin(), base.end(), one.begin(), one.end()).first == base.end();
}

// Przejazd w katalogu albumu, ścieżkami od katalogu albumu.
struct Shift {
    stdfs::path from;
    stdfs::path to;
};

// Utwór z towarzyszącymi — jadą razem albo wcale.
using Ride = std::vector<Shift>;

// Utwory albumu jako części pozycji: skan katalogu albumu i jego płyt, więc znaczniki czyta się raz na
// katalog; w katalogu albumu skan widzi same utwory (płyta i podkatalog pozycjami nie są). Ścieżka
// części jest od korzenia półki, a przy wrzucaniu — bezwzględna, jak ścieżka pozycji.
std::vector<Part> parts_of(const stdfs::path& folder, const stdfs::path& base, const Library& seen,
                           const codecs::Readers& readers) {
    std::vector<Part> made;

    const auto scan = [&](const stdfs::path& one) {
        for (Item& item : scanned(one, seen, readers))
            made.push_back(Part{base.empty() ? item.path : item.path.lexically_relative(base), std::move(item.card.identity), {}});
    };

    scan(folder);

    for (const Listed& one : listed(folder).all)
        if (disc(one)) scan(one.path);

    return made;
}

// Utwór z towarzyszącymi pod nazwą z układu, ścieżkami od katalogu albumu. Pod Pleksem utwór z płyty
// wychodzi do katalogu albumu.
Ride rode(const Part& part, const stdfs::path& from, const stdfs::path& file, const Folder& around, const Library& on) {
    const stdfs::path under = part.from.lexically_relative(from).parent_path();
    const stdfs::path into = on.layout == Layout::plex ? stdfs::path{} : under;
    const stdfs::path name = talcite::fs::from_string(named(part.identity, on, text(file.extension())));

    Ride ride{Shift{under / file.filename(), into / name}};

    for (const stdfs::path& companion : companions(file, around)) {
        const Media kind = media(companion);

        if (kind == Media::audio || kind == Media::video) continue;

        ride.push_back(Shift{under / companion.filename(), into / renamed(companion, file, text(name.stem()))});
    }

    std::erase_if(ride, [](const Shift& one) { return one.from == one.to; });

    return ride;
}

// Przejazdy bez zderzeń i w kolejności, w której każdy cel jest już wolny: przejazd, którego cel
// zajmuje plik, który zostaje, albo który celuje tam, gdzie inny, odpada; przejazd, którego cel jest
// źródłem innego, czeka na tamten. Koło zamian (a → b, b → a) odpada całe.
std::vector<Ride> settled(std::vector<Ride> rides, const std::set<std::string>& standing) {
    for (std::optional<std::size_t> dropped{0}; dropped;) {
        dropped.reset();

        std::set<std::string> sources;

        for (const Ride& ride : rides)
            for (const Shift& one : ride) sources.insert(key(one.from));

        std::set<std::string> claimed;

        for (std::size_t at = 0; at < rides.size() && !dropped; ++at)
            for (const Shift& one : rides[at]) {
                const std::string aim = key(one.to);

                if (claimed.contains(aim) || (standing.contains(aim) && !sources.contains(aim))) {
                    dropped = at;

                    break;
                }

                claimed.insert(aim);
            }

        if (dropped) rides.erase(rides.begin() + static_cast<std::ptrdiff_t>(*dropped));
    }

    std::vector<Ride> made;

    while (!rides.empty()) {
        const auto ready = std::find_if(rides.begin(), rides.end(), [&rides](const Ride& ride) {
            return std::none_of(ride.begin(), ride.end(), [&](const Shift& one) {
                return std::any_of(rides.begin(), rides.end(), [&](const Ride& other) {
                    return &other != &ride && std::any_of(other.begin(), other.end(), [&](const Shift& theirs) {
                               return key(theirs.from) == key(one.to);
                           });
                });
            });
        });

        if (ready == rides.end()) break;

        made.push_back(std::move(*ready));
        rides.erase(ready);
    }

    return made;
}

// Kroki w katalogu albumu, ścieżkami od niego: utwory z części pozycji, a pod Pleksem płyty, które
// opustoszały. Dysk daje tylko listings — co stoi i co towarzyszy utworom; nazwy biorą się z części, więc
// pozycja liczy się od nowa bez znaczników (za kandydatem, po wrzuceniu „tak, jak jest").
std::vector<Step> inside(const stdfs::path& folder, const Placement& one, const Library& on) {
    std::map<stdfs::path, Folder> listings;

    const auto around = [&listings](const stdfs::path& at) -> const Folder& {
        auto found = listings.find(at);

        if (found == listings.end()) found = listings.emplace(at, listed(at)).first;

        return found->second;
    };

    std::set<std::string> standing;
    std::vector<std::pair<stdfs::path, std::size_t>> discs;

    for (const Listed& each : around(folder).all) {
        standing.insert(key(each.path.filename()));

        if (!disc(each)) continue;

        const stdfs::path under = each.path.filename();

        for (const Listed& inner : around(each.path).all) standing.insert(key(under / inner.path.filename()));

        discs.emplace_back(under, around(each.path).all.size());
    }

    std::vector<Ride> rides;

    for (const Part& part : one.parts) {
        const stdfs::path file = folder / part.from.lexically_relative(one.from);

        if (Ride ride = rode(part, one.from, file, around(file.parent_path()), on); !ride.empty()) rides.push_back(std::move(ride));
    }

    std::vector<Step> made;
    std::vector<stdfs::path> gone;

    for (const Ride& ride : settled(std::move(rides), standing))
        for (const Shift& each : ride) {
            made.push_back(Moved{each.from, each.to});
            gone.push_back(each.from);
        }

    if (on.layout != Layout::plex) return made;

    for (const auto& [under, many] : discs) {
        const auto left = std::count_if(gone.begin(), gone.end(), [&under](const stdfs::path& each) { return beneath(each, under); });

        if (static_cast<std::size_t>(left) == many && many > 0) made.push_back(Trashed{under});
    }

    return made;
}

// Album na miejscu `to`: katalog wykonawcy, gdy go nie ma, przejazd katalogu albumu, a za nim kroki
// w środku, już pod nowym miejscem.
void seated(const Library& on, Placement& one, const std::vector<Step>& inner) {
    one.steps.clear();

    std::error_code why;

    if (one.from != one.to) {
        if (const stdfs::path above = one.to.parent_path(); !above.empty() && !stdfs::exists(on.root / above, why))
            one.steps.push_back(Made{above});

        one.steps.push_back(Moved{one.from, one.to});
    }

    for (const Step& step : inner) {
        if (const auto* moved = std::get_if<Moved>(&step)) one.steps.push_back(Moved{one.to / moved->from, one.to / moved->to});
        else if (const auto* trashed = std::get_if<Trashed>(&step)) one.steps.push_back(Trashed{one.to / trashed->from});
    }
}

// **Album wrzucany z zewnątrz** (L8 przy L12d): katalog wykonawcy, gdy go nie ma, katalog albumu
// i każdy plik z katalogu źródłowego przyniesiony pod nazwę z kroków w środku albo pod swoją — plik po
// pliku, jak film, żeby wpis znał każdy. Podkatalog powstaje tylko wtedy, gdy coś do niego przychodzi:
// pod Pleksem płyta, z której wyszły wszystkie utwory, po drugiej stronie nie zostawia pustego `CD1`.
void brought(const Library& on, Placement& one, const stdfs::path& folder, const std::vector<Step>& inner) {
    one.steps.clear();

    std::map<stdfs::path, stdfs::path> names;

    for (const Step& step : inner)
        if (const auto* moved = std::get_if<Moved>(&step)) names.emplace(moved->from, moved->to);

    std::error_code why;

    if (const stdfs::path above = one.to.parent_path(); !above.empty() && !stdfs::exists(on.root / above, why))
        one.steps.push_back(Made{above});

    one.steps.push_back(Made{one.to});

    std::vector<std::pair<stdfs::path, stdfs::path>> files;

    for (const stdfs::directory_entry& each : stdfs::recursive_directory_iterator{folder, why}) {
        if (each.is_symlink(why) || !each.is_regular_file(why)) continue;

        const stdfs::path relative = each.path().lexically_relative(folder);
        const auto renamed_as = names.find(relative);

        files.emplace_back(each.path(), renamed_as != names.end() ? renamed_as->second : relative);
    }

    std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) { return left.second < right.second; });

    std::set<stdfs::path> made;

    for (const auto& [origin, at] : files) {
        stdfs::path under;

        for (const stdfs::path& piece : at.parent_path()) {
            under /= piece;

            if (made.insert(under).second) one.steps.push_back(Made{one.to / under});
        }

        one.steps.push_back(Brought{origin, one.to / at, false});
    }
}

// **Katalog wykonawcy w pisowni, która już stoi** (L12d): `pink floyd` w korzeniu zostaje sobą, gdy
// układ chce `Pink Floyd` — na Windows to i tak ten sam katalog, a na Linuksie powstałby drugi obok
// pierwszego. Serwery biorą wykonawcę ze znaczników, nie z wielkości liter katalogu.
stdfs::path housed(const stdfs::path& to, const Folder& top) {
    const std::string wanted = key(to.parent_path());

    for (const Listed& one : top.all)
        if (one.folder && one.low == wanted) return one.path.filename() / to.filename();

    return to;
}

// Tytuły zgodne, gdy jeden zawiera drugi bez względu na wielkość liter — `Pink Floyd - The Wall`
// w nazwie i `The Wall` w znacznikach to ten sam album.
bool agreeing(const std::string& one, const std::string& two) {
    const std::string left = unicode::caseless(one);
    const std::string right = unicode::caseless(two);

    return left.find(right) != std::string::npos || right.find(left) != std::string::npos;
}

// Wątpliwości albumu ze znaczników: utwory mówią różne albumy albo znaczniki mówią co innego niż nazwa
// katalogu. Album rozpoznany z samej nazwy żadnej z nich nie ma.
std::vector<Doubt> doubted(const stdfs::path& folder, const Library& on, const Recognition& known) {
    std::vector<Doubt> made;

    if (std::find(known.evidence.begin(), known.evidence.end(), Evidence::tags) == known.evidence.end()) return made;

    if (known.certainty == Certainty::low) made.push_back(Doubt::tags_mixed);

    if (const std::optional<Identity> said = guessed(folder, on); said && !agreeing(said->title, known.identity.title))
        made.push_back(Doubt::tags_unlike);

    return made;
}

void unknown(const stdfs::path& path, const Library& on, std::vector<Placement>& into) {
    Placement one;
    one.from = path.lexically_relative(on.root);

    into.push_back(std::move(one));
}

// Miejsce z układu i kroki pozycji albumu za tożsamością `album`, z części, które już niesie. Spis
// korzenia przychodzi z zewnątrz, bo plan całej półki czyta go raz, a nie raz na album.
Placement laid(const Library& on, Placement given, const Identity& album, const Folder& top) {
    given.to = housed(placed(album, on), top);

    const bool outside = given.from.is_absolute();
    const stdfs::path folder = outside ? given.from : on.root / given.from;
    const std::vector<Step> inner = inside(folder, given, on);

    if (outside) brought(on, given, folder, inner);
    else seated(on, given, inner);

    return given;
}

// Album z rozpoznaniem, częściami i wątpliwościami, jeszcze bez miejsca; `seen` to półka, względem
// której katalog się rozpoznaje — przy wrzucaniu ta, w której katalog leżałby w korzeniu.
std::optional<Placement> heard(const stdfs::path& folder, const stdfs::path& base, const Library& seen,
                               const codecs::Readers& readers) {
    const std::optional<Recognition> known = recognition(folder, seen, readers);

    if (!known) return std::nullopt;

    Placement one;
    one.from = base.empty() ? folder : folder.lexically_relative(base);
    one.recognition = known;
    one.doubts = doubted(folder, seen, *known);
    one.parts = parts_of(folder, base, seen, readers);

    return one;
}

void album(const stdfs::path& folder, const Library& on, const codecs::Readers& readers, const Folder& top,
           std::vector<Placement>& into) {
    std::optional<Placement> one = heard(folder, on.root, on, readers);

    if (!one) {
        unknown(folder, on, into);

        return;
    }

    const Identity identity = one->recognition->identity;

    into.push_back(laid(on, std::move(*one), identity, top));
}

}

std::vector<Placement> albums(const Library& on, const codecs::Readers& readers) {
    std::vector<Placement> made;

    const Folder top = listed(on.root);

    for (const Listed& one : top.all) {
        if (unseen(one.path)) continue;

        if (sound(one)) unknown(one.path, on, made);

        if (!one.folder) continue;

        const Folder inner = listed(one.path);

        if (sounding(inner) && !holding(inner)) {
            album(one.path, on, readers, top, made);

            continue;
        }

        for (const Listed& each : inner.all) {
            if (unseen(each.path)) continue;

            if (sound(each)) unknown(each.path, on, made);

            if (each.folder && sounding(listed(each.path))) album(each.path, on, readers, top, made);
        }
    }

    return made;
}

std::optional<Placement> dropped_album(const stdfs::path& folder, const Library& on, const codecs::Readers& readers) {
    // Plik i katalog bez dźwięku albumem nie są — rozpoznanie by ich nie wzięło; katalog wykonawcy
    // z utworem luzem też nie, choć dźwięk ma.
    if (holding(listed(folder))) return std::nullopt;

    Library beside = on;

    beside.root = folder.parent_path();

    return heard(folder, {}, beside, readers);
}

Placement arranged(const Library& on, Placement given, const Identity& album) {
    return laid(on, std::move(given), album, listed(on.root));
}

}
