#include "twa/history.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/rewrite.hpp"

#include "clocks.hpp"
#include "den.hpp"
#include "probes.hpp"

namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

// **Katalog twa w korzeniu biblioteki.** Kropka chowa go przed człowiekiem i przed Jellyfinem, który
// katalogi z kropką pomija sam; Plex, Emby i Kodi tego nie obiecują, więc w środku leżą ich pliki
// wykluczeń. To nie jest ostrożność na zapas: w koszu leżą prawdziwe filmy, a skaner, który by tam
// zajrzał, dołożyłby usunięte pozycje z powrotem do biblioteki.
constexpr std::string_view den = ".twa";

struct Marker {
    std::string_view name;
    std::string_view text;
};

// Plex i Emby 4.9 czytają wzorce — gwiazdka to wszystko w głąb; Jellyfin i Emby 4.8 wykluczają
// katalog pustym `.ignore`, Kodi pustym `.nomedia`.
constexpr std::array<Marker, 4> markers{{
    {".plexignore", "*\n"},
    {".embyignore", "*\n"},
    {".ignore", ""},
    {".nomedia", ""},
}};

constexpr int version = 1;

stdfs::path den_of(const stdfs::path& root) { return root / stdfs::path{den}; }

// Ścieżka w historii jest **względna wobec korzenia i zawsze z ukośnikiem**: dysk podpięty na innym
// komputerze albo pod inną literą ma tę samą historię. Na Windows odwrotny ukośnik nie może stać
// w nazwie, więc zamiana jest bezpieczna; na POSIX-ie może, więc tam nic nie zamieniamy.
//
// Tekst bierze się z `fs::stored`, nie z `to_string`: nazwa spoza UTF-8 (Latin-1 ze starego
// archiwum) wywracała zapis całego wpisu i spisu, a postać przechowana jest zawsze poprawna
// i wraca dokładnie tą samą ścieżką — cofnięcie trafia w ten plik, który zapisano.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

stdfs::path unspelled(const std::string& said) { return talcite::fs::restored(said); }

// Ścieżka względna, o ile leży pod korzeniem; inaczej pusta — historia niczego spoza biblioteki nie
// zapisuje.
stdfs::path relative_to(const stdfs::path& root, const stdfs::path& where) {
    const stdfs::path made = where.lexically_normal().lexically_relative(root.lexically_normal());

    if (made.empty() || *made.begin() == "..") return {};

    return made;
}

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Zapis pliku twa: obok i przemianowanie, zawsze. To są nasze pliki, więc nie ma dowiązań ani
// cudzego właściciela, którego `auto` musiałoby oszczędzać.
talcite::Promise<void> put(stdfs::path where, talcite::Bytes what) {
    const Rewrite one{where, Rewrite::Way::safe};

    return talcite::fs::make_folder(where.parent_path())
        .then([one] { return one.open(); })
        .then([one, what = std::move(what)] { return one.write(what); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

talcite::Bytes coded(const codecs::Json& codec, const Value& value) {
    talcite::Bytes made = codec.encoded(value);

    made.push_back(std::byte{'\n'});

    return made;
}

const std::string* text_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr) return nullptr;

    const std::string* made = got->string();

    return made;
}

std::optional<std::int64_t> number_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

bool flag_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    return got != nullptr && got->boolean() != nullptr && *got->boolean();
}

// --- Biblioteka ----------------------------------------------------------------------------------

struct Claim {
    Library library;
    bool forgotten = false;
};

// Wyjątek od `shelf.tidy` (L10) stoi w opisie tylko wtedy, gdy jest — brak znaczy „jak w ustawieniach".
Value described(const Library& one, bool forgotten) {
    Object made{
        {"version", Value{version}},
        {"realm", Value{std::string{name_of(one.realm)}}},
        {"layout", Value{std::string{convention(one.layout).name}}},
        {"forgotten", Value{forgotten}},
        {"described", Value{one.described}},
        {"trusted", Value{one.trusted}},
    };

    if (one.tidy) made.push_back({"tidy", Value{std::string{name_of(*one.tidy)}}});

    return Value{std::move(made)};
}

