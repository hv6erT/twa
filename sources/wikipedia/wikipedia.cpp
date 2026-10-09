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

// **Źródło Wikipedia** (L12c) — zarys z artykułu, po numerze Wikidata; poza rdzeniem twa, na szwie
// `Fetcher`. Nie szuka: dopełnia kartę, która niesie numer Wikidata (`knows`, `added`) — film, serial
// i album. Artykuł wybiera Wikidata (odnośniki do wersji językowych): w języku z ustawień, zapasowym
// albo po angielsku. Zarys to streszczenie artykułu z API Wikipedii; film i serial dostają go jako
// zarys, album — jako opis, bo zarysu album nie ma. Tekst leży na CC BY-SA: przy podpowiedzi stoi
// „Źródła:" z adresem artykułu, więc numer artykułu („pl:Gorączka (film 1995)") idzie do identyfikatorów.
//
// Wikimedia chce User-Agenta z nazwą programu i kontaktem; dokłada go `Fetcher`. Zapytania idą przez
// kolejkę z `kit`: najwyżej `together` naraz, 429 wstrzymuje, 5xx ponawia.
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

// Język Wikipedii z zapisu ustawień: „pl-PL" → „pl", „pt-BR" → „pt" (Wikipedia ma jedną portugalską).
std::string spoken(const std::string& tongue) {
    std::string made;

    for (const char one : tongue.substr(0, tongue.find('-'))) made += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;

    return made;
}

// Języki po kolei: z ustawień, zapasowy i angielski — bez powtórek.
std::vector<std::string> languages(const Tongue& tongue) {
    std::vector<std::string> made;

    for (const std::string& one : {spoken(tongue.language), spoken(tongue.fallback), std::string{"en"}})
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(one);

    return made;
}

// Tytuł artykułu w adresie: odstępy jako podkreślenia, jak pisze je sama Wikipedia.
std::string underscored(std::string title) {
    std::replace(title.begin(), title.end(), ' ', '_');

    return title;
}

class Wikipedia : public shelf::Source, public std::enable_shared_from_this<Wikipedia> {
public:
    Wikipedia(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    [[nodiscard]] std::string_view name() const override { return "Wikipedia"; }

    [[nodiscard]] std::string_view id() const override { return "wikipedia"; }

    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* article = kit::known_as(one, "wikipedia");
        const std::size_t colon = article != nullptr ? article->find(':') : std::string::npos;

        if (colon == std::string::npos || colon == 0 || colon + 1 >= article->size()) return {};

        return "https://" + article->substr(0, colon) + ".wikipedia.org/wiki/" + underscored(article->substr(colon + 1));
    }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series || kind == Kind::album; }

    [[nodiscard]] bool knows(const Card& one) const override {
        return suits(one.identity.kind) && kit::known_as(one, "wikidata") != nullptr;
    }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = std::move(one.card)](auto resolve, auto) mutable { resolve(std::move(card)); }};
    }

    // Najpierw Wikidata mówi, które wersje językowe artykułu są, potem streszczenie pierwszej z nich.
    // Strona ujednoznaczniająca zarysem nie jest — wtedy nic.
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

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(broken("Wikipedia gives no posters."))); }};
    }

private:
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

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Wikipedia>(std::move(fetcher), std::move(codec), setting);
}

}
