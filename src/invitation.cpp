#include "twa/invitation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"

#include "keeping.hpp"

// **Zaproszenie** (S1b, rdzeń bez sieci). Zakres — pozycje, katalogi albo pliki — kod
// `etykieta-słowo`, ważność i granice: czas, pliki, dane, osoby, prędkość. Etykieta jest jawna
// i wskazuje zaproszenie spośród czynnych; słowo ma 48 bitów i jest sekretem, który sprawdzi
// uzgodnienie klucza (PAKE) — nigdy nie idzie siecią. Trzy alfabety do wyboru: litery i cyfry bez
// znaków mylących się w dyktowaniu (0 i o, 1, l i i), same litery, same cyfry.
//
// **Stan liczy się z faktów**, nie jest zapisany: odwołane, wstrzymane, wygasłe (czas minął),
// wyczerpane (pliki albo dane), wstrzymane po próbach (pięć nieudanych uścisków w dziesięć minut
// zatrzymuje etykietę na dziesięć minut — przy 48 bitach zgadywanie przez sieć i tak nie ma
// szans, a to zamyka temat) albo czynne. Osoba to stały znak komputera biorącego; granica osób
// liczy różne znaki.
//
// **Zapis**: zaproszenia w `invitations.json`, słowa osobno w `secrets.json`, tylko dla
// właściciela, a na Windows dodatkowo zaszyfrowane kluczem konta (`talcite::shielded`). Bez słowa
// zaproszenie nie może już niczego otworzyć — po zgubionym pliku sekretów wraca jako odwołane.
// Obok port nasłuchu demona w `port.json` — ten sam po każdym starcie, póki wolny.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t label_length = 4;

constexpr std::chrono::minutes patience_after_failures{10};

constexpr std::uint32_t failures_allowed = 5;

constexpr std::size_t log_kept = 500;

constexpr std::string_view mixed_symbols = "23456789abcdefghjkmnpqrstuvwxyz";
constexpr std::string_view letter_symbols = "abcdefghjkmnpqrstuvwxyz";
constexpr std::string_view digit_symbols = "0123456789";

std::string_view symbols(Alphabet one) {
    switch (one) {
        case Alphabet::mixed: return mixed_symbols;
        case Alphabet::letters: return letter_symbols;
        case Alphabet::digits: return digit_symbols;
    }

    return mixed_symbols;
}

// Ile znaków słowa daje co najmniej 48 bitów: 31¹⁰, 23¹¹ i 10¹⁵ — każde ponad 2⁴⁸.
std::size_t word_length(Alphabet one) {
    switch (one) {
        case Alphabet::mixed: return 10;
        case Alphabet::letters: return 11;
        case Alphabet::digits: return 15;
    }

    return 10;
}

// Znaki losowe równo z całego alfabetu: bajt spoza ostatniej pełnej wielokrotności odpada,
// inaczej pierwsze znaki alfabetu wypadałyby częściej.
std::string drawn(std::string_view from, std::size_t much) {
    const std::size_t base = from.size();
    const std::size_t limit = 256 - 256 % base;

    std::string made;

    while (made.size() < much) {
        for (const std::byte one : talcite::random(much * 2)) {
            const auto value = std::to_integer<std::size_t>(one);

            if (value >= limit) continue;

            made += from[value % base];

            if (made.size() == much) break;
        }
    }

    return made;
}

constexpr std::array<std::pair<Alphabet, std::string_view>, 3> alphabets{
    {{Alphabet::mixed, "mixed"}, {Alphabet::letters, "letters"}, {Alphabet::digits, "digits"}}};

template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

template <typename Enum, std::size_t Much>
std::string_view named(const std::array<std::pair<Enum, std::string_view>, Much>& table, Enum which) {
    for (const auto& [one, name] : table)
        if (one == which) return name;

    return table.front().second;
}

std::string hex(std::size_t much) {
    static constexpr char digits[] = "0123456789abcdef";

    std::string made;

    for (const std::byte one : talcite::random(much)) {
        made += digits[std::to_integer<unsigned>(one) >> 4];
        made += digits[std::to_integer<unsigned>(one) & 15];
    }

    return made;
}