// Odczyt `library.json` — na puli, wprost. Plik nie do odczytu albo z nieznanym słowem to brak
// biblioteki, a nie wyjątek: katalog z uszkodzonym opisem zachowuje się jak zwykły katalog, zamiast
// zatrzymywać panel.
std::optional<Claim> claimed(const stdfs::path& root, const codecs::Json& codec) {
    std::error_code why;

    const stdfs::path where = den_of(root) / "library.json";

    if (!stdfs::is_regular_file(where, why)) return std::nullopt;

    try {
        const Value told = codec.decoded(slurped(where));

        const std::string* realmed = text_of(told, "realm");
        const std::string* shaped = text_of(told, "layout");

        if (realmed == nullptr || shaped == nullptr) return std::nullopt;

        const std::optional<Realm> which = realm(*realmed);
        const std::optional<Layout> how = layout(*shaped);

        if (!which || !how) return std::nullopt;

        // `described` przyszło z L7; opis sprzed niego pisze NFO, jak każda nowa biblioteka. `tidy`
        // i `trusted` z L10: bez nich — jak w ustawieniach i z pytaniem; nieznane słowo `tidy` też.
        const Value* described = talcite::json::member(told, "described");
        const std::string* tidied = text_of(told, "tidy");

        return Claim{Library{root, *how, *which, described == nullptr || described->boolean() == nullptr || *described->boolean(),
                             tidied != nullptr ? tidy(*tidied) : std::nullopt, flag_of(told, "trusted")},
                     flag_of(told, "forgotten")};
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

talcite::Promise<void> declared(const Library& one, bool forgotten, const codecs::Json& codec) {
    return put(den_of(one.root) / "library.json", coded(codec, described(one, forgotten)));
}

talcite::Promise<void> marked(const stdfs::path& root) {
    talcite::Promise<void> made = done();

    for (const Marker& one : markers) {
        const stdfs::path where = den_of(root) / stdfs::path{one.name};

        talcite::Bytes what;

        for (const char letter : one.text) what.push_back(static_cast<std::byte>(letter));

        made = made.then([where, what] { return put(where, what); });
    }

    return made;
}

// --- Wpisy ---------------------------------------------------------------------------------------

constexpr std::array<std::pair<Cause, std::string_view>, 6> causes{{
    {Cause::tidy, "tidy"},
    {Cause::undo, "undo"},
    {Cause::redo, "redo"},
    {Cause::drop, "drop"},
    {Cause::outside, "outside"},
    {Cause::sync, "sync"},
}};

constexpr std::array<std::pair<Amiss, std::string_view>, 3> amisses{{
    {Amiss::taken, "taken"},
    {Amiss::gone, "gone"},
    {Amiss::refused, "refused"},
}};

constexpr std::array<std::pair<Noticed, std::string_view>, 3> notices{{
    {Noticed::appeared, "appeared"},
    {Noticed::vanished, "vanished"},
    {Noticed::altered, "altered"},
}};

template <typename Enum, std::size_t Many>
std::string_view word(const std::array<std::pair<Enum, std::string_view>, Many>& table, Enum one) {
    for (const auto& [value, name] : table)
        if (value == one) return name;

    return {};
}

template <typename Enum, std::size_t Many>
std::optional<Enum> unword(const std::array<std::pair<Enum, std::string_view>, Many>& table, std::string_view said) {
    for (const auto& [value, name] : table)
        if (name == said) return value;

    return std::nullopt;
}

struct Encoder {
    Value operator()(const Made& one) const {
        return Value{Object{{"kind", Value{"made"}}, {"at", Value{spelled(one.at)}}}};
    }

    Value operator()(const Moved& one) const {
        return Value{Object{{"kind", Value{"moved"}}, {"from", Value{spelled(one.from)}}, {"to", Value{spelled(one.to)}}}};
    }

    Value operator()(const Wrote& one) const {
        return Value{Object{{"kind", Value{"wrote"}}, {"at", Value{spelled(one.at)}}, {"fresh", Value{one.fresh}}}};
    }

    Value operator()(const Trashed& one) const {
        return Value{Object{{"kind", Value{"trashed"}}, {"from", Value{spelled(one.from)}}}};
    }

    Value operator()(const Seen& one) const {
        return Value{Object{{"kind", Value{"seen"}},
                            {"how", Value{std::string{word(notices, one.how)}}},
                            {"at", Value{spelled(one.at)}}}};
    }

    // Przyniesione spoza biblioteki (L8): skąd — ścieżka bezwzględna, tylko na pamiątkę, bo historia
    // jedzie z dyskiem na inny komputer — dokąd i czy źródło zniknęło (F6), czy zostało (F5).
    Value operator()(const Brought& one) const {
        return Value{Object{{"kind", Value{"brought"}},
                            {"origin", Value{spelled(one.origin)}},
                            {"at", Value{spelled(one.at)}},
                            {"moved", Value{one.moved}}}};
    }
};

std::optional<Step> stepped(const Value& one) {
    const std::string* kind = text_of(one, "kind");

    if (kind == nullptr) return std::nullopt;

    const auto path_of = [&one](std::string_view name) -> std::optional<stdfs::path> {
        const std::string* got = text_of(one, name);

        if (got == nullptr || got->empty()) return std::nullopt;

        return unspelled(*got);
    };

    if (*kind == "made") {
        if (const auto at = path_of("at")) return Made{*at};
    } else if (*kind == "moved") {
        const auto from = path_of("from");
        const auto to = path_of("to");

        if (from && to) return Moved{*from, *to};
    } else if (*kind == "wrote") {
        if (const auto at = path_of("at")) return Wrote{*at, flag_of(one, "fresh")};
    } else if (*kind == "trashed") {
        if (const auto from = path_of("from")) return Trashed{*from};
    } else if (*kind == "brought") {
        const auto origin = path_of("origin");
        const auto at = path_of("at");

        if (origin && at) return Brought{*origin, *at, flag_of(one, "moved")};
    } else if (*kind == "seen") {
        const std::string* how = text_of(one, "how");
        const auto at = path_of("at");

        if (how != nullptr && at) {
            if (const std::optional<Noticed> noticed = unword(notices, *how)) return Seen{*noticed, *at};
        }
    }

    return std::nullopt;
}

Value written(const Missed& one) {
    return Value{Object{{"at", Value{spelled(one.at)}}, {"why", Value{std::string{word(amisses, one.why)}}}}};
}

// Pominięte i numer cofniętego wpisu stoją w pliku tylko wtedy, gdy są — wpis sprzed nich czyta się
// tak samo jak dawniej.
Value written(const Entry& one) {
    Array steps;

    for (const Step& step : one.steps) steps.push_back(std::visit(Encoder{}, step));

    Object made{
        {"version", Value{version}},
        {"number", Value{static_cast<std::int64_t>(one.number)}},
        {"when", Value{static_cast<std::int64_t>(one.when.time_since_epoch().count())}},
        {"cause", Value{std::string{word(causes, one.cause)}}},
        {"finished", Value{one.finished}},
        {"steps", Value{std::move(steps)}},
    };

    if (!one.missed.empty()) {
        Array missed;

        for (const Missed& miss : one.missed) missed.push_back(written(miss));

        made.push_back(Member{"missed", Value{std::move(missed)}});
    }

    if (one.reverts) made.push_back(Member{"reverts", Value{static_cast<std::int64_t>(*one.reverts)}});

    if (!one.starts.empty()) {
        Array starts;

        for (const std::size_t start : one.starts) starts.push_back(Value{static_cast<std::int64_t>(start)});

        made.push_back(Member{"starts", Value{std::move(starts)}});
    }

    return Value{std::move(made)};
}

std::optional<Missed> missed_of(const Value& one) {
    const std::string* at = text_of(one, "at");
    const std::string* why = text_of(one, "why");

    if (at == nullptr || at->empty() || why == nullptr) return std::nullopt;

    const std::optional<Amiss> told = unword(amisses, *why);

    if (!told) return std::nullopt;

    return Missed{unspelled(*at), *told};
}

// Początek pozycji: numer kroku, rosnąco. Początek równy liczbie kroków jest dozwolony w dzienniku
// — pozycja się zaczęła, a jej pierwszy krok jeszcze nie doszedł — ale nie dalej.
std::optional<std::size_t> started(const Value& one, std::size_t steps) {
    const std::int64_t* got = one.integer();

    if (got == nullptr || *got < 0 || static_cast<std::size_t>(*got) > steps) return std::nullopt;

    return static_cast<std::size_t>(*got);
}

// Granice pozycji: pierwsza to zero, każda następna dalej niż poprzednia.
bool follows(const std::vector<std::size_t>& starts, std::size_t next) {
    return starts.empty() ? next == 0 : next > starts.back();
}

// **Dziennik wpisu** (`00000001.steps` obok `00000001.json`): kroki, pominięte i granice pozycji
// dopisywane w trakcie wykonania, zamiast przepisywać cały wpis po każdej pozycji — przy tysiącu
// filmów to był kwadrat bajtów na dysku. Rekord to tekst JSON poprzedzony znakiem RS (0x1E), jak
// w RFC 7464: koder pisze z wcięciami, więc wierszy nie da się użyć, a RS nie może stać w JSON-ie
// inaczej niż zakodowany. Rekord niesie swój numer kolejny (`at`), więc powtórzony albo zbędny — ten,
// który wpis już ma — odpada, a przerwa kończy czytanie. Ucięty ostatni rekord, po przerwanym
// zapisie, nie odczyta się i też kończy czytanie.
constexpr std::byte separator{0x1E};

void recorded(talcite::Bytes& into, const codecs::Json& codec, std::size_t at, std::string_view kind, Value what) {
    into.push_back(separator);

    const talcite::Bytes one = coded(codec, Value{Object{{"at", Value{static_cast<std::int64_t>(at)}}, {std::string{kind}, std::move(what)}}});

    into.insert(into.end(), one.begin(), one.end());
}

// Dopisanie dziennika do wpisu niedokończonego.
void journaled(Entry& entry, const codecs::Json& codec, const talcite::Bytes& bytes) {
    std::size_t from = 0;

    while (from < bytes.size()) {
        if (bytes[from] != separator) {
            ++from;

            continue;
        }

        std::size_t upto = from + 1;

        while (upto < bytes.size() && bytes[upto] != separator) ++upto;

        const talcite::Bytes one(bytes.begin() + static_cast<std::ptrdiff_t>(from + 1),
                                 bytes.begin() + static_cast<std::ptrdiff_t>(upto));

        from = upto;

        Value told;

        try {
            told = codec.decoded(one);
        } catch (const std::exception&) {
            return;
        }

        const std::optional<std::int64_t> at = number_of(told, "at");

        if (!at || *at < 0) return;

        const auto index = static_cast<std::size_t>(*at);

        if (const Value* step = talcite::json::member(told, "step"); step != nullptr) {
            if (index < entry.steps.size()) continue;
            if (index > entry.steps.size()) return;

            const std::optional<Step> got = stepped(*step);

            if (!got) return;

            entry.steps.push_back(*got);
        } else if (const Value* start = talcite::json::member(told, "start"); start != nullptr) {
            if (index < entry.starts.size()) continue;
            if (index > entry.starts.size()) return;

            const std::optional<std::size_t> got = started(*start, entry.steps.size());

            if (!got || !follows(entry.starts, *got)) return;

            entry.starts.push_back(*got);
        } else if (const Value* miss = talcite::json::member(told, "missed"); miss != nullptr) {
            if (index < entry.missed.size()) continue;
            if (index > entry.missed.size()) return;

            const std::optional<Missed> got = missed_of(*miss);

            if (!got) return;

            entry.missed.push_back(*got);
        } else {
            return;
        }
    }
}

// Wpis, którego nie da się przeczytać w całości, nie jest wpisem: krok zgubiony przy odczycie
// zmieniłby to, co cofnięcie zrobi z dyskiem.
std::optional<Entry> read_entry(const Value& one) {
    const std::optional<std::int64_t> number = number_of(one, "number");
    const std::optional<std::int64_t> when = number_of(one, "when");
    const std::string* cause = text_of(one, "cause");
    const Value* steps = talcite::json::member(one, "steps");

    if (!number || *number <= 0 || !when || cause == nullptr || steps == nullptr || steps->array() == nullptr)
        return std::nullopt;

    const std::optional<Cause> why = unword(causes, *cause);

    if (!why) return std::nullopt;

    Entry made;
    made.number = static_cast<std::uint64_t>(*number);
    made.when = std::chrono::sys_seconds{std::chrono::seconds{*when}};
    made.cause = *why;
    made.finished = flag_of(one, "finished");

    for (const Value& step : *steps->array()) {
        const std::optional<Step> got = stepped(step);

        if (!got) return std::nullopt;

        made.steps.push_back(*got);
    }

    if (const Value* missed = talcite::json::member(one, "missed"); missed != nullptr) {
        if (missed->array() == nullptr) return std::nullopt;

        for (const Value& miss : *missed->array()) {
            const std::optional<Missed> got = missed_of(miss);

            if (!got) return std::nullopt;

            made.missed.push_back(*got);
        }
    }

    if (const Value* starts = talcite::json::member(one, "starts"); starts != nullptr) {
        if (starts->array() == nullptr) return std::nullopt;

        for (const Value& start : *starts->array()) {
            const std::optional<std::size_t> got = started(start, made.steps.size());

            if (!got || !follows(made.starts, *got)) return std::nullopt;

            made.starts.push_back(*got);
        }
    }

    if (talcite::json::member(one, "reverts") != nullptr) {
        const std::optional<std::int64_t> reverts = number_of(one, "reverts");

        if (!reverts || *reverts <= 0) return std::nullopt;

        made.reverts = static_cast<std::uint64_t>(*reverts);
    }

    return made;
}

// Nazwa pliku wpisu to jego numer, dopełniony zerami — kolejność plików to kolejność wpisów.
std::string file_of(std::uint64_t number) {
    std::string made = std::to_string(number);

    if (made.size() < 8) made.insert(0, 8 - made.size(), '0');

    return made + ".json";
}

std::optional<std::uint64_t> number_in(const stdfs::path& file) {
    if (file.extension() != ".json") return std::nullopt;

    const std::string stem = talcite::fs::to_string(file.stem());

    if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](char one) { return one >= '0' && one <= '9'; }))
        return std::nullopt;

    try {
        return static_cast<std::uint64_t>(std::stoull(stem));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Najwyższy numer **po nazwach plików**, nie po treści: wpis uszkodzony dalej zajmuje swój numer,
// więc nowy go nie nadpisze.
std::uint64_t highest(const stdfs::path& root) {
    std::uint64_t most = 0;

    std::error_code why;

    for (const auto& one : stdfs::directory_iterator{den_of(root) / "history", why})
        if (const std::optional<std::uint64_t> number = number_in(one.path())) most = std::max(most, *number);

    return most;
}

// --- Spis ----------------------------------------------------------------------------------------

Value written(const Inventory& one) {
    Array pieces;

    for (const Piece& piece : one)
        pieces.push_back(Value{Object{
            {"at", Value{spelled(piece.at)}},
            {"size", Value{static_cast<std::int64_t>(piece.size)}},
            {"changed", Value{static_cast<std::int64_t>(piece.changed.time_since_epoch().count())}},
            {"folder", Value{piece.folder}},
        }});

    return Value{Object{{"version", Value{version}}, {"pieces", Value{std::move(pieces)}}}};
}

std::optional<Inventory> read_inventory(const Value& one) {
    const Value* pieces = talcite::json::member(one, "pieces");

    if (pieces == nullptr || pieces->array() == nullptr) return std::nullopt;

    Inventory made;

    for (const Value& piece : *pieces->array()) {
        const std::string* at = text_of(piece, "at");
        const std::optional<std::int64_t> size = number_of(piece, "size");
        const std::optional<std::int64_t> changed = number_of(piece, "changed");

        if (at == nullptr || !size || !changed || *size < 0) return std::nullopt;

        made.push_back(Piece{unspelled(*at), static_cast<std::uintmax_t>(*size),
                             std::chrono::sys_seconds{std::chrono::seconds{*changed}}, flag_of(piece, "folder")});
    }

    return made;
}

// Spis z odczytu całej biblioteki: pliki i katalogi, bez `.twa`, po ścieżce. Rozmiar i czas zmiany
// wystarczą — skrót dziesięciu gigabajtów wideo kosztowałby minuty, a wykrywa to samo, co człowiek
// może zrobić z plikiem poza twa.
Inventory counted(const stdfs::path& root, const std::vector<talcite::fs::Entry>& found) {
    Inventory made;

    for (const talcite::fs::Entry& one : found) {
        if (one.kind != talcite::fs::Kind::file && one.kind != talcite::fs::Kind::folder) continue;

        const stdfs::path at = relative_to(root, one.where);

        if (at.empty() || inside_den(at)) continue;

        const bool folder = one.kind == talcite::fs::Kind::folder;

        made.push_back(Piece{at, folder ? 0 : one.size, one.modified, folder});
    }

    std::sort(made.begin(), made.end(), [](const Piece& one, const Piece& two) { return one.at < two.at; });

    return made;
}

// Ten sam czas zapisu z tolerancją nośnika. FAT zapisuje czas co dwie sekundy; FAT32 trzyma czas
// lokalny, więc po zmianie czasu letniego Windows pokazuje każdy plik przesunięty o godzinę —
// i cała biblioteka na pendrivie wyglądała na zmienioną spoza twa. Tak samo robi robocopy z `/DST`.
// Rozmiar i tak musi się zgadzać, a podmiana pliku na inny tej samej długości dokładnie o godzinę
// jest mniej prawdopodobna niż zmiana czasu, którą widzi każdy właściciel takiego dysku.
bool alike(std::chrono::sys_seconds one, std::chrono::sys_seconds two) {
    constexpr std::chrono::seconds grain{2};

    const std::chrono::seconds apart = std::chrono::abs(one - two);

    return apart <= grain || std::chrono::abs(apart - std::chrono::seconds{std::chrono::hours{1}}) <= grain;
}

// Różnica dwóch spisów, oba po ścieżce. Katalog tylko się pojawia albo znika — jego czas zmiany
// rusza się przy każdym pliku w środku, więc „zmieniony katalog" byłby echem zmian, które i tak
// widać przy plikach.
std::vector<Step> compared(const Inventory& was, const Inventory& now) {
    std::vector<Step> made;

    std::size_t one = 0;
    std::size_t two = 0;

    while (one < was.size() || two < now.size()) {
        if (two == now.size() || (one < was.size() && was[one].at < now[two].at)) {
            made.push_back(Seen{Noticed::vanished, was[one].at});
            ++one;
        } else if (one == was.size() || now[two].at < was[one].at) {
            made.push_back(Seen{Noticed::appeared, now[two].at});
            ++two;
        } else {
            const Piece& before = was[one];
            const Piece& after = now[two];

            if (before.folder != after.folder) {
                made.push_back(Seen{Noticed::vanished, before.at});
                made.push_back(Seen{Noticed::appeared, after.at});
            } else if (!after.folder && (before.size != after.size || !alike(before.changed, after.changed))) {
                made.push_back(Seen{Noticed::altered, after.at});
            }

            ++one;
            ++two;
        }
    }

    return made;
}

}

