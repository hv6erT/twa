#include "tmdb/tmdb.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/json.hpp"

// The TMDB source: an adapter outside the core of twa, on the seams `Fetcher` (downloading) and
// `Vault` (the key). It handles films and series: `seek` searches by title and year, and when the
// year gives nothing, by title alone; `detail` takes the card of a film or series with cast and crew.
// The language comes from `Tongue`, and a plot or tagline missing in it is filled in from the
// fallback language with one more request.
//
// The key is recognized by its shape: a token (JWT, with two dots) goes in a `Bearer` header, a short
// v3 key as the `api_key` parameter. The user does not need to know which one they have.
//
// Requests go through a queue: at most `together` at once. A 429 response holds all of them back for
// the time from Retry-After, or without it for a time growing from `pause`; a 5xx is retried the same
// way, up to `attempts` times. A 401 means a wrong key and is not retried.
namespace twa::sources::tmdb {

namespace {

namespace json = talcite::json;

using shelf::Candidate;
using shelf::Card;
using shelf::SourceTrouble;
using shelf::Tongue;

using kit::dated;
using kit::encoded;
using kit::number_of;
using kit::text_of;

constexpr std::string_view host = "api.themoviedb.org";
constexpr std::string_view images = "https://image.tmdb.org/t/p/original";
constexpr std::string_view image_host = "image.tmdb.org";
constexpr std::string_view poster_path = "/t/p/w780/";

// The cast can be long; the card keeps those that the screen and the NFO actually show.
constexpr std::size_t cast_most = 20;

// How many of the collections a search finds have their films asked for: a folder's title names
// one series of films, and the next is only a near miss.
constexpr std::size_t collected_most = 2;

using kit::broken;

// An access token (JWT) has three parts separated by dots; a v3 key is 32 hex characters.
bool tokened(std::string_view key) { return std::count(key.begin(), key.end(), '.') == 2; }

// The names from an array of objects (`genres`, `production_countries`, `production_companies`).
std::vector<std::string> names(const json::Value& one, std::string_view name) {
    std::vector<std::string> made;

    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->array() == nullptr) return made;

    for (const json::Value& each : *found->array())
        if (const std::string* said = text_of(each, "name")) made.push_back(*said);

