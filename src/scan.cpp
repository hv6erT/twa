#include "twa/shelf.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/nfo.hpp"
#include "clocks.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "tagged.hpp"
#include "text.hpp"

// **Skan półki**: rozpoznanie wpisów katalogu po nazwie i po tym, co leży obok, grafiki, miejsce
// NFO i opis z niego. Czyta dysk wprost, bo biegnie wyłącznie na puli — `Panels::visit` woła go
// po odczycie katalogu, zanim wynik wróci na pętlę. Rozmiaru pojemnika skan nie liczy: to robi
// `weighed`, osobną obietnicą, po tym, jak panel już pokazał pozycje.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::array<std::string_view, 3> pictured{".jpg", ".jpeg", ".png"};

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// --- Rozpoznawanie ----------------------------------------------------------------------------

Media mediated(const stdfs::path& one) { return media(one); }

// **Wpis, o który pyta rozpoznanie: ścieżka, rodzaj i spis wnętrza — każde czytane najwyżej raz.**
// Rozpoznanie katalogu filmu czytało jego wnętrze trzy razy (`seriesish` i dwa razy `holds`), a skan
// czwarty raz, szukając wideo (`first`); na udziale sieciowym każdy odczyt to osobna podróż. Dziś
// wszystkie biorą z jednego spisu, czytanego przy pierwszym pytaniu — pliku nikt o wnętrze nie
// pyta, więc dla pliku nic się nie czyta. Nazwy w UTF-8 liczą się przy odczycie raz, a nie przy
// każdym porównaniu sortowania.
//
// Rodzaj podaje wołający, gdy go zna — skan ma go ze spisu katalogu. Wpis podany samą ścieżką pyta
// dysk przy pierwszej potrzebie, przez dowiązania, jak `is_directory`. Grafiki, `tvshow.nfo` i NFO
// dalej sprawdza się pytaniem o konkretną nazwę: tak odpowiada system plików, bez względu na
// wielkość liter tam, gdzie on jej nie rozróżnia.
class Visited {
public:
    struct Seen {
        stdfs::directory_entry entry;
        std::string name;
    };

    explicit Visited(stdfs::path path) : path_(std::move(path)) {}

    Visited(stdfs::path path, talcite::fs::Kind kind) : path_(std::move(path)), kind_(kind) {}

    [[nodiscard]] const stdfs::path& path() const { return path_; }

    [[nodiscard]] bool folder() const { return kinded() == talcite::fs::Kind::folder; }

    [[nodiscard]] bool file() const { return kinded() == talcite::fs::Kind::file; }

    [[nodiscard]] const std::vector<Seen>& seen() const {
        if (read_) return seen_;

        read_ = true;

        std::error_code why;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{path_, why})
            seen_.push_back(Seen{one, text(one.path().filename())});

        return seen_;
    }

private:
    [[nodiscard]] talcite::fs::Kind kinded() const {
        if (kind_) return *kind_;

        std::error_code why;

        kind_ = stdfs::is_directory(path_, why)      ? talcite::fs::Kind::folder
                : stdfs::is_regular_file(path_, why) ? talcite::fs::Kind::file
                                                     : talcite::fs::Kind::none;

        return *kind_;
    }

    stdfs::path path_;
    mutable std::optional<talcite::fs::Kind> kind_;
    mutable bool read_ = false;
    mutable std::vector<Seen> seen_;
};

bool imaged(const Visited& folder) {
    std::error_code why;

    return std::any_of(folder.seen().begin(), folder.seen().end(),
                       [&why](const Visited::Seen& one) { return disc_image(one.name, one.entry.is_directory(why)); });
}

bool holds(const Visited& folder, Media wanted) {
    std::error_code why;

    for (const Visited::Seen& one : folder.seen()) {
        if (!one.entry.is_regular_file(why)) continue;
        if (mediated(one.entry.path()) == wanted) return true;
    }

    return false;
}

// Numer sezonu z nazwy katalogu w serialu: `Season 02`, `Specials`, ale też `S02` albo paczka
// `Show.S02.1080p` wstawiona do serialu, jak przyszła.
std::optional<int> season_of(std::string_view name, const Convention& how) {
    if (const std::optional<int> count = seasoned(name, how)) return count;

    if (const std::optional<Packed> pack = packed(name)) return pack->season;

    return std::nullopt;
}

// Serial poznaje się po sezonach w środku, po `tvshow.nfo` albo po plikach z `S01E05` w nazwie.
bool seriesish(const Visited& folder, const Convention& how) {
    std::error_code why;

    if (stdfs::is_regular_file(folder.path() / "tvshow.nfo", why)) return true;

    for (const Visited::Seen& one : folder.seen()) {
        if (one.entry.is_directory(why)) {
            if (season_of(one.name, how)) return true;

            continue;
        }

        if (mediated(one.entry.path()) == Media::video && episodic(text(one.entry.path().stem()))) return true;
    }

    return false;
}

// **Głos utworów albumu** (L12). Album to to, co mówią jego utwory: najczęstsza para (album,
// wykonawca albumu), a przy niej najczęstszy rok — pierwszego wydania, gdy znaczniki go znają, inaczej
// tego wydania (decyzja Huberta: „Album (1973)" to ten sam album bez względu na remaster). Wykonawca
// albumu, którego znaczniki nie mają, to „Various Artists" przy składance, a bez niej pierwszy wykonawca
// utworu. `many` — album na kilku płytach: numer albo liczba płyt ponad jeden w którymkolwiek utworze
// albo płyty w podkatalogach. `agreed` — wszystkie utwory ze znacznikami mówią to samo; `identified` —
// do tego ten sam identyfikator albumu z MusicBrainz. `sample` to znaczniki pierwszego utworu
// zgodnego z głosem: z nich album dostaje opis (gatunki, składanka, identyfikatory).
struct Voted {
    std::optional<Identity> album;
    bool many = false;
    bool agreed = false;
    bool identified = false;
    Tagged sample;
};