bool inside_den(const std::filesystem::path& relative) {
    return !relative.empty() && *relative.begin() == std::filesystem::path{den};
}

std::filesystem::path incoming() { return std::filesystem::path{den} / "incoming"; }

bool inside_incoming(const std::filesystem::path& relative) {
    const std::filesystem::path inner = relative.lexically_normal().lexically_relative(incoming());

    return !inner.empty() && inner != "." && *inner.begin() != "..";
}

// --- Historia ------------------------------------------------------------------------------------

// Stan wspólny kopii: numery wpisów rozdaje się pod zamkiem, żeby dwa `begun` naraz nie dostały
// tego samego — dysk mówi, jaki numer był ostatni, a pamięć pilnuje tych, które właśnie się piszą.
// Ile czego wpis ma już na dysku — od tego miejsca dopisuje się dziennik.
struct Grown {
    std::size_t steps = 0;
    std::size_t missed = 0;
    std::size_t starts = 0;
};

struct History::Held {
    stdfs::path root;
    codecs::Json codec;

    std::mutex guard;
    std::uint64_t last = 0;

    std::uint64_t next() {
        const std::lock_guard<std::mutex> held{guard};

        last = std::max(last, highest(root)) + 1;

        return last;
    }

    [[nodiscard]] stdfs::path entry_file(std::uint64_t number) const {
        return den_of(root) / "history" / stdfs::path{file_of(number)};
    }