    return made;
}

// The full address of a TMDB image path, or empty when there is none.
std::string pictured(const std::string* path) { return path == nullptr ? std::string{} : std::string{images} + *path; }

// The file name from an image address TMDB gave: `https://image.tmdb.org/t/p/<size>/<file>`, the file
// made of letters, digits, dots, underscores and hyphens. Any other shape gives nothing.
std::optional<std::string> filed(std::string_view address) {
    constexpr std::string_view prefix = "https://image.tmdb.org/t/p/";

    if (!address.starts_with(prefix)) return std::nullopt;

    address.remove_prefix(prefix.size());

    const std::size_t cut = address.find('/');

    if (cut == std::string_view::npos || cut == 0) return std::nullopt;

    const std::string_view size = address.substr(0, cut);
    const std::string_view file = address.substr(cut + 1);

    const auto plain = [](char one) {
        return (one >= 'a' && one <= 'z') || (one >= 'A' && one <= 'Z') || (one >= '0' && one <= '9');
    };

    if (!std::all_of(size.begin(), size.end(), plain)) return std::nullopt;

    if (file.empty() || file.front() == '.' ||
        !std::all_of(file.begin(), file.end(), [&plain](char one) { return plain(one) || one == '.' || one == '_' || one == '-'; }))
        return std::nullopt;

    return std::string{file};
}

// Crew and cast: directing and writing from `crew`, actors from the `cast` array (for an episode,
// `guest_stars`), in TMDB's order, at most `cast_most`. A film and a series have them under
// `credits`, an episode directly in itself.
void credited(Card& made, const json::Value& credits, std::string_view acting) {
    std::vector<std::string> directors;
    std::vector<std::string> writers;

    if (const json::Value* crew = json::member(credits, "crew"); crew != nullptr && crew->array() != nullptr)
        for (const json::Value& one : *crew->array()) {
            const std::string* name = text_of(one, "name");

            if (name == nullptr) continue;

            const std::string* job = text_of(one, "job");
            const std::string* department = text_of(one, "department");

            std::vector<std::string>& into = job != nullptr && *job == "Director" ? directors : writers;

            const bool wanted = (job != nullptr && *job == "Director") || (department != nullptr && *department == "Writing");

            if (wanted && std::find(into.begin(), into.end(), *name) == into.end()) into.push_back(*name);
        }

    if (!directors.empty()) made.description.set(shelf::Trait::director, std::move(directors));
    if (!writers.empty()) made.description.set(shelf::Trait::writer, std::move(writers));

    std::vector<std::pair<std::int64_t, shelf::Actor>> ordered;

    if (const json::Value* cast = json::member(credits, acting); cast != nullptr && cast->array() != nullptr)
        for (const json::Value& one : *cast->array()) {
            const std::string* name = text_of(one, "name");

            if (name == nullptr) continue;

            const std::string* role = text_of(one, "character");

            ordered.emplace_back(number_of(one, "order").value_or(static_cast<std::int64_t>(ordered.size())),
                                 shelf::Actor{*name, role != nullptr ? *role : std::string{}, pictured(text_of(one, "profile_path"))});
        }

    std::stable_sort(ordered.begin(), ordered.end(), [](const auto& one, const auto& two) { return one.first < two.first; });

    std::vector<shelf::Actor> actors;

    for (auto& one : ordered) {
        if (actors.size() == cast_most) break;

        actors.push_back(std::move(one.second));
    }

    if (!actors.empty()) made.description.set(shelf::Trait::cast, std::move(actors));
}

// A card from a film object, from a search result or from the details. What the object lacks, the
// card lacks: the details add the tagline, runtime, genres, countries, studios, IMDb, the crew and
// the collection a film of a series of films belongs to (`belongs_to_collection`), which the NFO
// writes as its set, so that media servers gather the films by it themselves.
Card carded(const json::Value& movie) {
    Card made;

    made.identity.kind = shelf::Kind::movie;

    const std::string* title = text_of(movie, "title");
    const std::string* original = text_of(movie, "original_title");

    made.identity.title = title != nullptr ? *title : original != nullptr ? *original : std::string{};

    const std::optional<std::chrono::year_month_day> premiered = dated(text_of(movie, "release_date"));

    if (premiered) {
        made.identity.years.from = static_cast<int>(premiered->year());
        made.description.set(shelf::Trait::premiered, *premiered);
    }

    if (original != nullptr) made.description.set(shelf::Trait::original, *original);
    if (const std::string* one = text_of(movie, "overview")) made.description.set(shelf::Trait::plot, *one);
    if (const std::string* one = text_of(movie, "tagline")) made.description.set(shelf::Trait::tagline, *one);
    if (const std::string* one = text_of(movie, "original_language")) made.description.set(shelf::Trait::language, *one);

    if (const std::optional<std::int64_t> minutes = number_of(movie, "runtime"); minutes && *minutes > 0)
        made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});

    if (std::vector<std::string> one = names(movie, "genres"); !one.empty())
        made.description.set(shelf::Trait::genre, std::move(one));
    if (std::vector<std::string> one = names(movie, "production_countries"); !one.empty())
        made.description.set(shelf::Trait::country, std::move(one));
    if (std::vector<std::string> one = names(movie, "production_companies"); !one.empty())
        made.description.set(shelf::Trait::studio, std::move(one));

    if (const json::Value* set = json::member(movie, "belongs_to_collection"))
        if (const std::string* name = text_of(*set, "name"); name != nullptr && !name->empty())
            made.description.set(shelf::Trait::collection, *name);

    std::map<std::string, std::string> ids;

    if (const std::optional<std::int64_t> id = number_of(movie, "id")) ids["tmdb"] = std::to_string(*id);
    if (const std::string* imdb = text_of(movie, "imdb_id")) ids["imdb"] = *imdb;

    made.description.set(shelf::Trait::ids, std::move(ids));

    if (const json::Value* credits = json::member(movie, "credits")) credited(made, *credits, "cast");

    return made;
}