// Znaczniki i głosy jednego biegu skanu, wspólne dla każdego `Above` w nim — utwór przeczytany przy
// głosie albumu nie jest czytany drugi raz przy własnym rozpoznaniu.
struct Heard {
    std::map<stdfs::path, std::optional<Tagged>> tags;
    std::map<stdfs::path, Voted> votes;
};

// **Tożsamość katalogu nad wpisem, liczona raz.** Rozpoznanie wpisu na głębokości większej niż
// jeden pyta o rodzica, a rozpoznanie rodzica czyta jego katalog, a przez `seriesish` i `holds`
// jeszcze katalog wyżej. Dawniej robił to każdy wpis skanu od nowa; teraz skan ma jedno `Above`
// na cały katalog, a tożsamość rodzica liczy się przy pierwszym pytaniu — leniwie, bo muzyka na
// drugim poziomie i książki bez cyklu o rodzica nie pytają wcale.
//
// **Płyta albumu** (L12): katalog `CD1` albo `Disc 2` w albumie nie jest pozycją — jego tożsamość to
// album wyżej, a `disc()` mówi, którą płytą jest. Szwy (`readers`) idą w dół do każdego rozpoznania,
// a znaczniki czytają się przez nie raz na bieg (`Heard`).
class Above {
public:
    Above(stdfs::path folder, const Library& on, codecs::Readers readers = {},
          std::shared_ptr<Heard> heard = std::make_shared<Heard>())
        : folder_(std::move(folder)), on_(on), readers_(std::move(readers)), heard_(std::move(heard)) {}

    [[nodiscard]] const std::optional<Identity>& identity() const;

    [[nodiscard]] std::optional<int> disc() const {
        (void)identity();

        return disc_;
    }

    [[nodiscard]] const Tagged* tags(const stdfs::path& file) const;

    [[nodiscard]] const Voted& voted(const Visited& album) const;

    [[nodiscard]] const Voted* album() const;

    [[nodiscard]] Above higher(const stdfs::path& folder) const { return Above{folder, on_, readers_, heard_}; }

private:
    stdfs::path folder_;
    const Library& on_;
    codecs::Readers readers_;
    std::shared_ptr<Heard> heard_;
    mutable std::optional<std::optional<Identity>> known_;
    mutable std::optional<int> disc_;
};

Identity built(Kind kind, std::string title, Years years = {}, std::string by = {}) {
    Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

Identity within(Kind kind, std::string title, int number, Identity above) {
    Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const Identity>(std::move(above));

    return one;
}

std::optional<Identity> validated(Identity one) {
    if (!valid(one)) return std::nullopt;

    return one;
}

// Tytuł filmu z nazwy: najpierw postać porządna, `Tytuł (Rok)`; bez roku w nawiasie — nazwa
// z bałaganu (`scened`), `The.Matrix.1999.1080p.BluRay` to „The Matrix" z 1999.
Named billed(std::string_view given) {
    const Named told = titled(given);

    if (told.years.from) return told;

    if (std::optional<Named> scene = scened(given)) return *scene;

    return told;
}

// Odcinek pod sezonem, z ostatnim odcinkiem pliku, gdy plik ma ich kilka.
std::optional<Identity> episode_of(const Episodic& coded, Identity season) {
    Identity one = within(Kind::episode, coded.title, coded.number, std::move(season));

    one.through = coded.through;

    return validated(std::move(one));
}

// Serial z nazwy z bałaganu przed kodem albo znacznikiem sezonu: `Breaking.Bad.` → „Breaking Bad",
// `Doctor.Who.2005.` → „Doctor Who" z 2005. Bez tytułu — nic.
std::optional<Identity> show_of(std::string_view before) {
    const std::optional<Named> told = scened(before);

    if (!told) return std::nullopt;

    return validated(built(Kind::series, told->title, {told->years.from, std::nullopt}));
}

std::optional<Identity> filmed(const Visited& one, const Library& on, std::size_t depth, const Above& up) {
    const stdfs::path& path = one.path();
    const bool folder = one.folder();
    const Convention& how = convention(on.layout);
    const std::string name = text(path.filename());
    const std::string stem = text(path.stem());

    if (depth == 1) {
        if (folder) {
            // Paczka sezonu (`Show.S02.1080p`) to sezon pod serialem z jej nazwy — choć leży luzem.
            if (const std::optional<Packed> pack = packed(name); pack && holds(one, Media::video))
                if (std::optional<Identity> show = show_of(pack->before))
                    return validated(within(Kind::season, {}, pack->season, std::move(*show)));

            // Wydanie jednego odcinka w katalogu (`Show.S02E05.720p/`) to też sezon pod serialem z nazwy.
            if (const std::optional<Episodic> coded = episodic(name); coded && holds(one, Media::video))
                if (std::optional<Identity> show = show_of(coded->before))
                    return validated(within(Kind::season, {}, coded->season, std::move(*show)));

            if (seriesish(one, how)) {
                const Named told = billed(name);

                return validated(built(Kind::series, told.title, told.years));
            }

            // Film na płytach w podkatalogach albo obraz płyty (L11d) to też film, choć w samym
            // katalogu wideo nie ma.
            if (!holds(one, Media::video) && !holds(one, Media::nfo) && !imaged(one) && discs(path).empty())
                return std::nullopt;

            const Named told = billed(name);

            return validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));
        }

        if (mediated(path) != Media::video) return std::nullopt;

        // Odcinek luzem (`Breaking.Bad.S01E01.Pilot.mkv`): serial z tego, co przed kodem.
        if (const std::optional<Episodic> coded = episodic(stem))
            if (std::optional<Identity> show = show_of(coded->before))
                return episode_of(*coded, within(Kind::season, {}, coded->season, std::move(*show)));

        const Named told = billed(stem);

        return validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));
    }

    const std::optional<Identity>& above = up.identity();

    if (!above) return std::nullopt;

    if (folder) {
        if (above->kind != Kind::series) return std::nullopt;

        const std::optional<int> count = season_of(name, how);

        if (!count) return std::nullopt;

        return validated(within(Kind::season, {}, *count, *above));
    }

    if (mediated(path) != Media::video) return std::nullopt;

    if (above->kind == Kind::movie) return above;

    const std::optional<Episodic> coded = episodic(stem);

    if (!coded) return std::nullopt;

    if (above->kind == Kind::season) return episode_of(*coded, *above);

    if (above->kind != Kind::series) return std::nullopt;

    return episode_of(*coded, within(Kind::season, {}, coded->season, *above));
}

