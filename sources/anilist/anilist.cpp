#include "anilist/anilist.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/json.hpp"

// The AniList source: anime films and series, an adapter outside the twa core behind the `Fetcher`
// seam. It needs no key. AniList answers GraphQL, so every question is a POST of a query with its
// variables to graphql.anilist.co. `seek` searches anime by title, `identified` finds one by its
// AniList or MyAnimeList id, and `detail` adds the characters with their Japanese voice actors.
// AniList knows no episode titles, so `episodes` stays with the default (none); a series takes them
// from another source (TVmaze).
//
// Titles: the English one when there is one, otherwise the romanized one, as file names of anime
// are written; the original title is the romanized one when it differs from the title, otherwise
// the native one. A film (format MOVIE) is a movie, every other format but music videos a series.
//
// AniList allows about thirty requests a minute and answers 429 with a pause of a minute, longer
// than the queue waits; so the queue keeps the requests apart (`spacing`) and never runs into the
// limit. Its terms allow non-commercial use and forbid hoarding the data, which a program asking
// about the films on one disk does not do.
namespace twa::sources::anilist {

namespace {

namespace json = talcite::json;

using kit::broken;
using kit::number_of;
using kit::text_of;
using kit::texts;
using kit::unmarked;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

constexpr std::string_view host = "graphql.anilist.co";
constexpr std::string_view image_host = "s4.anilist.co";
constexpr std::string_view image_prefix = "https://s4.anilist.co/file/anilistcdn/";

constexpr std::size_t found_most = 10;
constexpr std::size_t cast_most = 20;

// The fields of an entry that make its card, shared by every question.
constexpr std::string_view fields =
    "id idMal format status episodes duration seasonYear countryOfOrigin genres "
    "title { romaji english native } startDate { year month day } endDate { year month day } "
    "description(asHtml: false) coverImage { extraLarge large } studios(isMain: true) { nodes { name } }";

// The countries an anime comes from, by the code AniList gives; another code says nothing.
constexpr std::pair<std::string_view, std::string_view> countries[] = {
    {"JP", "Japan"}, {"KR", "South Korea"}, {"CN", "China"}, {"TW", "Taiwan"}};

// The kind of an entry by its format: a film is a movie, music videos are nothing, and every other
// format (TV, TV_SHORT, ONA, OVA, SPECIAL) is a series.
std::optional<Kind> kind_of(const std::string* format) {
    if (format == nullptr || *format == "MUSIC") return std::nullopt;

    return *format == "MOVIE" ? Kind::movie : Kind::series;
}

// A date from AniList's year, month and day; nothing without all three.
std::optional<std::chrono::year_month_day> dated(const json::Value& entry, std::string_view name) {
    const json::Value* date = json::member(entry, name);

    if (date == nullptr) return std::nullopt;

    const std::optional<std::int64_t> year = number_of(*date, "year");
    const std::optional<std::int64_t> month = number_of(*date, "month");
    const std::optional<std::int64_t> day = number_of(*date, "day");

    if (!year || !month || !day) return std::nullopt;

    const std::chrono::year_month_day made{std::chrono::year{static_cast<int>(*year)},
                                           std::chrono::month{static_cast<unsigned>(*month)},
                                           std::chrono::day{static_cast<unsigned>(*day)}};

    return made.ok() ? std::optional{made} : std::nullopt;
}

// The year of AniList's date, when it has one.
std::optional<int> year_of(const json::Value& entry, std::string_view name) {
    const json::Value* date = json::member(entry, name);
    const std::optional<std::int64_t> year = date != nullptr ? number_of(*date, "year") : std::nullopt;

    return year ? std::optional{static_cast<int>(*year)} : std::nullopt;
}

// The poster address: the largest cover, or the large one.
std::string pictured(const json::Value& entry) {
    const json::Value* cover = json::member(entry, "coverImage");

    if (cover == nullptr) return {};

    if (const std::string* largest = text_of(*cover, "extraLarge")) return *largest;
    if (const std::string* large = text_of(*cover, "large")) return *large;

    return {};
}

// The card of an entry, or nothing for an entry that is no film or series or has no title. The
// year range of a series is closed only once it has finished.
std::optional<Card> carded(const json::Value& entry) {
    const std::optional<Kind> kind = kind_of(text_of(entry, "format"));
    const json::Value* titles = json::member(entry, "title");

    if (!kind || titles == nullptr) return std::nullopt;

    const std::string* english = text_of(*titles, "english");
    const std::string* romaji = text_of(*titles, "romaji");
    const std::string* native = text_of(*titles, "native");

    const std::string* title = english != nullptr ? english : romaji != nullptr ? romaji : native;

    if (title == nullptr) return std::nullopt;

    Card made;

    made.identity.kind = *kind;
    made.identity.title = *title;

    // The original title: the romanized one, or the native one when the romanized one is the title
    // already ("Cowboy Bebop" in both); nothing when only the native title exists.
    for (const std::string* original : {romaji, native})
        if (original != nullptr && *original != *title) {
            made.description.set(shelf::Trait::original, *original);

            break;
        }

    made.identity.years.from = year_of(entry, "startDate");

    if (!made.identity.years.from)
        if (const std::optional<std::int64_t> season = number_of(entry, "seasonYear")) made.identity.years.from = static_cast<int>(*season);

    if (const std::optional<std::chrono::year_month_day> first = dated(entry, "startDate"))
        made.description.set(shelf::Trait::premiered, *first);

    const std::string* status = text_of(entry, "status");

    if (*kind == Kind::series && status != nullptr) {
        if (*status == "FINISHED") made.description.set(shelf::Trait::status, std::string{"Ended"});
        else if (*status == "RELEASING") made.description.set(shelf::Trait::status, std::string{"Continuing"});

        if (*status == "FINISHED" && made.identity.years.from)
            if (const std::optional<int> last = year_of(entry, "endDate"); last && *last >= *made.identity.years.from)
                made.identity.years.to = *last;
    }

    // The duration is of an episode for a series and of the whole film for a film.
    if (const std::optional<std::int64_t> minutes = number_of(entry, "duration"); minutes && *minutes > 0)
        made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});

