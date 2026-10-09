#include "tmdb/tmdb.hpp"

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

// **Źródło TMDB** — przejściówka poza rdzeniem twa, na szwach `Fetcher` (pobieranie) i `Vault`
// (klucz). Umie filmy: `seek` szuka tytułem i rokiem, a gdy z rokiem nic nie ma — samym tytułem;
// `detail` bierze kartę filmu z obsadą i ekipą. Język z `Tongue`, a zarys i hasło, których
// w nim nie ma, dochodzą z języka zapasowego jednym zapytaniem więcej.
//
// Klucz rozpoznaje się po kształcie: token (JWT, z dwiema kropkami) idzie w nagłówku `Bearer`,
// krótki klucz v3 — parametrem `api_key`. Człowiek nie musi wiedzieć, który ma.
//
// Zapytania idą przez **kolejkę**: najwyżej `together` naraz. Odpowiedź 429 wstrzymuje wszystkie
// na czas z `Retry-After`, a bez niego na czas rosnący od `pause`; 5xx ponawia się tak samo, do
// `attempts` razy. 401 to zły klucz — bez ponawiania.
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

// Obsada bywa długa; karta trzyma tych, których ekran i NFO naprawdę pokażą.
constexpr std::size_t cast_most = 20;

using kit::broken;

// Token dostępu (JWT) ma trzy części rozdzielone kropkami; klucz v3 to 32 znaki szesnastkowe.
bool tokened(std::string_view key) { return std::count(key.begin(), key.end(), '.') == 2; }

// Nazwy z tablicy obiektów (`genres`, `production_countries`, `production_companies`).
std::vector<std::string> names(const json::Value& one, std::string_view name) {
    std::vector<std::string> made;

    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->array() == nullptr) return made;

    for (const json::Value& each : *found->array())
        if (const std::string* said = text_of(each, "name")) made.push_back(*said);

    return made;
}

std::string pictured(const std::string* path) { return path == nullptr ? std::string{} : std::string{images} + *path; }

// Nazwa pliku z adresu obrazu, który dało TMDB: `https://image.tmdb.org/t/p/<wielkość>/<plik>`, plik
// z liter, cyfr, kropek, podkreśleń i myślników. Każdy inny kształt — pusto.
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

// Ekipa i obsada: reżyseria i scenariusz z `crew`, aktorzy z tablicy `cast` (dla odcinka —
// `guest_stars`), w kolejności z TMDB, najwyżej `cast_most`. Film i serial mają je w `credits`,
// odcinek wprost w sobie.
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

// Karta z obiektu filmu — z wyniku wyszukiwania albo ze szczegółów. Czego obiekt nie ma, tego
// karta nie ma: szczegóły dokładają hasło, czas, gatunki, kraje, wytwórnie, IMDb i ekipę.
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

    std::map<std::string, std::string> ids;

    if (const std::optional<std::int64_t> id = number_of(movie, "id")) ids["tmdb"] = std::to_string(*id);
    if (const std::string* imdb = text_of(movie, "imdb_id")) ids["imdb"] = *imdb;

    made.description.set(shelf::Trait::ids, std::move(ids));

    if (const json::Value* credits = json::member(movie, "credits")) credited(made, *credits, "cast");

    return made;
}

// Lata serialu: od pierwszej emisji, a zakres zamknięty tylko wtedy, gdy TMDB mówi, że serial się
// skończył — trwający i taki, o którym nic nie wiadomo, mają sam rok początku.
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

// Karta serialu z wyniku wyszukiwania albo ze szczegółów. Szczegóły dokładają status i zakres lat,
// czas odcinka, gatunki, kraje, stacje (jako wytwórnie), IMDb i TVDB z `external_ids` i obsadę.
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

    // Czas odcinka: `episode_run_time` TMDB przestał wypełniać (przychodzi pusty, sprawdzone na żywo),
    // więc zapasem jest czas ostatniego wyemitowanego odcinka, a dla serialu przed emisją — następnego.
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

// Karta odcinka z listy sezonu, pod sezonem pod serialem kandydata: numer, tytuł, zarys, data
// emisji, czas, reżyseria i scenariusz, goście jako obsada, numer TMDB odcinka.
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

