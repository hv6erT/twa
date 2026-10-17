#include "musicbrainz/musicbrainz.hpp"

#include <algorithm>
#include <cstddef>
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

// The MusicBrainz source: albums as release groups, outside the core of twa, on the `Fetcher` seam.
// It needs no key. The core data (titles, artists, dates, relations) is CC0, but genres are
// CC BY-NC-SA, so the source is credited in About and in the help. A search sends the album's title
// and artist (the year is weighed by our own scoring); the details bring the artists, the year of the
// first release, the genres and the Wikidata number from the relations, through which Wikidata and
// Wikipedia complete the card. An album recognized from its tags already carries a release-group
// number; such an album is not searched for, only completed (`knows`, `added`).
//
// MusicBrainz accepts one request per second from an address and wants a User-Agent with the
// program's name; `Fetcher` adds it. The queue keeps the gap (`spacing`) and retries a 503 sent
// after the limit was exceeded on its own.
namespace twa::sources::musicbrainz {

namespace {

namespace json = talcite::json;

using kit::broken;
using kit::encoded;
using kit::text_of;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

using Ids = std::map<std::string, std::string>;

constexpr std::string_view host = "musicbrainz.org";

constexpr std::size_t searched_most = 10;
constexpr std::size_t genres_most = 8;

constexpr std::string_view group_key = "musicbrainzreleasegroup";

// The text as a quoted phrase of a Lucene query. Inside quotes only the backslash and the double
// quote are special, so only those are escaped.
std::string phrased(std::string_view text) {
    std::string made = "\"";

    for (const char one : text) {
        if (one == '\\' || one == '"') made += '\\';

        made += one;
    }

    return made + "\"";
}

// The year of a MusicBrainz date, which is "1979-11-30", "1979-11" or just "1979". Returns nothing
// for a missing or malformed date and for year 0.
std::optional<int> year_of(const std::string* date) {
    if (date == nullptr || date->size() < 4) return std::nullopt;

    int made = 0;

    for (std::size_t at = 0; at < 4; ++at) {
        const char one = (*date)[at];

        if (one < '0' || one > '9') return std::nullopt;

        made = made * 10 + (one - '0');
    }

    return made > 0 ? std::optional<int>{made} : std::nullopt;
}

// The group's artists as MusicBrainz credits them: names with their join phrases
// ("Simon & Garfunkel", "X feat. Y").
std::string credited(const json::Value& group) {
    const json::Value* credit = json::member(group, "artist-credit");

    if (credit == nullptr || credit->array() == nullptr) return {};

    std::string made;

    for (const json::Value& one : *credit->array()) {
        if (const std::string* name = text_of(one, "name")) made += *name;

        if (const std::string* joined = text_of(one, "joinphrase")) made += *joined;
    }

    return made;
}

// The MusicBrainz id of the first credited artist, or null when the group credits nobody.
const std::string* first_artist(const json::Value& group) {
    const json::Value* credit = json::member(group, "artist-credit");

    if (credit == nullptr || credit->array() == nullptr || credit->array()->empty()) return nullptr;

    const json::Value* artist = json::member(credit->array()->front(), "artist");

    return artist != nullptr ? text_of(*artist, "id") : nullptr;
}

// A card from a release group: title, artists, year of the first release, the ids of the group and
// of the first artist under the NFO keys (the same ones the tags use), and the compilation flag from
// the secondary type. Returns nothing when the group lacks an id or a title.
std::optional<Card> carded(const json::Value& group) {
    const std::string* id = text_of(group, "id");
    const std::string* title = text_of(group, "title");

    if (id == nullptr || title == nullptr) return std::nullopt;

    Card made;

    made.identity.kind = Kind::album;
    made.identity.title = *title;
    made.identity.by = credited(group);
    made.identity.years.from = year_of(text_of(group, "first-release-date"));

    Ids ids{{std::string{group_key}, *id}};

    if (const std::string* artist = first_artist(group)) ids["musicbrainzalbumartist"] = *artist;

    made.description.set(shelf::Trait::ids, std::move(ids));

    if (const json::Value* secondary = json::member(group, "secondary-types"); secondary != nullptr && secondary->array() != nullptr)
        for (const json::Value& one : *secondary->array())
            if (const std::string* type = one.string(); type != nullptr && *type == "Compilation")
                made.description.set(shelf::Trait::compilation, true);

    return made;
}

// Adds the details to the card: the genres, most voted first, and the Wikidata number from the
// relations.
void detailed_into(Card& made, const json::Value& group) {
    if (const json::Value* genres = json::member(group, "genres"); genres != nullptr && genres->array() != nullptr) {
        std::vector<std::pair<std::int64_t, std::string>> voted;

        for (const json::Value& one : *genres->array())
            if (const std::string* name = text_of(one, "name"))
                voted.emplace_back(kit::number_of(one, "count").value_or(0), *name);

        std::stable_sort(voted.begin(), voted.end(), [](const auto& left, const auto& right) { return left.first > right.first; });

        std::vector<std::string> names;

        for (const auto& [count, name] : voted)
            if (names.size() < genres_most) names.push_back(name);

        if (!names.empty()) made.description.set(shelf::Trait::genre, std::move(names));
    }

    const json::Value* relations = json::member(group, "relations");

    if (relations == nullptr || relations->array() == nullptr) return;

    Ids ids;

    if (const Ids* kept = made.description.get<Ids>(shelf::Trait::ids)) ids = *kept;

    for (const json::Value& one : *relations->array()) {
        const std::string* type = text_of(one, "type");
        const json::Value* url = json::member(one, "url");
        const std::string* resource = url != nullptr ? text_of(*url, "resource") : nullptr;

        if (type == nullptr || resource == nullptr || *type != "wikidata") continue;

        const std::size_t at = resource->rfind("/wiki/");

        if (at != std::string::npos && at + 6 < resource->size()) ids.try_emplace("wikidata", resource->substr(at + 6));
    }

    made.description.set(shelf::Trait::ids, std::move(ids));
}

class Musicbrainz : public shelf::Source, public std::enable_shared_from_this<Musicbrainz> {
public:
    // A source that asks MusicBrainz through the fetcher, paced by the queue as the setting says.
    Musicbrainz(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause, setting.spacing}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    // The id under which settings and candidates refer to this source.
    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    // The release group's page on musicbrainz.org, or an empty string for a card without a group id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* group = kit::known_as(one, group_key);