// --- zapis -----------------------------------------------------------------------------------

Value number(std::uint64_t one) { return Value{static_cast<std::int64_t>(one)}; }

std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

std::optional<std::chrono::sys_seconds> moment(const Value* one) {
    if (one == nullptr || one->integer() == nullptr) return std::nullopt;

    return std::chrono::sys_seconds{std::chrono::seconds{*one->integer()}};
}

Value seconds_of(std::chrono::sys_seconds when) { return Value{static_cast<std::int64_t>(when.time_since_epoch().count())}; }

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

Array scope_of(const std::vector<stdfs::path>& scope) {
    Array made;

    for (const stdfs::path& each : scope) made.push_back(Value{talcite::fs::stored(each)});

    return made;
}

Object limits_of(const Limits& limits) {
    Object made;

    if (limits.until) made.push_back(Member{"until", seconds_of(*limits.until)});
    if (limits.files) made.push_back(Member{"files", number(*limits.files)});
    if (limits.bytes) made.push_back(Member{"bytes", number(*limits.bytes)});
    if (limits.persons) made.push_back(Member{"persons", number(*limits.persons)});
    if (limits.speed) made.push_back(Member{"speed", number(*limits.speed)});

    return made;
}

std::vector<stdfs::path> scope_from(const Value* scope) {
    std::vector<stdfs::path> made;

    if (scope != nullptr && scope->array() != nullptr)
        for (const Value& each : *scope->array())
            if (each.string() != nullptr) made.push_back(talcite::fs::restored(*each.string()));

    return made;
}

std::uint32_t narrowed(std::uint64_t one) { return static_cast<std::uint32_t>(std::min<std::uint64_t>(one, 0xffffffffu)); }

// Granice z zapisu. Bez obiektu granic zostają domyślne (jedna osoba); obiekt bez wpisu osób
// znaczy bez granicy osób.
Limits limits_from(const Value* limits) {
    Limits made;

    if (limits == nullptr || limits->object() == nullptr) return made;

    made.until = moment(talcite::json::member(*limits, "until"));
    made.files = whole(talcite::json::member(*limits, "files"));
    made.bytes = whole(talcite::json::member(*limits, "bytes"));

    const std::optional<std::uint64_t> persons = whole(talcite::json::member(*limits, "persons"));

    made.persons = persons ? std::optional<std::uint32_t>{narrowed(*persons)} : std::nullopt;
    made.speed = whole(talcite::json::member(*limits, "speed"));

    return made;
}

}

// Zwykle udostępnia się film z napisami, plakatami i kartą.
std::string media_of(const std::vector<shelf::Media>& media) {
    std::string made;

    for (const shelf::Media each : media) {
        if (!made.empty()) made += ',';

        made += shelf::media_word(each);
    }

    return made;
}

// Rodzaje po przecinku; nieznany wypada, reszta zostaje.
std::vector<shelf::Media> media_from(std::string_view media) {
    std::vector<shelf::Media> made;

    for (std::size_t at = 0; at < media.size();) {
        const std::size_t end = std::min(media.find(',', at), media.size());

        if (const std::optional<shelf::Media> each = shelf::media_named(media.substr(at, end - at)))
            made.push_back(*each);

        at = end + 1;
    }

    return made;
}

std::vector<shelf::Media> usual_media() {
    return {shelf::Media::video, shelf::Media::subtitle, shelf::Media::image, shelf::Media::nfo};
}

Code coined(Alphabet alphabet, const std::set<std::string>& taken) {
    const std::string_view from = symbols(alphabet);

    Code made;

    do {
        made.label = drawn(from, label_length);
    } while (taken.count(made.label) != 0);

    made.word = drawn(from, word_length(alphabet));

    return made;
}

// Do pokazania i podyktowania: etykieta, a słowo w grupach po pięć.
std::string spelled(const Code& code) {
    std::string made = code.label;

    for (std::size_t at = 0; at < code.word.size(); at += 5) made += "-" + code.word.substr(at, 5);

    return made;
}