    if (const std::string* description = text_of(entry, "description"))
        if (std::string plot = unmarked(*description); !plot.empty()) made.description.set(shelf::Trait::plot, std::move(plot));

    if (std::vector<std::string> genres = texts(entry, "genres"); !genres.empty())
        made.description.set(shelf::Trait::genre, std::move(genres));

    if (const json::Value* studios = json::member(entry, "studios"))
        if (const json::Value* nodes = json::member(*studios, "nodes"); nodes != nullptr && nodes->array() != nullptr) {
            std::vector<std::string> names;

            for (const json::Value& one : *nodes->array())
                if (const std::string* name = text_of(one, "name")) names.push_back(*name);

            if (!names.empty()) made.description.set(shelf::Trait::studio, std::move(names));
        }

    if (const std::string* code = text_of(entry, "countryOfOrigin"))
        for (const auto& [known, land] : countries)
            if (*code == known) made.description.set(shelf::Trait::country, std::vector<std::string>{std::string{land}});

    std::map<std::string, std::string> ids;

    if (const std::optional<std::int64_t> id = number_of(entry, "id")) ids["anilist"] = std::to_string(*id);
    if (const std::optional<std::int64_t> mal = number_of(entry, "idMal")) ids["mal"] = std::to_string(*mal);

    made.description.set(shelf::Trait::ids, std::move(ids));

    return made;
}

// The cast from "characters.edges": the Japanese voice actor of each character, the character's
// name as the role, and the actor's picture, in AniList's order (main roles first), at most
// `cast_most` of them.
void cast_into(Card& made, const json::Value& entry) {
    const json::Value* characters = json::member(entry, "characters");
    const json::Value* edges = characters != nullptr ? json::member(*characters, "edges") : nullptr;

    if (edges == nullptr || edges->array() == nullptr) return;

    std::vector<shelf::Actor> actors;

    for (const json::Value& edge : *edges->array()) {
        if (actors.size() == cast_most) break;

        const json::Value* node = json::member(edge, "node");
        const json::Value* role_name = node != nullptr ? json::member(*node, "name") : nullptr;
        const std::string* role = role_name != nullptr ? text_of(*role_name, "full") : nullptr;
        const json::Value* voices = json::member(edge, "voiceActors");

        if (voices == nullptr || voices->array() == nullptr || voices->array()->empty()) continue;

        const json::Value& voice = voices->array()->front();
        const json::Value* name = json::member(voice, "name");
        const std::string* full = name != nullptr ? text_of(*name, "full") : nullptr;

        if (full == nullptr) continue;

        const json::Value* image = json::member(voice, "image");
        const std::string* thumb = image != nullptr ? text_of(*image, "medium") : nullptr;

        actors.push_back(shelf::Actor{*full, role != nullptr ? *role : std::string{}, thumb != nullptr ? *thumb : std::string{}});
    }

    if (!actors.empty()) made.description.set(shelf::Trait::cast, std::move(actors));
}