    [[nodiscard]] stdfs::path inventory_file() const { return den_of(root) / "inventory.json"; }

    [[nodiscard]] stdfs::path journal_file(std::uint64_t number) const {
        return stdfs::path{entry_file(number)}.replace_extension(".steps");
    }

    [[nodiscard]] talcite::Promise<void> stored(const Entry& one) const {
        return put(entry_file(one.number), coded(codec, written(one)));
    }

    // **Numer wpisu zajmuje się na dysku, a nie w pamięci.** Zamek wyżej pilnuje tylko jednego
    // programu; dwa okna twa albo dwa komputery na tej samej bibliotece w udziale sieciowym liczyły
    // ten sam „najwyższy + 1" i drugi wpis po cichu zastępował pierwszy — a z nim możliwość cofnięcia
    // tamtych przeniesień. Plik wpisu powstaje więc **wyłącznie nowy** (`Mode::exclusive`; przez SMB
    // też niepodzielnie), a numer zajęty w międzyczasie przechodzi na następny.
    static talcite::Promise<Entry> claimed(const std::shared_ptr<Held>& held, Entry made, int left) {
        const stdfs::path file = held->entry_file(made.number);
        const talcite::Bytes bytes = coded(held->codec, written(made));

        const auto taken = std::make_shared<bool>(false);
        const auto why = std::make_shared<std::string>();

        talcite::Promise<void> tried =
            talcite::fs::make_folder(file.parent_path())
                .then([file] { return talcite::fs::open(file, talcite::fs::Mode::exclusive); })
                .then([bytes](talcite::fs::File one) {
                    // Zamknięty od razu po utrwaleniu: zaraz zastąpi go zapis obok z `stored`,
                    // a Windows nie zastępuje pliku, który ktoś trzyma otwartym.
                    return one.write(0, bytes).then([one](std::size_t) { return one.sync(); }).then([one]() mutable {
                        one.close();
                    });
                })
                .then([taken] { *taken = true; })
                .fail([why](const std::exception& trouble) { *why = trouble.what(); });

        return talcite::Promise<void>::all_settled(std::move(tried))
            .then([held, made, left, taken, why, file]() mutable -> talcite::Promise<Entry> {
                if (*taken) return talcite::Promise<Entry>{[made](auto resolve, auto) { resolve(made); }};

                if (left == 0 || why->find("already exists") == std::string::npos)
                    throw talcite::fs::Trouble{*why, file};

                made.number = held->next();

                return claimed(held, std::move(made), left - 1);
            });
    }