// Podkatalogi albumu, które są jego płytami: nazwa płyty (`CD1`, `Disc 2`) i dźwięk w środku.
std::vector<std::pair<int, stdfs::path>> disc_folders(const Visited& album) {
    std::error_code why;

    std::vector<std::pair<int, stdfs::path>> made;

    for (const Visited::Seen& one : album.seen()) {
        if (!one.entry.is_directory(why)) continue;

        const std::optional<int> number = disc_of(one.name);

        if (number && holds(Visited{one.entry.path(), talcite::fs::Kind::folder}, Media::audio))
            made.emplace_back(*number, one.entry.path());
    }

    std::sort(made.begin(), made.end());

    return made;
}

// Utwór: numer i tytuł ze znaczników, a bez nich z nazwy (`05 - Tytuł`); numer płyty tylko w albumie
// na kilku płytach — z katalogu płyty, a bez niego ze znaczników.
std::optional<Identity> track_of(const Visited& one, const Above& up) {
    const std::optional<Identity>& above = up.identity();

    if (!above || above->kind != Kind::album) return std::nullopt;

    const Tagged* told = up.tags(one.path());
    const std::optional<Numbered> counted = numbered(text(one.path().stem()));
    const std::optional<int> number = told != nullptr && told->track ? told->track : counted ? std::optional<int>{counted->number} : std::nullopt;

    if (!number) return std::nullopt;

    const std::string title = told != nullptr && !told->title.empty() ? told->title : counted ? counted->title : std::string{};

    Identity made = within(Kind::track, title, *number, *above);

    if (const std::optional<int> disc = up.disc()) {
        made.disc = disc;
    } else if (const Voted* vote = up.album(); vote != nullptr && vote->many && told != nullptr && told->disc) {
        made.disc = told->disc;
    }

    return validated(std::move(made));
}

std::optional<Identity> played(const Visited& one, const Library& on, std::size_t depth, const Above& up) {
    (void)on;

    const stdfs::path& path = one.path();
    const std::string name = text(path.filename());

    if (!one.folder()) return mediated(path) == Media::audio ? track_of(one, up) : std::nullopt;

    // Płyta albumu nie jest pozycją — jej utwory należą do albumu wyżej (`Above`).
    if (depth >= 2 && disc_of(name))
        if (const std::optional<Identity>& above = up.identity(); above && above->kind == Kind::album) return std::nullopt;

    if (depth > 2) return std::nullopt;

    if (depth == 1 && !holds(one, Media::audio) && disc_folders(one).empty()) return std::nullopt;

    if (const Voted& vote = up.voted(one); vote.album) return vote.album;

    const Named told = titled(name);

    if (depth == 1) return validated(built(Kind::album, told.title, told.years));

    return validated(built(Kind::album, told.title, told.years, text(path.parent_path().filename())));
}

std::optional<Identity> read(const Visited& one, const Library& on, std::size_t depth, const Above& up) {
    const stdfs::path& path = one.path();
    const bool folder = one.folder();
    const std::string name = text(path.filename());
    const std::string stem = text(path.stem());

    if (depth == 1) {
        if (folder || mediated(path) != Media::book) return std::nullopt;

        const Named told = titled(stem);

        return validated(built(Kind::book, told.title, {told.years.from, std::nullopt}));
    }

    if (folder) {
        if (depth != 2) return std::nullopt;

        const Named told = titled(name);

        return validated(built(Kind::cycle, told.title, told.years, text(path.parent_path().filename())));
    }

    if (mediated(path) != Media::book) return std::nullopt;

    if (depth == 2) {
        const Named told = titled(stem);

        return validated(built(Kind::book, told.title, {told.years.from, std::nullopt},
                            text(path.parent_path().filename())));
    }

    const std::optional<Identity>& above = up.identity();

    if (!above || above->kind != Kind::cycle) return std::nullopt;

    const std::optional<Numbered> counted = numbered(stem);

    if (!counted) return std::nullopt;

    return validated(within(Kind::book, counted->title, counted->number, *above));
}

