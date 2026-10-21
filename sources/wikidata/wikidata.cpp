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

// The Wikidata source: an adapter for films and series that lives outside the twa core, behind the
// `Fetcher` seam. It has no key and needs none, and the data is CC0, so it is the only film source
// available with nothing set up. It is also a bridge between databases: one entry carries the IMDb,
// TMDB and TVmaze ids, by which candidates from different sources merge into one. It gives the
// title in the language from settings (the label), the original title (P1476), years and runtime,
// and in the details direction, writing, genres and countries. It gives no posters and no episodes.
// It also completes cards that carry its id (`knows`, `added`): films and series with the same data
// as the details, albums with genres and the record label. It does not search for albums.
//
// A search takes at most three requests to the action API: wbsearchentities in the language from
// settings (and, with no hits, again in English), then one wbgetentities for all the hits, from
// which only films or series by P31 remain. Details take two: the entry, and the labels of what it
// points to.
//
// Wikimedia requires a User-Agent with contact details; the `Fetcher` that the program assembles
// adds it. Requests go through the queue from `kit`: at most `together` at once, 429 pauses, 5xx
// retries.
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

// P31 classes that mean a film or a series. Wikidata knows more of them (subclasses), but the vast
// majority of films and series carry one of these directly, and asking about subclasses would need
// SPARQL.
constexpr std::array<std::string_view, 7> films{"Q11424",   "Q506240", "Q202866", "Q93204",
                                                "Q24862",   "Q226730", "Q24869"};
constexpr std::array<std::string_view, 6> serials{"Q5398426", "Q581714", "Q526877", "Q1259759", "Q63952888", "Q117467246"};

constexpr std::string_view minute = "http://www.wikidata.org/entity/Q7727";
constexpr std::string_view hour = "http://www.wikidata.org/entity/Q25235";

using kit::broken;

// A language as Wikidata writes it: "pl-PL" becomes "pl", but "pt-BR" becomes "pt-br", because
// Wikidata keeps that variant separately.
std::string spoken(const std::string& tongue) {
    std::string made;

    for (const char one : tongue) made += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;

    if (made == "pt-br") return made;

    return made.substr(0, made.find('-'));
}

// The label languages: the one from settings, the fallback and English, without repeats, in that
// order.
std::vector<std::string> languages(const Tongue& tongue) {
    std::vector<std::string> made;

    for (const std::string& one : {spoken(tongue.language), spoken(tongue.fallback), std::string{"en"}})
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(one);

    return made;
}

// The ids joined with '|', as the action API takes lists.
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) {
        if (!made.empty()) made += '|';

        made += one;
    }

    return made;
}

// The values of one property's statements: only those with a value (not "unknown" or "no value")
// and without deprecated rank. Preferred rank goes before normal, as in Wikidata itself.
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

// The item ids a property points to, without repeats, preferred first.
std::vector<std::string> items(const json::Value& entity, std::string_view property) {
    std::vector<std::string> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::string* id = text_of(*one, "id"); id != nullptr && std::find(made.begin(), made.end(), *id) == made.end())
            made.push_back(*id);

    return made;
}

// The first non-empty string value of a property, if there is one.
std::optional<std::string> string_of(const json::Value& entity, std::string_view property) {
    for (const json::Value* one : claimed(entity, property))
        if (const std::string* text = one->string(); text != nullptr && !text->empty()) return *text;

    return std::nullopt;
}

// The year of a Wikidata time value such as "+1995-12-15T00:00:00Z". A year before the common era
// or a malformed value gives nothing.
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

// The earliest year of a property. There may be several premieres (festivals, countries); the first
// one counts.
std::optional<int> earliest(const json::Value& entity, std::string_view property) {
    std::optional<int> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::optional<int> year = year_of(*one); year && (!made || *year < *made)) made = year;

    return made;
}

// The latest year of a property, such as the end of a series' run.
std::optional<int> latest(const json::Value& entity, std::string_view property) {
    std::optional<int> made;

    for (const json::Value* one : claimed(entity, property))
        if (const std::optional<int> year = year_of(*one); year && (!made || *year > *made)) made = year;

    return made;
}

