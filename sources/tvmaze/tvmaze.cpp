#include "tvmaze/tvmaze.hpp"

#include <algorithm>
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

// The TVmaze source: a series adapter outside the core of twa, behind the `Fetcher` seam. It has
// no key and needs none, so series are matched even without a TMDB key. It knows only series:
// `seek` searches by name (TVmaze takes no year; our scoring weighs the year), `detail` takes the
// card with the cast, and `episodes` gives a season's episodes from the list of all the series'
// episodes, fetched once per series. TVmaze data is in English, and an episode title is the
// original title; TVmaze does not number specials, so this source knows no season zero.
//
// TVmaze data is licensed under CC BY-SA; the attribution stands in the About dialog and in help.
// Requests go through the queue from `kit`: at most `together` at a time, 429 pauses, 5xx retries.
namespace twa::sources::tvmaze {

namespace {

namespace json = talcite::json;

using kit::dated;
using kit::encoded;
using kit::number_of;
using kit::text_of;
using shelf::Candidate;
using shelf::Card;
using shelf::SourceTrouble;
using shelf::Tongue;

constexpr std::string_view host = "api.tvmaze.com";
constexpr std::string_view image_host = "static.tvmaze.com";
constexpr std::string_view image_prefix = "https://static.tvmaze.com/uploads/images/";

constexpr std::size_t cast_most = 20;

using kit::broken;
using kit::requested;

// A TVmaze summary is a piece of HTML (<p>...<b>...</b></p>): the tags go, a few entities turn
// back into characters, and runs of whitespace merge into one space.
std::string unmarked(std::string_view given) {
    std::string bare;

    for (std::size_t at = 0; at < given.size(); ++at) {
        if (given[at] == '<') {
            const std::size_t shut = given.find('>', at);

            if (shut == std::string_view::npos) break;

            bare += ' ';
            at = shut;

            continue;
        }

        bare += given[at];
    }

    constexpr std::pair<std::string_view, std::string_view> entities[] = {
        {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"}, {"&nbsp;", " "}};

    std::string made;

    for (std::size_t at = 0; at < bare.size();) {
        bool replaced = false;

        if (bare[at] == '&')
            for (const auto& [entity, sign] : entities)
                if (bare.compare(at, entity.size(), entity) == 0) {
                    made += sign;
                    at += entity.size();
                    replaced = true;

                    break;
                }

        if (replaced) continue;

        const char one = bare[at++];
        const bool blank = one == ' ' || one == '\n' || one == '\t' || one == '\r';

        if (blank && (made.empty() || made.back() == ' ')) continue;

        made += blank ? ' ' : one;
    }

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

// The non-empty strings of the named array member; nothing when the member is not an array.
std::vector<std::string> texts(const json::Value& one, std::string_view name) {
    std::vector<std::string> made;

    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->array() == nullptr) return made;

    for (const json::Value& each : *found->array())
        if (const std::string* said = each.string(); said != nullptr && !said->empty()) made.push_back(*said);

    return made;
}

// The image address: "original", or "medium" when there is none; empty without an image.
std::string pictured(const json::Value& one) {
    const json::Value* image = json::member(one, "image");

    if (image == nullptr) return {};

    if (const std::string* original = text_of(*image, "original")) return *original;
    if (const std::string* medium = text_of(*image, "medium")) return *medium;

    return {};
}

// The series card from a "show" object. The year range is closed only for a series that has ended
// (status "Ended"); the network or web channel is the studio, and the country is the network's
// country.
Card showed(const json::Value& show) {
    Card made;

    made.identity.kind = shelf::Kind::series;

    if (const std::string* name = text_of(show, "name")) {
        made.identity.title = *name;
        made.description.set(shelf::Trait::original, *name);
    }

    if (const std::optional<std::chrono::year_month_day> first = dated(text_of(show, "premiered"))) {
        made.identity.years.from = static_cast<int>(first->year());
        made.description.set(shelf::Trait::premiered, *first);
    }

    const std::string* status = text_of(show, "status");

    if (status != nullptr) made.description.set(shelf::Trait::status, *status);

    if (status != nullptr && *status == "Ended" && made.identity.years.from)
        if (const std::optional<std::chrono::year_month_day> last = dated(text_of(show, "ended"));
            last && static_cast<int>(last->year()) >= *made.identity.years.from)
            made.identity.years.to = static_cast<int>(last->year());

    if (const std::string* summary = text_of(show, "summary"))
        if (std::string plot = unmarked(*summary); !plot.empty()) made.description.set(shelf::Trait::plot, std::move(plot));

    // The episode runtime: "runtime" when the series has a single one, otherwise the average
    // ("averageRuntime").
    for (const std::string_view field : {std::string_view{"runtime"}, std::string_view{"averageRuntime"}})
        if (const std::optional<std::int64_t> minutes = number_of(show, field); minutes && *minutes > 0) {
            made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});

            break;
        }

    if (std::vector<std::string> genres = texts(show, "genres"); !genres.empty())
        made.description.set(shelf::Trait::genre, std::move(genres));

    for (const std::string_view channel : {std::string_view{"network"}, std::string_view{"webChannel"}}) {
        const json::Value* one = json::member(show, channel);

        if (one == nullptr) continue;

        if (const std::string* name = text_of(*one, "name")) {
            made.description.set(shelf::Trait::studio, std::vector<std::string>{*name});

            if (const json::Value* country = json::member(*one, "country"))
                if (const std::string* land = text_of(*country, "name"))
                    made.description.set(shelf::Trait::country, std::vector<std::string>{*land});

            break;
        }
    }

    std::map<std::string, std::string> ids;

    if (const std::optional<std::int64_t> id = number_of(show, "id")) ids["tvmaze"] = std::to_string(*id);

    if (const json::Value* external = json::member(show, "externals")) {
        if (const std::string* imdb = text_of(*external, "imdb")) ids["imdb"] = *imdb;
        if (const std::optional<std::int64_t> tvdb = number_of(*external, "thetvdb")) ids["tvdb"] = std::to_string(*tvdb);
    }

    made.description.set(shelf::Trait::ids, std::move(ids));

    return made;
}

// The cast from "_embedded.cast": the person, the role and the person's photo, in TVmaze's order,
// at most `cast_most` of them.
void cast_into(Card& made, const json::Value& show) {
    const json::Value* embedded = json::member(show, "_embedded");
    const json::Value* cast = embedded != nullptr ? json::member(*embedded, "cast") : nullptr;

    if (cast == nullptr || cast->array() == nullptr) return;

    std::vector<shelf::Actor> actors;

    for (const json::Value& one : *cast->array()) {
        if (actors.size() == cast_most) break;

        const json::Value* person = json::member(one, "person");
        const json::Value* character = json::member(one, "character");
        const std::string* name = person != nullptr ? text_of(*person, "name") : nullptr;

        if (name == nullptr) continue;

        const std::string* role = character != nullptr ? text_of(*character, "name") : nullptr;

        actors.push_back(shelf::Actor{*name, role != nullptr ? *role : std::string{}, pictured(*person)});
    }

    if (!actors.empty()) made.description.set(shelf::Trait::cast, std::move(actors));
}

// The card of an episode under its season: number, title (also the original one), plot, air date,
// runtime, TVmaze id. An episode without a number is a special and gives no card.
std::optional<Card> episoded(const json::Value& one, const shelf::Identity& season) {
    const std::optional<std::int64_t> number = number_of(one, "number");

    if (!number || *number < 1) return std::nullopt;

    Card made;

    made.identity.kind = shelf::Kind::episode;
    made.identity.number = static_cast<int>(*number);
    made.identity.parent = std::make_shared<const shelf::Identity>(season);

    if (const std::string* name = text_of(one, "name")) {
        made.identity.title = *name;
        made.description.set(shelf::Trait::original, *name);
    }

    if (const std::string* summary = text_of(one, "summary"))
        if (std::string plot = unmarked(*summary); !plot.empty()) made.description.set(shelf::Trait::plot, std::move(plot));

    if (const std::optional<std::chrono::year_month_day> aired = dated(text_of(one, "airdate")))
        made.description.set(shelf::Trait::aired, *aired);

    if (const std::optional<std::int64_t> minutes = number_of(one, "runtime"); minutes && *minutes > 0)
        made.description.set(shelf::Trait::runtime, std::chrono::minutes{*minutes});

    if (const std::optional<std::int64_t> id = number_of(one, "id"))
        made.description.set(shelf::Trait::ids, std::map<std::string, std::string>{{"tvmaze", std::to_string(*id)}});

    return made;
}

// The image path from an address that TVmaze gave: our prefix, followed by letters, digits,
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

class Tvmaze : public shelf::Source, public std::enable_shared_from_this<Tvmaze> {
public:
    // A source that asks through the fetcher, paced by the setting's queue limits.
    Tvmaze(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "TVmaze"; }