// Kod tak, jak go ktoś wpisał: wielkość liter i odstępy nie mają znaczenia, kreski dzielą tylko na
// etykietę i resztę. Długości i znaki muszą pasować do jednego z alfabetów.
std::optional<Code> heard(std::string_view said) {
    std::string clean;

    for (const char one : said) {
        if (one == ' ' || one == '\t') continue;

        clean += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;
    }

    const std::size_t cut = clean.find('-');

    if (cut == std::string::npos) return std::nullopt;

    Code made;

    made.label = clean.substr(0, cut);

    for (const char one : clean.substr(cut + 1))
        if (one != '-') made.word += one;

    for (const auto& [alphabet, name] : alphabets) {
        const std::string_view from = symbols(alphabet);

        const auto fits_in = [&from](const std::string& text) {
            return std::all_of(text.begin(), text.end(), [&from](char one) { return from.find(one) != std::string_view::npos; });
        };

        if (made.label.size() == label_length && made.word.size() == word_length(alphabet) && fits_in(made.label) &&
            fits_in(made.word))
            return made;
    }

    return std::nullopt;
}

Invitation fresh(Proposal proposal, const std::vector<Invitation>& others, std::chrono::sys_seconds now) {
    std::set<std::string> taken;

    for (const Invitation& one : others) taken.insert(one.code.label);

    Invitation made;

    made.id = hex(8);
    made.name = std::move(proposal.name);
    made.scope = std::move(proposal.scope);
    made.media = std::move(proposal.media);
    made.made = now;
    made.limits = proposal.limits;
    made.alphabet = proposal.alphabet;
    made.friendship = proposal.friendship;
    made.code = coined(proposal.alphabet, taken);

    return made;
}

State state(const Invitation& one, std::chrono::sys_seconds now) {
    if (one.revoked) return State::revoked;

    if (one.paused) return State::paused;

    if (one.limits.until && *one.limits.until <= now) return State::expired;

    if ((one.limits.files && one.use.files >= *one.limits.files) || (one.limits.bytes && one.use.bytes >= *one.limits.bytes))
        return State::exhausted;

    if (one.use.failures >= failures_allowed && one.use.failed && now - *one.use.failed < patience_after_failures)
        return State::stalled;

    return State::active;
}

// Czy ten komputer może teraz zacząć brać. Osoba, która już brała, wraca bez liczenia drugi raz.
Verdict admitted(const Invitation& one, std::string_view person, std::chrono::sys_seconds now) {
    switch (state(one, now)) {
        case State::revoked: return Verdict::revoked;
        case State::paused: return Verdict::paused;
        case State::expired: return Verdict::expired;
        case State::exhausted: return Verdict::exhausted;
        case State::stalled: return Verdict::stalled;
        case State::active: break;
    }

    const bool known = std::find(one.use.persons.begin(), one.use.persons.end(), person) != one.use.persons.end();

    if (!known && one.limits.persons && one.use.persons.size() >= *one.limits.persons) return Verdict::crowded;

    return Verdict::granted;
}

// Czy ten plik mieści się w zaproszeniu: rodzaj z listy i to, co jeszcze zostało z granic.
bool fits(const Invitation& one, const stdfs::path& file, std::uint64_t size) {
    if (std::find(one.media.begin(), one.media.end(), shelf::media(file)) == one.media.end()) return false;

    if (one.limits.files && one.use.files + 1 > *one.limits.files) return false;

    if (one.limits.bytes && (size > *one.limits.bytes || one.use.bytes > *one.limits.bytes - size)) return false;

    return true;
}

void charged(Invitation& one, std::string_view person, std::uint64_t files, std::uint64_t bytes) {
    if (std::find(one.use.persons.begin(), one.use.persons.end(), person) == one.use.persons.end())
        one.use.persons.emplace_back(person);

    one.use.files += files;
    one.use.bytes += bytes;
}

