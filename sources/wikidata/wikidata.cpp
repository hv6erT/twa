#include "wikidata/wikidata.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/json.hpp"

// **Źródło Wikidata** (L4) — przejściówka filmów i seriali poza rdzeniem twa, na szwie `Fetcher`.
// Klucza nie ma i nie potrzebuje, a dane leżą na CC0, więc to jedyne źródło filmowe dostępne bez
// niczego — i most między bazami: jeden wpis niesie numery IMDb, TMDB i TVmaze, po których kandydaci
// z różnych źródeł zlewają się w jednego. Daje tytuł w języku z ustawień (etykieta), oryginalny
// (P1476), lata, czas, a w szczegółach reżyserię, scenariusz, gatunki i kraje. Plakatów i odcinków
// nie daje. Od L12c dopełnia też karty, które niosą jej numer (`knows`, `added`): filmy i seriale
// tym samym, co szczegóły, albumy — gatunkami i wytwórnią. Albumów nie szuka.
//
// Szukanie to najwyżej trzy zapytania do API akcji: `wbsearchentities` w języku z ustawień (bez
// trafień — drugi raz po angielsku), potem jedno `wbgetentities` dla wszystkich trafień, z którego
// zostają tylko filmy albo seriale według P31. Szczegóły — dwa: wpis i etykiety tego, na co wskazuje.
//
// Wikimedia wymaga User-Agenta z kontaktem; dokłada go `Fetcher`, który składa program. Zapytania idą
// przez kolejkę z `kit`: najwyżej `together` naraz, 429 wstrzymuje, 5xx ponawia.
namespace twa::sources::wikidata {

namespace {

namespace json = talcite::json;

using kit::encoded;
using kit::text_of;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::SourceTrouble;
using shelf::Tongue;

constexpr std::string_view host = "www.wikidata.org";

constexpr std::size_t searched_most = 20;

// Klasy P31, które znaczą film albo serial. Wikidata zna ich więcej (podklasy), ale filmy i seriale
// w zdecydowanej większości mają którąś z tych wprost — a pytanie o podklasy wymagałoby SPARQL-a.
constexpr std::array<std::string_view, 7> films{"Q11424",   "Q506240", "Q202866", "Q93204",
                                                "Q24862",   "Q226730", "Q24869"};
constexpr std::array<std::string_view, 6> serials{"Q5398426", "Q581714", "Q526877", "Q1259759", "Q63952888", "Q117467246"};

constexpr std::string_view minute = "http://www.wikidata.org/entity/Q7727";
constexpr std::string_view hour = "http://www.wikidata.org/entity/Q25235";

using kit::broken;

// Język w zapisie Wikidata: „pl-PL" → „pl", a „pt-BR" → „pt-br", bo tę odmianę Wikidata ma osobno.
std::string spoken(const std::string& tongue) {
    std::string made;

    for (const char one : tongue) made += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;

    if (made == "pt-br") return made;

    return made.substr(0, made.find('-'));
}

// Języki etykiet: z ustawień, zapasowy i angielski — bez powtórek, w tej kolejności.
std::vector<std::string> languages(const Tongue& tongue) {
    std::vector<std::string> made;

    for (const std::string& one : {spoken(tongue.language), spoken(tongue.fallback), std::string{"en"}})
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(one);

    return made;
}

std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) {
        if (!made.empty()) made += '|';

        made += one;
    }

    return made;
}

// Wartości twierdzeń jednej własności: tylko z wartością (nie „nieznana" ani „brak") i bez rangi
// odrzuconej. Ranga preferowana idzie przed zwykłymi, jak w samej Wikidata.
std::vector<const json::Value*> claimed(const json::Value& entity, std::string_view property) {
    std::vector<const json::Value*> preferred;
    std::vector<const json::Value*> normal;

    const json::Value* claims = json::member(entity, "claims");
    const json::Value* listed = claims != nullptr ? json::member(*claims, property) : nullptr;

    if (listed == nullptr || listed->array() == nullptr) return {};

    for (const json::Value& one : *listed->array()) {
        const std::string* rank = text_of(one, "rank");

        if (rank != nullptr && *rank == "deprecated") continue;

        const json::Value* snak = json::member(one, "mainsnak");
        const json::Value* data = snak != nullptr ? json::member(*snak, "datavalue") : nullptr;
        const json::Value* value = data != nullptr ? json::member(*data, "value") : nullptr;

        if (value == nullptr) continue;

        (rank != nullptr && *rank == "preferred" ? preferred : normal).push_back(value);
    }

    preferred.insert(preferred.end(), normal.begin(), normal.end());

    return preferred;
}