// Odcinki z odpowiedzi o sezon — po numerze, bo z każdego języka dokładamy co innego.
std::map<int, Card> seasoned(const json::Value& got, const shelf::Identity& season) {
    std::map<int, Card> made;

    const json::Value* episodes = json::member(got, "episodes");

    if (episodes == nullptr || episodes->array() == nullptr) throw broken("TMDB answered a season without episodes.");

    for (const json::Value& one : *episodes->array())
        if (std::optional<Card> card = episoded(one, season)) made.emplace(*card->identity.number, std::move(*card));

    return made;
}

// Czy język z `Tongue` (`pl-PL`) to ten sam język co kod TMDB (`pl`).
bool spoken(std::string_view tongue, std::string_view language) { return tongue.substr(0, tongue.find('-')) == language; }

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Zarys odcinka, którego brak, z odpowiedzi w innym języku.
void filled(std::map<int, Card>& cards, const std::map<int, Card>& other) {
    for (auto& [number, card] : cards) {
        if (card.description.has(shelf::Trait::plot)) continue;

        if (const auto there = other.find(number); there != other.end())
            if (const std::string* plot = there->second.description.get<std::string>(shelf::Trait::plot))
                card.description.set(shelf::Trait::plot, *plot);
    }
}

using Parameters = std::vector<std::pair<std::string, std::string>>;

class Tmdb : public shelf::Source, public std::enable_shared_from_this<Tmdb> {
public:
    Tmdb(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<shelf::Vault> vault, codecs::Json codec, Setting setting)
        : vault_(std::move(vault)), codec_(std::move(codec)),
          queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "tmdb");

        if (id == nullptr) return {};

        return std::string{"https://www.themoviedb.org/"} + (one.identity.kind == shelf::Kind::movie ? "movie/" : "tv/") + *id;
    }

    [[nodiscard]] bool suits(shelf::Kind kind) const override {
        return kind == shelf::Kind::movie || kind == shelf::Kind::series;
    }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue tongue) override {
        const auto self = shared_from_this();

        return searched(wanted, tongue, true).then([self, wanted, tongue](std::vector<Candidate> found) {
            if (!found.empty() || !wanted.years.from) return talcite::Promise<std::vector<Candidate>>{
                [found = std::move(found)](auto resolve, auto) mutable { resolve(std::move(found)); }};

            return self->searched(wanted, tongue, false);
        });
    }

    // Szczegóły filmu albo serialu — rodzaj mówi kandydat. Serial bierze jeszcze identyfikatory IMDb
    // i TVDB, których jego obiekt sam nie ma.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue tongue) override {
        const auto self = shared_from_this();
        const bool show = one.card.identity.kind == shelf::Kind::series;
        const std::string path = (show ? "/tv/" : "/movie/") + one.id;

        return asked(path, {{"language", tongue.language}, {"append_to_response", show ? "credits,external_ids" : "credits"}})
            .then([self, path, tongue, show](const json::Value& got) -> talcite::Promise<Card> {
                Card made = show ? showed(got) : carded(got);

                if (made.description.has(shelf::Trait::plot) || tongue.fallback.empty() || tongue.fallback == tongue.language)
                    return talcite::Promise<Card>{[made = std::move(made)](auto resolve, auto) mutable { resolve(std::move(made)); }};

                // Z zapasowego tylko zarys i hasło — film i serial mają je pod tymi samymi polami.
                return self->asked(path, {{"language", tongue.fallback}}).then([made = std::move(made)](const json::Value& other) mutable {
                    for (const auto& [trait, field] : {std::pair{shelf::Trait::plot, "overview"}, std::pair{shelf::Trait::tagline, "tagline"}})
                        if (!made.description.has(trait))
                            if (const std::string* said = text_of(other, field)) made.description.set(trait, *said);

                    return made;
                });
            });
    }

    // **Odcinki sezonu** serialu-kandydata. Tytuł i zarys w języku z `Tongue`; tytuł w języku oryginału
    // serialu (`original`, z niego powstaje nazwa na dysku) — drugim zapytaniem, gdy to inny język;
    // zarys, którego brak, z języka zapasowego — trzecim, chyba że ten jest językiem oryginału, a ten
    // już przyszedł. Język oryginału zna karta ze szczegółów; kandydat z samego wyszukiwania też,
    // a kandydat z pamięci — nie: wtedy tytuł oryginalny to tytuł w języku.
    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate show, int season, Tongue tongue) override {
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
        };

        const auto gathered = std::make_shared<Gathered>();

        return asked(path, {{"language", tongue.language}})
            .then([self, path, numbered, language, tongue, gathered](const json::Value& got) -> talcite::Promise<void> {
                gathered->cards = seasoned(got, numbered);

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
                std::vector<Card> made;

                for (auto& [number, card] : gathered->cards) {
                    const auto there = gathered->original.find(number);
                    const std::string& original = there != gathered->original.end() ? there->second.identity.title : card.identity.title;

                    if (!original.empty()) card.description.set(shelf::Trait::original, original);

                    made.push_back(std::move(card));
                }

                return made;
            });
    }

    // **Plakat kandydata** — tylko z hosta obrazów TMDB i tylko przez HTTPS, w wielkości `w780`.
    // Adres przychodzi z kandydata, a kandydat bywa z pamięci na dysku, więc przyjmujemy wyłącznie
    // kształt, który sami dajemy: nasz przedrostek, wielkość i jedną nazwę pliku bez znaków
    // specjalnych. Obraz nie potrzebuje klucza. Czy bajty są obrazem, sprawdza rdzeń.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::optional<std::string> file = filed(one.poster);

        if (!file)
            return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
                reject(std::make_exception_ptr(broken("The poster address does not belong to TMDB.")));
            }};

        talcite::net::Request request;

        request.url.secure = true;
        request.url.host = std::string{image_host};
        request.url.port = 443;
        request.url.target = std::string{poster_path} + *file;

        return pulled(std::move(request)).then([](talcite::net::Response got) { return std::move(got.body); });
    }

