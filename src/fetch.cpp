#include "twa/fetch.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <utility>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/random.hpp"
#include "twa/box.hpp"

#include "keeping.hpp"

// **Pobranie z zaproszenia** (S1b, strona biorącego, rdzeń bez sieci). Zlecenie pamięta kod
// (etykietę i słowo), adresy podane przez człowieka (puste — szukaj majakiem w tej sieci),
// bibliotekę, do której ma trafić, i las z udostępniającego, plik po pliku z tym, ile bajtów już
// sprawdzono — od tego miejsca idzie wznowienie, także po ponownym uruchomieniu komputera.
//
// **Gdzie leży, zanim trafi do biblioteki**: `.twa/fetched/<znak>` w bibliotece, pod ścieżkami
// z lasu (sprawdzonymi twardo, `checked`). Nie `.twa/incoming`: tam sprząta się resztki starsze niż
// doba, a pobieranie potrafi trwać dłużej. Do biblioteki rzecz kładzie dopiero wrzucenie (L8) —
// swoim układem, swoim NFO — gdy człowiek je zatwierdzi.
//
// **Stan z faktów**, jak w zaproszeniu: odwołane przez człowieka, gotowe, odmowa na stałe (zły kod,
// zaproszenie odwołane, wygasłe, wyczerpane, nieznane), wstrzymane, czekające. Odmowa na chwilę
// (wstrzymane u udostępniającego, za dużo prób, za dużo osób, zerwana sieć) zostaje jako kłopot
// i nie zmienia stanu — demon spróbuje znowu.
//
// **Ze skrzynki znajomego** (S2d, `pulled`): to samo pobieranie, tylko zamiast kodu klucz przyjaźni
// (`kin`), zamiast lasu zaproszenia — las skrzynki (`box`), a z niego tylko wybrane pliki (`only`).
// Słowa nie ma, więc i nic do zapomnienia.
//
// **Słowo** jest tylko tak długo, jak trzeba: gotowe zlecenie je zeruje, a zapis trzyma słowa osobno,
// jak zaproszenia (tylko dla właściciela, na Windows zaszyfrowane kluczem konta).
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t most_reaches = 16;

constexpr std::size_t longest_host = 253;

constexpr std::size_t person_length = 16;

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

// Nazwa komputera, jak w DNS: litery, cyfry, kropki i kreski, bez kreski na brzegu części.
bool named_host(std::string_view host) {
    if (host.empty() || host.size() > longest_host) return false;

    std::size_t at = 0;

    while (at <= host.size()) {
        const std::size_t end = std::min(host.find('.', at), host.size());
        const std::string_view part = host.substr(at, end - at);

        if (part.empty() || part.size() > 63 || part.front() == '-' || part.back() == '-') return false;

        for (const char one : part)
            if (!(std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '-')) return false;

        at = end + 1;
    }

    return true;
}

// Jeden adres z portem: `[IPv6]:port`, `IPv4:port` albo `nazwa:port`. Wynik w jednej postaci —
// adres liczbowy tak, jak go wypisze `Address::spelled`, nazwa małymi literami.
std::optional<std::string> reach_of(std::string_view one) {
    std::string_view host;
    std::string_view port;

    if (one.starts_with('[')) {
        const std::size_t close = one.find(']');

        if (close == std::string_view::npos || close + 1 >= one.size() || one[close + 1] != ':') return std::nullopt;

        host = one.substr(0, close + 1);
        port = one.substr(close + 2);
    } else {
        const std::size_t colon = one.rfind(':');

        if (colon == std::string_view::npos || one.find(':') != colon) return std::nullopt;

        host = one.substr(0, colon);
        port = one.substr(colon + 1);
    }

    if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return std::nullopt;

    const int number = std::stoi(std::string{port});

    if (number < 1 || number > 65535) return std::nullopt;

    try {
        const talcite::net::Address numeric{host, static_cast<std::uint16_t>(number)};

        return numeric.spelled();
    } catch (const std::exception&) {
    }

    if (!named_host(host)) return std::nullopt;

    std::string lowered{host};

    for (char& each : lowered) each = static_cast<char>(std::tolower(static_cast<unsigned char>(each)));

    return lowered + ":" + std::string{port};
}

Value only_of(const std::vector<stdfs::path>& only) {
    Array made;

    for (const stdfs::path& each : only) made.push_back(Value{talcite::fs::stored(each)});

    return Value{std::move(made)};
}

Value described_files(const std::vector<Wanted>& files) {
    std::vector<Shared> forest;
    Array verified;

    for (const Wanted& one : files) {
        forest.push_back(one.shared);
        verified.push_back(Value{static_cast<std::int64_t>(one.verified)});
    }

    return Value{Object{{"forest", described(forest)}, {"verified", Value{std::move(verified)}}}};
}