    // The key of the source in the settings and among a card's identifiers.
    [[nodiscard]] std::string_view id() const override { return "tvmaze"; }

    // The show's page on TVmaze, or empty when the card has no TVmaze id.
    [[nodiscard]] std::string address(const shelf::Card& one) const override {
        const std::string* id = kit::known_as(one, "tvmaze");

        return id == nullptr ? std::string{} : "https://www.tvmaze.com/shows/" + *id;
    }

    // TVmaze knows only series.
    [[nodiscard]] bool suits(shelf::Kind kind) const override { return kind == shelf::Kind::series; }

    // Searches series by title; anything but a series with a title finds nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue) override {
        if (wanted.kind != shelf::Kind::series || wanted.title.empty())
            return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};

        return asked("/search/shows?q=" + encoded(wanted.title)).then([source = std::string{id()}](const json::Value& got) {
            if (got.array() == nullptr) throw broken("TVmaze answered a search that is not a list.");

            std::vector<Candidate> made;

            for (const json::Value& one : *got.array()) {
                const json::Value* show = json::member(one, "show");

                if (show == nullptr) continue;

                const std::optional<std::int64_t> number = number_of(*show, "id");

                if (!number) continue;

                made.push_back(Candidate{.card = showed(*show), .source = source, .id = std::to_string(*number), .poster = pictured(*show)});
            }

            return made;
        });
    }

