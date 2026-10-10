#include "wikipedia/wikipedia.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/json.hpp"

// The Wikipedia source: an outline from the article, found by the Wikidata id. It lives outside the
// core of twa, behind the `Fetcher` seam. It does not search: it completes a card that carries a
// Wikidata id (`knows`, `added`), for a film, a series or an album. Wikidata picks the article (its
// links to the language editions): in the language from the settings, the fallback one, or English.
// The outline is the article summary from the Wikipedia API; a film or a series gets it as the
// outline, an album as the plot, since an album has no outline. The text is under CC BY-SA: the hint
// shows "Sources:" with the article's address, so the article id ("en:Heat (1995 film)") goes to the
// identifiers.
//
// Wikimedia wants a User-Agent with the program's name and a contact; `Fetcher` adds it. Requests
// go through the queue from `kit`: at most `together` at a time, 429 pauses, 5xx retries.
namespace twa::sources::wikipedia {

namespace {

namespace json = talcite::json;

using kit::broken;
using kit::text_of;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

constexpr std::string_view wikidata = "www.wikidata.org";

// The Wikipedia language from the settings' tag: "pl-PL" -> "pl", "pt-BR" -> "pt" (Wikipedia has a
// single Portuguese edition).
std::string spoken(const std::string& tongue) {
    std::string made;

    for (const char one : tongue.substr(0, tongue.find('-'))) made += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;

    return made;
}

// The languages in order: from the settings, the fallback, and English, without repeats.
std::vector<std::string> languages(const Tongue& tongue) {
    std::vector<std::string> made;

    for (const std::string& one : {spoken(tongue.language), spoken(tongue.fallback), std::string{"en"}})
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(one);

    return made;
}

// An article title for an address: spaces become underscores, as Wikipedia itself writes them.
std::string underscored(std::string title) {
    std::replace(title.begin(), title.end(), ' ', '_');

    return title;
}

class Wikipedia : public shelf::Source, public std::enable_shared_from_this<Wikipedia> {
public:
    // A source that asks through the fetcher, paced by the setting's queue limits.
    Wikipedia(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "Wikipedia"; }

    // The key of the source in the settings and among a card's identifiers.
    [[nodiscard]] std::string_view id() const override { return "wikipedia"; }

    // The article's address from the "wikipedia" identifier ("pl:Title"), or empty when the card
    // has none or it is malformed.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* article = kit::known_as(one, "wikipedia");
        const std::size_t colon = article != nullptr ? article->find(':') : std::string::npos;

        if (colon == std::string::npos || colon == 0 || colon + 1 >= article->size()) return {};

        return "https://" + article->substr(0, colon) + ".wikipedia.org/wiki/" + underscored(article->substr(colon + 1));
    }

    // Wikipedia completes films, series and albums.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series || kind == Kind::album; }

    // Whether the card is of a suitable kind and carries a Wikidata id to find the article by.
    [[nodiscard]] bool knows(const Card& one) const override {
        return suits(one.identity.kind) && kit::known_as(one, "wikidata") != nullptr;
    }

    // Wikipedia does not search: no candidates, ever.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    // Nothing to add to a candidate's card: it comes back as it is.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = std::move(one.card)](auto resolve, auto) mutable { resolve(std::move(card)); }};
    }

    // First Wikidata says which language editions of the article exist, then we take the summary of
    // the first wanted one. A disambiguation page is not an outline, so then there is nothing.
    [[nodiscard]] talcite::Promise<shelf::Description> added(Card known, Tongue tongue) override {
        const std::string* found = kit::known_as(known, "wikidata");

        if (found == nullptr)
            return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};

        const std::string entity = *found;
        const std::vector<std::string> wanted = languages(tongue);
        const shelf::Trait trait = shelf::has(shelf::rule(shelf::Trait::outline).kinds, known.identity.kind) ? shelf::Trait::outline
                                                                                                         : shelf::Trait::plot;

        std::string sites;

        for (const std::string& one : wanted) sites += (sites.empty() ? "" : "|") + one + "wiki";

        const auto self = shared_from_this();

        return asked(wikidata, "/w/api.php?action=wbgetentities&format=json&props=sitelinks&ids=" + kit::encoded(entity) +
                                   "&sitefilter=" + kit::encoded(sites))
            .then([self, entity, wanted, trait](const json::Value& got) -> talcite::Promise<shelf::Description> {
                const json::Value* entities = json::member(got, "entities");
                const json::Value* one = entities != nullptr ? json::member(*entities, entity) : nullptr;
                const json::Value* links = one != nullptr ? json::member(*one, "sitelinks") : nullptr;

                for (const std::string& language : wanted) {
                    const json::Value* link = links != nullptr ? json::member(*links, language + "wiki") : nullptr;
                    const std::string* title = link != nullptr ? text_of(*link, "title") : nullptr;

                    if (title == nullptr) continue;

                    const std::string article = *title;

                    return self->asked(language + ".wikipedia.org", "/api/rest_v1/page/summary/" + kit::encoded(underscored(article)))
                        .then([language, article, trait](const json::Value& summary) {
                            shelf::Description made;

                            const std::string* type = text_of(summary, "type");
                            const std::string* extract = text_of(summary, "extract");

                            if ((type != nullptr && *type == "disambiguation") || extract == nullptr) return made;

                            made.set(trait, *extract);
                            made.set(shelf::Trait::ids, std::map<std::string, std::string>{{"wikipedia", language + ":" + article}});

                            return made;
                        });
                }

                return talcite::Promise<shelf::Description>{[](auto resolve, auto) { resolve(shelf::Description{}); }};
            });
    }

    // Wikipedia gives no posters: always rejects.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(broken("Wikipedia gives no posters."))); }};
    }

private:
    // Asks a host through the queue and decodes the JSON answer; anything other than 200, or a body
    // that is not JSON, rejects with a message.
    [[nodiscard]] talcite::Promise<json::Value> asked(std::string_view on, std::string target) {
        const auto self = shared_from_this();

        return queue_.pulled(kit::requested(on, std::move(target))).then([self](const talcite::net::Response& got) {
            if (got.status != 200) throw broken("Wikipedia answered " + std::to_string(got.status) + ".");

            try {
                return self->codec_.decoded(got.body);
            } catch (const std::exception&) {
                throw broken("Wikipedia answered with something that is not JSON.");
            }
        });
    }

    codecs::Json codec_;
    kit::Queue queue_;
};

}

// Makes the Wikipedia source.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Wikipedia>(std::move(fetcher), std::move(codec), setting);
}

}