// Plik zaczęty przez tę osobę: liczy się raz do granicy plików i zostaje zapisany, żeby osoba mogła
// go dokończyć, także w następnej sesji i także wtedy, gdy zaproszenie jest już wyczerpane.
void started(Invitation& one, std::string_view person, const stdfs::path& file) {
    charged(one, person, 1, 0);

    one.use.begun.push_back(Begun{std::string{person}, talcite::fs::stored(file)});
}

bool resumed(const Invitation& one, std::string_view person, const stdfs::path& file) {
    const std::string what = talcite::fs::stored(file);

    return std::any_of(one.use.begun.begin(), one.use.begun.end(),
                       [&](const Begun& each) { return each.who == person && each.what == what; });
}

// Wpuszczenie z prawem do dokończenia: wyczerpane zaproszenie nie wpuszcza nowych plików, ale osoba,
// która coś zaczęła, może po to wrócić — do lasu (`file` puste: czy w ogóle coś zaczęła) albo do tego
// jednego pliku. Wstrzymanie, odwołanie, wygaśnięcie i próby nie mają wyjątków.
Verdict continued(const Invitation& one, std::string_view person, std::chrono::sys_seconds now, const stdfs::path* file) {
    const Verdict verdict = admitted(one, person, now);

    if (verdict != Verdict::exhausted) return verdict;

    const bool going = file != nullptr ? resumed(one, person, *file)
                                       : std::any_of(one.use.begun.begin(), one.use.begun.end(),
                                                     [&person](const Begun& each) { return each.who == person; });

    return going ? Verdict::granted : verdict;
}

// Nieudany uścisk. Próby liczą się w oknie dziesięciu minut od ostatniej — po spokojnej przerwie
// licznik zaczyna od zera.
void failed(Invitation& one, std::chrono::sys_seconds now) {
    if (one.use.failed && now - *one.use.failed >= patience_after_failures) one.use.failures = 0;

    ++one.use.failures;
    one.use.failed = now;
}

void noted(Invitation& one, std::chrono::sys_seconds when, std::string who, std::string what) {
    one.log.push_back(Note{when, std::move(who), std::move(what)});

    if (one.log.size() > log_kept) one.log.erase(one.log.begin(), one.log.begin() + static_cast<std::ptrdiff_t>(one.log.size() - log_kept));
}

// Zaproszenie do zapisu i do rozmowy z twa — wszystko poza słowem.
Value described(const Invitation& one) {
    Array persons;

    for (const std::string& each : one.use.persons) persons.push_back(Value{each});

    Array log;

    for (const Note& each : one.log) log.push_back(Value{Array{seconds_of(each.when), Value{each.who}, Value{each.what}}});

    Object use{{"files", number(one.use.files)}, {"bytes", number(one.use.bytes)}, {"persons", Value{std::move(persons)}},
               {"failures", number(one.use.failures)}};

    if (one.use.failed) use.push_back(Member{"failed", seconds_of(*one.use.failed)});

    Array begun;

    for (const Begun& each : one.use.begun) begun.push_back(Value{Array{Value{each.who}, Value{each.what}}});

    use.push_back(Member{"begun", Value{std::move(begun)}});

    return Value{Object{{"id", Value{one.id}},
                        {"name", Value{one.name}},
                        {"scope", Value{scope_of(one.scope)}},
                        {"media", Value{media_of(one.media)}},
                        {"made", seconds_of(one.made)},
                        {"limits", Value{limits_of(one.limits)}},
                        {"use", Value{std::move(use)}},
                        {"paused", Value{one.paused}},
                        {"revoked", Value{one.revoked}},
                        {"alphabet", Value{std::string{named(alphabets, one.alphabet)}}},
                        {"label", Value{one.code.label}},
                        {"log", Value{std::move(log)}},
                        {"friendship", Value{one.friendship}}}};
}