    // The full card of a show, with its cast.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return asked("/shows/" + encoded(one.id) + "?embed=cast").then([](const json::Value& got) {
            Card made = showed(got);

            cast_into(made, got);

            return made;
        });
    }

    // The episodes of a season, sorted by number, from the list of all the series' episodes: one
    // request per series, then from the source's memory. TVmaze has no season zero.
    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate show, int season, Tongue) override {
        if (season < 1)
            return talcite::Promise<std::vector<Card>>{[](auto resolve, auto) { resolve(std::vector<Card>{}); }};

        shelf::Identity numbered;

        numbered.kind = shelf::Kind::season;
        numbered.number = season;
        numbered.parent = std::make_shared<const shelf::Identity>(show.card.identity);

        return listed(show.id).then([numbered, season](const json::Value& got) {
            std::vector<Card> made;

            for (const json::Value& one : *got.array())
                if (number_of(one, "season") == std::optional<std::int64_t>{season})
                    if (std::optional<Card> card = episoded(one, numbered)) made.push_back(std::move(*card));

            std::stable_sort(made.begin(), made.end(), [](const Card& left, const Card& right) {
                return *left.identity.number < *right.identity.number;
            });

            return made;
        });
    }

    // The candidate's poster, only from the TVmaze image host and only over HTTPS. The address
    // comes with the candidate, and a candidate may come from the cache on disk, so we accept only
    // the shape we give ourselves. Whether the bytes are an image is checked by the core.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::optional<std::string> path = filed(one.poster);

        if (!path)
            return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
                reject(std::make_exception_ptr(broken("The poster address does not belong to TVmaze.")));
            }};

        return pulled(requested(image_host, *path)).then([](talcite::net::Response got) { return std::move(got.body); });
    }

private:
    // The series' list of episodes: from memory, or else from the network, and then remembered.
    [[nodiscard]] talcite::Promise<json::Value> listed(const std::string& show) {
        {
            const std::lock_guard<std::mutex> held{guard_};

            if (const auto found = lists_.find(show); found != lists_.end())
                return talcite::Promise<json::Value>{[got = found->second](auto resolve, auto) mutable { resolve(std::move(got)); }};
        }

        const auto self = shared_from_this();

        return asked("/shows/" + encoded(show) + "/episodes").then([self, show](json::Value got) {
            if (got.array() == nullptr) throw broken("TVmaze answered episodes that are not a list.");

            const std::lock_guard<std::mutex> held{self->guard_};

            self->lists_[show] = got;

            return got;
        });
    }

    // Asks the API host and decodes the JSON answer; a body that is not JSON rejects with a message.
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string target) {
        const auto self = shared_from_this();

        return pulled(requested(host, std::move(target))).then([self](const talcite::net::Response& got) {
            try {
                return self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                throw broken("TVmaze answered with something that is not JSON.");
            }
        });
    }

    // A 200 answer through the queue (the queue itself retries 429 and 5xx); any other status is a
    // broken exchange.
    [[nodiscard]] talcite::Promise<talcite::net::Response> pulled(talcite::net::Request request) {
        return queue_.pulled(std::move(request)).then([](talcite::net::Response got) {
            if (got.status != 200) throw broken("TVmaze answered " + std::to_string(got.status) + ".");

            return got;
        });
    }

    codecs::Json codec_;
    kit::Queue queue_;

    std::mutex guard_;
    std::map<std::string, json::Value> lists_;
};

}

// Makes the TVmaze source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Tvmaze>(std::move(fetcher), std::move(codec), setting);
}

}
