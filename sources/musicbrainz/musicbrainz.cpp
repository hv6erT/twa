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

// **Źródło MusicBrainz** (L12c) — albumy jako grupy wydań, poza rdzeniem twa, na szwie `Fetcher`.
// Klucza nie ma, a dane rdzenia (tytuły, wykonawcy, daty, powiązania) leżą na CC0; gatunki są na
// CC BY-NC-SA, więc źródło stoi w „O programie" i w pomocy. Szukanie bierze tytuł i wykonawcę albumu
// (rok waży ocena u nas), szczegóły — wykonawców, rok pierwszego wydania, gatunki i numer Wikidata
// z powiązań, po którym kartę dopełniają Wikidata i Wikipedia. Album rozpoznany ze znaczników niesie
// numer grupy wydań — takiego MusicBrainz nie szuka, tylko dopełnia (`knows`, `added`).
//
// MusicBrainz przyjmuje jedno zapytanie na sekundę z adresu i chce User-Agenta z nazwą programu; ten
// dokłada `Fetcher`. Odstęp trzyma kolejka (`spacing`), 503 po przekroczeniu ponawia sama.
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

// Fraza w cudzysłowie zapytania Lucene: w środku znaczą tylko ukośnik wsteczny i cudzysłów.
std::string phrased(std::string_view text) {
    std::string made = "\"";

    for (const char one : text) {
        if (one == '\\' || one == '"') made += '\\';

        made += one;
    }

    return made + "\"";
}

// Rok z daty MusicBrainz: „1979-11-30", „1979-11" albo samo „1979".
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

// Wykonawcy grupy tak, jak MusicBrainz ich podaje: imiona z łącznikami („Simon & Garfunkel", „X feat. Y").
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

const std::string* first_artist(const json::Value& group) {
    const json::Value* credit = json::member(group, "artist-credit");

    if (credit == nullptr || credit->array() == nullptr || credit->array()->empty()) return nullptr;

    const json::Value* artist = json::member(credit->array()->front(), "artist");

    return artist != nullptr ? text_of(*artist, "id") : nullptr;
}

// Karta z grupy wydań: tytuł, wykonawcy, rok pierwszego wydania, numery grupy i pierwszego wykonawcy
// pod kluczami NFO (te same, co ze znaczników), składanka z typu dodatkowego.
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

// Szczegóły dokładane do karty: gatunki od najczęściej głosowanego i numer Wikidata z powiązań.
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
    Musicbrainz(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause, setting.spacing}) {}

    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* group = kit::known_as(one, group_key);

        return group == nullptr ? std::string{} : "https://musicbrainz.org/release-group/" + *group;
    }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    [[nodiscard]] bool knows(const Card& one) const override {
        return one.identity.kind == Kind::album && kit::known_as(one, group_key) != nullptr;
    }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue) override {
        if (wanted.kind != Kind::album || wanted.title.empty())
            return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};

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

                        made.push_back(Candidate{std::move(*card), source, group, {}, {}, {}, {}});
                    }

                return made;
            });
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override { return looked(one.id); }

    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue) override {
        const std::string* group = kit::known_as(known, group_key);

        if (group == nullptr)
            return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};

        return looked(*group).then([](Card got) { return got.description; });
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
            reject(std::make_exception_ptr(broken("MusicBrainz keeps no covers; they live in the Cover Art Archive.")));
        }};
    }

private:
    // Grupa wydań z wykonawcami, gatunkami i powiązaniami — jedno zapytanie.
    [[nodiscard]] talcite::Promise<Card> looked(const std::string& group) {
        return asked("/ws/2/release-group/" + encoded(group) + "?inc=artist-credits+genres+url-rels&fmt=json")
            .then([group](const json::Value& got) {
                std::optional<Card> card = carded(got);

                if (!card) throw broken("MusicBrainz did not answer about " + group + ".");

                detailed_into(*card, got);

                return std::move(*card);
            });
    }

    // Odpowiedź 200 z JSON-em; inna to zepsuta rozmowa — ze zdaniem MusicBrainz, gdy je dało (`error`).
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string target) {
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(host, std::move(target))).then([self](const talcite::net::Response& got) {
            json::Value made;

            try {
                made = self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                if (got.status != 200) throw broken("MusicBrainz answered " + std::to_string(got.status) + ".");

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

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Musicbrainz>(std::move(fetcher), std::move(codec), setting);
}

}