private:
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> searched(const shelf::Identity& wanted, const Tongue& tongue,
                                                                   bool yearly) {
        if (wanted.title.empty())
            return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};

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

                made.push_back(Candidate{show ? showed(one) : carded(one), source, std::to_string(*id), pictured(text_of(one, "poster_path"))});
            }

            return made;
        });
    }

    // Klucz z sejfu — raz na źródło, dopóki TMDB go nie odrzuci.
    [[nodiscard]] talcite::Promise<std::string> keyed() {
        {
            const std::lock_guard<std::mutex> held{guard_};

            if (key_) return talcite::Promise<std::string>{[key = *key_](auto resolve, auto) { resolve(key); }};
        }

        const auto self = shared_from_this();

        return vault_.provider().secret(std::string{id()}).then([self](std::optional<std::string> got) {
            if (!got) throw SourceTrouble{SourceTrouble::Why::keyless, "There is no TMDB key."};

            const std::lock_guard<std::mutex> held{self->guard_};

            self->key_ = *got;

            return *got;
        });
    }

    void forgotten() {
        const std::lock_guard<std::mutex> held{guard_};

        key_.reset();
    }

    // Zapytanie do API z kluczem, przez kolejkę; oddaje rozebrany JSON odpowiedzi 200.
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

    // Odpowiedź 200 przez kolejkę (429 i 5xx ponawia sama kolejka): 401 to zły klucz, reszta to
    // zepsuta rozmowa.
    [[nodiscard]] talcite::Promise<talcite::net::Response> pulled(talcite::net::Request request) {
        const auto self = shared_from_this();

        return queue_.pulled(std::move(request)).then([self](talcite::net::Response got) {
            if (got.status == 401) {
                self->forgotten();

                throw SourceTrouble{SourceTrouble::Why::refused, "TMDB refused the key."};
            }

            if (got.status != 200) throw broken("TMDB answered " + std::to_string(got.status) + ".");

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

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<shelf::Vault> vault,
                                      codecs::Json codec, Setting setting) {
    return std::make_shared<Tmdb>(std::move(fetcher), std::move(vault), std::move(codec), setting);
}

}