// Zaproszenie z zapisu albo z rozmowy, bez słowa. Wpis bez znaku, bez etykiety albo z nieznanym
// alfabetem wypada — z połową danych zaproszenie otworzyłoby coś, czego nikt nie chciał.
std::optional<Invitation> understood(const Value& one) {
    Invitation made;

    made.id = text_of(talcite::json::member(one, "id"));
    made.code.label = text_of(talcite::json::member(one, "label"));

    const std::optional<Alphabet> alphabet = parsed(alphabets, text_of(talcite::json::member(one, "alphabet")));

    if (made.id.empty() || made.code.label.empty() || !alphabet) return std::nullopt;

    made.alphabet = *alphabet;
    made.name = text_of(talcite::json::member(one, "name"));
    made.scope = scope_from(talcite::json::member(one, "scope"));
    made.media = media_from(text_of(talcite::json::member(one, "media")));
    made.made = moment(talcite::json::member(one, "made")).value_or(std::chrono::sys_seconds{});
    made.limits = limits_from(talcite::json::member(one, "limits"));

    if (const Value* use = talcite::json::member(one, "use"); use != nullptr) {
        made.use.files = whole(talcite::json::member(*use, "files")).value_or(0);
        made.use.bytes = whole(talcite::json::member(*use, "bytes")).value_or(0);
        made.use.failures = narrowed(whole(talcite::json::member(*use, "failures")).value_or(0));
        made.use.failed = moment(talcite::json::member(*use, "failed"));

        if (const Value* persons = talcite::json::member(*use, "persons"); persons != nullptr && persons->array() != nullptr)
            for (const Value& each : *persons->array())
                if (each.string() != nullptr) made.use.persons.push_back(*each.string());

        if (const Value* begun = talcite::json::member(*use, "begun"); begun != nullptr && begun->array() != nullptr)
            for (const Value& each : *begun->array()) {
                const Array* pair = each.array();

                if (pair == nullptr || pair->size() != 2) continue;

                Begun one_begun{text_of(&pair->front()), text_of(&pair->back())};

                if (!one_begun.who.empty() && !one_begun.what.empty()) made.use.begun.push_back(std::move(one_begun));
            }
    }

    const Value* paused = talcite::json::member(one, "paused");
    const Value* revoked = talcite::json::member(one, "revoked");

    const Value* friendship = talcite::json::member(one, "friendship");

    made.paused = paused != nullptr && paused->boolean() != nullptr && *paused->boolean();
    made.revoked = revoked != nullptr && revoked->boolean() != nullptr && *revoked->boolean();
    made.friendship = friendship != nullptr && friendship->boolean() != nullptr && *friendship->boolean();

    if (const Value* log = talcite::json::member(one, "log"); log != nullptr && log->array() != nullptr)
        for (const Value& each : *log->array()) {
            if (each.array() == nullptr || each.array()->size() != 3) continue;

            const std::optional<std::chrono::sys_seconds> when = moment(&(*each.array())[0]);

            if (!when) continue;

            made.log.push_back(Note{*when, text_of(&(*each.array())[1]), text_of(&(*each.array())[2])});
        }

    return made;
}

// Prośba o zaproszenie — to, o co prosi twa, zanim demon nada znak i kod.
Value described(const Proposal& one) {
    return Value{Object{{"name", Value{one.name}},
                        {"scope", Value{scope_of(one.scope)}},
                        {"media", Value{media_of(one.media)}},
                        {"limits", Value{limits_of(one.limits)}},
                        {"alphabet", Value{std::string{named(alphabets, one.alphabet)}}},
                        {"friendship", Value{one.friendship}}}};
}

// Prośba z rozmowy. Bez zakresu (chyba że do znajomych) albo z nieznanym alfabetem to nie prośba; bez wpisu rodzajów —
// zwykłe rodzaje, bez wpisu alfabetu — litery i cyfry.
std::optional<Proposal> proposed(const Value& one) {
    Proposal made;

    if (const Value* alphabet = talcite::json::member(one, "alphabet"); alphabet != nullptr) {
        const std::optional<Alphabet> known = parsed(alphabets, text_of(alphabet));

        if (!known) return std::nullopt;

        made.alphabet = *known;
    }

    const Value* friendship = talcite::json::member(one, "friendship");

    made.name = text_of(talcite::json::member(one, "name"));
    made.scope = scope_from(talcite::json::member(one, "scope"));
    made.friendship = friendship != nullptr && friendship->boolean() != nullptr && *friendship->boolean();

    // Bez zakresu tylko zaproszenie do znajomych — samo w sobie nic nie udostępnia.
    if (made.scope.empty() && !made.friendship) return std::nullopt;

    const Value* media = talcite::json::member(one, "media");

    made.media = media != nullptr ? media_from(text_of(media)) : usual_media();
    made.limits = limits_from(talcite::json::member(one, "limits"));

    return made;
}