std::optional<std::vector<Wanted>> files_of(const Value* one) {
    if (one == nullptr) return std::nullopt;

    const Value* forest = talcite::json::member(*one, "forest");
    const Value* verified = talcite::json::member(*one, "verified");

    if (forest == nullptr || verified == nullptr || verified->array() == nullptr) return std::nullopt;

    std::vector<Shared> listed;

    try {
        listed = checked(*forest, false);
    } catch (const std::exception&) {
        return std::nullopt;
    }

    if (listed.size() != verified->array()->size()) return std::nullopt;

    std::vector<Wanted> made;

    for (std::size_t at = 0; at < listed.size(); ++at) {
        const std::optional<std::uint64_t> done = whole(&(*verified->array())[at]);

        if (!done || *done > listed[at].size) return std::nullopt;

        made.push_back(Wanted{listed[at], *done});
    }

    return made;
}

void wiped(std::string& word) {
    word.assign(word.size(), '\0');
    word.clear();
}

}

std::optional<std::vector<std::string>> reaches_of(std::string_view said) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < said.size()) {
        const std::size_t end = std::min(said.find_first_of(", ;\t\r\n", at), said.size());
        const std::string_view one = said.substr(at, end - at);

        at = end + 1;

        if (one.empty()) continue;

        const std::optional<std::string> reach = reach_of(one);

        if (!reach) return std::nullopt;

        if (std::find(made.begin(), made.end(), *reach) == made.end()) made.push_back(*reach);

        if (made.size() > most_reaches) return std::nullopt;
    }

    return made;
}

Fetch ordered(Code code, std::vector<std::string> reaches, stdfs::path library, std::chrono::sys_seconds now) {
    Fetch made;

    made.id = hex_of(talcite::random(8));
    made.code = std::move(code);
    made.reaches = std::move(reaches);
    made.library = std::move(library);
    made.made = now;

    return made;
}

Fetch pulled(std::string kin, std::string box, std::vector<std::string> reaches, stdfs::path here, std::vector<stdfs::path> only,
             std::chrono::sys_seconds now) {
    Fetch made;

    made.id = hex_of(talcite::random(8));
    made.kin = std::move(kin);
    made.box = std::move(box);
    made.reaches = std::move(reaches);
    made.library = std::move(here);
    made.only = std::move(only);
    made.made = now;

    return made;
}

Stage stage(const Fetch& one) {
    if (one.cancelled) return Stage::cancelled;

    if (one.done) return Stage::done;

    if (!one.refusal.empty()) return Stage::failed;

    if (one.paused) return Stage::paused;

    return Stage::waiting;
}

std::string_view named(Stage one) {
    switch (one) {
        case Stage::waiting: return "waiting";
        case Stage::paused: return "paused";
        case Stage::done: return "done";
        case Stage::failed: return "failed";
        case Stage::cancelled: return "cancelled";
    }

    return "waiting";
}

// Odmowy, po których nie ma po co próbować znowu.
bool lasting(std::string_view refusal) {
    static const std::set<std::string_view> these{"unknown", "revoked", "expired", "exhausted", "denied", "version", "bad", "no-friendship"};

    return these.contains(refusal);
}

std::uint64_t fetched_bytes(const Fetch& one) {
    std::uint64_t made = 0;

    for (const Wanted& each : one.files) made += each.verified;

    return made;
}

std::uint64_t wanted_bytes(const Fetch& one) {
    std::uint64_t made = 0;

    for (const Wanted& each : one.files) made += each.shared.size;

    return made;
}

// Ze skrzynki znajomego do poczekalni skrzynki (`staging_of`): stamtąd bierze ją wrzutka skrzynki.
stdfs::path fetching_in(const Fetch& one) {
    if (!one.box.empty()) return staging_in(one.library, one.box);

    return one.library / ".twa" / "fetched" / talcite::fs::from_string(one.id);
}

// Las na nowo (wznowienie, zmiana u źródła): plik ten sam co do numeru, ścieżki, rozmiaru, czasu
// i rodzaju zachowuje to, co już sprawdzone; każdy inny zaczyna od zera.
void relisted(Fetch& one, const std::vector<Shared>& forest) {
    std::vector<Wanted> made;

    for (const Shared& each : forest) {
        if (!one.only.empty() && std::find(one.only.begin(), one.only.end(), each.shown) == one.only.end()) continue;

        const auto before = std::find_if(one.files.begin(), one.files.end(),
                                         [&each](const Wanted& known) { return known.shared == each; });

        made.push_back(Wanted{each, before != one.files.end() ? before->verified : 0});
    }

    one.files = std::move(made);
    one.listed = true;
}

void finished(Fetch& one) {
    one.done = true;
    one.trouble.clear();

    wiped(one.code.word);
}

Value described(const Fetch& one) {
    Array reaches;

    for (const std::string& each : one.reaches) reaches.push_back(Value{each});

    return Value{Object{{"id", Value{one.id}},
                        {"label", Value{one.code.label}},
                        {"reaches", Value{std::move(reaches)}},
                        {"library", Value{talcite::fs::stored(one.library)}},
                        {"made", Value{static_cast<std::int64_t>(one.made.time_since_epoch().count())}},
                        {"files", described_files(one.files)},
                        {"listed", Value{one.listed}},
                        {"paused", Value{one.paused}},
                        {"cancelled", Value{one.cancelled}},
                        {"done", Value{one.done}},
                        {"refusal", Value{one.refusal}},
                        {"trouble", Value{one.trouble}},
                        {"friend", Value{one.kin}},
                        {"box", Value{one.box}},
                        {"only", only_of(one.only)}}};
}