std::vector<std::string> items(const json::Value& entity, std::string_view property) {
    std::vector<std::string> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::string* id = text_of(*one, "id"); id != nullptr && std::find(made.begin(), made.end(), *id) == made.end())
            made.push_back(*id);

    return made;
}

std::optional<std::string> string_of(const json::Value& entity, std::string_view property) {
    for (const json::Value* one : claimed(entity, property))
        if (const std::string* text = one->string(); text != nullptr && !text->empty()) return *text;

    return std::nullopt;
}

// Rok z wartości czasu Wikidata: „+1995-12-15T00:00:00Z". Rok sprzed naszej ery albo krzywy zapis — nic.
std::optional<int> year_of(const json::Value& one) {
    const std::string* time = text_of(one, "time");

    if (time == nullptr || time->size() < 5 || (*time)[0] != '+') return std::nullopt;

    int made = 0;

    const char* from = time->data() + 1;
    const char* end = time->data() + time->size();
    const auto [stop, why] = std::from_chars(from, end, made);

    if (why != std::errc{} || stop == from || stop == end || *stop != '-' || made < 1) return std::nullopt;

    return made;
}

// Najwcześniejszy rok własności — premiery bywa kilka (festiwal, kraje), liczy się pierwsza.
std::optional<int> earliest(const json::Value& entity, std::string_view property) {
    std::optional<int> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::optional<int> year = year_of(*one); year && (!made || *year < *made)) made = year;

    return made;
}

std::optional<int> latest(const json::Value& entity, std::string_view property) {
    std::optional<int> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::optional<int> year = year_of(*one); year && (!made || *year > *made)) made = year;

    return made;
}

// Etykieta w pierwszym z języków, który ją ma; bez żadnego — pusto.
std::string labeled(const json::Value& entity, const std::vector<std::string>& wanted) {
    const json::Value* labels = json::member(entity, "labels");

    if (labels == nullptr) return {};

    for (const std::string& one : wanted) {
        const json::Value* label = json::member(*labels, one);

        if (const std::string* value = label != nullptr ? text_of(*label, "value") : nullptr) return *value;
    }

    return {};
}

std::optional<Kind> kind_of(const json::Value& entity) {
    const std::vector<std::string> classes = items(entity, "P31");

    const auto among = [&classes](const auto& known) {
        return std::any_of(classes.begin(), classes.end(), [&known](const std::string& one) {
            return std::find(known.begin(), known.end(), one) != known.end();
        });
    };

    if (among(films)) return Kind::movie;
    if (among(serials)) return Kind::series;

    return std::nullopt;
}

// Karta z wpisu. Tytuł oryginalny to P1476; bez niego — etykieta angielska, gdy język z ustawień jest
// inny (pliki zwykle noszą tytuł angielski albo oryginalny). Film bierze rok najwcześniejszej premiery
// (P577); serial — lata emisji (P580–P582), a bez początku też premierę.
std::optional<Card> carded(const json::Value& entity, const std::string& id, const std::vector<std::string>& wanted) {
    const std::optional<Kind> kind = kind_of(entity);

    if (!kind) return std::nullopt;

    Card made;

    made.identity.kind = *kind;
    made.identity.title = labeled(entity, wanted);

    std::string original;

    for (const json::Value* one : claimed(entity, "P1476"))
        if (const std::string* text = text_of(*one, "text")) {
            original = *text;

            break;
        }

    if (original.empty() && wanted.front() != "en") original = labeled(entity, {"en"});

    if (made.identity.title.empty()) made.identity.title = original;

    if (made.identity.title.empty()) return std::nullopt;

    if (!original.empty()) made.description.set(shelf::Trait::original, original);

    if (*kind == Kind::movie) {
        made.identity.years.from = earliest(entity, "P577");
    } else {
        made.identity.years.from = earliest(entity, "P580");

        if (!made.identity.years.from) made.identity.years.from = earliest(entity, "P577");

        const std::optional<int> ended = latest(entity, "P582");

        if (ended && made.identity.years.from && *ended >= *made.identity.years.from) made.identity.years.to = ended;
    }

    for (const json::Value* one : claimed(entity, "P2047")) {
        const std::string* amount = text_of(*one, "amount");
        const std::string* unit = text_of(*one, "unit");

        if (amount == nullptr || unit == nullptr) continue;

        const std::string_view digits = amount->starts_with('+') ? std::string_view{*amount}.substr(1) : std::string_view{*amount};

        long long much = 0;

        if (std::from_chars(digits.data(), digits.data() + digits.size(), much).ec != std::errc{} || much <= 0) continue;

        if (*unit == minute) made.description.set(shelf::Trait::runtime, std::chrono::minutes{much});
        else if (*unit == hour) made.description.set(shelf::Trait::runtime, std::chrono::minutes{much * 60});
        else continue;

        break;
    }

    std::map<std::string, std::string> ids{{"wikidata", id}};

    if (const std::optional<std::string> imdb = string_of(entity, "P345"); imdb && imdb->starts_with("tt")) ids["imdb"] = *imdb;

    if (const std::optional<std::string> tmdb = string_of(entity, *kind == Kind::movie ? "P4947" : "P4983")) ids["tmdb"] = *tmdb;

    if (*kind == Kind::series)
        if (const std::optional<std::string> tvmaze = string_of(entity, "P8600")) ids["tvmaze"] = *tvmaze;

    made.description.set(shelf::Trait::ids, std::move(ids));

    return made;
}