    // Wpisy niedokończone w takim stanie, w jakim leżą na dysku (plik wpisu i dziennik razem).
    std::map<std::uint64_t, Entry> open;

    // Wpis da się dopisać, gdy jest tym samym wpisem co na dysku, tylko dłuższym: ta sama chwila,
    // przyczyna i cofany numer, a zapisane kroki, pominięte i początki pozycji stoją w nim bez zmian
    // na początku. Oddaje, od których zaczyna się nowe.
    [[nodiscard]] std::optional<Grown> appendable(const Entry& one) {
        const std::lock_guard<std::mutex> held{guard};

        const auto found = open.find(one.number);

        if (found == open.end() || one.finished) return std::nullopt;

        const Entry& was = found->second;

        if (was.when != one.when || was.cause != one.cause || was.reverts != one.reverts) return std::nullopt;

        if (one.steps.size() < was.steps.size() || one.missed.size() < was.missed.size() ||
            one.starts.size() < was.starts.size())
            return std::nullopt;

        if (!std::equal(was.steps.begin(), was.steps.end(), one.steps.begin()) ||
            !std::equal(was.missed.begin(), was.missed.end(), one.missed.begin()) ||
            !std::equal(was.starts.begin(), was.starts.end(), one.starts.begin()))
            return std::nullopt;

        return Grown{was.steps.size(), was.missed.size(), was.starts.size()};
    }