// Odwrotność pisowni: z miejsca pod korzeniem tożsamość, z rodzicami z nazw wyżej. Głębokość
// mówi, czym rzecz może być; treść nazwy i to, co leży obok, rozstrzyga resztą. Poza półką
// i w samym korzeniu — nic. Za głęboko też nic, ale to wychodzi samo: czwarty poziom pyta
// o rodzica na trzecim, a ten nie jest już niczym, w co dałoby się wejść. Rodzaje spoza
// dziedziny też nie wymagają straży — każda dziedzina wytwarza wyłącznie swoje.
std::optional<Identity> recognized(const Visited& one, const Library& on, const Above& up) {
    const stdfs::path& path = one.path();
    const stdfs::path relative = path.lexically_relative(on.root);

    if (relative.empty() || relative == "." || *relative.begin() == "..") return std::nullopt;

    const std::size_t depth =
        static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    if (depth == 0 || unseen(path)) return std::nullopt;

    if (!one.folder() && !one.file()) return std::nullopt;

    std::optional<Identity> found;

    switch (on.realm) {
        case Realm::film:
            found = filmed(one, on, depth, up);
            break;
        case Realm::music:
            found = played(one, on, depth, up);
            break;
        case Realm::book:
            found = read(one, on, depth, up);
            break;
    }

    return found;
}

// Tożsamość katalogu nad wpisem. Płyta albumu bierze tożsamość albumu nad sobą i zapamiętuje swój numer;
// każdy inny katalog — rozpoznanie jego samego, z rodzicem o poziom wyżej. Wszystko leniwie i raz.
const std::optional<Identity>& Above::identity() const {
    if (known_) return *known_;

    if (on_.realm == Realm::music)
        if (const std::optional<int> number = disc_of(text(folder_.filename()))) {
            const stdfs::path album = folder_.parent_path();
            std::optional<Identity> found = recognized(Visited{album}, on_, higher(album.parent_path()));

            if (found && found->kind == Kind::album) {
                disc_ = number;
                known_ = std::move(found);

                return *known_;
            }
        }

    known_ = recognized(Visited{folder_}, on_, higher(folder_.parent_path()));

    return *known_;
}

// Znaczniki pliku przez szew, raz na bieg. Bez szwu, przy błędzie odczytu i przy pliku bez
// jakiegokolwiek pola — pustka: rozpoznanie idzie wtedy z nazwy, jak bez znaczników.
const Tagged* Above::tags(const stdfs::path& file) const {
    const auto known = heard_->tags.find(file);

    if (known != heard_->tags.end()) return known->second ? &*known->second : nullptr;

    std::optional<Tagged> made;

    if (readers_.meta.bound()) {
        try {
            const talcite::meta::Description told = readers_.meta.described(file).await();

            if (!told.fields.empty()) made = tags_of(told);
        } catch (const std::exception&) {
        }
    }

    const auto put = heard_->tags.emplace(file, std::move(made)).first;

    return put->second ? &*put->second : nullptr;
}

// Ilu utworów pytamy o znaczniki przy głosie albumu: tylu, rozłożonych równo po albumie, bo album na
// udziale sieciowym z setką utworów nie ma powodu czytać setki plików, żeby poznać swoją nazwę.
constexpr std::size_t asked = 8;

const Voted& Above::voted(const Visited& album) const {
    if (const auto known = heard_->votes.find(album.path()); known != heard_->votes.end()) return known->second;

    Voted made;

    if (readers_.meta.bound()) {
        std::error_code why;

        std::vector<stdfs::path> files;

        for (const Visited::Seen& one : album.seen())
            if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == Media::audio) files.push_back(one.entry.path());

        const std::vector<std::pair<int, stdfs::path>> discs = disc_folders(album);

        for (const auto& [number, folder] : discs) {
            const Visited disc{folder, talcite::fs::Kind::folder};

            for (const Visited::Seen& one : disc.seen())
                if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == Media::audio) files.push_back(one.entry.path());
        }

        std::sort(files.begin(), files.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

        std::vector<const Tagged*> heard;

        for (std::size_t at = 0; at < std::min(files.size(), asked); ++at)
            if (const Tagged* one = tags(files[files.size() <= asked ? at : at * files.size() / asked])) heard.push_back(one);

        using Key = std::pair<std::string, std::string>;

        const auto by = [](const Tagged& one) {
            if (!one.album_artist.empty()) return one.album_artist;

            if (one.compilation) return std::string{"Various Artists"};

            return one.artists.empty() ? std::string{} : one.artists.front();
        };

        std::vector<std::pair<Key, std::size_t>> counted;

        for (const Tagged* one : heard) {
            if (one->album.empty()) continue;

            const Key key{one->album, by(*one)};
            const auto seen = std::find_if(counted.begin(), counted.end(), [&](const auto& each) { return each.first == key; });

            if (seen == counted.end()) counted.emplace_back(key, 1);
            else ++seen->second;
        }

        const auto best = std::max_element(counted.begin(), counted.end(),
                                           [](const auto& left, const auto& right) { return left.second < right.second; });

        if (best != counted.end()) {
            const Key& key = best->first;

            std::vector<std::pair<int, std::size_t>> years;
            const Tagged* sample = nullptr;

            for (const Tagged* one : heard) {
                if (one->album != key.first || by(*one) != key.second) continue;

                if (sample == nullptr) sample = one;

                if (const std::optional<int> year = one->original ? one->original : one->released) {
                    const auto seen = std::find_if(years.begin(), years.end(), [&](const auto& each) { return each.first == *year; });

                    if (seen == years.end()) years.emplace_back(*year, 1);
                    else ++seen->second;
                }
            }

            const auto year = std::max_element(years.begin(), years.end(),
                                               [](const auto& left, const auto& right) { return left.second < right.second; });

            made.album = validated(built(Kind::album, key.first, {year == years.end() ? std::nullopt : std::optional<int>{year->first}, std::nullopt},
                                         key.second));
            made.sample = *sample;
            made.agreed = counted.size() == 1 && best->second == heard.size();

            const auto id = [](const Tagged& one) {
                const auto found = one.ids.find("musicbrainzalbum");

                return found == one.ids.end() ? std::string{} : found->second;
            };

            made.identified = made.agreed && !id(*heard.front()).empty() &&
                              std::all_of(heard.begin(), heard.end(), [&](const Tagged* one) { return id(*one) == id(*heard.front()); });
        }

        made.many = !discs.empty() || std::any_of(heard.begin(), heard.end(), [](const Tagged* one) {
                        return (one->disc && *one->disc > 1) || (one->discs && *one->discs > 1);
                    });
    }

    return heard_->votes.emplace(album.path(), std::move(made)).first->second;
}