// Zlecenie z zapisu, bez słowa. Bez znaku, etykiety albo biblioteki, z krzywym lasem albo
// adresami — wypada w całości.
std::optional<Fetch> fetch_of(const Value& one) {
    Fetch made;

    made.id = text_of(talcite::json::member(one, "id"));
    made.code.label = text_of(talcite::json::member(one, "label"));

    const std::string library = text_of(talcite::json::member(one, "library"));
    const Value* reaches = talcite::json::member(one, "reaches");
    const std::optional<std::uint64_t> when = whole(talcite::json::member(one, "made"));
    const std::optional<std::vector<Wanted>> files = files_of(talcite::json::member(one, "files"));

    made.kin = text_of(talcite::json::member(one, "friend"));
    made.box = text_of(talcite::json::member(one, "box"));

    // Zlecenie z kodu ma etykietę; ze skrzynki — znajomego i skrzynkę.
    const bool coded = made.kin.empty() && made.box.empty();

    if (made.id.empty() || (coded ? made.code.label.empty() : made.kin.empty() || made.box.empty()) || library.empty() ||
        reaches == nullptr || reaches->array() == nullptr || !when || !files)
        return std::nullopt;

    if (const Value* only = talcite::json::member(one, "only"); only != nullptr && only->array() != nullptr)
        for (const Value& each : *only->array())
            if (each.string() != nullptr) made.only.push_back(talcite::fs::restored(*each.string()));

    for (const Value& each : *reaches->array()) {
        const std::optional<std::string> reach = reach_of(text_of(&each));

        if (!reach) return std::nullopt;

        made.reaches.push_back(*reach);
    }

    made.library = talcite::fs::from_string(library);
    made.made = std::chrono::sys_seconds{std::chrono::seconds{static_cast<std::int64_t>(*when)}};
    made.files = *files;
    made.listed = flag_of(talcite::json::member(one, "listed"));
    made.paused = flag_of(talcite::json::member(one, "paused"));
    made.cancelled = flag_of(talcite::json::member(one, "cancelled"));
    made.done = flag_of(talcite::json::member(one, "done"));
    made.refusal = text_of(talcite::json::member(one, "refusal"));
    made.trouble = text_of(talcite::json::member(one, "trouble"));

    return made;
}

// Zlecenia z dysku. Znak tego komputera — dla udostępniających to „osoba" — powstaje przy pierwszym
// odczycie i zostaje na zawsze. Zlecenie bez słowa, które nie jest gotowe ani odwołane, nie ma jak
// dokończyć — wraca jako odmowa `forgotten`.
talcite::Promise<Fetches> recalled_fetches(stdfs::path folder, codecs::Json json) {
    const auto secrets = std::make_shared<talcite::Bytes>();

    return read_or_empty(folder / "fetch-secrets.json")
        .then([folder, secrets](talcite::Bytes got) {
            *secrets = std::move(got);

            return read_or_empty(folder / "fetches.json");
        })
        .then([json, secrets](const talcite::Bytes& got) {
            Fetches made;

            Value all;

            try {
                if (!got.empty()) all = json.decoded(got);
            } catch (const std::exception&) {
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* list = talcite::json::member(all, "fetches");

            made.person = text_of(talcite::json::member(all, "person"));

            const bool fitting = made.person.size() == person_length &&
                                 std::all_of(made.person.begin(), made.person.end(), [](char one) {
                                     return (one >= '0' && one <= '9') || (one >= 'a' && one <= 'f');
                                 });

            if (!fitting) made.person = hex_of(talcite::random(person_length / 2));

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
                list->array() == nullptr)
                return made;

            const std::map<std::string, std::string> words = unhidden(json, *secrets);

            for (const Value& each : *list->array()) {
                std::optional<Fetch> one = fetch_of(each);

                if (!one) continue;

                if (const auto word = words.find(one->id); word != words.end()) one->code.word = word->second;

                if (one->kin.empty() && one->code.word.empty() && !one->done && !one->cancelled && one->refusal.empty())
                    one->refusal = "forgotten";

                made.all.push_back(std::move(*one));
            }

            return made;
        });
}

talcite::Promise<void> kept_fetches(stdfs::path folder, codecs::Json json, Fetches these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> words;

        for (const Fetch& one : these.all) {
            list.push_back(described(one));

            if (!one.code.word.empty()) words.emplace(one.id, one.code.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}},
                                          {"person", Value{these.person}},
                                          {"fetches", Value{std::move(list)}}}});
        secret = hidden(json, version, words);
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "fetch-secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "fetches.json", open, std::nullopt); });
}

}
