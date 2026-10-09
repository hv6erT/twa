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

// **Źródło TVmaze** — przejściówka seriali poza rdzeniem twa, na szwie `Fetcher`. Klucza nie ma
// i nie potrzebuje, więc seriale dopasowują się także bez klucza TMDB. Umie tylko seriale: `seek`
// szuka nazwą (TVmaze roku nie przyjmuje — rok waży ocena u nas), `detail` bierze kartę z obsadą,
// `episodes` — odcinki sezonu z listy wszystkich odcinków serialu, pobieranej raz na serial.
// Dane TVmaze są po angielsku, a tytuł odcinka jest tytułem oryginalnym; odcinków specjalnych
// TVmaze nie numeruje, więc sezonu zerowego to źródło nie zna.
//
// Dane TVmaze są na licencji CC BY-SA — atrybucja stoi w oknie „O programie" i w pomocy.
// Zapytania idą przez kolejkę z `kit`: najwyżej `together` naraz, 429 wstrzymuje, 5xx ponawia.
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

// Zarys TVmaze to kawałek HTML (`<p>…<b>…</b></p>`): znaczniki schodzą, kilka encji wraca do znaków,
// odstępy sklejają się w jeden.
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

std::vector<std::string> texts(const json::Value& one, std::string_view name) {
    std::vector<std::string> made;

    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->array() == nullptr) return made;

    for (const json::Value& each : *found->array())
        if (const std::string* said = each.string(); said != nullptr && !said->empty()) made.push_back(*said);

    return made;
}

// Adres obrazu: `original`, a bez niego `medium`.
std::string pictured(const json::Value& one) {
    const json::Value* image = json::member(one, "image");

    if (image == nullptr) return {};

    if (const std::string* original = text_of(*image, "original")) return *original;
    if (const std::string* medium = text_of(*image, "medium")) return *medium;

    return {};
}

// Karta serialu z obiektu `show`. Zakres lat zamknięty tylko dla serialu zakończonego (`Ended`),
// stacja albo serwis to wytwórnia, a kraj — kraj stacji.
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

    // Czas odcinka: `runtime`, gdy serial ma jeden, a inaczej średni (`averageRuntime`).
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

// Obsada z `_embedded.cast`: osoba, rola i zdjęcie osoby, w kolejności TVmaze.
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

// Karta odcinka pod sezonem: numer, tytuł (zarazem oryginalny), zarys, data emisji, czas, numer
// TVmaze. Odcinek bez numeru — specjalny — kartą nie jest.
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

// Ścieżka obrazu z adresu, który dało TVmaze: nasz przedrostek, a za nim litery, cyfry, ukośniki,
// kropki, podkreślenia i myślniki, bez `..`. Każdy inny kształt — pusto.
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
    Tvmaze(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting)
        : codec_(std::move(codec)), queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    [[nodiscard]] std::string_view name() const override { return "TVmaze"; }

    [[nodiscard]] std::string_view id() const override { return "tvmaze"; }

    [[nodiscard]] std::string address(const shelf::Card& one) const override {
        const std::string* id = kit::known_as(one, "tvmaze");

        return id == nullptr ? std::string{} : "https://www.tvmaze.com/shows/" + *id;
    }

    [[nodiscard]] bool suits(shelf::Kind kind) const override { return kind == shelf::Kind::series; }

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

                made.push_back(Candidate{showed(*show), source, std::to_string(*number), pictured(*show)});
            }

            return made;
        });
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return asked("/shows/" + encoded(one.id) + "?embed=cast").then([](const json::Value& got) {
            Card made = showed(got);

            cast_into(made, got);

            return made;
        });
    }

    // **Odcinki sezonu** z listy wszystkich odcinków serialu — jedno zapytanie na serial, potem
    // z pamięci źródła. Sezonu zerowego TVmaze nie ma.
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

    // **Plakat kandydata** — tylko z hosta obrazów TVmaze i tylko przez HTTPS. Adres przychodzi
    // z kandydata, a kandydat bywa z pamięci na dysku, więc przyjmujemy wyłącznie kształt, który
    // sami dajemy. Czy bajty są obrazem, sprawdza rdzeń.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::optional<std::string> path = filed(one.poster);

        if (!path)
            return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
                reject(std::make_exception_ptr(broken("The poster address does not belong to TVmaze.")));
            }};

        return pulled(requested(image_host, *path)).then([](talcite::net::Response got) { return std::move(got.body); });
    }

private:
    // Lista odcinków serialu — z pamięci, a bez niej z sieci, zapamiętana.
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

    // Odpowiedź 200 przez kolejkę (429 i 5xx ponawia sama kolejka); każda inna to zepsuta rozmowa.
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

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec, Setting setting) {
    return std::make_shared<Tvmaze>(std::move(fetcher), std::move(codec), setting);
}

}