// The years of a series: from the first air date, with a closed range only when TMDB says the series
// has ended; a running one, and one about which nothing is known, has only the starting year.
shelf::Years spanned(const json::Value& show) {
    shelf::Years made;

    const std::optional<std::chrono::year_month_day> first = dated(text_of(show, "first_air_date"));

    if (!first) return made;

    made.from = static_cast<int>(first->year());

    const std::string* status = text_of(show, "status");

    if (status == nullptr || (*status != "Ended" && *status != "Canceled")) return made;

    if (const std::optional<std::chrono::year_month_day> last = dated(text_of(show, "last_air_date"));
        last && static_cast<int>(last->year()) >= *made.from)
        made.to = static_cast<int>(last->year());

    return made;
}

// A series card from a search result or from the details. The details add the status and the range
// of years, the episode runtime, genres, countries, networks (as studios), IMDb and TVDB from
// `external_ids`, and the cast.
Card showed(const json::Value& show) {
    Card made;

    made.identity.kind = shelf::Kind::series;

    const std::string* title = text_of(show, "name");
    const std::string* original = text_of(show, "original_name");

    made.identity.title = title != nullptr ? *title : original != nullptr ? *original : std::string{};
    made.identity.years = spanned(show);

    if (const std::optional<std::chrono::year_month_day> first = dated(text_of(show, "first_air_date")))
        made.description.set(shelf::Trait::premiered, *first);

    if (original != nullptr) made.description.set(shelf::Trait::original, *original);
    if (const std::string* one = text_of(show, "overview")) made.description.set(shelf::Trait::plot, *one);
    if (const std::string* one = text_of(show, "tagline")) made.description.set(shelf::Trait::tagline, *one);
    if (const std::string* one = text_of(show, "original_language")) made.description.set(shelf::Trait::language, *one);
    if (const std::string* one = text_of(show, "status")) made.description.set(shelf::Trait::status, *one);

    // Episode runtime: TMDB no longer fills `episode_run_time` (it arrives empty, checked against the
    // live API), so the fallback is the runtime of the last aired episode, and for a series not yet
    // aired, of the next one.
    if (const json::Value* times = json::member(show, "episode_run_time"); times != nullptr && times->array() != nullptr)
        for (const json::Value& one : *times->array())
            if (one.integer() != nullptr && *one.integer() > 0) {
                made.description.set(shelf::Trait::runtime, std::chrono::minutes{*one.integer()});

                break;
            }

    for (const std::string_view aired : {std::string_view{"last_episode_to_air"}, std::string_view{"next_episode_to_air"}}) {
        if (made.description.get<std::chrono::minutes>(shelf::Trait::runtime) != nullptr) break;

        if (const json::Value* episode = json::member(show, aired))
            if (const std::optional<std::int64_t> minutes = number_of(*episode, "runtime"); minutes && *minutes > 0)
                made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});
    }

    if (std::vector<std::string> one = names(show, "genres"); !one.empty())
        made.description.set(shelf::Trait::genre, std::move(one));
    if (std::vector<std::string> one = names(show, "production_countries"); !one.empty())
        made.description.set(shelf::Trait::country, std::move(one));
    if (std::vector<std::string> one = names(show, "networks"); !one.empty())
        made.description.set(shelf::Trait::studio, std::move(one));

    std::map<std::string, std::string> ids;

    if (const std::optional<std::int64_t> id = number_of(show, "id")) ids["tmdb"] = std::to_string(*id);

    if (const json::Value* external = json::member(show, "external_ids")) {
        if (const std::string* imdb = text_of(*external, "imdb_id")) ids["imdb"] = *imdb;
        if (const std::optional<std::int64_t> tvdb = number_of(*external, "tvdb_id")) ids["tvdb"] = std::to_string(*tvdb);
    }

    made.description.set(shelf::Trait::ids, std::move(ids));

    if (const json::Value* credits = json::member(show, "credits")) credited(made, *credits, "cast");

    return made;
}