// The label in the first of the languages that has one; empty when none does.
std::string labeled(const json::Value& entity, const std::vector<std::string>& wanted) {
    const json::Value* labels = json::member(entity, "labels");

    if (labels == nullptr) return {};

    for (const std::string& one : wanted) {
        const json::Value* label = json::member(*labels, one);

        if (const std::string* value = label != nullptr ? text_of(*label, "value") : nullptr) return *value;
    }

    return {};
}

// Whether the entry is a film or a series by its P31 classes; anything else gives nothing.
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

// A card from an entry. The original title is P1476; without it, the English label when the
// language from settings is another (files usually carry the English or the original title). A film
// takes the year of its earliest premiere (P577); a series takes its years on air (P580 to P582),
// and without a start, the premiere as well.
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


// The action API path of a search for the title in the given language.
std::string search_target(const std::string& title, const std::string& language) {
    return "/w/api.php?action=wbsearchentities&format=json&type=item&limit=" + std::to_string(searched_most) +
           "&language=" + encoded(language) + "&uselang=" + encoded(language) + "&search=" + encoded(title);
}

// The action API path that fetches the given properties of entries, with labels in the given
// languages.
std::string entities_target(const std::vector<std::string>& ids, std::string_view props, const std::vector<std::string>& wanted) {
    return "/w/api.php?action=wbgetentities&format=json&props=" + encoded(props) + "&languages=" + encoded(joined(wanted)) +
           "&ids=" + encoded(joined(ids));
}

// The entry ids from a search answer, without repeats.
std::vector<std::string> found_ids(const json::Value& got) {
    const json::Value* search = json::member(got, "search");

    if (search == nullptr || search->array() == nullptr) throw broken("Wikidata answered a search without results.");

    std::vector<std::string> made;

    for (const json::Value& one : *search->array())
        if (const std::string* id = text_of(one, "id"); id != nullptr && std::find(made.begin(), made.end(), *id) == made.end())
            made.push_back(*id);

    return made;
}

// The entities object of an answer; without one the answer counts as broken.
const json::Value& entities_of(const json::Value& got) {
    const json::Value* entities = json::member(got, "entities");

    if (entities == nullptr || entities->object() == nullptr) throw broken("Wikidata answered without entities.");

    return *entities;
}

// Properties whose labels go into traits: one list for films and series, one for albums.
using Pointed = std::pair<std::string_view, shelf::Trait>;

const std::vector<Pointed> filmed{{"P57", shelf::Trait::director},
                                  {"P58", shelf::Trait::writer},
                                  {"P136", shelf::Trait::genre},
                                  {"P495", shelf::Trait::country}};

const std::vector<Pointed> played{{"P136", shelf::Trait::genre}, {"P264", shelf::Trait::label}};

class Wikidata : public shelf::Source, public std::enable_shared_from_this<Wikidata> {
public:
    // Builds the source over the shared fetcher, pacing requests as the setting says.
    Wikidata(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "Wikidata"; }

    // The source's fixed id, as settings and stored cards name it.
    [[nodiscard]] std::string_view id() const override { return "wikidata"; }

    // The entry's Wikidata page, or an empty string when the card carries no Wikidata id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "wikidata");