std::string search_target(const std::string& title, const std::string& language) {
    return "/w/api.php?action=wbsearchentities&format=json&type=item&limit=" + std::to_string(searched_most) +
           "&language=" + encoded(language) + "&uselang=" + encoded(language) + "&search=" + encoded(title);
}

std::string entities_target(const std::vector<std::string>& ids, std::string_view props, const std::vector<std::string>& wanted) {
    return "/w/api.php?action=wbgetentities&format=json&props=" + encoded(props) + "&languages=" + encoded(joined(wanted)) +
           "&ids=" + encoded(joined(ids));
}

// Numery wpisów z odpowiedzi szukania, bez powtórek.
std::vector<std::string> found_ids(const json::Value& got) {
    const json::Value* search = json::member(got, "search");

    if (search == nullptr || search->array() == nullptr) throw broken("Wikidata answered a search without results.");

    std::vector<std::string> made;

    for (const json::Value& one : *search->array())
        if (const std::string* id = text_of(one, "id"); id != nullptr && std::find(made.begin(), made.end(), *id) == made.end())
            made.push_back(*id);

    return made;
}

const json::Value& entities_of(const json::Value& got) {
    const json::Value* entities = json::member(got, "entities");

    if (entities == nullptr || entities->object() == nullptr) throw broken("Wikidata answered without entities.");

    return *entities;
}

// Własności, których etykiety idą do cech: dla filmu i serialu, i dla albumu.
using Pointed = std::pair<std::string_view, shelf::Trait>;

const std::vector<Pointed> filmed{{"P57", shelf::Trait::director},
                                  {"P58", shelf::Trait::writer},
                                  {"P136", shelf::Trait::genre},
                                  {"P495", shelf::Trait::country}};

const std::vector<Pointed> played{{"P136", shelf::Trait::genre}, {"P264", shelf::Trait::label}};

class Wikidata : public shelf::Source, public std::enable_shared_from_this<Wikidata> {
public:
    Wikidata(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    [[nodiscard]] std::string_view name() const override { return "Wikidata"; }

    [[nodiscard]] std::string_view id() const override { return "wikidata"; }

    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "wikidata");