// An episode card from a season's list, under the season under the candidate's series: number,
// title, plot, air date, runtime, directing and writing, guest stars as the cast, and the episode's
// TMDB id.
std::optional<Card> episoded(const json::Value& one, const shelf::Identity& season) {
    const std::optional<std::int64_t> number = number_of(one, "episode_number");

    if (!number || *number < 1) return std::nullopt;

    Card made;

    made.identity.kind = shelf::Kind::episode;
    made.identity.number = static_cast<int>(*number);
    made.identity.parent = std::make_shared<const shelf::Identity>(season);

    if (const std::string* name = text_of(one, "name")) made.identity.title = *name;
    if (const std::string* plot = text_of(one, "overview")) made.description.set(shelf::Trait::plot, *plot);

    if (const std::optional<std::chrono::year_month_day> aired = dated(text_of(one, "air_date")))
        made.description.set(shelf::Trait::aired, *aired);

    if (const std::optional<std::int64_t> minutes = number_of(one, "runtime"); minutes && *minutes > 0)
        made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});

    if (const std::optional<std::int64_t> id = number_of(one, "id"))
        made.description.set(shelf::Trait::ids, std::map<std::string, std::string>{{"tmdb", std::to_string(*id)}});

    credited(made, one, "guest_stars");

    return made;
}

// The episodes from a season response, keyed by number, because each language adds something else.
std::map<int, Card> seasoned(const json::Value& got, const shelf::Identity& season) {
    std::map<int, Card> made;

    const json::Value* episodes = json::member(got, "episodes");

    if (episodes == nullptr || episodes->array() == nullptr) throw broken("TMDB answered a season without episodes.");

    for (const json::Value& one : *episodes->array())
        if (std::optional<Card> card = episoded(one, season)) made.emplace(*card->identity.number, std::move(*card));

    return made;
}

// Whether a language from `Tongue` (`pl-PL`) is the same language as a TMDB code (`pl`).
bool spoken(std::string_view tongue, std::string_view language) { return tongue.substr(0, tongue.find('-')) == language; }

// A promise that is already fulfilled.
talcite::Promise<void> done() {
    return talcite::ready();
}

// Fills in missing episode plots from a response in another language.
void filled(std::map<int, Card>& cards, const std::map<int, Card>& other) {
    for (auto& [number, card] : cards) {
        if (card.description.has(shelf::Trait::plot)) continue;

        if (const auto there = other.find(number); there != other.end())
            if (const std::string* plot = there->second.description.get<std::string>(shelf::Trait::plot))
                card.description.set(shelf::Trait::plot, *plot);
    }
}

using Parameters = std::vector<std::pair<std::string, std::string>>;

// Whether the text is an IMDb id: "tt" and seven to nine digits. Only such an id goes into the
// request's path.
bool imdb_shaped(const std::string& one) {
    if (one.size() < 9 || one.size() > 11 || !one.starts_with("tt")) return false;

    return std::all_of(one.begin() + 2, one.end(), [](char sign) { return sign >= '0' && sign <= '9'; });
}

// A collection from its object: its name and its parts as candidates of the source's films, in the
// order of their release, a film without a date last. Nothing for a collection without a name or
// without films.
std::optional<shelf::Collection> filmed_in(const json::Value& got, const std::string& source, const std::string& id) {
    shelf::Collection made{source, id, {}, {}};

    if (const std::string* name = text_of(got, "name")) made.name = *name;

    if (const json::Value* parts = json::member(got, "parts"); parts != nullptr && parts->array() != nullptr)
        for (const json::Value& part : *parts->array())
            if (const std::optional<std::int64_t> film = number_of(part, "id"))
                made.films.push_back(Candidate{.card = carded(part), .source = source, .id = std::to_string(*film),
                                               .poster = pictured(text_of(part, "poster_path"))});

    std::stable_sort(made.films.begin(), made.films.end(), [](const Candidate& left, const Candidate& right) {
        const std::optional<int> early = left.card.identity.years.from;
        const std::optional<int> late = right.card.identity.years.from;

        return early && (!late || *early < *late);
    });

    if (made.name.empty() || made.films.empty()) return std::nullopt;

    return made;
}