        return id == nullptr ? std::string{} : "https://www.wikidata.org/wiki/" + *id;
    }

    // The entry a Wikidata address points at: wikidata.org/wiki/Q190050, as `address` writes it, or
    // /entity/Q190050. The address does not say the kind, so it is the one the person looks for,
    // when Wikidata serves it.
    [[nodiscard]] std::optional<talcite::Promise<std::vector<Candidate>>> linked(std::string_view given, Kind wanted) override {
        const std::optional<std::vector<std::string>> path = shelf::pathed(given, "wikidata.org");

        if (!path || path->size() < 2 || ((*path)[0] != "wiki" && (*path)[0] != "entity") || !suits(wanted)) return std::nullopt;

        const std::string& entry = (*path)[1];

        const bool shaped = entry.size() >= 2 && entry[0] == 'Q' &&
                            std::all_of(entry.begin() + 1, entry.end(), [](char one) { return one >= '0' && one <= '9'; });

        if (!shaped) return std::nullopt;

        Candidate made;
        made.card.identity.kind = wanted;
        made.source = std::string{id()};
        made.id = entry;

        return talcite::ready(std::vector<Candidate>{std::move(made)});
    }

    // Wikidata knows albums but does not search for them; it completes them by the id that comes
    // from MusicBrainz.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series || kind == Kind::album; }

    // Whether the card carries a Wikidata id and is of a kind this source serves.
    [[nodiscard]] bool knows(const Card& one) const override {
        return kit::known_as(one, "wikidata") != nullptr && suits(one.identity.kind);
    }

    // Searches for films and series by title: in the language from settings, again in English when
    // that finds nothing, then fetches the hits and keeps those of the wanted kind.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue tongue) override {
        if ((wanted.kind != Kind::movie && wanted.kind != Kind::series) || wanted.title.empty())
            return talcite::ready(std::vector<Candidate>{});

        const std::vector<std::string> spoken_in = languages(tongue);
        const std::string first = spoken_in.front();
        const auto self = shared_from_this();

        return asked(search_target(wanted.title, first))
            .then([self, wanted, first](const json::Value& got) -> talcite::Promise<std::vector<std::string>> {
                std::vector<std::string> ids = found_ids(got);

                if (!ids.empty() || first == "en")
                    return talcite::ready(std::vector<std::string>(ids));

                return self->asked(search_target(wanted.title, "en")).then([](const json::Value& again) {
                    return found_ids(again);
                });
            })
            .then([self, wanted, spoken_in, source = std::string{id()}](
                      const std::vector<std::string>& ids) -> talcite::Promise<std::vector<Candidate>> {
                if (ids.empty())
                    return talcite::ready(std::vector<Candidate>{});

                return self->asked(entities_target(ids, "labels|claims", spoken_in))
                    .then([ids, wanted, spoken_in, source](const json::Value& got) {
                        const json::Value& entities = entities_of(got);

                        std::vector<Candidate> made;

                        for (const std::string& one : ids) {
                            const json::Value* entity = json::member(entities, one);

                            if (entity == nullptr) continue;

                            std::optional<Card> card = carded(*entity, one, spoken_in);

                            if (!card || card->identity.kind != wanted.kind) continue;

                            made.push_back(Candidate{.card = std::move(*card), .source = source, .id = one});
                        }

                        return made;
                    });
            });
    }

    // Details: the entry once more and the labels of what it points to (direction P57, writing P58,
    // genres P136, countries P495), in the language from settings, falling back to English.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        const std::vector<std::string> spoken_in = languages(tongue);
        const auto self = shared_from_this();
        const std::string id = one.id;

        return asked(entities_target({id}, "labels|claims", spoken_in))
            .then([self, id, spoken_in, one = std::move(one)](const json::Value& got) mutable -> talcite::Promise<Candidate> {
                const json::Value* entity = json::member(entities_of(got), id);

                if (entity == nullptr) throw broken("Wikidata did not answer about " + id + ".");

                std::optional<Card> card = carded(*entity, id, spoken_in);

                if (!card) throw broken("Wikidata says " + id + " is neither a film nor a series.");

                return self->labelled(*entity, filmed, spoken_in).then([card = std::move(*card), one = std::move(one)](shelf::Description told) mutable {
                    card.description += told;
                    one.card = std::move(card);

                    return one;
                });
            });
    }

    // Completion by id: films and series get the same as the details, albums get genres (P136) and
    // the record label (P264).
    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue tongue) override {
        const std::string* id = kit::known_as(known, "wikidata");

        if (id == nullptr)
            return talcite::ready(shelf::Description{});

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

    // Wikidata has no posters, so asking for one always rejects.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(broken("Wikidata has no posters.")));
    }

private:
    // The labels of what the entry points to through the `pointed` properties, in one request, in
    // the language from settings or the fallback. A trait with no label at all does not appear in
    // the description.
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

        if (all.empty()) return talcite::ready(shelf::Description{});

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

    // A JSON answer; an API error (the error member) is a broken exchange carrying Wikidata's own
    // reason.
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string target) {
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(host, std::move(target))).then([self](const talcite::net::Response& got) {
            if (got.status != 200) throw kit::answered("Wikidata", got.status);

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

// Creates the Wikidata source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Wikidata>(std::move(fetcher), std::move(codec), setting);
}

}