// Głos albumu, do którego należą wpisy tego katalogu: sam katalog albo — dla płyty — katalog wyżej.
const Voted* Above::album() const {
    const std::optional<Identity>& found = identity();

    if (!found || found->kind != Kind::album) return nullptr;

    return &voted(Visited{disc_ ? folder_.parent_path() : folder_});
}

// --- Skan -------------------------------------------------------------------------------------

// Data pliku z wpisu spisu, bo tam, gdzie system podaje ją razem ze spisem (Windows), wpis ją już
// ma i nie trzeba pytać dysku drugi raz.
std::chrono::sys_seconds dated(const stdfs::directory_entry& one) {
    std::error_code why;

    const stdfs::file_time_type told = one.last_write_time(why);

    if (why) return {};

    return clocked(told);
}

// Treść filmu w katalogu, tak jak wybierają ją serwery mediów: najpierw plik o nazwie katalogu,
// potem pierwszy, który nie jest dodatkiem — w porządku bajtów UTF-8, a nie `path::operator<`,
// który pod Windows porównuje inaczej. Same dodatki to film bez wideo. Dawniej wygrywała najmniejsza
// ścieżka, a `Heat (1995)-trailer.mkv` jest mniejsza od `Heat (1995).mkv`, bo `-` stoi przed `.` —
// rozmiar był wtedy zły, a bez `movie.nfo` okno karty zakładało NFO pod nazwą zwiastuna.
const Visited::Seen* first(const Visited& folder, Media wanted) {
    std::error_code why;

    std::vector<const Visited::Seen*> found;

    for (const Visited::Seen& one : folder.seen())
        if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == wanted) found.push_back(&one);

    std::sort(found.begin(), found.end(),
              [](const Visited::Seen* left, const Visited::Seen* right) { return left->name < right->name; });

    const std::string named = text(folder.path().filename());

    for (const Visited::Seen* one : found)
        if (text(one->entry.path().stem()) == named) return one;

    for (const Visited::Seen* one : found)
        if (!extra(one->entry.path())) return one;

    return nullptr;
}

stdfs::path pictured_at(const stdfs::path& folder, std::string_view stem) {
    std::error_code why;

    for (const std::string_view ending : pictured) {
        const stdfs::path one = folder / talcite::fs::from_string(std::string{stem} + std::string{ending});

        if (stdfs::is_regular_file(one, why)) return one;
    }

    return {};
}

// Grafiki obok pozycji, według konwencji: plakat i tło w katalogu pozycji albo przy pliku
// z przyrostkiem; miniatura odcinka przy pliku; plakat sezonu tam, gdzie każe układ; okładka
// albumu jako `cover` albo `folder`.
void pictured_in(Item& item, const Library& on, bool folder) {
    const Convention& how = convention(on.layout);
    const stdfs::path& path = item.path;
    const stdfs::path& file = item.content.empty() ? item.path : item.content;
    const std::string stem = text(file.stem());
    const stdfs::path beside = file.parent_path();

    switch (item.card.identity.kind) {
        case Kind::movie:
            // W katalogu filmu grafiki leżą w nim samym — także wtedy, gdy wideo nie ma, a „plikiem"
            // byłby sam katalog i `beside` wskazywałoby katalog wyżej.
            if (folder) {
                item.poster = pictured_at(path, "poster");
                item.fanart = pictured_at(path, "fanart");
            } else {
                item.poster = pictured_at(beside, stem + std::string{how.poster});
                item.fanart = pictured_at(beside, stem + "-fanart");
            }

            return;
        case Kind::series:
            item.poster = pictured_at(path, "poster");
            item.fanart = pictured_at(path, "fanart");

            return;
        case Kind::season: {
            // Sezon zerowy ma w Plex i Kodi plakat pod jednym, osobnym imieniem
            // (`season-specials-poster`), nie pod numerem; w katalogu sezonu jak każdy.
            const int count = item.card.identity.number.value_or(0);
            const bool special = count == 0;

            if (how.seasons == Seasoned::inside) item.poster = pictured_at(path, "poster");
            if (how.seasons == Seasoned::stamped)
                item.poster = pictured_at(beside, special ? "season-specials-poster" : "Season" + padded(count));
            if (how.seasons == Seasoned::above)
                item.poster = pictured_at(beside, special ? "season-specials-poster" : "season" + padded(count) + "-poster");

            return;
        }
        case Kind::episode:
            item.thumb = pictured_at(beside, stem + std::string{how.thumb});

            return;
        case Kind::album:
            item.poster = pictured_at(path, "cover");

            if (item.poster.empty()) item.poster = pictured_at(path, "folder");

            return;
        default:
            return;
    }
}