        return group == nullptr ? std::string{} : "https://musicbrainz.org/release-group/" + *group;
    }

    // The album a MusicBrainz address points at, as `address` writes it and as the site shows it:
    // musicbrainz.org/release-group/ and the group's number, 36 characters of hex digits and
    // dashes.
    [[nodiscard]] std::optional<Candidate> linked(std::string_view given, Kind) const override {
        const std::optional<std::vector<std::string>> path = shelf::pathed(given, "musicbrainz.org");

        if (!path || path->size() < 2 || (*path)[0] != "release-group") return std::nullopt;

        const std::string& group = (*path)[1];

        const bool shaped = group.size() == 36 && std::all_of(group.begin(), group.end(), [](char one) {
                                return (one >= '0' && one <= '9') || (one >= 'a' && one <= 'f') || one == '-';
                            });

        if (!shaped) return std::nullopt;

        Candidate made;
        made.card.identity.kind = Kind::album;
        made.source = std::string{id()};
        made.id = group;

        return made;
    }

    // MusicBrainz is asked only about albums.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // True for an album that already carries a release-group id, which needs no search.
    [[nodiscard]] bool knows(const Card& one) const override {
        return one.identity.kind == Kind::album && kit::known_as(one, group_key) != nullptr;
    }

    // Searches release groups by title and, when known, artist; at most `searched_most` candidates.
    // Anything other than an album with a title resolves to an empty list without a request.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue) override {
        if (wanted.kind != Kind::album || wanted.title.empty())
            return talcite::ready(std::vector<Candidate>{});

        std::string query = "releasegroup:" + phrased(wanted.title);

        if (!wanted.by.empty()) query += " AND artist:" + phrased(wanted.by);

        return asked("/ws/2/release-group/?query=" + encoded(query) + "&fmt=json&limit=" + std::to_string(searched_most))
            .then([source = std::string{id()}](const json::Value& got) {
                const json::Value* groups = json::member(got, "release-groups");

                if (groups == nullptr || groups->array() == nullptr) throw broken("MusicBrainz answered a search without release groups.");

                std::vector<Candidate> made;

                for (const json::Value& one : *groups->array())
                    if (std::optional<Card> card = carded(one)) {
                        const std::string group = *text_of(one, "id");

                        made.push_back(Candidate{std::move(*card), source, group, {}, {}, {}, {}, false});
                    }

                return made;
            });
    }

    // The full card of a chosen candidate, whose id is the release-group id.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override { return looked(one.id); }

    // What MusicBrainz adds to a card that already has a release-group id; an empty description for
    // a card without one.
    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue) override {
        const std::string* group = kit::known_as(known, group_key);

        if (group == nullptr)
            return talcite::ready(shelf::Description{});

        return looked(*group).then([](Card got) { return got.description; });
    }

    // Always rejects: covers come from the Cover Art Archive, not from MusicBrainz.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(broken("MusicBrainz keeps no covers; they live in the Cover Art Archive.")));
    }

private:
    // A release group with its artists, genres and relations, in a single request.
    [[nodiscard]] talcite::Promise<Card> looked(const std::string& group) {
        return asked("/ws/2/release-group/" + encoded(group) + "?inc=artist-credits+genres+url-rels&fmt=json")
            .then([group](const json::Value& got) {
                std::optional<Card> card = carded(got);

                if (!card) throw broken("MusicBrainz did not answer about " + group + ".");

                detailed_into(*card, got);

                return std::move(*card);
            });
    }

    // The decoded JSON of a 200 answer. Any other status is a failed exchange; the exception carries
    // MusicBrainz's own explanation (its error field) when the answer gave one.
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string target) {
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(host, std::move(target))).then([self](const talcite::net::Response& got) {
            json::Value made;

            try {
                made = self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                if (got.status != 200) throw kit::answered("MusicBrainz", got.status);

                throw broken("MusicBrainz answered with something that is not JSON.");
            }

            if (got.status != 200) {
                const std::string* said = text_of(made, "error");

                throw broken("MusicBrainz refused: " + (said != nullptr ? *said : std::to_string(got.status)) + ".");
            }

            return made;
        });
    }

    codecs::Json codec_;
    kit::Queue queue_;
};

}

// Creates the MusicBrainz source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Musicbrainz>(std::move(fetcher), std::move(codec), setting);
}

}
