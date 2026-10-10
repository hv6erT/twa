#include "listenbrainz/listenbrainz.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/json.hpp"

// The ListenBrainz source: what listeners say about an album, looked up by its MusicBrainz release
// group id. It lives outside the twa core, behind the `Fetcher` seam. It does not search; it only
// completes a card that already carries the id (`knows`, `added`). It takes the listener tags that
// MusicBrainz recognizes as genres (they carry a genre id), most frequent first; loose tags ("seen
// live") are left out. Popularity is not taken until there is somewhere to show it.
//
// Like MusicBrainz, which it comes from, ListenBrainz wants one request per second and a User-Agent
// naming the program. The queue keeps the spacing and retries 429 and 5xx on its own.
namespace twa::sources::listenbrainz {

namespace {

namespace json = talcite::json;

using kit::broken;
using kit::text_of;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

constexpr std::string_view host = "api.listenbrainz.org";

constexpr std::size_t genres_most = 8;

constexpr std::string_view group_key = "musicbrainzreleasegroup";

// The group's genres from a metadata answer: the entry under the group id, and in it the tags of
// the release group (not those of the artist).
shelf::Description told(const json::Value& got, const std::string& group) {
    shelf::Description made;

    const json::Value* entry = json::member(got, group);
    const json::Value* tags = entry != nullptr ? json::member(*entry, "tag") : nullptr;
    const json::Value* own = tags != nullptr ? json::member(*tags, "release_group") : nullptr;

    if (own == nullptr || own->array() == nullptr) return made;

    std::vector<std::pair<std::int64_t, std::string>> voted;

    for (const json::Value& one : *own->array()) {
        const std::string* tag = text_of(one, "tag");

        if (tag == nullptr || text_of(one, "genre_mbid") == nullptr) continue;

        voted.emplace_back(kit::number_of(one, "count").value_or(0), *tag);
    }

    std::stable_sort(voted.begin(), voted.end(), [](const auto& left, const auto& right) { return left.first > right.first; });

    std::vector<std::string> names;

    for (const auto& [count, name] : voted)
        if (names.size() < genres_most) names.push_back(name);

    if (!names.empty()) made.set(shelf::Trait::genre, std::move(names));

    return made;
}

class Listenbrainz : public shelf::Source, public std::enable_shared_from_this<Listenbrainz> {
public:
    // Builds the source over the shared fetcher, pacing requests as the setting says.
    Listenbrainz(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause, setting.spacing}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "ListenBrainz"; }

    // The source's fixed id, as settings and stored cards name it.
    [[nodiscard]] std::string_view id() const override { return "listenbrainz"; }

    // The album's ListenBrainz page, or an empty string when the card carries no release group id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* group = kit::known_as(one, group_key);

        return group == nullptr ? std::string{} : "https://listenbrainz.org/album/" + *group + "/";
    }

    // ListenBrainz describes albums only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // Whether the card is an album that carries a MusicBrainz release group id.
    [[nodiscard]] bool knows(const Card& one) const override {
        return one.identity.kind == Kind::album && kit::known_as(one, group_key) != nullptr;
    }

    // ListenBrainz does not search, so a search always finds nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    // Nothing to detail: the candidate's card is handed back as it is.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = std::move(one.card)](auto resolve, auto) mutable { resolve(std::move(card)); }};
    }

    // Looks up the album's genres by its release group id. A card without the id gets an empty
    // description; an answer other than 200, or one that is not JSON, rejects with a message.
    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue) override {
        const std::string* found = kit::known_as(known, group_key);

        if (found == nullptr)
            return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};

        const std::string group = *found;
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(host, "/1/metadata/release_group/?release_group_mbids=" + kit::encoded(group) + "&inc=tag"))
            .then([self, group](const talcite::net::Response& got) {
                if (got.status != 200) throw broken("ListenBrainz answered " + std::to_string(got.status) + ".");

                json::Value made;

                try {
                    made = self->codec_.decoded(got.body);
                } catch (const std::exception&) {
                    throw broken("ListenBrainz answered with something that is not JSON.");
                }

                return told(made, group);
            });
    }

    // ListenBrainz keeps no covers, so asking for one always rejects.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(broken("ListenBrainz keeps no covers."))); }};
    }

private:
    codecs::Json codec_;
    kit::Queue queue_;
};

}

// Creates the ListenBrainz source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Listenbrainz>(std::move(fetcher), std::move(codec), setting);
}

}