class Tmdb : public shelf::Source, public std::enable_shared_from_this<Tmdb> {
public:
    // The source with its own request queue, paced by the setting.
    Tmdb(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<shelf::Vault> vault, codecs::Json codec, Setting setting)
        : vault_(std::move(vault)), codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The id under which the source's key and card ids are kept.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // The page of the card on themoviedb.org, or empty when the card has no TMDB id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "tmdb");

        if (id == nullptr) return {};

        return std::string{"https://www.themoviedb.org/"} + (one.identity.kind == shelf::Kind::movie ? "movie/" : "tv/") + *id;
    }

    // The film or series a TMDB address points at, as `address` writes it and as the site shows it:
    // themoviedb.org/movie/949-heat for a film, /tv/1396-breaking-bad for a series. The address
    // says the kind itself.
    [[nodiscard]] std::optional<talcite::Promise<std::vector<Candidate>>> linked(std::string_view given, shelf::Kind) override {
        const std::optional<std::vector<std::string>> path = shelf::pathed(given, "themoviedb.org");

        if (!path || path->size() < 2 || ((*path)[0] != "movie" && (*path)[0] != "tv")) return std::nullopt;

        const std::optional<std::string> number = kit::numeral((*path)[1]);

        if (!number) return std::nullopt;

        Candidate made;
        made.card.identity.kind = (*path)[0] == "tv" ? shelf::Kind::series : shelf::Kind::movie;
        made.source = std::string{id()};
        made.id = *number;

        return talcite::ready(std::vector<Candidate>{std::move(made)});
    }

    // TMDB is asked about films and series.
    [[nodiscard]] bool suits(shelf::Kind kind) const override {
        return kind == shelf::Kind::movie || kind == shelf::Kind::series;
    }

    // Candidates for the identity: searched with the year first and, when that finds nothing, by
    // title alone.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue tongue) override {
        const auto self = shared_from_this();

        return searched(wanted, tongue, true).then([self, wanted, tongue](std::vector<Candidate> found) {
            if (!found.empty() || !wanted.years.from) return talcite::ready(std::vector<Candidate>(std::move(found)));

            return self->searched(wanted, tongue, false);
        });
    }

    // Candidates by the IMDb id the item carries, through TMDB's find: the film or the series itself,
    // with the IMDb id kept in the candidate, so that it scores as the item. Without an IMDb id, or
    // with one of a wrong shape, nothing is asked.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids,
                                                                      Tongue tongue) override {
        const auto imdb = ids.find("imdb");

        if (imdb == ids.end() || !imdb_shaped(imdb->second))
            return talcite::ready(std::vector<Candidate>{});

        return asked("/find/" + imdb->second, {{"external_source", "imdb_id"}, {"language", tongue.language}})
            .then([source = std::string{id()}, wanted = imdb->second](const json::Value& got) {
                std::vector<Candidate> made;

                for (const auto& [field, show] : {std::pair{"movie_results", false}, std::pair{"tv_results", true}}) {
                    const json::Value* results = json::member(got, field);

                    if (results == nullptr || results->array() == nullptr) continue;

                    for (const json::Value& one : *results->array()) {
                        const std::optional<std::int64_t> number = number_of(one, "id");

                        if (!number) continue;

                        Candidate found{.card = show ? showed(one) : carded(one), .source = source, .id = std::to_string(*number),
                                        .poster = pictured(text_of(one, "poster_path"))};

                        std::map<std::string, std::string> known;

                        if (const auto* had = found.card.description.get<std::map<std::string, std::string>>(shelf::Trait::ids))
                            known = *had;

                        known["imdb"] = wanted;

                        found.card.description.set(shelf::Trait::ids, std::move(known));

                        made.push_back(std::move(found));
                    }
                }

                return made;
            });
    }

    // The details of a film or a series; the candidate says which. A series also takes the IMDb and
    // TVDB ids, which its own object lacks. The poster's address comes with the details, as TMDB
    // has it now, so a candidate remembered or approved long ago learns of a new poster.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        const auto self = shared_from_this();
        const bool show = one.card.identity.kind == shelf::Kind::series;
        const std::string path = (show ? "/tv/" : "/movie/") + one.id;

        return asked(path, {{"language", tongue.language}, {"append_to_response", show ? "credits,external_ids" : "credits"}})
            .then([self, path, tongue, show, one = std::move(one)](const json::Value& got) mutable -> talcite::Promise<Candidate> {
                one.card = show ? showed(got) : carded(got);

                if (const std::string* poster = text_of(got, "poster_path")) {
                    one.poster = pictured(poster);
                    one.pictured.clear();
                }

                if (one.card.description.has(shelf::Trait::plot) || tongue.fallback.empty() || tongue.fallback == tongue.language)
                    return talcite::ready(Candidate(std::move(one)));

                // Only the plot and the tagline come from the fallback; a film and a series have them
                // under the same fields.
                return self->asked(path, {{"language", tongue.fallback}}).then([made = std::move(one)](const json::Value& other) mutable {
                    for (const auto& [trait, field] : {std::pair{shelf::Trait::plot, "overview"}, std::pair{shelf::Trait::tagline, "tagline"}})
                        if (!made.card.description.has(trait))
                            if (const std::string* said = text_of(other, field)) made.card.description.set(trait, *said);

                    return made;
                });
            });
    }

    // The episodes of the candidate series' season. Title and plot in the language from `Tongue`; the
    // title in the series' original language (`original`, from which the name on disk is made) with a
    // second request when that is another language; a missing plot from the fallback language with a
    // third, unless that is the original language, which has already arrived. The card from the
    // details knows the original language, and so does a candidate from a search, but a candidate
    // from the cache does not: then the original title is the title in the language. The season's
    // own object also gives the address of its poster.
    [[nodiscard]] talcite::Promise<shelf::Episodes> episodes(Candidate show, int season, Tongue tongue) override {
        const auto self = shared_from_this();
        const std::string path = "/tv/" + show.id + "/season/" + std::to_string(season);

        shelf::Identity numbered;

        numbered.kind = shelf::Kind::season;
        numbered.number = season;
        numbered.parent = std::make_shared<const shelf::Identity>(show.card.identity);

        const std::string* known = show.card.description.get<std::string>(shelf::Trait::language);
        const std::string language = known != nullptr ? *known : std::string{};

        struct Gathered {
            std::map<int, Card> cards;
            std::map<int, Card> original;
            std::string poster;
        };

        const auto gathered = std::make_shared<Gathered>();

        return asked(path, {{"language", tongue.language}})
            .then([self, path, numbered, language, tongue, gathered](const json::Value& got) -> talcite::Promise<void> {
                gathered->cards = seasoned(got, numbered);
                gathered->poster = pictured(text_of(got, "poster_path"));

                if (language.empty() || spoken(tongue.language, language)) return done();

                return self->asked(path, {{"language", language}}).then([gathered, numbered](const json::Value& other) {
                    gathered->original = seasoned(other, numbered);
                });
            })
            .then([self, path, numbered, language, tongue, gathered]() -> talcite::Promise<void> {
                const bool bare = std::any_of(gathered->cards.begin(), gathered->cards.end(), [](const auto& one) {
                    return !one.second.description.has(shelf::Trait::plot);
                });

                if (!bare || tongue.fallback.empty() || tongue.fallback == tongue.language) return done();

                if (!gathered->original.empty() && spoken(tongue.fallback, language)) {
                    filled(gathered->cards, gathered->original);

                    return done();
                }

                return self->asked(path, {{"language", tongue.fallback}}).then([gathered, numbered](const json::Value& other) {
                    filled(gathered->cards, seasoned(other, numbered));
                });
            })
            .then([gathered] {
                shelf::Episodes made;

                for (auto& [number, card] : gathered->cards) {
                    const auto there = gathered->original.find(number);
                    const std::string& original = there != gathered->original.end() ? there->second.identity.title : card.identity.title;

                    if (!original.empty()) card.description.set(shelf::Trait::original, original);

                    made.cards.push_back(std::move(card));
                }

                made.poster = gathered->poster;

                return made;
            });
    }

    // How many episodes each season of the candidate series has, from the series' own object: its
    // `seasons` with `season_number` and `episode_count`, season zero (the specials) aside. The
    // counts do not depend on the language, so none is asked for. A film, or a series whose object
    // lists no seasons, has none.
    [[nodiscard]] talcite::Promise<std::map<int, int>> seasons(Candidate show) override {
        if (show.card.identity.kind != shelf::Kind::series) return talcite::ready(std::map<int, int>{});

        return asked("/tv/" + show.id, {}).then([](const json::Value& got) {
            std::map<int, int> made;

            const json::Value* listed = json::member(got, "seasons");

            if (listed == nullptr || listed->array() == nullptr) return made;

            for (const json::Value& one : *listed->array()) {
                const std::optional<std::int64_t> season = number_of(one, "season_number");
                const std::optional<std::int64_t> count = number_of(one, "episode_count");

                if (season && count && *season > 0 && *season < 1000 && *count > 0 && *count < 100000)
                    made[static_cast<int>(*season)] = static_cast<int>(*count);
            }

            return made;
        });
    }

    // The collections whose name answers the identity's title, each with its films as candidates of
    // TMDB films in the order of their release, a film without a date last (`filmed_in`): a search
    // of collections, then the parts of each of the first `collected_most` found, one question at a
    // time (`collected`), in the language from `Tongue`. No title, no question.
    [[nodiscard]] talcite::Promise<std::vector<shelf::Collection>> collections(shelf::Identity wanted, Tongue tongue) override {
        if (wanted.title.empty()) return talcite::ready(std::vector<shelf::Collection>{});

        const auto self = shared_from_this();

        return asked("/search/collection", {{"query", wanted.title}, {"language", tongue.language}})
            .then([self, tongue](const json::Value& found) {
                const json::Value* results = json::member(found, "results");

                if (results == nullptr || results->array() == nullptr) throw broken("TMDB answered a search without results.");

                std::vector<std::string> ids;

                for (const json::Value& one : *results->array()) {
                    if (ids.size() == collected_most) break;

                    if (const std::optional<std::int64_t> id = number_of(one, "id")) ids.push_back(std::to_string(*id));
                }

                return self->collected(std::move(ids), 0, tongue, {});
            });
    }

    // The candidate's poster, only from TMDB's image host and only over HTTPS, at size `w780`. The
    // address comes from the candidate, and a candidate may come from the cache on disk, so we accept
    // only the shape we produce ourselves: our prefix, a size, and a single file name without special
    // characters. An image needs no key. The core checks whether the bytes are an image.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::optional<std::string> file = filed(one.poster);

        if (!file)
            return talcite::failed<talcite::Bytes>(std::make_exception_ptr(broken("The poster address does not belong to TMDB.")));

        talcite::net::Request request;

        request.url.secure = true;
        request.url.host = std::string{image_host};
        request.url.port = 443;
        request.url.target = std::string{poster_path} + *file;

        return pulled(std::move(request)).then([](talcite::net::Response got) { return std::move(got.body); });
    }