    void remembered(const Entry& one) {
        const std::lock_guard<std::mutex> held{guard};

        if (one.finished) {
            open.erase(one.number);

            return;
        }

        Entry& was = open[one.number];

        if (was.number == one.number && was.steps.size() <= one.steps.size() && was.missed.size() <= one.missed.size() &&
            was.starts.size() <= one.starts.size()) {
            was.steps.insert(was.steps.end(), one.steps.begin() + static_cast<std::ptrdiff_t>(was.steps.size()),
                             one.steps.end());
            was.missed.insert(was.missed.end(), one.missed.begin() + static_cast<std::ptrdiff_t>(was.missed.size()),
                              one.missed.end());
            was.starts.insert(was.starts.end(), one.starts.begin() + static_cast<std::ptrdiff_t>(was.starts.size()),
                              one.starts.end());
            was.when = one.when;
            was.cause = one.cause;
            was.reverts = one.reverts;
        } else {
            was = one;
        }
    }
};

History::History(stdfs::path root, codecs::Json codec) : kept_(std::make_shared<Held>()) {
    kept_->root = std::move(root);
    kept_->codec = std::move(codec);
}

const stdfs::path& History::root() const { return kept_->root; }

// Wszystkie wpisy od najstarszego. **Wpis uszkodzony jest pomijany, a jego plik zostaje nietknięty**
// — jeden zepsuty plik nie zabiera całej historii, a numer dalej należy do niego. Zgłosi go okno
// historii; tu nie ma komu.
talcite::Promise<std::vector<Entry>> History::entries() const {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<std::vector<Entry>>{[held](auto resolve, auto) {
        std::vector<std::pair<std::uint64_t, stdfs::path>> files;

        std::error_code why;

        for (const auto& one : stdfs::directory_iterator{den_of(held->root) / "history", why})
            if (const std::optional<std::uint64_t> number = number_in(one.path()))
                files.emplace_back(*number, one.path());

        std::sort(files.begin(), files.end());

        std::vector<Entry> made;

        for (const auto& [number, file] : files) {
            try {
                if (std::optional<Entry> got = read_entry(held->codec.decoded(slurped(file)));
                    got && got->number == number) {
                    const stdfs::path journal = held->journal_file(number);

                    if (!got->finished && stdfs::is_regular_file(journal, why))
                        journaled(*got, held->codec, slurped(journal));

                    made.push_back(std::move(*got));
                }
            } catch (const std::exception&) {
            }
        }

        resolve(std::move(made));
    }};
}