// Gdzie leży NFO pozycji: film w katalogu ma je pod nazwą wideo albo jako `movie.nfo`, serial
// `tvshow.nfo`, sezon `season.nfo`, album `album.nfo`; plik (odcinek, film bez katalogu) ma je
// obok siebie pod własną nazwą. Pierwszy istniejący kandydat wygrywa; **bez istniejącego wraca
// pierwszy kandydat** — miejsce, w którym okno karty NFO założy, bo okno nie ma prawa zgadywać
// ścieżek. Rodzaj bez NFO (utwór, książka, cykl) oddaje pustkę, sezon w układzie bez NFO sezonu
// (Kodi, Plex) też.
stdfs::path noted(const Item& item, bool boxed, Layout layout) {
    std::error_code why;

    if (nature(item.card.identity.kind).root.empty()) return {};

    // NFO sezonu mają tylko układy, które trzymają rzeczy sezonu w jego katalogu.
    if (item.card.identity.kind == Kind::season && convention(layout).seasons != Seasoned::inside) return {};

    std::vector<stdfs::path> these;

    if (!boxed) {
        these.push_back(stdfs::path{item.path}.replace_extension(".nfo"));
    } else {
        switch (item.card.identity.kind) {
            case Kind::movie:
                if (!item.content.empty()) these.push_back(stdfs::path{item.content}.replace_extension(".nfo"));

                these.push_back(item.path / "movie.nfo");
                break;
            case Kind::series: these.push_back(item.path / "tvshow.nfo"); break;
            case Kind::season: these.push_back(item.path / "season.nfo"); break;
            case Kind::album: these.push_back(item.path / "album.nfo"); break;
            default: break;
        }
    }

    for (const stdfs::path& one : these)
        if (stdfs::is_regular_file(one, why)) return one;

    return these.empty() ? stdfs::path{} : these.front();
}


// Opis z NFO nakłada się na to, co wyszło z nazwy: tytuł, gdy NFO go ma, i cały opis. Rodzaj
// zostaje z nazwy — miejsce w półce mówi, czym rzecz jest, a NFO tylko co o niej wiadomo. NFO,
// którego nie da się przeczytać (nie-XML, obcy korzeń, brak dostawcy), po prostu nie liczy się:
// skan nie ma prawa wywrócić panelu przez jeden zepsuty plik.
void described(Item& item, const stdfs::path& where,
               const codecs::Xml& codec) {
    std::error_code why;

    if (where.empty() || !codec.bound() || !stdfs::is_regular_file(where, why)) return;

    try {
        Nfo one{codec};

        one.bytes(slurped(where));

        if (const std::string title = one.title(); !title.empty()) item.card.identity.title = title;

        item.card.description = one.description();
    } catch (const std::exception&) {
    }
}

// **Opis ze znaczników** (L12) — tylko to, czego NFO nie powiedziało: gatunki, składanka (album),
// identyfikatory MusicBrainz. Album bierze je z utworu, który głosował za nim; utwór — z siebie.
void told_in(Item& item, const Above& up, const Visited& one) {
    const Kind kind = item.card.identity.kind;
    const Tagged* told = nullptr;

    if (kind == Kind::album) {
        const Voted& vote = up.voted(one);

        if (vote.album) told = &vote.sample;
    } else if (kind == Kind::track) {
        told = up.tags(one.path());
    }

    if (told == nullptr) return;

    Description& made = item.card.description;

    if (!told->genres.empty() && !made.has(Trait::genre)) made.set(Trait::genre, told->genres);

    if (kind == Kind::album && told->compilation && !made.has(Trait::compilation)) made.set(Trait::compilation, true);

    static constexpr std::array<std::string_view, 3> album_ids{"musicbrainzalbum", "musicbrainzreleasegroup", "musicbrainzalbumartist"};
    static constexpr std::array<std::string_view, 3> track_ids{"musicbrainzrecording", "musicbrainztrack", "musicbrainzartist"};

    std::map<std::string, std::string> ids;

    for (const std::string_view key : kind == Kind::album ? album_ids : track_ids)
        if (const auto found = told->ids.find(std::string{key}); found != told->ids.end()) ids.insert(*found);

    if (!ids.empty() && !made.has(Trait::ids)) made.set(Trait::ids, std::move(ids));
}

}

// Rozpoznanie jednej ścieżki z własnym `Above` — dla wołających spoza skanu.
std::optional<Identity> guessed(const stdfs::path& path, const Library& on) {
    const Above up{path.parent_path(), on};

    return recognized(Visited{path}, on, up);
}

namespace {

// Pewność z nazwy: postać porządna to człowiek, który już nazwał rzecz; nazwa z bałaganu z rokiem to
// dobre zgadnięcie; sam tytuł — słabe.
Certainty certainty_of(std::string_view said) {
    if (titled(said).years.from) return Certainty::high;

    if (const std::optional<Named> scene = scened(said); scene && scene->years.from) return Certainty::fair;

    return Certainty::low;
}

// Filmy katalogu — wideo, które nie są dodatkami — w porządku bajtów nazwy.
std::vector<stdfs::path> films_of(const Visited& folder) {
    std::error_code why;

    std::vector<stdfs::path> made;

    for (const Visited::Seen& one : folder.seen())
        if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == Media::video && !extra(one.entry.path()))
            made.push_back(one.entry.path());