std::string_view named(State one) {
    switch (one) {
        case State::active: return "active";
        case State::paused: return "paused";
        case State::revoked: return "revoked";
        case State::expired: return "expired";
        case State::exhausted: return "exhausted";
        case State::stalled: return "stalled";
    }

    return "active";
}

// Zaproszenia z dysku. Brak plików to brak zaproszeń; zepsuty plik zaproszeń — też, bo nie wiadomo,
// czego by dotyczyły. Zaproszenie bez słowa (plik sekretów zgubiony albo nie do odczytania na tym
// koncie) wraca odwołane.
talcite::Promise<std::vector<Invitation>> recalled(stdfs::path folder, codecs::Json json) {
    const auto secrets = std::make_shared<talcite::Bytes>();

    return read_or_empty(folder / "secrets.json")
        .then([folder, secrets](talcite::Bytes got) {
            *secrets = std::move(got);

            return read_or_empty(folder / "invitations.json");
        })
        .then([json, secrets](const talcite::Bytes& got) {
            std::vector<Invitation> made;

            if (got.empty()) return made;

            Value all;

            try {
                all = json.decoded(got);
            } catch (const std::exception&) {
                return made;
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* list = talcite::json::member(all, "invitations");

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
                list->array() == nullptr)
                return made;

            const std::map<std::string, std::string> words = unhidden(json, *secrets);

            for (const Value& each : *list->array()) {
                std::optional<Invitation> one = understood(each);

                if (!one) continue;

                if (const auto word = words.find(one->id); word != words.end()) one->code.word = word->second;

                if (one->code.word.empty()) one->revoked = true;

                made.push_back(std::move(*one));
            }

            return made;
        });
}

// Zaproszenia na dysk: najpierw sekrety (tylko dla właściciela), potem reszta. Odmowa kodera albo
// szyfrowania to odmowa obietnicy.
talcite::Promise<void> kept(stdfs::path folder, codecs::Json json, std::vector<Invitation> these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> words;

        for (const Invitation& one : these) {
            list.push_back(described(one));
            words.emplace(one.id, one.code.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}}, {"invitations", Value{std::move(list)}}}});
        secret = hidden(json, version, words);
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "invitations.json", open, std::nullopt); });
}

talcite::Promise<std::optional<std::uint16_t>> recalled_port(stdfs::path folder, codecs::Json json) {
    return read_or_empty(folder / "port.json").then([json](const talcite::Bytes& got) -> std::optional<std::uint16_t> {
        if (got.empty()) return std::nullopt;

        Value all;

        try {
            all = json.decoded(got);
        } catch (const std::exception&) {
            return std::nullopt;
        }

        const Value* number = talcite::json::member(all, "version");
        const Value* port = talcite::json::member(all, "port");

        if (number == nullptr || number->integer() == nullptr || *number->integer() != version || port == nullptr ||
            port->integer() == nullptr || *port->integer() <= 0 || *port->integer() > 65535)
            return std::nullopt;

        return static_cast<std::uint16_t>(*port->integer());
    });
}

talcite::Promise<void> kept_port(stdfs::path folder, codecs::Json json, std::uint16_t port) {
    talcite::Bytes made;

    try {
        made = encoded(json, Value{Object{{"version", Value{version}}, {"port", Value{static_cast<std::int64_t>(port)}}}});
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return talcite::fs::make_folder(folder).then(
        [folder, made = std::move(made)] { return rewritten(folder / "port.json", made, std::nullopt); });
}

}