private:
    // One search for films or series by title, with the year when `yearly`; an empty title finds
    // nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> searched(const shelf::Identity& wanted, const Tongue& tongue,
                                                                   bool yearly) {
        if (wanted.title.empty())
            return talcite::ready(std::vector<Candidate>{});

        const bool show = wanted.kind == shelf::Kind::series;

        Parameters parameters{{"query", wanted.title}, {"include_adult", "false"}, {"language", tongue.language}};

        if (yearly && wanted.years.from)
            parameters.emplace_back(show ? "first_air_date_year" : "year", std::to_string(*wanted.years.from));

        return asked(show ? "/search/tv" : "/search/movie", std::move(parameters)).then([source = std::string{id()}, show](const json::Value& got) {
            const json::Value* results = json::member(got, "results");

            if (results == nullptr || results->array() == nullptr) throw broken("TMDB answered a search without results.");

            std::vector<Candidate> made;

            for (const json::Value& one : *results->array()) {
                const std::optional<std::int64_t> id = number_of(one, "id");

                if (!id) continue;

                made.push_back(Candidate{.card = show ? showed(one) : carded(one), .source = source, .id = std::to_string(*id), .poster = pictured(text_of(one, "poster_path"))});
            }

            return made;
        });
    }

    // The collections of `ids` from `at` on, one question at a time, after those already `made`; a
    // collection without a name or without films is left out (`filmed_in`).
    [[nodiscard]] talcite::Promise<std::vector<shelf::Collection>> collected(std::vector<std::string> ids, std::size_t at, Tongue tongue,
                                                                          std::vector<shelf::Collection> made) {
        if (at >= ids.size()) return talcite::ready(std::move(made));

        const auto self = shared_from_this();
        const std::string id = ids[at];

        return asked("/collection/" + id, {{"language", tongue.language}})
            .then([self, ids = std::move(ids), at, tongue, made = std::move(made), id](const json::Value& got) mutable {
                if (std::optional<shelf::Collection> one = filmed_in(got, std::string{self->id()}, id)) made.push_back(std::move(*one));

                return self->collected(std::move(ids), at + 1, tongue, std::move(made));
            });
    }

    // The key from the vault, read once per source until TMDB refuses it.
    [[nodiscard]] talcite::Promise<std::string> keyed() {
        {
            const std::lock_guard<std::mutex> held{guard_};

            if (key_) return talcite::ready(std::string(*key_));
        }

        const auto self = shared_from_this();

        return vault_.provider().secret(std::string{id()}).then([self](std::optional<std::string> got) {
            if (!got) throw SourceTrouble{SourceTrouble::Why::keyless, "There is no TMDB key."};

            const std::lock_guard<std::mutex> held{self->guard_};

            self->key_ = *got;

            return *got;
        });
    }

    // Forgets the key, so that the next request reads it from the vault again.
    void forgotten() {
        const std::lock_guard<std::mutex> held{guard_};

        key_.reset();
    }

    // A request to the API with the key, through the queue; gives the parsed JSON of a 200 response.
    [[nodiscard]] talcite::Promise<json::Value> asked(const std::string& path, Parameters parameters) {
        const auto self = shared_from_this();

        return keyed().then([self, path, parameters = std::move(parameters)](const std::string& key) mutable {
            talcite::net::Request request;

            request.url.secure = true;
            request.url.host = std::string{host};
            request.url.port = 443;
            request.url.target = "/3" + path;

            if (!tokened(key)) parameters.emplace_back("api_key", key);

            char joint = '?';

            for (const auto& [name, value] : parameters) {
                if (value.empty()) continue;

                request.url.target += joint + name + "=" + encoded(value);
                joint = '&';
            }

            request.headers.push_back({"Accept", "application/json"});

            if (tokened(key)) request.headers.push_back({"Authorization", "Bearer " + key});

            return self->tried(std::move(request));
        });
    }

    // Sends the request and parses the body as JSON.
    [[nodiscard]] talcite::Promise<json::Value> tried(talcite::net::Request request) {
        const auto self = shared_from_this();

        return pulled(std::move(request)).then([self](const talcite::net::Response& got) {
            try {
                return self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                throw broken("TMDB answered with something that is not JSON.");
            }
        });
    }

    // A 200 response through the queue (the queue itself retries 429 and 5xx): 401 means a wrong key,
    // anything else a broken exchange.
    [[nodiscard]] talcite::Promise<talcite::net::Response> pulled(talcite::net::Request request) {
        const auto self = shared_from_this();

        return queue_.pulled(std::move(request)).then([self](talcite::net::Response got) {
            if (got.status == 401) {
                self->forgotten();

                throw SourceTrouble{SourceTrouble::Why::refused, "TMDB refused the key."};
            }

            if (got.status != 200) throw kit::answered("TMDB", got.status);

            return got;
        });
    }

    talcite::Seam<shelf::Vault> vault_;
    codecs::Json codec_;
    kit::Queue queue_;

    std::mutex guard_;
    std::optional<std::string> key_;
};

}

// Makes the TMDB source on the given seams.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<shelf::Vault> vault,
                                      codecs::Json codec, Setting setting) {
    return std::make_shared<Tmdb>(std::move(fetcher), std::move(vault), std::move(codec), setting);
}

}