    std::sort(made.begin(), made.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

    return made;
}

// Katalog z kilkoma filmami nie jest katalogiem filmu, tylko workiem — każdy film w nim mówi sam za
// siebie. Wersje i części jednego filmu (L11) to jeden film, nie worek.
bool crowded(const Visited& folder) { return grouped(films_of(folder), text(folder.path().filename())).size() >= 2; }

// Wersje, części i dodatki filmu w katalogu (L11): wersje z grupy, gdy wideo składają się w jeden
// film; dodatki z przyrostków i z katalogów dodatków, jeden poziom w głąb.
void composed(Item& item, const Visited& folder) {
    const std::vector<Group> groups = grouped(films_of(folder), text(folder.path().filename()));

    if (groups.size() == 1) item.cuts = cut(groups.front());

    std::error_code why;

    for (const Visited::Seen& one : folder.seen()) {
        if (one.entry.is_regular_file(why)) {
            if (mediated(one.entry.path()) == Media::video)
                if (const std::optional<Bonus> kind = bonus(one.entry.path())) item.extras.push_back(Extra{one.entry.path(), *kind});

            continue;
        }

        if (!one.entry.is_directory(why)) continue;

        const std::optional<Bonus> kind = bonus_folder(one.name);

        if (!kind) continue;

        std::vector<stdfs::path> inside;

        for (const stdfs::directory_entry& each : stdfs::directory_iterator{one.entry.path(), why})
            if (each.is_regular_file(why) && mediated(each.path()) == Media::video) inside.push_back(each.path());

        std::sort(inside.begin(), inside.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

        for (stdfs::path& each : inside) item.extras.push_back(Extra{std::move(each), *kind});
    }

    std::sort(item.extras.begin(), item.extras.end(),
              [](const Extra& left, const Extra& right) { return text(left.path) < text(right.path); });
}

}

// **Rozpoznanie z pewnością i dowodami.** Tożsamość jak `guessed`, a obok: skąd się wzięła i jak
// jest pewna. Nazwa pliku albo katalogu (plik w katalogu filmu mówi nazwą katalogu) daje pewność
// z `certainty_of`; NFO z tytułem i rokiem albo z identyfikatorem bazy — wysoką, bo to już ktoś
// sprawdził. Tytuł z NFO wygrywa z nazwą — oryginalny przed przetłumaczonym, bo z rozpoznania
// powstaje nazwa na dysku — a rok, którego nazwa nie ma, bierze się z daty premiery. Film w worku
// z kilkoma filmami mówi własną nazwą, nie nazwą worka.
std::optional<Recognition> recognition(const stdfs::path& path, const Library& on, const codecs::Readers& readers) {
    std::error_code why;

    const stdfs::path relative = path.lexically_relative(on.root);
    const auto depth = static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    const bool bagged = depth == 2 && !stdfs::is_directory(path, why) && crowded(Visited{path.parent_path()});

    return recognition(path, on, readers, bagged);
}

// To samo, gdy wołający wie już, czy plik leży w worku — plan zna spis katalogu i nie każe liczyć go
// od nowa dla każdego filmu w środku.
std::optional<Recognition> recognition(const stdfs::path& path, const Library& on, const codecs::Readers& readers,
                                       bool bagged) {
    const Visited one{path};
    const Above up{path.parent_path(), on, readers};

    std::optional<Identity> found = recognized(one, on, up);

    if (!found) return std::nullopt;

    std::error_code why;

    const bool folder = one.folder();
    const stdfs::path relative = path.lexically_relative(on.root);
    const auto depth = static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    bagged = bagged && found->kind == Kind::movie && !folder && depth == 2;

    // W worku plik mówi swoją podstawą — bez etykiety wersji i znacznika części (L11): `Heat (1995) -
    // 2009 Remaster` to „Heat" z 1995, nie „Heat (1995)" z 2009.
    const std::string base = bagged ? sliced(text(path.stem()), text(path.parent_path().filename())).base : std::string{};

    if (bagged) {
        const Named told = billed(base);

        found = validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));

        if (!found) return std::nullopt;
    }

    Recognition made;
    made.identity = *found;

    const bool inside = found->kind == Kind::movie && !folder && depth >= 2 && !bagged;
    const std::string said = inside   ? text(path.parent_path().filename())
                             : folder ? text(path.filename())
                             : bagged ? base
                                      : text(path.stem());

    made.evidence.push_back(inside ? Evidence::folder : Evidence::name);
    made.certainty = certainty_of(said);

    // Muzyka ze znaczników (L12): album, gdy powiedział go głos utworów, utwór — gdy miał własne
    // znaczniki. Pewność z głosu: ten sam identyfikator MusicBrainz u wszystkich — wysoka, zgodne
    // wszystkie — średnia, niezgodne — niska; nazwa katalogu przestaje się wtedy liczyć.
    if (found->kind == Kind::album || found->kind == Kind::track) {
        const Voted* vote = found->kind == Kind::album ? &up.voted(one) : up.album();
        const bool told = found->kind == Kind::album ? vote->album.has_value() : up.tags(path) != nullptr;

        if (told) {
            made.evidence = {Evidence::tags};
            made.certainty = vote == nullptr || !vote->album ? Certainty::low
                             : vote->identified            ? Certainty::high
                             : vote->agreed                ? Certainty::fair
                                                           : Certainty::low;
        }

        return made;
    }

    const codecs::Xml& codec = readers.xml;

    if (found->kind != Kind::movie || !codec.bound()) return made;

    Item item;
    item.card.identity = *found;
    item.path = path;
    item.content = path;

    if (folder) {
        const Visited::Seen* video = first(one, Media::video);

        item.content = video != nullptr ? video->entry.path() : stdfs::path{};
    }

    const stdfs::path where = noted(item, folder, on.layout);

    if (where.empty() || !stdfs::is_regular_file(where, why)) return made;

    try {
        Nfo one{codec};

        one.bytes(slurped(where));

        const Description told = one.description();
        const std::string* original = told.get<std::string>(Trait::original);
        const std::string title = original != nullptr && !original->empty() ? *original : one.title();

        if (!made.identity.years.from)
            if (const auto* day = told.get<std::chrono::year_month_day>(Trait::premiered))
                made.identity.years.from = static_cast<int>(day->year());

        if (!title.empty()) {
            made.identity.title = title;
            made.evidence.push_back(Evidence::nfo);

            if (made.identity.years.from) made.certainty = Certainty::high;
        }

        if (const auto* ids = told.get<std::map<std::string, std::string>>(Trait::ids); ids != nullptr) {
            made.evidence.push_back(Evidence::ids);
            made.certainty = Certainty::high;
        }
    } catch (const std::exception&) {
    }

    return made;
}