        return id == nullptr ? std::string{} : "https://www.wikidata.org/wiki/" + *id;
    }

    // Albumy Wikidata zna, ale ich nie szuka — dopełnia je po numerze, który przychodzi z MusicBrainz.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series || kind == Kind::album; }

    [[nodiscard]] bool knows(const Card& one) const override {
        return kit::known_as(one, "wikidata") != nullptr && suits(one.identity.kind);
    }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue tongue) override {
        if ((wanted.kind != Kind::movie && wanted.kind != Kind::series) || wanted.title.empty())
            return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};

        const std::vector<std::string> spoken_in = languages(tongue);
        const std::string first = spoken_in.front();
        const auto self = shared_from_this();

        return asked(search_target(wanted.title, first))
            .then([self, wanted, first](const json::Value& got) -> talcite::Promise<std::vector<std::string>> {
                std::vector<std::string> ids = found_ids(got);

                if (!ids.empty() || first == "en")
                    return talcite::Promise<std::vector<std::string>>{[ids](auto resolve, auto) { resolve(ids); }};

                return self->asked(search_target(wanted.title, "en")).then([](const json::Value& again) {
                    return found_ids(again);
                });
            })
            .then([self, wanted, spoken_in, source = std::string{id()}](
                      const std::vector<std::string>& ids) -> talcite::Promise<std::vector<Candidate>> {
                if (ids.empty())
                    return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};

                return self->asked(entities_target(ids, "labels|claims", spoken_in))
                    .then([ids, wanted, spoken_in, source](const json::Value& got) {
                        const json::Value& entities = entities_of(got);

                        std::vector<Candidate> made;

                        for (const std::string& one : ids) {
                            const json::Value* entity = json::member(entities, one);

                            if (entity == nullptr) continue;

                            std::optional<Card> card = carded(*entity, one, spoken_in);

                            if (!card || card->identity.kind != wanted.kind) continue;

                            made.push_back(Candidate{std::move(*card), source, one, {}, {}});
                        }

                        return made;
                    });
            });
    }

    // **Szczegóły**: wpis na nowo i etykiety tego, na co wskazuje — reżyseria (P57), scenariusz (P58),
    // gatunki (P136), kraje (P495) — w języku z ustawień, zapasowo po angielsku.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue tongue) override {
        const std::vector<std::string> spoken_in = languages(tongue);
        const auto self = shared_from_this();
        const std::string id = one.id;

        return asked(entities_target({id}, "labels|claims", spoken_in))
            .then([self, id, spoken_in](const json::Value& got) -> talcite::Promise<Card> {
                const json::Value* entity = json::member(entities_of(got), id);

                if (entity == nullptr) throw broken("Wikidata did not answer about " + id + ".");

                std::optional<Card> card = carded(*entity, id, spoken_in);

                if (!card) throw broken("Wikidata says " + id + " is neither a film nor a series.");

                return self->labelled(*entity, filmed, spoken_in).then([card = std::move(*card)](shelf::Description told) mutable {
                    card.description += told;

                    return card;
                });
            });
    }

    // **Dopełnianie po numerze** — film i serial tym samym, co szczegóły; album gatunkami (P136)
    // i wytwórnią (P264).
    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue tongue) override {
        const std::string* id = kit::known_as(known, "wikidata");

        if (id == nullptr)
            return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};

        const std::vector<std::string> spoken_in = languages(tongue);
        const auto self = shared_from_this();
        const std::vector<Pointed> pointed = known.identity.kind == Kind::album ? played : filmed;

        return asked(entities_target({*id}, "labels|claims", spoken_in))
            .then([self, id = *id, spoken_in, pointed](const json::Value& got) {
                const json::Value* entity = json::member(entities_of(got), id);

                if (entity == nullptr) throw broken("Wikidata did not answer about " + id + ".");

                return self->labelled(*entity, pointed, spoken_in);
            });
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(broken("Wikidata has no posters."))); }};
    }

private:
    // Etykiety tego, na co wpis wskazuje własnościami `pointed`, jednym zapytaniem, w języku z ustawień
    // albo zapasowym. Cecha bez żadnej etykiety nie staje w opisie.
    [[nodiscard]] talcite::Promise<shelf::Description> labelled(const json::Value& entity, const std::vector<Pointed>& pointed,
                                                              const std::vector<std::string>& spoken_in) {
        std::vector<std::pair<shelf::Trait, std::vector<std::string>>> wanted;
        std::vector<std::string> all;

        for (const auto& [property, trait] : pointed) {
            std::vector<std::string> these = items(entity, property);

            for (const std::string& each : these)
                if (std::find(all.begin(), all.end(), each) == all.end() && all.size() < 50) all.push_back(each);

            wanted.emplace_back(trait, std::move(these));
        }

        if (all.empty()) return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};

        return asked(entities_target(all, "labels", spoken_in)).then([wanted, spoken_in](const json::Value& named) {
            const json::Value& entities = entities_of(named);

            shelf::Description made;

            for (const auto& [trait, these] : wanted) {
                std::vector<std::string> labels;

                for (const std::string& each : these)
                    if (const json::Value* entity = json::member(entities, each))
                        if (std::string label = labeled(*entity, spoken_in); !label.empty()) labels.push_back(std::move(label));

                if (!labels.empty()) made.set(trait, std::move(labels));
            }

            return made;
        });
    }

    // Odpowiedź z JSON-em; błąd API (`error`) to zepsuta rozmowa ze zdaniem Wikidata.
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string target) {
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(host, std::move(target))).then([self](const talcite::net::Response& got) {
            if (got.status != 200) throw broken("Wikidata answered " + std::to_string(got.status) + ".");

            json::Value made;

            try {
                made = self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                throw broken("Wikidata answered with something that is not JSON.");
            }

            if (const json::Value* error = json::member(made, "error")) {
                const std::string* info = text_of(*error, "info");

                throw broken("Wikidata refused: " + (info != nullptr ? *info : std::string{"no reason given"}) + ".");
            }

            return made;
        });
    }

    codecs::Json codec_;
    kit::Queue queue_;
};

}

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Wikidata>(std::move(fetcher), std::move(codec), setting);
}

}