// The image path from an address that AniList gave: our prefix, followed by letters, digits,
// slashes, dots, underscores and hyphens, without "..". Any other shape gives nothing.
std::optional<std::string> filed(std::string_view address) {
    if (!address.starts_with(image_prefix)) return std::nullopt;

    const std::string_view rest = address.substr(image_prefix.size());

    if (rest.empty() || rest.find("..") != std::string_view::npos) return std::nullopt;

    const auto plain = [](char one) {
        return (one >= 'a' && one <= 'z') || (one >= 'A' && one <= 'Z') || (one >= '0' && one <= '9') || one == '/' ||
               one == '.' || one == '_' || one == '-';
    };

    if (!std::all_of(rest.begin(), rest.end(), plain)) return std::nullopt;

    return std::string{address.substr(address.find('/', std::string_view{"https://"}.size()))};
}

// The candidates from the entries of an answer: the films and series among them, each with its
// AniList id and poster.
std::vector<Candidate> candidates(const json::Array& entries) {
    std::vector<Candidate> made;

    for (const json::Value& entry : entries) {
        const std::optional<std::int64_t> id = number_of(entry, "id");
        std::optional<Card> card = carded(entry);

        if (!id || !card) continue;

        made.push_back(Candidate{.card = std::move(*card), .source = "anilist", .id = std::to_string(*id), .poster = pictured(entry)});
    }

    return made;
}

class Anilist : public shelf::Source, public std::enable_shared_from_this<Anilist> {
public:
    // A source that asks through the fetcher, paced by the setting's queue limits.
    Anilist(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause, setting.spacing}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "AniList"; }

    // The key of the source in the settings and among a card's identifiers.
    [[nodiscard]] std::string_view id() const override { return "anilist"; }

    // The entry's page on AniList, or empty when the card has no AniList id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "anilist");

        return id == nullptr ? std::string{} : "https://anilist.co/anime/" + *id;
    }

    // The anime an AniList address points at, as `address` writes it and as the site shows it:
    // anilist.co/anime/21/One-Piece. The address does not say whether it is a film or a series, so
    // it is the kind the person looks for, a series when that is neither.
    [[nodiscard]] std::optional<talcite::Promise<std::vector<Candidate>>> linked(std::string_view given, Kind wanted) override {
        const std::optional<std::vector<std::string>> path = shelf::pathed(given, "anilist.co");

        if (!path || path->size() < 2 || (*path)[0] != "anime") return std::nullopt;

        const std::optional<std::string> number = kit::numeral((*path)[1]);

        if (!number) return std::nullopt;

        Candidate made;
        made.card.identity.kind = suits(wanted) ? wanted : Kind::series;
        made.source = std::string{id()};
        made.id = *number;

        return talcite::ready(std::vector<Candidate>{std::move(made)});
    }

    // AniList knows anime films and series.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series; }

    // Searches anime by title, best matches first; anything but a film or series with a title finds
    // nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue) override {
        if (!suits(wanted.kind) || wanted.title.empty())
            return talcite::ready(std::vector<Candidate>{});

        const std::string query = "query ($search: String) { Page(perPage: " + std::to_string(found_most) +
                                  ") { media(search: $search, type: ANIME, sort: SEARCH_MATCH) { " + std::string{fields} + " } } }";

        return asked(query, json::Object{{"search", json::Value{wanted.title}}}).then([](const json::Value& data) {
            const json::Value* page = json::member(data, "Page");
            const json::Value* media = page != nullptr ? json::member(*page, "media") : nullptr;

            if (media == nullptr || media->array() == nullptr) throw broken("AniList answered a search without entries.");

            return candidates(*media->array());
        });
    }

    // The entry the item's AniList or MyAnimeList id names; without either, nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue) override {
        const auto anilist = ids.find("anilist");
        const auto mal = ids.find("mal");

        const std::optional<std::int64_t> number = anilist != ids.end() ? whole(anilist->second)
                                                   : mal != ids.end()   ? whole(mal->second)
                                                                        : std::nullopt;

        if (!number) return talcite::ready(std::vector<Candidate>{});

        const std::string by = anilist != ids.end() ? "id" : "idMal";
        const std::string query = "query ($id: Int) { Media(" + by + ": $id, type: ANIME) { " + std::string{fields} + " } }";

        return asked(query, json::Object{{"id", json::Value{*number}}}, true).then([](const json::Value& data) {
            const json::Value* media = json::member(data, "Media");

            if (media == nullptr || media->object() == nullptr) return std::vector<Candidate>{};

            return candidates(json::Array{*media});
        });
    }

    // The entry with its full card, the characters and their voice actors, and its cover as AniList
    // has it now.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        const std::optional<std::int64_t> number = whole(one.id);

        if (!number)
            return talcite::failed<Candidate>(std::make_exception_ptr(broken("The AniList id is not a number.")));

        const std::string query = "query ($id: Int) { Media(id: $id, type: ANIME) { " + std::string{fields} +
                                  " characters(sort: [ROLE, RELEVANCE], perPage: " + std::to_string(cast_most) +
                                  ") { edges { node { name { full } } voiceActors(language: JAPANESE) { name { full } image { medium } } } } } }";

        return asked(query, json::Object{{"id", json::Value{*number}}}).then([one = std::move(one)](const json::Value& data) mutable {
            const json::Value* media = json::member(data, "Media");
            std::optional<Card> made = media != nullptr ? carded(*media) : std::nullopt;

            if (!made) throw broken("AniList answered without the entry.");

            cast_into(*made, *media);

            one.card = std::move(*made);

            if (std::string poster = pictured(*media); !poster.empty()) {
                one.poster = std::move(poster);
                one.pictured.clear();
            }

            return one;
        });
    }

    // The candidate's poster, only from the AniList image host and only over HTTPS. The address
    // comes with the candidate, and a candidate may come from the cache on disk, so we accept only
    // the shape we give ourselves. Whether the bytes are an image is checked by the core.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::optional<std::string> path = filed(one.poster);

        if (!path)
            return talcite::failed<talcite::Bytes>(std::make_exception_ptr(broken("The poster address does not belong to AniList.")));

        return queue_.pulled(kit::requested(image_host, *path)).then([](talcite::net::Response got) {
            if (got.status != 200) throw kit::answered("AniList", got.status);

            return std::move(got.body);
        });
    }