// Pozycje jednego poziomu, w porządku nazw. `path` to wpis, jaki skan zobaczył — po nim panel
// dopasowuje pozycję do wiersza; `content` to główny plik treści: wideo w katalogu filmu, ten sam
// plik dla odcinka i utworu, nic dla pojemnika. Data idzie z treści. Rozmiar skan daje tylko
// pozycji-plikowi; pojemnik zostawia bez rozmiaru, bo jego waga to przejście w głąb, a tego skan na
// swojej drodze nie robi — waży `weighed`, osobną obietnicą (A2.16). Rodzica wpisów rozpoznaje raz
// (`Above`), a nie przy każdym wpisie. Opis czyta się z NFO od razu przy skanie — to jest ta
// droższa droga, wybrana świadomie: panel ma pokazywać to, co w NFO stoi, a nie to, co wyszło
// z nazwy.
//
// **Spis poziomu podaje wołający.** Panel ma go już z `talcite::fs::list` — dawniej skan czytał
// katalog drugi raz i pytał dysk o rodzaj każdego wpisu dwa razy, o rozmiar i o datę, choć spis
// wiedział to wszystko. Rodzaj, rozmiar i data pliku idą ze spisu. Dowiązania skan pomija, jak
// dotąd — i nie potrzeba do tego straży: dowiązanie nie jest ani katalogiem, ani plikiem, więc
// rozpoznanie go nie bierze. Pytanie o dysk zostaje tam, gdzie spisu nie ma: wnętrze katalogu
// wpisu (raz na katalog, `Visited`), grafiki i NFO.
std::vector<Item> scanned(const stdfs::path& folder, std::span<const talcite::fs::Entry> listed, const Library& on,
                          const codecs::Readers& readers) {
    struct Named {
        const talcite::fs::Entry* entry = nullptr;
        std::string name;
    };

    std::vector<Named> inside;

    inside.reserve(listed.size());

    for (const talcite::fs::Entry& one : listed) inside.push_back(Named{&one, text(one.where.filename())});

    std::sort(inside.begin(), inside.end(), [](const Named& left, const Named& right) { return left.name < right.name; });

    std::vector<Item> made;

    const Above up{folder, on, readers};

    for (const Named& named : inside) {
        const talcite::fs::Entry& entry = *named.entry;
        const Visited one{entry.where, entry.kind};

        std::optional<Identity> found = recognized(one, on, up);

        if (!found) continue;

        Item item;

        item.card.identity = std::move(*found);
        item.path = entry.where;
        item.added = entry.modified;

        const bool boxed = one.folder();

        if (!boxed) {
            item.content = entry.where;
            item.size = entry.size;
        }

        if (boxed && item.card.identity.kind == Kind::movie) {
            if (const Visited::Seen* video = first(one, Media::video); video != nullptr) {
                item.content = video->entry.path();
                item.added = dated(video->entry);
            }

            composed(item, one);

            // Płyty w podkatalogach (L11d): jedna wersja w częściach, treścią część pierwsza.
            if (item.content.empty())
                if (const std::vector<Disc> found = discs(entry.where); !found.empty()) {
                    Cut whole;

                    for (const Disc& each : found) whole.parts.push_back(each.video);

                    item.content = found.front().video;
                    item.added = dated(stdfs::directory_entry{found.front().video});
                    item.cuts = {std::move(whole)};
                }
        }

        pictured_in(item, on, boxed);

        item.nfo = noted(item, boxed, on.layout);

        described(item, item.nfo, readers.xml);

        told_in(item, up, one);

        made.push_back(std::move(item));
    }

    return made;
}

// Skan bez spisu z zewnątrz czyta poziom sam, przez `std::filesystem`, i odpowiada tym samym, co
// z gotowym spisem.
std::vector<Item> scanned(const stdfs::path& folder, const Library& on, const codecs::Readers& readers) {
    std::vector<talcite::fs::Entry> listed;

    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why}) {
        talcite::fs::Entry entry;

        entry.where = one.path();
        entry.modified = dated(one);

        if (one.is_symlink(why)) {
            entry.kind = talcite::fs::Kind::link;
        } else if (one.is_directory(why)) {
            entry.kind = talcite::fs::Kind::folder;
        } else if (one.is_regular_file(why)) {
            entry.kind = talcite::fs::Kind::file;

            const std::uintmax_t size = one.file_size(why);

            if (!why) entry.size = size;
        }

        listed.push_back(std::move(entry));
    }

    return scanned(folder, listed, on, readers);
}

}