// **Wpis powstaje, zanim cokolwiek się stanie** — niedokończony, bez kroków. Wykonawca dopisuje
// kroki `noted` po każdym, więc przerwany program zostawia historię, z której wiadomo, co zdążyło
// się stać.
talcite::Promise<Entry> History::begun(Cause cause) {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<Entry>{[held, cause](auto resolve, auto) {
               Entry made;
               made.number = held->next();
               made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
               made.cause = cause;

               resolve(std::move(made));
           }}
        .then([held](Entry made) { return Held::claimed(held, std::move(made), 1000); })
        .then([held](Entry made) {
            held->remembered(made);

            return made;
        });
}

// **Zapis wpisu.** Wpis, który tylko urósł, dopisuje do dziennika same nowe kroki i pominięte —
// dopisanie zostawia to, co już leży, nietknięte. Każdy inny zapisuje się w całości: zamknięty (a jego
// dziennik schodzi, bo plik wpisu ma już wszystko — dziennik, który by został, i tak nie liczy się
// przy wpisie zamkniętym) albo zmieniony inaczej niż przez dopisanie (dziennik schodzi przed zapisem,
// bo jego rekordy mówiłyby o innych krokach).
talcite::Promise<void> History::noted(Entry entry) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path journal = held->journal_file(entry.number);

    if (const auto from = held->appendable(entry)) {
        talcite::Bytes bytes;

        for (std::size_t at = from->steps; at < entry.steps.size(); ++at)
            recorded(bytes, held->codec, at, "step", std::visit(Encoder{}, entry.steps[at]));

        for (std::size_t at = from->missed; at < entry.missed.size(); ++at)
            recorded(bytes, held->codec, at, "missed", written(entry.missed[at]));

        for (std::size_t at = from->starts; at < entry.starts.size(); ++at)
            recorded(bytes, held->codec, at, "start", talcite::json::Value{static_cast<std::int64_t>(entry.starts[at])});

        if (bytes.empty()) return done();

        return talcite::fs::open(journal, talcite::fs::Mode::write)
            .then([bytes = std::move(bytes)](talcite::fs::File file) {
                return file.size()
                    .then([file, bytes](std::uintmax_t at) { return file.write(at, bytes); })
                    .then([file](std::size_t) mutable { file.close(); });
            })
            .then([held, entry] { held->remembered(entry); });
    }

    if (entry.finished)
        return held->stored(entry).then([journal] { return talcite::fs::erase(journal); }).then([held, entry] {
            held->remembered(entry);
        });

    return talcite::fs::erase(journal).then([held, entry] { return held->stored(entry); }).then([held, entry] {
        held->remembered(entry);
    });
}

// **Zmiany spoza twa.** Spis bieżący porównany z zapisanym; różnica staje się osobnym wpisem, a spis
// — nowym. Pierwsze spisanie niczego nie zgłasza, bo nie ma z czym porównać: to jest punkt wyjścia.
// Bez zmian nie ma wpisu ani zapisu.
talcite::Promise<std::optional<Entry>> History::noticed() {
    const std::shared_ptr<Held> held = kept_;

    return talcite::fs::walk(held->root).then([held](std::vector<talcite::fs::Entry> found)
                                                  -> talcite::Promise<std::optional<Entry>> {
        const Inventory now = counted(held->root, found);

        std::optional<Inventory> was;

        std::error_code why;

        if (stdfs::is_regular_file(held->inventory_file(), why)) {
            try {
                was = read_inventory(held->codec.decoded(slurped(held->inventory_file())));
            } catch (const std::exception&) {
            }
        }

        using Out = talcite::Promise<std::optional<Entry>>;

        const auto stored_inventory = [held, now] { return put(held->inventory_file(), coded(held->codec, written(now))); };

        if (!was) return stored_inventory().then([] { return std::optional<Entry>{}; });

        std::vector<Step> steps = compared(*was, now);

        if (steps.empty()) return Out{[](auto resolve, auto) { resolve(std::optional<Entry>{}); }};

        Entry made;
        made.number = held->next();
        made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        made.cause = Cause::outside;
        made.steps = std::move(steps);
        made.finished = true;

        return held->stored(made).then(stored_inventory).then([made] { return std::optional<Entry>{made}; });
    });
}

// Spis po wykonaniu planu: to, co zrobiło twa, nie ma wracać jako „zmiana spoza twa".
talcite::Promise<void> History::inventoried() {
    const std::shared_ptr<Held> held = kept_;

    return talcite::fs::walk(held->root).then([held](std::vector<talcite::fs::Entry> found) {
        return put(held->inventory_file(), coded(held->codec, written(counted(held->root, found))));
    });
}

stdfs::path History::kept(const Entry& entry, const stdfs::path& at) const {
    return den_of(kept_->root) / "kept" / std::to_string(entry.number) / at;
}

stdfs::path History::trash(const Entry& entry, const stdfs::path& at) const {
    return den_of(kept_->root) / "trash" / std::to_string(entry.number) / at;
}