private:
    // A whole number written in decimal, or nothing.
    [[nodiscard]] static std::optional<std::int64_t> whole(const std::string& text) {
        if (text.empty() || text.size() > 18 || !std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; }))
            return std::nullopt;

        return std::stoll(text);
    }

    // Sends a GraphQL query with its variables and gives the "data" of the answer. An answer with
    // errors is a broken exchange carrying AniList's own message, except that a query by id whose
    // entry does not exist (`missing_allowed`; AniList answers 404 with an error) gives empty data.
    [[nodiscard]] talcite::Promise<json::Value> asked(const std::string& query, json::Object variables, bool missing_allowed = false) {
        const auto self = shared_from_this();

        const talcite::Bytes body =
            codec_.encoded(json::Value{json::Object{{"query", json::Value{query}}, {"variables", json::Value{std::move(variables)}}}});

        return queue_.pulled(kit::posted(host, "/", body)).then([self, missing_allowed](const talcite::net::Response& got) {
            if (got.status == 404 && missing_allowed) return json::Value{json::Object{}};

            if (got.status != 200) throw kit::answered("AniList", got.status);

            json::Value made;

            try {
                made = self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                throw broken("AniList answered with something that is not JSON.");
            }

            if (const json::Value* errors = json::member(made, "errors"); errors != nullptr && errors->array() != nullptr &&
                                                                          !errors->array()->empty()) {
                const std::string* said = text_of(errors->array()->front(), "message");

                throw broken("AniList refused: " + (said != nullptr ? *said : std::string{"no reason given"}) + ".");
            }

            const json::Value* data = json::member(made, "data");

            if (data == nullptr || data->object() == nullptr) throw broken("AniList answered without data.");

            return *data;
        });
    }

    codecs::Json codec_;
    kit::Queue queue_;
};

}

// Makes the AniList source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Anilist>(std::move(fetcher), std::move(codec), setting);
}

}