// Kosz wpisu starszego niż `keep` znika na dobre; sam wpis zostaje, a jego `Trashed` stają się nie
// do cofnięcia. Wiek liczy się z chwili wpisu; katalog kosza bez czytelnego wpisu — z jego własnego
// czasu zmiany, żeby porzucony kosz też kiedyś zniknął. Oddaje, ile katalogów zdjął.
talcite::Promise<std::size_t> History::swept(std::chrono::days keep) {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<std::size_t>{[held, keep](auto resolve, auto) {
        const auto now = std::chrono::system_clock::now();

        std::size_t gone = 0;

        std::error_code why;

        std::vector<stdfs::path> old;

        for (const auto& one : stdfs::directory_iterator{den_of(held->root) / "trash", why}) {
            const std::string name = talcite::fs::to_string(one.path().filename());

            std::optional<std::chrono::sys_seconds> when;

            try {
                const std::uint64_t number = std::stoull(name);

                if (std::optional<Entry> got =
                        read_entry(held->codec.decoded(slurped(held->entry_file(number)))))
                    when = got->when;
            } catch (const std::exception&) {
            }

            if (!when) {
                std::error_code bad;

                const auto touched = stdfs::last_write_time(one.path(), bad);

                if (bad) continue;

                when = clocked(touched);
            }

            if (now - *when > keep) old.push_back(one.path());
        }

        for (const stdfs::path& one : old) {
            std::error_code bad;

            stdfs::remove_all(one, bad);

            if (!bad) ++gone;
        }

        resolve(gone);
    }};
}

// --- Biblioteka na dysku -------------------------------------------------------------------------

// **Biblioteka to katalog z `.twa`.** Szukamy od podanego katalogu w górę; wygrywa najgłębsza.
// Zapomniana nie zasłania tej, w której leży — szukanie idzie dalej, jakby jej nie było.
talcite::Promise<std::optional<Library>> found(stdfs::path where, codecs::Json codec) {
    return talcite::Promise<std::optional<Library>>{[where = std::move(where), codec](auto resolve, auto) {
        stdfs::path at = where.lexically_normal();

        for (;;) {
            if (std::optional<Claim> got = claimed(at, codec); got && !got->forgotten) {
                resolve(std::optional<Library>{got->library});

                return;
            }

            const stdfs::path up = at.parent_path();

            if (up.empty() || up == at) break;

            at = up;
        }

        resolve(std::optional<Library>{});
    }};
}

// Założenie albo zmiana biblioteki: `.twa`, opis i pliki wykluczeń. Powtórzone niczego nie psuje —
// istniejąca historia zostaje, a opis dostaje to, co podano, także po wcześniejszym zapomnieniu.
//
// Na Windows `.twa` dostaje atrybut ukrycia — tak jak `.git` u Gita dla Windows. Kropka ukrywa tylko na
// POSIX-ie; bez atrybutu katalog stał w panelu, w Eksploratorze i w serwerach multimediów na widoku.
talcite::Promise<void> founded(Library made, codecs::Json codec) {
    return declared(made, false, codec).then([root = made.root] { return marked(root); }).then([root = made.root] {
#ifdef _WIN32
        const stdfs::path den = den_of(root);

        return talcite::fs::attributes(den).then([den](talcite::fs::Attributes told) {
            told.hidden = true;

            return talcite::fs::attributes(den, told);
        });
#else
        (void)root;

        return done();
#endif
    });
}

// **Zapomnienie nie niszczy historii**: opis dostaje znacznik, soczewka gaśnie, a ponowne założenie
// wraca razem ze wszystkim, co było. Korzeń bez `.twa` nie ma czego zapominać.
talcite::Promise<void> forgotten(stdfs::path root, codecs::Json codec) {
    return talcite::Promise<std::optional<Claim>>{[root, codec](auto resolve, auto) { resolve(claimed(root, codec)); }}
        .then([codec](std::optional<Claim> got) -> talcite::Promise<void> {
            if (!got) return done();

            return declared(got->library, true, codec);
        });
}

// **Przejście ze spisu w ustawieniach.** Dawniej biblioteka była wpisem w ustawieniach; dziś jest
// katalogiem z `.twa`, a spis zostaje spisem znanych korzeni. Korzeń ze spisu, który istnieje, a nie
// ma jeszcze `library.json`, dostaje je teraz. Korzeń nieistniejący — dysk odpięty — czeka do
// następnego razu; korzeń z opisem, także zapomnianym, zostaje, jak jest; korzeń, w którym opisu
// nie da się zapisać, czeka tak samo. Pytamy o opis, nie o sam
// `.twa`: założenie kładzie katalog, zanim opis stanie na miejscu, więc drugie odwiedziny w tej samej
// chwili widziały `.twa`, pomijały założenie i szukały biblioteki, której opis jeszcze się pisał.
talcite::Promise<void> migrated(std::vector<Library> known, codecs::Json codec) {
    return talcite::Promise<std::vector<Library>>{[known = std::move(known)](auto resolve, auto) {
               std::vector<Library> wanted;

               for (const Library& one : known) {
                   std::error_code why;

                   if (stdfs::is_directory(one.root, why) && !stdfs::exists(den_of(one.root) / "library.json", why))
                       wanted.push_back(one);
               }

               resolve(std::move(wanted));
           }}
        .then([codec](std::vector<Library> wanted) {
            talcite::Promise<void> made = done();

            // Korzeń, któremu nie da się założyć `.twa` (płyta, udział tylko do odczytu), nie zatrzymuje
            // reszty ani wołającego — przejście jest tłem odwiedzin, a odwiedziny nie mogą od niego paść.
            for (const Library& one : wanted)
                made = made.then([one, codec] { return talcite::Promise<void>::all_settled(founded(one, codec)); });

            return made;
        });
}

}
