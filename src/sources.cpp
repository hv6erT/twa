#include "sources.hpp"

#include <cmath>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <map>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/trouble.hpp"

#include "music.hpp"
#include "options.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The language twa speaks, as TMDB takes it ("pl-PL"); English while none is spoken yet.
std::string spoken_language() {
    std::string code = said::dictionary().code();

    return code.empty() ? std::string{"en-US"} : code;
}

// The titles of the translations of a film or a `series` in `details` of TMDB (`translations`) in
// English and in the language twa speaks (W10a), each once: of a language the one of its own
// country first ("en-US": US), else the first that has one. A translation with an empty title has
// none of its own (the title of the original stands for it).
std::vector<std::string> translated_titles(const tal::json::Value& details, bool series) {
    const std::string own = spoken_language();
    std::vector<std::string> made;
    const tal::json::Value* translations = details.find("translations");
    const tal::json::Value* all = translations != nullptr && translations->kind() == tal::json::Kind::object ? translations->find("translations") : nullptr;

    if (all == nullptr || all->kind() != tal::json::Kind::array) return made;

    for (const std::string& code : {std::string{"en-US"}, own}) {
        const std::string language = code.substr(0, 2);
        const std::string country = code.size() > 3 ? code.substr(3) : std::string{};
        std::string found;

        for (std::size_t at = 0; at < all->size(); ++at) {
            const tal::json::Value& one = all->at(at);
            const tal::json::Value* data = one.find("data");
            const tal::json::Value* title = data != nullptr && data->kind() == tal::json::Kind::object ? data->find(series ? "name" : "title") : nullptr;

            if (title == nullptr || title->kind() != tal::json::Kind::string || title->string().empty()) continue;

            const tal::json::Value* tongue = one.find("iso_639_1");
            const tal::json::Value* land = one.find("iso_3166_1");

            if (tongue == nullptr || tongue->kind() != tal::json::Kind::string || tongue->string() != language) continue;

            if (found.empty()) found = title->string();

            if (land != nullptr && land->kind() == tal::json::Kind::string && land->string() == country) {
                found = title->string();

                break;
            }
        }

        if (!found.empty() && std::find(made.begin(), made.end(), found) == made.end()) made.push_back(std::move(found));
    }

    return made;
}

using tal::json::Kind;
using tal::json::Value;

// How many of the films a search gives are kept, and how many of them are asked for their details
// (the runtime, the dates in every country, the other titles).
constexpr std::size_t kept_found = 5;
constexpr std::size_t detailed_found = 3;

// Of an album: the releases it is named by looked up at most, the titles of its tracks searched
// by at most, and the recordings that search finds.
constexpr std::size_t named_found = 6;
constexpr std::size_t searched_titles = 4;
constexpr std::size_t sought_recordings = 25;

// The error AcoustID gives for a key of an application it does not know.
constexpr std::int64_t invalid_key = 4;

// The last of TMDB's kinds of a release that count as the film coming out: 1 a premiere, 2 a few
// cinemas, 3 the cinemas; 4 and on (the web, discs, television) do not.
constexpr std::int64_t release_in_cinemas = 3;

// How many times an answer "too many" (429) is waited out before the source counts as silent, and
// the wait when the source does not say how long.
constexpr int most_waits = 3;
constexpr std::chrono::milliseconds usual_wait{2000};

// The longest a source may ask to be waited for; one that asks for more is taken to be busy.
constexpr std::chrono::milliseconds longest_wait{120000};

// What Wikidata says a film or a series is (P31): films, short films, films for television; series,
// miniseries, series of anime.
constexpr std::array<std::string_view, 4> film_classes{"Q11424", "Q24862", "Q506240", "Q20650540"};
constexpr std::array<std::string_view, 3> series_classes{"Q5398426", "Q1259759", "Q63952888"};

// The minute as Wikidata's unit of a duration.
constexpr std::string_view minute_unit = "http://www.wikidata.org/entity/Q7727";

// The properties of Wikidata that hold the numbers of a work at other sites, by the kind of the
// number (`Identity::kind`); those of TMDB differ for a film and a series (`wikidata_property`).
constexpr std::array<std::pair<std::string_view, std::string_view>, 11> wikidata_properties{{{"imdb", "P345"},
                                                                                             {"filmweb", "P5032"},
                                                                                             {"letterboxd", "P6127"},
                                                                                             {"rottentomatoes", "P1258"},
                                                                                             {"metacritic", "P1712"},
                                                                                             {"trakt", "P8013"},
                                                                                             {"myanimelist", "P4086"},
                                                                                             {"thetvdb", "P4835"},
                                                                                             {"kinopoisk", "P2603"},
                                                                                             {"allocine", "P1265"},
                                                                                             {"douban", "P4529"}}};

// The property of Wikidata that holds a number of the kind `kind` of a work of the form `form`;
// nothing for a kind it does not hold.
std::string_view wikidata_property(std::string_view kind, Form form) {
    if (kind == "tmdb") return form == Form::series ? "P4983" : "P4947";

    for (const auto& [one, property] : wikidata_properties)
        if (one == kind) return property;

    return {};
}

// The string at `name` in `one`, or empty.
std::string text_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::string ? found->string() : std::string{};
}

// The whole number at `name` in `one`, or none.
std::optional<std::int64_t> number_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    if (found == nullptr) return std::nullopt;

    if (found->kind() == Kind::integer) return found->integer();

    // A fraction is cut to its whole part; one past the bounds of the count (or no number at all)
    // is none, as a cast of it would be undefined.
    constexpr double bound = 9.0e18;

    if (found->kind() == Kind::number && found->number() > -bound && found->number() < bound) return static_cast<std::int64_t>(found->number());

    return std::nullopt;
}

// The length in minutes at `name` in `one`: none without one, or past a day (no telecast is).
std::optional<std::chrono::minutes> minutes_at(const Value& one, std::string_view name) {
    const std::optional<std::int64_t> said = number_at(one, name);

    if (!said || *said <= 0 || *said >= 1440) return std::nullopt;

    return std::chrono::minutes{*said};
}

// The array at `name` in `one`, or none.
const Value* array_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::array ? found : nullptr;
}

// `minutes` as a runtime, none for none or for nothing at all.
std::optional<std::chrono::minutes> runtime_of(std::optional<std::int64_t> minutes) {
    // No film lasts a hundred days; a runtime past it is a mistake of the source, and its
    // milliseconds would leave the bounds of their count.
    constexpr std::int64_t most_minutes = 100 * 24 * 60;

    return minutes && *minutes > 0 && *minutes <= most_minutes ? std::optional<std::chrono::minutes>{std::chrono::minutes{*minutes}} : std::nullopt;
}

// A secret held by a coroutine, wiped from memory when the coroutine ends, however it ends.
class Wiping {
public:
    explicit Wiping(std::string& secret) : secret_(secret) {}

    Wiping(const Wiping&) = delete;
    Wiping& operator=(const Wiping&) = delete;

    // Wipes the secret.
    ~Wiping() { tal::crypto::wipe(secret_); }

private:
    std::string& secret_;
};

// Whether `key` of TMDB is a key of the API v3 (32 hexadecimal digits) rather than a token v4.
bool key_v3(std::string_view key) {
    return key.size() == 32 && std::all_of(key.begin(), key.end(), [](char one) { return std::isxdigit(static_cast<unsigned char>(one)) != 0; });
}


// The series of TVmaze `show` (a show of its answers), with its first date and the runtime of an
// episode; none without a number.
std::optional<Candidate> tvmaze_candidate(const Value& show) {
    const std::optional<std::int64_t> number = number_at(show, "id");

    if (!number) return std::nullopt;

    Candidate made;

    made.source = "tvmaze";
    made.id = std::to_string(*number);
    made.form = Form::series;
    made.title = text_at(show, "name");
    made.years = years_in({text_at(show, "premiered")});
    made.runtime = runtime_of(number_at(show, "runtime"));

    if (!made.runtime) made.runtime = runtime_of(number_at(show, "averageRuntime"));

    if (const Value* image = show.find("image"); image != nullptr && image->kind() == Kind::object) made.thumbnail = text_at(*image, "medium");

    return made;
}

// The anime of AniList `one` (a medium of its answers) when it is of the form `form` (a film for a
// MOVIE, a series for the rest): its titles (English, native, romaji), the year it began, the
// length of an episode or of the film and its cover; none without a number or a title.
std::optional<Candidate> anilist_candidate(const Value& one, Form form) {
    const std::optional<std::int64_t> number = number_at(one, "id");

    if (!number || (text_at(one, "format") == "MOVIE" ? Form::film : Form::series) != form) return std::nullopt;

    Candidate made;
    const Value* titles = one.find("title");

    made.source = "anilist";
    made.id = std::to_string(*number);
    made.form = form;

    if (titles != nullptr) {
        made.title = text_at(*titles, "english");
        made.original = text_at(*titles, "native");

        if (std::string romaji = text_at(*titles, "romaji"); !romaji.empty()) {
            if (made.title.empty()) made.title = romaji;
            else made.others.push_back(std::move(romaji));
        }
    }

    if (const Value* start = one.find("startDate"); start != nullptr)
        if (const std::optional<std::int64_t> year = number_at(*start, "year")) made.years.push_back(static_cast<int>(*year));

    made.runtime = runtime_of(number_at(one, "duration"));

    if (const Value* cover = one.find("coverImage"); cover != nullptr) made.thumbnail = text_at(*cover, "medium");

    if (made.title.empty()) return std::nullopt;

    return made;
}

}

// A request of `method` to the address `address`, which twa builds and which therefore parses;
// one that does not is a fault of twa.
tal::net::Request request_to(std::string address, std::string method) {
    const std::optional<tal::net::Url> url = tal::net::Url::parsed(address);

    if (!url) throw tal::Trouble{tal::Kind::malformed, "An address twa built does not parse: " + address};

    tal::net::Request made;

    made.method = std::move(method);
    made.url = *url;
    made.headers.push_back(tal::net::Header{"User-Agent", std::string{user_agent}});
    made.headers.push_back(tal::net::Header{"Accept", "application/json"});

    return made;
}

// A pace of `per` requests in every `window`, at most `most` of them going at once.
Pacer::Pacer(std::size_t most, std::size_t per, std::chrono::milliseconds window) : most_(std::max<std::size_t>(most, 1)), per_(std::max<std::size_t>(per, 1)), window_(window) {}

// Waits until a request may go: fewer than `most` go, the window holds fewer than `per` started,
// and a wait the source asked for (`hold`) is over. While `most` go it sleeps until one ends
// (`finish`), however long that takes, waking nobody meanwhile. It takes no turn itself (`take`): a
// request given up before it took one holds none.
tal::Task<void> Pacer::turn() {
    for (;;) {
        const auto now = std::chrono::steady_clock::now();

        std::erase_if(started_, [&](std::chrono::steady_clock::time_point one) { return now - one >= window_; });

        auto ready = std::max(now, held_until_);

        if (started_.size() >= per_) ready = std::max(ready, started_.front() + window_);

        if (going_ >= most_) {
            const tal::Pending<void> ended;

            waiting_.push_back(ended);

            tal::Task<void> waited = ended.task();

            co_await std::move(waited);

            continue;
        }

        if (ready <= now) co_return;

        co_await tal::after(std::max(std::chrono::ceil<std::chrono::milliseconds>(ready - now), std::chrono::milliseconds{1}));
    }
}

// Takes the turn of a request when one may go now (`turn`): it counts as going until `finish`.
// False when another took it meanwhile.
bool Pacer::take() {
    const auto now = std::chrono::steady_clock::now();

    std::erase_if(started_, [&](std::chrono::steady_clock::time_point one) { return now - one >= window_; });

    const bool ready = going_ < most_ && held_until_ <= now && started_.size() < per_;

    if (!ready) return false;

    ++going_;
    started_.push_back(now);

    return true;
}

// A request ended: another may go. All those that wait for it wake and the first takes its turn,
// the rest waiting again, so that one given up meanwhile loses no turn for the others.
void Pacer::finish() {
    if (going_ > 0) --going_;

    std::vector<tal::Pending<void>> woken = std::move(waiting_);

    waiting_.clear();

    for (tal::Pending<void>& one : woken) one.settle();
}

// The source asked to wait `much` before the next request.
void Pacer::hold(std::chrono::milliseconds much) { held_until_ = std::max(held_until_, std::chrono::steady_clock::now() + much); }

namespace {

// A request counted as going at its pace while this lives, from the turn it took (`Pacer::take`):
// it ends (`Pacer::finish`) however the request ends, given up with its work too.
struct Going {
    explicit Going(Pacer& on) : pace(on) {}

    Going(const Going&) = delete;
    Going& operator=(const Going&) = delete;

    ~Going() { pace.finish(); }

    Pacer& pace;
};

}

// What `one` to the source gives through `web` at the pace `pace`, read as JSON: an answer "too
// many" (429, or 503 as MusicBrainz says it) waited out as long as the source says (Retry-After, in
// seconds) up to `most_waits` times; 401 and 403 refused, another failure broken, an answer that is
// no JSON malformed.
tal::Task<Value> Source::answered(Web& web, Pacer& pace, tal::net::Request one) const {
    for (int waits = 0;; ++waits) {
        do {
            co_await pace.turn();
        } while (!pace.take());

        tal::net::Response got;
        std::exception_ptr failed;

        {
            const Going going{pace};

            try {
                got = co_await web.fetched(one);
            } catch (...) {
                failed = std::current_exception();
            }
        }

        if (failed) std::rethrow_exception(failed);

        if ((got.status == 429 || got.status == 503) && waits < most_waits) {
            std::chrono::milliseconds wait = usual_wait;

            if (const std::string* after = got.header("Retry-After")) {
                int seconds = 0;
                const auto [end, fault] = std::from_chars(after->data(), after->data() + after->size(), seconds);

                if (fault == std::errc{} && end == after->data() + after->size()) wait = std::chrono::seconds{std::max(seconds, 0)};
            }

            if (wait > longest_wait) throw tal::Trouble{tal::Kind::busy, std::string{id()} + ": " + std::to_string(got.status), one.url.host, got.status};

            pace.hold(wait);

            continue;
        }

        if (got.status == 401 || got.status == 403) throw tal::Trouble{tal::Kind::refused, std::string{id()} + ": " + std::to_string(got.status), one.url.host, got.status};

        if (got.status < 200 || got.status >= 300) throw tal::Trouble{tal::Kind::broken, std::string{id()} + ": " + std::to_string(got.status), one.url.host, got.status};

        try {
            co_return tal::json::parsed(tal::text::of(got.body));
        } catch (const tal::Trouble&) {
        }

        throw tal::Trouble{tal::Kind::malformed, std::string{id()} + ": no JSON", one.url.host};
    }
}

// The film or the series the source knows by `known`, a number of its own or of another source:
// none for a source that is not asked by numbers.
tal::Task<std::vector<Candidate>> Source::identified(Form, Identity) { co_return std::vector<Candidate>{}; }

// Whether the source finds a work by a number of the kind `kind` (`identified`): none by default.
bool Source::knows(std::string_view) const { return false; }

// The details of the film or the series the source knows by `known`: unsupported by a source that
// gives no details.
tal::Task<std::vector<Details>> Source::described(Form, Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no details"};
    co_return std::vector<Details>{};
}

// The episodes of the series the source knows by `known`: unsupported by a source that knows no
// series.
tal::Task<std::vector<Telecast>> Source::telecasts(Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no episodes"};
    co_return std::vector<Telecast>{};
}

// The posters of the film or the series the source knows by `known`: unsupported by a source
// without pictures.
tal::Task<std::vector<Poster>> Source::posters(Form, Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no posters"};
    co_return std::vector<Poster>{};
}

// The releases of an album the source finds by its artist and title (`asked`): unsupported by a
// source of films.
tal::Task<std::vector<AlbumRelease>> Source::releases(AlbumAsked) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no albums"};
    co_return std::vector<AlbumRelease>{};
}

// The release of the source's own number `id`: unsupported by a source of films.
tal::Task<std::optional<AlbumRelease>> Source::released(std::string) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no albums"};
    co_return std::nullopt;
}

// The releases of a group of releases, with their tracks: unsupported but by a source of albums.
tal::Task<std::vector<AlbumRelease>> Source::editions(std::string) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no albums"};
    co_return std::vector<AlbumRelease>{};
}

// The backgrounds of the film or the series the source knows by `known`: unsupported by a source
// without pictures.
tal::Task<std::vector<Poster>> Source::backdrops(Form, Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no backdrops"};
    co_return std::vector<Poster>{};
}

// The covers of the release or the group of releases the source knows by `known`: unsupported by
// a source without covers.
tal::Task<std::vector<Poster>> Source::covers(Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no covers"};
    co_return std::vector<Poster>{};
}

// What the source offers besides finding works (`sought`, `identified`): nothing, unless it says.
bool Source::offers(Offering) const { return false; }

// The numbers of the film the source knows by `known` and of the collection of films it belongs
// to: unsupported by a source without collections.
tal::Task<Collected> Source::collected(Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no collections"};
    co_return Collected{};
}

// The collection of films numbered `id` with its parts: unsupported by a source without
// collections.
tal::Task<std::optional<FilmCollection>> Source::collection(std::string) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no collections"};
    co_return std::nullopt;
}

// The name of the person the source knows by `person`: unsupported by a source without people.
tal::Task<std::string> Source::person_named(Identity) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no people"};
    co_return std::string{};
}

// The studio albums of the artist `artist`: unsupported but by a source of albums.
tal::Task<std::vector<StudioAlbum>> Source::discography(std::string) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no albums"};
    co_return std::vector<StudioAlbum>{};
}

// The recordings the source hears in `print`: unsupported by a source that does not listen.
tal::Task<std::vector<Heard>> Source::heard(Fingerprint) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": does not listen"};
    co_return std::vector<Heard>{};
}

// The editions of the book `asked` the source knows: unsupported by a source that knows no books.
tal::Task<std::vector<BookEdition>> Source::books(BookAsked) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no books"};
    co_return std::vector<BookEdition>{};
}

// The series of comics of the name `series` the source knows: unsupported by a source that knows no
// comics.
tal::Task<std::vector<ComicEdition>> Source::comics(std::string) {
    throw tal::Trouble{tal::Kind::unsupported, std::string{id()} + ": no comics"};
    co_return std::vector<ComicEdition>{};
}

// TMDB offers the details, episodes, posters and backgrounds of films and series, their
// collections and the names of people.
bool TmdbSource::offers(Offering what) const {
    return what == Offering::details || what == Offering::telecasts || what == Offering::posters || what == Offering::backdrops || what == Offering::collections || what == Offering::people;
}

// TMDB through `web`, with the key the system keeps in `secrets`: up to 40 requests a second, four
// at once.
TmdbSource::TmdbSource(tal::Port<Web> web, tal::Port<tal::Secrets> secrets) : web_(std::move(web)), secrets_(std::move(secrets)), pace_(4, 40, std::chrono::milliseconds{1000}) {}

// A request of `target` (a path of the API v3 with its query) with `key`: in the query as api_key
// for a key v3, as a bearer for a token v4; the answers in the language twa speaks.
tal::net::Request TmdbSource::request(std::string_view key, std::string target) const {
    const bool v3 = key_v3(key);
    const char joiner = target.find('?') == std::string::npos ? '?' : '&';

    target += joiner + std::string{"language="} + spoken_language() + (v3 ? "&api_key=" + std::string{key} : std::string{});

    tal::net::Request made = request_to("https://api.themoviedb.org/3" + target);

    if (!v3) made.headers.push_back(tal::net::Header{"Authorization", "Bearer " + std::string{key}});

    return made;
}

// The request that checks `key` with TMDB before it is kept: the authentication of the API, which
// answers 200 for a key that works and 401 for one that does not.
tal::net::Request TmdbSource::checking(std::string_view key) {
    const bool v3 = key_v3(key);
    tal::net::Request made = request_to("https://api.themoviedb.org/3/authentication" + (v3 ? "?api_key=" + std::string{key} : std::string{}));

    if (!v3) made.headers.push_back(tal::net::Header{"Authorization", "Bearer " + std::string{key}});

    return made;
}

// The films or the series TMDB finds for `asked` (of its year when it has one, every year when
// that finds nothing), the first `detailed_found` of them with their runtime, the dates of their
// release in every country and their other titles. Without a key it is
// refused, as TMDB answers nothing without one. The key is wiped from memory once it was used.
tal::Task<std::vector<Candidate>> TmdbSource::sought(Query asked) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    const bool series = asked.form == Form::series;
    const std::string searched = std::string{series ? "/search/tv" : "/search/movie"} + "?include_adult=false&query=" + query_encoded(asked.title);
    Value found = asked.year ? co_await answered(*web_, pace_, request(*key, searched + (series ? "&first_air_date_year=" : "&year=") + std::to_string(*asked.year))) : Value{};
    const Value* dated = array_at(found, "results");

    if (!asked.year || dated == nullptr || dated->size() == 0) found = co_await answered(*web_, pace_, request(*key, searched));

    std::vector<Candidate> made;

    if (const Value* results = array_at(found, "results"))
        for (std::size_t at = 0; at < results->size() && made.size() < kept_found; ++at)
            if (Candidate candidate = found_in(results->at(at), asked.form); !candidate.id.empty()) made.push_back(std::move(candidate));

    for (std::size_t at = 0; at < made.size() && at < detailed_found; ++at) {
        tal::Task<Candidate> asking = detailed(*key, made[at]);

        made[at] = co_await std::move(asking);
    }

    co_return made;
}

// The film or the series TMDB knows by `known`: its own number ("tmdb") asked for at once, a number
// of IMDb ("imdb") found first; each in detail. Nothing for another kind of number or for one TMDB
// does not know; refused without a key.
tal::Task<std::vector<Candidate>> TmdbSource::identified(Form form, Identity known) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});
    std::vector<Candidate> made;

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    if (known.id.empty()) co_return made;

    const Wiping forgotten{*key};
    Candidate one;

    one.source = "tmdb";
    one.form = form;

    if (known.kind == "tmdb") {
        one.id = known.id;
    } else if (known.kind == "imdb") {
        const Value found = co_await answered(*web_, pace_, request(*key, "/find/" + query_encoded(known.id) + "?external_source=imdb_id"));
        const Value* results = array_at(found, form == Form::series ? "tv_results" : "movie_results");

        if (results == nullptr || results->size() == 0) co_return made;

        one = found_in(results->at(0), form);
    }

    if (one.id.empty()) co_return made;

    tal::Task<Candidate> asking = detailed(*key, std::move(one));

    made.push_back(co_await std::move(asking));

    co_return made;
}

// TMDB finds a work by its own number and by one of IMDb.
bool TmdbSource::knows(std::string_view kind) const { return kind == "tmdb" || kind == "imdb"; }

// A film or a series of the form `form` as a search of TMDB (or its details) gives it: its number,
// its titles, the year of its release and its poster; no number for what is not one.
Candidate TmdbSource::found_in(const Value& one, Form form) {
    const bool series = form == Form::series;
    const std::optional<std::int64_t> number = number_at(one, "id");
    Candidate made;

    if (!number) return made;

    made.source = "tmdb";
    made.id = std::to_string(*number);
    made.form = form;
    made.title = text_at(one, series ? "name" : "title");
    made.original = text_at(one, series ? "original_name" : "original_title");
    made.years = years_in({text_at(one, series ? "first_air_date" : "release_date")});

    if (const std::string poster = text_at(one, "poster_path"); !poster.empty()) made.thumbnail = "https://image.tmdb.org/t/p/w92" + poster;

    return made;
}

// The number at TMDB of the film or the series (`form`) known by `known`: its own, or found by
// its number of IMDb with `key`; empty for another kind of number or one TMDB does not know.
tal::Task<std::string> TmdbSource::numbered(std::string key, Form form, Identity known) {
    const Wiping forgotten{key};

    if (known.kind == "tmdb") co_return known.id;

    if (known.kind != "imdb" || known.id.empty()) co_return std::string{};

    const Value found = co_await answered(*web_, pace_, request(key, "/find/" + query_encoded(known.id) + "?external_source=imdb_id"));
    const Value* results = array_at(found, form == Form::series ? "tv_results" : "movie_results");

    if (results == nullptr || results->size() == 0) co_return std::string{};

    const std::optional<std::int64_t> number = number_at(results->at(0), "id");

    co_return number ? std::to_string(*number) : std::string{};
}

// What TMDB says of the film or the series known by `known`, in Polish: its titles, years and
// runtime (`detailed`), who directed it (the crew's directors; for a series who created it), its
// genres, what it is about and its numbers at IMDb and Wikidata. Refused without a key.
tal::Task<std::vector<Details>> TmdbSource::described(Form form, Identity known) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    const std::string id = co_await numbered(*key, form, known);
    std::vector<Details> made;

    if (id.empty()) co_return made;

    const bool series = form == Form::series;
    const Value got = co_await answered(*web_, pace_, request(*key, std::string{series ? "/tv/" : "/movie/"} + id + "?append_to_response=credits,external_ids"));
    Details one;

    one.film = found_in(got, form);
    one.film.runtime = series ? std::nullopt : runtime_of(number_at(got, "runtime"));
    one.plot = text_at(got, "overview");

    if (const Value* genres = array_at(got, "genres"))
        for (std::size_t at = 0; at < genres->size(); ++at)
            if (std::string name = text_at(genres->at(at), "name"); !name.empty()) one.genres.push_back(std::move(name));

    if (series) {
        if (const Value* creators = array_at(got, "created_by"))
            for (std::size_t at = 0; at < creators->size(); ++at)
                if (std::string name = text_at(creators->at(at), "name"); !name.empty()) one.directors.push_back(std::move(name));
    } else if (const Value* credits = got.find("credits"); credits != nullptr) {
        if (const Value* crew = array_at(*credits, "crew"))
            for (std::size_t at = 0; at < crew->size(); ++at)
                if (text_at(crew->at(at), "job") == "Director")
                    if (std::string name = text_at(crew->at(at), "name"); !name.empty() && std::find(one.directors.begin(), one.directors.end(), name) == one.directors.end())
                        one.directors.push_back(std::move(name));
    }

    one.known.push_back(Identity{"tmdb", one.film.id.empty() ? id : one.film.id});

    if (const Value* external = got.find("external_ids"); external != nullptr) {
        if (std::string imdb = text_at(*external, "imdb_id"); !imdb.empty()) one.known.push_back(Identity{"imdb", std::move(imdb)});

        if (std::string wikidata = text_at(*external, "wikidata_id"); !wikidata.empty()) one.known.push_back(Identity{"wikidata", std::move(wikidata)});
    }

    made.push_back(std::move(one));

    co_return made;
}

// The episodes of the series known by `known`, as TMDB gives them season by season (the specials
// as season 0), with their lengths and the days they were first aired where it has them; a season TMDB does not give stands as one
// telecast numbered 0, a season whose episodes are unknown, so that the seasons that came are
// kept. Refused without a key.
tal::Task<std::vector<Telecast>> TmdbSource::telecasts(Identity known) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    const std::string id = co_await numbered(*key, Form::series, known);
    std::vector<Telecast> made;

    if (id.empty()) co_return made;

    const Value show = co_await answered(*web_, pace_, request(*key, "/tv/" + id));
    std::vector<std::int64_t> seasons;

    if (const Value* all = array_at(show, "seasons"))
        for (std::size_t at = 0; at < all->size(); ++at)
            if (const std::optional<std::int64_t> number = number_at(all->at(at), "season_number")) seasons.push_back(*number);

    for (const std::int64_t season : seasons) {
        Value got;

        try {
            got = co_await answered(*web_, pace_, request(*key, "/tv/" + id + "/season/" + std::to_string(season)));
        } catch (const tal::Trouble&) {
            made.push_back(Telecast{static_cast<int>(season), 0, {}, std::nullopt});

            continue;
        }

        if (const Value* episodes = array_at(got, "episodes"))
            for (std::size_t at = 0; at < episodes->size(); ++at)
                if (const std::optional<std::int64_t> number = number_at(episodes->at(at), "episode_number"))
                    made.push_back(Telecast{static_cast<int>(season), static_cast<int>(*number), text_at(episodes->at(at), "name"), minutes_at(episodes->at(at), "runtime"),
                                            day_read(text_at(episodes->at(at), "air_date"))});
    }

    co_return made;
}

// The posters TMDB has of the film or the series known by `known` (`imaged`): small for choosing,
// 185 wide, and large for keeping, 780 wide.
tal::Task<std::vector<Poster>> TmdbSource::posters(Form form, Identity known) { co_return co_await imaged(form, known, "posters", "w185", "w780"); }

// The backgrounds TMDB has of the film or the series known by `known` (`imaged`): small, 300 wide,
// and large for keeping, 1280 wide.
tal::Task<std::vector<Poster>> TmdbSource::backdrops(Form form, Identity known) { co_return co_await imaged(form, known, "backdrops", "w300", "w1280"); }

// The number at TMDB of the film known by `known` and of the collection it belongs to (none when
// it belongs to none, both none when TMDB does not know it). Refused without a key.
tal::Task<Collected> TmdbSource::collected(Identity known) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    Collected made;

    made.film = co_await numbered(*key, Form::film, known);

    if (made.film.empty()) co_return made;

    const Value got = co_await answered(*web_, pace_, request(*key, "/movie/" + made.film));

    if (const Value* belongs = got.find("belongs_to_collection"); belongs != nullptr && belongs->kind() == Kind::object)
        if (const std::optional<std::int64_t> number = number_at(*belongs, "id")) made.collection = std::to_string(*number);

    co_return made;
}

// The name TMDB gives the person IMDb numbers `person` ("nm0000338"); none for a person it does not
// know, or another kind of number. Refused without a key.
tal::Task<std::string> TmdbSource::person_named(Identity person) {
    if (person.kind != "imdb" || !person.id.starts_with("nm")) co_return std::string{};

    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    const Value found = co_await answered(*web_, pace_, request(*key, "/find/" + query_encoded(person.id) + "?external_source=imdb_id"));
    const Value* results = array_at(found, "person_results");

    if (results == nullptr || results->size() == 0) co_return std::string{};

    co_return text_at(results->at(0), "name");
}

// The collection numbered `id` at TMDB, its name and its parts (their numbers, titles, days of
// release and votes) in TMDB's order; none when TMDB does not know it. Refused without a key.
tal::Task<std::optional<FilmCollection>> TmdbSource::collection(std::string id) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    Value got;

    try {
        got = co_await answered(*web_, pace_, request(*key, "/collection/" + query_encoded(id)));
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::broken || why.code() != 404) throw;

        co_return std::nullopt;
    }

    FilmCollection made;

    made.id = id;
    made.name = text_at(got, "name");

    if (const Value* parts = array_at(got, "parts"))
        for (std::size_t at = 0; at < parts->size(); ++at) {
            const Value& each = parts->at(at);
            const std::optional<std::int64_t> number = number_at(each, "id");

            if (!number) continue;

            CollectionPart part;

            part.id = std::to_string(*number);
            part.title = text_at(each, "title");
            part.released = day_read(text_at(each, "release_date"));

            if (const Value* average = each.find("vote_average"); average != nullptr && (average->kind() == Kind::number || average->kind() == Kind::integer))
                part.rating = average->kind() == Kind::number ? average->number() : static_cast<double>(average->integer());

            if (const std::optional<std::int64_t> votes = number_at(each, "vote_count"); votes && *votes > 0) part.votes = static_cast<std::uint32_t>(std::min<std::int64_t>(*votes, 0xFFFFFFFF));

            made.parts.push_back(std::move(part));
        }

    co_return made;
}

// The pictures of `kind` ("posters", "backdrops") TMDB has of the film or the series known by
// `known`: those in the language twa speaks first, then those without words, then those in
// English, each kind in TMDB's own order; each in the sizes `small` and `large`. Refused without
// a key.
tal::Task<std::vector<Poster>> TmdbSource::imaged(Form form, Identity known, std::string_view kind, std::string_view small, std::string_view large) {
    std::optional<std::string> key = co_await secrets_->read(std::string{tmdb_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "tmdb: no key"};

    const Wiping forgotten{*key};
    const std::string id = co_await numbered(*key, form, known);
    std::vector<Poster> made;

    if (id.empty()) co_return made;

    const Value got = co_await answered(*web_, pace_, request(*key, std::string{form == Form::series ? "/tv/" : "/movie/"} + id + "/images?include_image_language=" + spoken_language().substr(0, 2) + ",null,en"));

    if (const Value* all = array_at(got, kind))
        for (std::size_t at = 0; at < all->size(); ++at) {
            const Value& one = all->at(at);
            const std::string path = text_at(one, "file_path");

            if (path.empty()) continue;

            made.push_back(Poster{"https://image.tmdb.org/t/p/" + std::string{small} + path, "https://image.tmdb.org/t/p/" + std::string{large} + path, text_at(one, "iso_639_1"),
                                  static_cast<int>(number_at(one, "width").value_or(0)), static_cast<int>(number_at(one, "height").value_or(0))});
        }

    const std::string own = spoken_language().substr(0, 2);
    const auto rank = [&own](const Poster& one) { return one.language == own ? 0 : one.language.empty() ? 1 : one.language == "en" ? 2 : 3; };

    std::stable_sort(made.begin(), made.end(), [&rank](const Poster& one, const Poster& other) { return rank(one) < rank(other); });

    co_return made;
}

// `one` with what TMDB says of it in detail: the runtime (of an episode, for a series, with the
// count of its episodes), the dates it came out in cinemas in every country (premieres and
// releases in cinemas; not those on discs, on the web or on television, which come years later)
// and every other title, the English one and the one in the language twa speaks among them
// (`translated_titles`); its titles, year and poster too where `one` has none yet.
tal::Task<Candidate> TmdbSource::detailed(std::string key, Candidate one) {
    const Wiping forgotten{key};
    const bool series = one.form == Form::series;
    const Value got = co_await answered(*web_, pace_, request(key, std::string{series ? "/tv/" : "/movie/"} + one.id + "?append_to_response=" + (series ? "alternative_titles,translations" : "release_dates,alternative_titles,translations")));
    std::vector<std::string> dates;

    if (one.title.empty()) {
        const Candidate own = found_in(got, one.form);

        one.title = own.title;
        one.original = own.original;
        one.years = own.years;
        one.thumbnail = own.thumbnail;
    }

    if (series) {
        if (const Value* runs = array_at(got, "episode_run_time"); runs != nullptr && runs->size() > 0 && runs->at(0).kind() == Kind::integer) one.runtime = runtime_of(runs->at(0).integer());

        if (const std::optional<std::int64_t> many = number_at(got, "number_of_episodes"); many && *many > 0 && *many < 100000) one.episodes = static_cast<int>(*many);
    } else {
        one.runtime = runtime_of(number_at(got, "runtime"));
    }

    if (const Value* releases = got.find("release_dates"); releases != nullptr)
        if (const Value* countries = array_at(*releases, "results"))
            for (std::size_t at = 0; at < countries->size(); ++at)
                if (const Value* each = array_at(countries->at(at), "release_dates"))
                    for (std::size_t date = 0; date < each->size(); ++date)
                        if (number_at(each->at(date), "type").value_or(release_in_cinemas) <= release_in_cinemas) dates.push_back(text_at(each->at(date), "release_date"));

    std::vector<int> years = years_in(dates);

    for (const int year : one.years)
        if (std::find(years.begin(), years.end(), year) == years.end()) years.push_back(year);

    std::sort(years.begin(), years.end());
    one.years = std::move(years);

    if (const Value* alternative = got.find("alternative_titles"); alternative != nullptr)
        if (const Value* titles = array_at(*alternative, series ? "results" : "titles"))
            for (std::size_t at = 0; at < titles->size(); ++at)
                if (std::string title = text_at(titles->at(at), "title"); !title.empty()) one.others.push_back(std::move(title));

    for (std::string title : translated_titles(got, series))
        if (title != one.title && title != one.original && std::find(one.others.begin(), one.others.end(), title) == one.others.end()) one.others.push_back(std::move(title));

    co_return one;
}

// Wikidata through `web`: one request at a time, five a second.
WikidataSource::WikidataSource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 5, std::chrono::milliseconds{1000}) {}

// The films or the series Wikidata knows by the name in `asked`: the items its search finds, those
// that are films or series of the form asked, each with its labels in Polish and English, its
// title, its other names, every date of its publication and its duration in minutes.
tal::Task<std::vector<Candidate>> WikidataSource::sought(Query asked) {
    const Value found = co_await answered(*web_, pace_,
                                          request_to("https://www.wikidata.org/w/api.php?action=wbsearchentities&format=json&type=item&language=pl&uselang=pl&limit=7&search=" + query_encoded(asked.title)));
    std::vector<std::string> ids;

    if (const Value* search = array_at(found, "search"))
        for (std::size_t at = 0; at < search->size(); ++at)
            if (std::string id = text_at(search->at(at), "id"); !id.empty()) ids.push_back(std::move(id));

    tal::Task<std::vector<Candidate>> reading = entities(std::move(ids), asked.form);

    co_return co_await std::move(reading);
}

// The film or the series Wikidata knows by `known`: the item of its own number ("Q…"), the item of
// an article of Wikipedia ("pl:Title", by the link of the article), or the item that holds a number
// of another site (`wikidata_property`: IMDb, TMDB, Filmweb, Letterboxd…), found by its statement;
// nothing for another kind of number.
tal::Task<std::vector<Candidate>> WikidataSource::identified(Form form, Identity known) {
    std::vector<std::string> ids;

    if (known.id.empty()) co_return std::vector<Candidate>{};

    if (known.kind == "wikidata") {
        ids.push_back(known.id);
    } else if (known.kind == "wikipedia") {
        const std::size_t colon = known.id.find(':');

        if (colon == std::string::npos) co_return std::vector<Candidate>{};

        const Value found = co_await answered(*web_, pace_,
                                              request_to("https://www.wikidata.org/w/api.php?action=wbgetentities&format=json&props=info&sites=" +
                                                         query_encoded(known.id.substr(0, colon) + "wiki") + "&titles=" + query_encoded(known.id.substr(colon + 1))));
        const Value* entities = found.find("entities");

        if (entities != nullptr && entities->kind() == Kind::object)
            for (const std::string& id : entities->names())
                if (!id.empty() && id.front() == 'Q') ids.push_back(id);
    } else {
        const std::string_view property = wikidata_property(known.kind, form);

        if (property.empty()) co_return std::vector<Candidate>{};

        const Value found = co_await answered(*web_, pace_,
                                              request_to("https://www.wikidata.org/w/api.php?action=query&format=json&list=search&srlimit=3&srsearch=" +
                                                         query_encoded("haswbstatement:" + std::string{property} + "=" + known.id)));
        const Value* query = found.find("query");
        const Value* search = query != nullptr ? array_at(*query, "search") : nullptr;

        if (search != nullptr)
            for (std::size_t at = 0; at < search->size(); ++at)
                if (std::string id = text_at(search->at(at), "title"); !id.empty()) ids.push_back(std::move(id));
    }

    tal::Task<std::vector<Candidate>> reading = entities(std::move(ids), form);

    co_return co_await std::move(reading);
}

// Wikidata finds a work by its own number, by an article of Wikipedia and by the numbers of the
// sites it keeps (`wikidata_property`).
bool WikidataSource::knows(std::string_view kind) const { return kind == "wikidata" || kind == "wikipedia" || !wikidata_property(kind, Form::film).empty(); }

// The items `ids` of Wikidata that are films or series of the form `form`, in the order of `ids`:
// each with its labels in Polish and English, its title, its other names, every date of its
// publication, its duration in minutes and its numbers at IMDb and TMDB.
tal::Task<std::vector<Candidate>> WikidataSource::entities(std::vector<std::string> ids, Form form) {
    std::string listed;

    for (const std::string& id : ids) listed += (listed.empty() ? "" : "%7C") + id;

    if (listed.empty()) co_return std::vector<Candidate>{};

    const Value items = co_await answered(*web_, pace_, request_to("https://www.wikidata.org/w/api.php?action=wbgetentities&format=json&props=labels%7Caliases%7Cclaims&languages=pl%7Cen&ids=" + listed));
    const Value* entities = items.find("entities");
    std::vector<Candidate> made;

    if (entities == nullptr || entities->kind() != Kind::object) co_return made;

    const auto claims_of = [](const Value& entity, std::string_view property) -> const Value* {
        const Value* claims = entity.find("claims");

        return claims != nullptr ? array_at(*claims, property) : nullptr;
    };
    const auto value_of = [](const Value& claim) -> const Value* {
        const Value* snak = claim.find("mainsnak");
        const Value* data = snak != nullptr ? snak->find("datavalue") : nullptr;

        return data != nullptr ? data->find("value") : nullptr;
    };

    for (const std::string& id : ids) {
        const Value* held = entities->find(id);

        if (held == nullptr) continue;

        const Value& entity = *held;
        std::optional<Form> kind_of;

        if (const Value* classes = claims_of(entity, "P31"))
            for (std::size_t at = 0; at < classes->size(); ++at)
                if (const Value* value = value_of(classes->at(at))) {
                    const std::string kind = text_at(*value, "id");

                    if (std::find(film_classes.begin(), film_classes.end(), kind) != film_classes.end()) kind_of = Form::film;

                    if (std::find(series_classes.begin(), series_classes.end(), kind) != series_classes.end()) kind_of = Form::series;
                }

        if (!kind_of || *kind_of != form) continue;

        Candidate candidate;
        const Value* labels = entity.find("labels");

        candidate.source = "wikidata";
        candidate.id = id;
        candidate.form = form;

        if (labels != nullptr) {
            for (const char* language : {"pl", "en"})
                if (const Value* label = labels->find(language); label != nullptr && candidate.title.empty()) candidate.title = text_at(*label, "value");

            if (const Value* english = labels->find("en"); english != nullptr && text_at(*english, "value") != candidate.title) candidate.others.push_back(text_at(*english, "value"));
        }

        if (const Value* titles = claims_of(entity, "P1476"); titles != nullptr && titles->size() > 0)
            if (const Value* value = value_of(titles->at(0))) candidate.original = text_at(*value, "text");

        if (const Value* aliases = entity.find("aliases"); aliases != nullptr && aliases->kind() == Kind::object)
            for (const std::string& language : aliases->names())
                if (const Value* names = array_at(*aliases, language))
                    for (std::size_t at = 0; at < names->size(); ++at) candidate.others.push_back(text_at(names->at(at), "value"));

        std::vector<std::string> dates;

        if (const Value* published = claims_of(entity, "P577"))
            for (std::size_t at = 0; at < published->size(); ++at)
                if (const Value* value = value_of(published->at(at))) {
                    std::string time = text_at(*value, "time");

                    if (!time.empty() && (time.front() == '+' || time.front() == '-')) time.erase(0, 1);

                    dates.push_back(std::move(time));
                }

        candidate.years = years_in(dates);

        if (const Value* durations = claims_of(entity, "P2047"); durations != nullptr && durations->size() > 0)
            if (const Value* value = value_of(durations->at(0)); value != nullptr && text_at(*value, "unit") == minute_unit) {
                const std::string amount = text_at(*value, "amount");
                double minutes = 0;

                if (std::sscanf(amount.c_str(), "%lf", &minutes) == 1) candidate.runtime = runtime_of(static_cast<std::int64_t>(std::llround(minutes)));
            }

        for (const auto& [kind, property] : {std::pair{std::string_view{"imdb"}, std::string_view{"P345"}}, std::pair{std::string_view{"tmdb"}, wikidata_property("tmdb", form)}})
            if (const Value* claims = claims_of(entity, property); claims != nullptr && claims->size() > 0)
                if (const Value* value = value_of(claims->at(0)); value != nullptr && value->kind() == Kind::string && !value->string().empty())
                    candidate.numbers.push_back(Identity{std::string{kind}, value->string()});

        if (!candidate.title.empty()) made.push_back(std::move(candidate));
    }

    co_return made;
}

// TVmaze offers the episodes of series.
bool TvmazeSource::offers(Offering what) const { return what == Offering::telecasts; }

// TVmaze through `web`: twenty requests in ten seconds, two at once.
TvmazeSource::TvmazeSource(tal::Port<Web> web) : web_(std::move(web)), pace_(2, 20, std::chrono::milliseconds{10000}) {}

// The series TVmaze finds by the name in `asked`, each with its first date and the runtime of an
// episode; TVmaze knows no films, so a film asked for finds nothing.
tal::Task<std::vector<Candidate>> TvmazeSource::sought(Query asked) {
    if (asked.form != Form::series) co_return std::vector<Candidate>{};

    const Value found = co_await answered(*web_, pace_, request_to("https://api.tvmaze.com/search/shows?q=" + query_encoded(asked.title)));
    std::vector<Candidate> made;

    if (found.kind() != Kind::array) co_return made;

    for (std::size_t at = 0; at < found.size() && made.size() < kept_found; ++at) {
        const Value* show = found.at(at).kind() == Kind::object ? found.at(at).find("show") : nullptr;

        if (show == nullptr) continue;

        if (std::optional<Candidate> candidate = tvmaze_candidate(*show)) made.push_back(std::move(*candidate));
    }

    co_return made;
}

// The series TVmaze knows by `known`: its own number, or one of IMDb or of TheTVDB looked up; none
// for a film, for another kind of number or for one TVmaze does not know.
tal::Task<std::vector<Candidate>> TvmazeSource::identified(Form form, Identity known) {
    std::vector<Candidate> made;
    std::string target;

    if (form != Form::series || known.id.empty()) co_return made;

    if (known.kind == "tvmaze") target = "/shows/" + query_encoded(known.id);
    else if (known.kind == "imdb" || known.kind == "thetvdb") target = "/lookup/shows?" + known.kind + "=" + query_encoded(known.id);
    else co_return made;

    Value show;

    try {
        show = co_await answered(*web_, pace_, request_to("https://api.tvmaze.com" + target));
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::broken || why.code() != 404) throw;
    }

    if (std::optional<Candidate> candidate = show.kind() == Kind::object ? tvmaze_candidate(show) : std::nullopt) made.push_back(std::move(*candidate));

    co_return made;
}

// TVmaze finds a series by its own number and by one of IMDb or of TheTVDB.
bool TvmazeSource::knows(std::string_view kind) const { return kind == "tvmaze" || kind == "imdb" || kind == "thetvdb"; }

// The episodes of the series TVmaze knows by `known`: its own number, or one of IMDb looked up;
// the specials as season 0 numbered in their order; with their lengths where it has them.
tal::Task<std::vector<Telecast>> TvmazeSource::telecasts(Identity known) {
    std::string id;

    if (known.kind == "tvmaze") {
        id = known.id;
    } else if (known.kind == "imdb" && !known.id.empty()) {
        const Value show = co_await answered(*web_, pace_, request_to("https://api.tvmaze.com/lookup/shows?imdb=" + query_encoded(known.id)));

        if (const std::optional<std::int64_t> number = number_at(show, "id")) id = std::to_string(*number);
    }

    std::vector<Telecast> made;

    if (id.empty()) co_return made;

    const Value got = co_await answered(*web_, pace_, request_to("https://api.tvmaze.com/shows/" + query_encoded(id) + "/episodes?specials=1"));
    int special = 0;

    if (got.kind() == Kind::array)
        for (std::size_t at = 0; at < got.size(); ++at) {
            const Value& one = got.at(at);
            const std::optional<std::int64_t> season = number_at(one, "season");
            const std::optional<std::int64_t> number = number_at(one, "number");
            const bool extra = text_at(one, "type") == "significant_special" || text_at(one, "type") == "insignificant_special" || !number;

            if (!season) continue;

            if (extra) made.push_back(Telecast{0, ++special, text_at(one, "name"), minutes_at(one, "runtime")});
            else made.push_back(Telecast{static_cast<int>(*season), static_cast<int>(*number), text_at(one, "name"), minutes_at(one, "runtime")});
        }

    co_return made;
}

// AniList through `web`: thirty requests a minute, one at once.
AnilistSource::AnilistSource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 30, std::chrono::milliseconds{60000}) {}

// The anime AniList finds by the name in `asked`, of the form asked: a film for a MOVIE, a series
// for the rest; each with its titles (romaji, English, native), the year it began and the length of
// an episode, or of the film.
tal::Task<std::vector<Candidate>> AnilistSource::sought(Query asked) {
    Value variables = Value::object();
    Value body = Value::object();

    variables.put("search", asked.title);
    body.put("query", "query($search:String){Page(perPage:5){media(search:$search,type:ANIME){id format title{romaji english native} startDate{year} duration coverImage{medium}}}}");
    body.put("variables", std::move(variables));

    tal::net::Request request = request_to("https://graphql.anilist.co", "POST");

    request.headers.push_back(tal::net::Header{"Content-Type", "application/json"});
    request.body = tal::bytes(tal::json::written(body));

    const Value found = co_await answered(*web_, pace_, std::move(request));
    const Value* data = found.find("data");
    const Value* page = data != nullptr ? data->find("Page") : nullptr;
    const Value* media = page != nullptr ? array_at(*page, "media") : nullptr;
    std::vector<Candidate> made;

    if (media == nullptr) co_return made;

    for (std::size_t at = 0; at < media->size(); ++at)
        if (std::optional<Candidate> candidate = anilist_candidate(media->at(at), asked.form)) made.push_back(std::move(*candidate));

    co_return made;
}

// The anime AniList knows by `known`: its own number, or one of MyAnimeList; none of another form,
// for another kind of number or for one AniList does not know.
tal::Task<std::vector<Candidate>> AnilistSource::identified(Form form, Identity known) {
    std::vector<Candidate> made;
    const std::optional<std::int64_t> number = known.id.empty() || !std::all_of(known.id.begin(), known.id.end(), [](char one) { return one >= '0' && one <= '9'; }) || known.id.size() > 9
                                                   ? std::nullopt
                                                   : std::optional<std::int64_t>{std::stoll(known.id)};

    if (!number || (known.kind != "anilist" && known.kind != "myanimelist")) co_return made;

    const std::string field = known.kind == "anilist" ? "id" : "idMal";
    Value variables = Value::object();
    Value body = Value::object();

    variables.put("id", *number);
    body.put("query", "query($id:Int){Media(" + field + ":$id,type:ANIME){id format title{romaji english native} startDate{year} duration coverImage{medium}}}");
    body.put("variables", std::move(variables));

    tal::net::Request request = request_to("https://graphql.anilist.co", "POST");

    request.headers.push_back(tal::net::Header{"Content-Type", "application/json"});
    request.body = tal::bytes(tal::json::written(body));

    Value found;

    try {
        found = co_await answered(*web_, pace_, std::move(request));
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::broken || why.code() != 404) throw;
    }

    const Value* data = found.find("data");
    const Value* one = data != nullptr ? data->find("Media") : nullptr;

    if (one != nullptr && one->kind() == Kind::object)
        if (std::optional<Candidate> candidate = anilist_candidate(*one, form)) made.push_back(std::move(*candidate));

    co_return made;
}

// AniList finds an anime by its own number and by one of MyAnimeList.
bool AnilistSource::knows(std::string_view kind) const { return kind == "anilist" || kind == "myanimelist"; }

// MusicBrainz offers releases, the editions of their groups and the discographies of artists.
bool MusicBrainzSource::offers(Offering what) const { return what == Offering::releases || what == Offering::editions || what == Offering::discographies; }

// MusicBrainz through `web`: one request a second, as it asks of every program, one at a time.
MusicBrainzSource::MusicBrainzSource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 1, std::chrono::milliseconds{1000}) {}

// MusicBrainz knows no films: unsupported.
tal::Task<std::vector<Candidate>> MusicBrainzSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "musicbrainz: no films"};
    co_return std::vector<Candidate>{};
}

// `text` as a phrase of the Lucene syntax of MusicBrainz: in quotes, quotes and backslashes
// escaped.
namespace {

std::string phrased(const std::string& text) {
    std::string made = "\"";

    for (const char one : text) {
        if (one == '"' || one == '\\') made += '\\';

        made += one;
    }

    return made + "\"";
}

}

// The search of MusicBrainz for the album `asked`, in its Lucene syntax: the title as a phrase,
// or without one the titles of its first tracks, each a phrase of a recording; and the artist as
// one where there is an artist that is not Various Artists. Empty with nothing to search by.
std::string MusicBrainzSource::searched(const AlbumAsked& asked) {
    std::string made;

    if (!asked.album.empty()) {
        made = "release:" + phrased(asked.album);
    } else {
        for (std::size_t at = 0; at < asked.titles.size() && at < searched_titles; ++at) {
            if (asked.titles[at].empty()) continue;

            made += (made.empty() ? "(" : " OR ") + std::string{"recording:"} + phrased(asked.titles[at]);
        }

        if (!made.empty()) made += ")";
    }

    if (!made.empty() && !asked.artist.empty() && asked.artist != various_artists) made += " AND artist:" + phrased(asked.artist);

    return made;
}

// The releases MusicBrainz has for the album `asked`, each looked up for its tracks
// (`released`): first those it is named by (the numbers in its tags, what AcoustID heard), then
// those of its table of contents (`disc`, none where MusicBrainz does not know it), then those of
// the addresses of pages of the album at other sites (`addresses`: Discogs, Bandcamp…, as
// MusicBrainz links them to a release or a group) and of the groups of releases (`groups`, a few
// of each), then those of its barcode and its catalogue number (a few of each), then the first
// few its search finds (`searched`) — of releases by their title in the order of the score, of
// recordings by their titles the releases most of them are on. Each once; one that cannot be
// looked up is passed, unless MusicBrainz refuses; a search that fails with releases named
// passed too, unless none of them could be looked up.
tal::Task<std::vector<AlbumRelease>> MusicBrainzSource::releases(AlbumAsked asked) {
    std::vector<std::string> ids;
    const auto add = [&ids](const std::string& id) {
        if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    };

    for (std::size_t at = 0; at < asked.releases.size() && at < named_found; ++at) add(asked.releases[at]);

    if (!asked.disc.empty()) {
        try {
            const Value found = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/discid/" + query_encoded(asked.disc) + "?fmt=json"));
            const Value* list = array_at(found, "releases");

            for (std::size_t at = 0; list != nullptr && at < list->size() && at < named_found; ++at) add(text_at(list->at(at), "id"));
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::broken || why.code() != 404) throw;
        }
    }

    std::vector<std::string> groups = asked.groups;

    for (std::size_t at = 0; at < asked.addresses.size() && at < named_found; ++at) {
        Value found;

        try {
            found = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/url?fmt=json&inc=release-rels+release-group-rels&resource=" + query_encoded(asked.addresses[at])));
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::broken || why.code() != 404) throw;
        }

        const Value* relations = array_at(found, "relations");

        for (std::size_t one = 0; relations != nullptr && one < relations->size(); ++one) {
            const Value& relation = relations->at(one);

            if (const Value* release = relation.find("release"); release != nullptr && release->kind() == Kind::object) add(text_at(*release, "id"));

            if (const Value* group = relation.find("release-group"); group != nullptr && group->kind() == Kind::object)
                if (std::string id = text_at(*group, "id"); !id.empty() && std::find(groups.begin(), groups.end(), id) == groups.end()) groups.push_back(std::move(id));
        }
    }

    for (std::size_t at = 0; at < groups.size() && at < named_found; ++at) {
        const Value found = co_await answered(*web_, pace_,
                                              request_to("https://musicbrainz.org/ws/2/release?fmt=json&limit=" + std::to_string(named_found) + "&release-group=" + query_encoded(groups[at])));
        const Value* list = array_at(found, "releases");

        for (std::size_t one = 0; list != nullptr && one < list->size() && ids.size() < named_found; ++one) add(text_at(list->at(one), "id"));
    }

    // The barcode and the catalogue number (W10b), each a search of releases by that field alone.
    std::string barcode;

    for (const char one : asked.barcode)
        if (one >= '0' && one <= '9') barcode += one;

    for (const auto& [field, code] : {std::pair{std::string_view{"barcode"}, barcode}, std::pair{std::string_view{"catno"}, asked.catalog}}) {
        if (code.empty()) continue;

        const Value found = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/release/?fmt=json&limit=" + std::to_string(named_found) + "&query=" + query_encoded(std::string{field} + ":" + phrased(code))));
        const Value* list = array_at(found, "releases");

        for (std::size_t at = 0; list != nullptr && at < list->size() && at < named_found; ++at) add(text_at(list->at(at), "id"));
    }

    const std::string query = searched(asked);
    std::optional<tal::Trouble> failed;

    try {
        if (!query.empty() && !asked.album.empty()) {
            const Value found = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/release/?fmt=json&limit=" + std::to_string(kept_found) + "&query=" + query_encoded(query)));
            const Value* list = array_at(found, "releases");

            for (std::size_t at = 0, taken = 0; list != nullptr && at < list->size() && taken < detailed_found; ++at) {
                const std::string id = text_at(list->at(at), "id");

                if (id.empty()) continue;

                add(id);
                ++taken;
            }
        } else if (!query.empty()) {
            const Value found = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/recording/?fmt=json&limit=" + std::to_string(sought_recordings) + "&query=" + query_encoded(query)));
            const Value* list = array_at(found, "recordings");
            std::vector<std::pair<std::string, std::size_t>> counted;

            for (std::size_t at = 0; list != nullptr && at < list->size(); ++at) {
                const Value* on = array_at(list->at(at), "releases");

                for (std::size_t one = 0; on != nullptr && one < on->size(); ++one) {
                    const std::string id = text_at(on->at(one), "id");

                    if (id.empty()) continue;

                    const auto held = std::find_if(counted.begin(), counted.end(), [&id](const auto& each) { return each.first == id; });

                    if (held == counted.end()) counted.emplace_back(id, 1);
                    else ++held->second;
                }
            }

            std::stable_sort(counted.begin(), counted.end(), [](const auto& one, const auto& other) { return one.second > other.second; });

            for (std::size_t at = 0; at < counted.size() && at < detailed_found; ++at) add(counted[at].first);
        }
    } catch (const tal::Trouble& why) {
        if (why.kind() == tal::Kind::refused || ids.empty()) throw;

        failed = why;
    }

    std::vector<AlbumRelease> made;

    for (const std::string& id : ids) {
        std::optional<AlbumRelease> one;

        try {
            one = co_await released(id);
        } catch (const tal::Trouble& why) {
            if (why.kind() == tal::Kind::refused) throw;
        }

        if (one) made.push_back(std::move(*one));
    }

    if (made.empty() && failed) throw *failed;

    co_return made;
}

namespace {

// The release MusicBrainz says in `got` (as it answers for a release, or each of a browse of a
// group): its group, its artists, its labels and every track of every medium; none for what is no
// release.
std::optional<AlbumRelease> brainz_release_read(const Value& got) {
    const auto credited = [](const Value& one) {
        std::string made;
        const Value* credit = array_at(one, "artist-credit");

        for (std::size_t at = 0; credit != nullptr && at < credit->size(); ++at) made += text_at(credit->at(at), "name") + text_at(credit->at(at), "joinphrase");

        return made;
    };
    const auto year_of_date = [](const std::string& date) {
        const std::vector<int> years = years_in({date});

        return years.empty() ? std::nullopt : std::optional<int>{years.front()};
    };

    if (text_at(got, "id").empty()) return std::nullopt;

    AlbumRelease made;

    made.source = "musicbrainz";
    made.id = text_at(got, "id");
    made.title = text_at(got, "title");
    made.artist = credited(got);
    made.date = text_at(got, "date");
    made.year = year_of_date(made.date);
    made.country = text_at(got, "country");
    made.disambiguation = text_at(got, "disambiguation");
    made.status = text_at(got, "status");
    made.barcode = text_at(got, "barcode");

    if (const Value* labels = array_at(got, "label-info"); labels != nullptr && labels->size() > 0) {
        made.catalog = text_at(labels->at(0), "catalog-number");

        if (const Value* label = labels->at(0).find("label"); label != nullptr && label->kind() == Kind::object) made.label = text_at(*label, "name");
    }

    if (const Value* credit = array_at(got, "artist-credit"); credit != nullptr && credit->size() > 0)
        if (const Value* artist = credit->at(0).find("artist")) made.artist_id = text_at(*artist, "id");

    if (const Value* group = got.find("release-group"); group != nullptr && group->kind() == Kind::object) {
        made.group_id = text_at(*group, "id");
        made.group_title = text_at(*group, "title");
        made.first_year = year_of_date(text_at(*group, "first-release-date"));
    }

    const Value* media = array_at(got, "media");
    int disc = 0;

    for (std::size_t at = 0; media != nullptr && at < media->size(); ++at) {
        const Value& medium = media->at(at);
        const Value* tracks = array_at(medium, "tracks");

        disc = static_cast<int>(number_at(medium, "position").value_or(disc + 1));

        if (made.medium.empty()) made.medium = text_at(medium, "format");

        for (std::size_t track = 0; tracks != nullptr && track < tracks->size(); ++track) {
            const Value& one = tracks->at(track);
            Released released;
            const Value* recording = one.find("recording");

            released.disc = disc;
            released.number = static_cast<int>(number_at(one, "position").value_or(static_cast<std::int64_t>(track + 1)));
            released.title = text_at(one, "title");
            released.artist = credited(one);

            // A track past a day long is a mistake of the source, left out of the sums of lengths.
            if (const std::optional<std::int64_t> length = number_at(one, "length"); length && *length > 0 && *length < 24LL * 3600 * 1000)
                released.length = std::chrono::milliseconds{*length};

            if (recording != nullptr && recording->kind() == Kind::object) {
                released.recording_id = text_at(*recording, "id");

                if (const Value* isrcs = array_at(*recording, "isrcs"))
                    for (std::size_t code = 0; code < isrcs->size(); ++code)
                        if (isrcs->at(code).kind() == Kind::string) released.isrcs.push_back(isrcs->at(code).string());
            }

            made.tracks.push_back(std::move(released));
        }
    }

    made.discs = std::max(disc, 1);

    return made;
}

}

// The release `id` of MusicBrainz with its group, its artists, its labels and every track of every
// medium: the title, the artist (credited as MusicBrainz joins the names), the date and year of the
// release and the year of the first of its group, the first label with its catalogue number, the
// country, the format of the first medium, the discs, and each track with its disc, number, title,
// artist, length, recording and the ISRCs of the recording. None for an answer that is no release.
tal::Task<std::optional<AlbumRelease>> MusicBrainzSource::released(std::string id) {
    const Value got = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/release/" + query_encoded(id) + "?fmt=json&inc=recordings+artist-credits+release-groups+labels+isrcs"));

    co_return brainz_release_read(got);
}

// Every release of the group `group` with its tracks, a page of a hundred at a time, as
// MusicBrainz browses them; each knows its group.
tal::Task<std::vector<AlbumRelease>> MusicBrainzSource::editions(std::string group) {
    std::vector<AlbumRelease> made;

    for (std::size_t offset = 0;;) {
        const Value got = co_await answered(*web_, pace_,
                                            request_to("https://musicbrainz.org/ws/2/release?fmt=json&limit=100&offset=" + std::to_string(offset) + "&inc=recordings+media+artist-credits&release-group=" + query_encoded(group)));
        const Value* list = array_at(got, "releases");
        const std::size_t count = static_cast<std::size_t>(number_at(got, "release-count").value_or(0));

        for (std::size_t at = 0; list != nullptr && at < list->size(); ++at)
            if (std::optional<AlbumRelease> one = brainz_release_read(list->at(at))) {
                if (one->group_id.empty()) one->group_id = group;

                made.push_back(std::move(*one));
            }

        offset += list == nullptr ? 0 : list->size();

        if (list == nullptr || list->size() == 0 || offset >= count) break;
    }

    co_return made;
}

// The studio albums of the artist `artist` at MusicBrainz: the groups of releases of the type
// Album without other types (compilations, live recordings, soundtracks, remixes, demos and the
// like) and with an official release, their titles, first years and ratings, and how many releases
// each has; the first hundred of each.
tal::Task<std::vector<StudioAlbum>> MusicBrainzSource::discography(std::string artist) {
    const Value browsed = co_await answered(*web_, pace_, request_to("https://musicbrainz.org/ws/2/release-group?fmt=json&limit=100&type=album&inc=ratings&artist=" + query_encoded(artist)));
    const Value searched = co_await answered(*web_, pace_,
                                             request_to("https://musicbrainz.org/ws/2/release-group/?fmt=json&limit=100&query=" + query_encoded("arid:" + artist + " AND primarytype:album AND status:official")));
    std::map<std::string, std::uint32_t> official;
    std::vector<StudioAlbum> made;

    if (const Value* list = array_at(searched, "release-groups"))
        for (std::size_t at = 0; at < list->size(); ++at)
            if (std::string id = text_at(list->at(at), "id"); !id.empty()) official[id] = static_cast<std::uint32_t>(std::max<std::int64_t>(number_at(list->at(at), "count").value_or(0), 0));

    if (const Value* list = array_at(browsed, "release-groups"))
        for (std::size_t at = 0; at < list->size(); ++at) {
            const Value& each = list->at(at);
            const Value* other = each.find("secondary-types");
            StudioAlbum one;

            one.id = text_at(each, "id");

            const auto counted = official.find(one.id);

            if (counted == official.end() || text_at(each, "primary-type") != "Album" || (other != nullptr && other->kind() == Kind::array && other->size() > 0)) continue;

            one.title = text_at(each, "title");
            one.releases = counted->second;

            if (const std::string first = text_at(each, "first-release-date"); first.size() >= 4) {
                int year = 0;
                const auto [end, why] = std::from_chars(first.data(), first.data() + 4, year);

                if (why == std::errc{} && end == first.data() + 4 && year > 0) one.year = year;
            }

            if (const Value* rating = each.find("rating"); rating != nullptr && rating->kind() == Kind::object) {
                if (const Value* value = rating->find("value"); value != nullptr && (value->kind() == Kind::number || value->kind() == Kind::integer))
                    one.rating = value->kind() == Kind::number ? value->number() : static_cast<double>(value->integer());

                one.votes = static_cast<std::uint32_t>(std::max<std::int64_t>(number_at(*rating, "votes-count").value_or(0), 0));
            }

            made.push_back(std::move(one));
        }

    co_return made;
}

// The Cover Art Archive offers covers.
bool CoverArtSource::offers(Offering what) const { return what == Offering::covers; }

// The Cover Art Archive through `web`: ten requests a second, two at once.
CoverArtSource::CoverArtSource(tal::Port<Web> web) : web_(std::move(web)), pace_(2, 10, std::chrono::milliseconds{1000}) {}

// The Cover Art Archive knows no films: unsupported.
tal::Task<std::vector<Candidate>> CoverArtSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "coverart: no films"};
    co_return std::vector<Candidate>{};
}

// The front covers of the release (`known` of MusicBrainz) or of its group ("musicbrainz-group"):
// each with its thumbnail of 250 and the picture of 1200, else the picture itself; none where the
// archive has none (404). Unsupported for a number of another source.
tal::Task<std::vector<Poster>> CoverArtSource::covers(Identity known) {
    std::string kind;

    if (known.kind == "musicbrainz") kind = "release";
    else if (known.kind == "musicbrainz-group") kind = "release-group";
    else throw tal::Trouble{tal::Kind::unsupported, "coverart: not of MusicBrainz"};

    Value got;
    bool none = false;

    try {
        got = co_await answered(*web_, pace_, request_to("https://coverartarchive.org/" + kind + "/" + query_encoded(known.id)));
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::broken || why.code() != 404) throw;

        none = true;
    }

    std::vector<Poster> made;
    const Value* images = none ? nullptr : array_at(got, "images");

    for (std::size_t at = 0; images != nullptr && at < images->size(); ++at) {
        const Value& one = images->at(at);
        const Value* front = one.find("front");
        const Value* thumbnails = one.find("thumbnails");

        if (front == nullptr || front->kind() != Kind::boolean || !front->boolean()) continue;

        Poster cover;
        const std::string large = thumbnails != nullptr ? text_at(*thumbnails, "1200") : std::string{};

        cover.small = thumbnails != nullptr ? text_at(*thumbnails, "250") : std::string{};
        cover.large = large.empty() ? text_at(one, "image") : large;

        if (cover.small.empty()) cover.small = cover.large;

        if (!cover.large.empty()) made.push_back(std::move(cover));
    }

    co_return made;
}

// AcoustID offers what it hears in prints.
bool AcoustidSource::offers(Offering what) const { return what == Offering::hearing; }

// AcoustID through `web`, with the key of the application the system keeps in `secrets`: three
// requests a second, as it asks of every program, one at a time.
AcoustidSource::AcoustidSource(tal::Port<Web> web, tal::Port<tal::Secrets> secrets) : web_(std::move(web)), secrets_(std::move(secrets)), pace_(1, 3, std::chrono::milliseconds{1000}) {}

// AcoustID knows no films: unsupported.
tal::Task<std::vector<Candidate>> AcoustidSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "acoustid: no films"};
    co_return std::vector<Candidate>{};
}

// The lookup of `print` with the key `key`, sent in the body (a fingerprint is too long for an
// address, and the key stays out of every log of addresses): the recordings and the releases they
// are on.
tal::net::Request AcoustidSource::lookup(std::string_view key, const Fingerprint& print) {
    tal::net::Request made = request_to("https://api.acoustid.org/v2/lookup", "POST");
    const auto seconds = std::max<std::int64_t>(1, (print.length.count() + 500) / 1000);

    made.headers.push_back(tal::net::Header{"Content-Type", "application/x-www-form-urlencoded"});
    made.body = tal::bytes("client=" + query_encoded(key) + "&meta=recordings%20releaseids&duration=" + std::to_string(seconds) + "&fingerprint=" + query_encoded(print.fingerprint));

    return made;
}

// The request that checks `key` with AcoustID before it is kept: a lookup of a fingerprint of
// nothing, which AcoustID refuses for what it is unless the key is no key of it (`accepted`).
tal::net::Request AcoustidSource::checking(std::string_view key) { return lookup(key, Fingerprint{std::chrono::milliseconds{1000}, "AQAAAA"}); }

// What `answer` to `checking` says of the key: kept for an answer, and for one that refuses only
// the fingerprint; refused when AcoustID says the key is none of its own (its error 4); none when
// AcoustID could not be heard (another status, or an answer that is no JSON).
std::optional<bool> AcoustidSource::accepted(const tal::net::Response& answer) {
    if (answer.status == 200) return true;

    if (answer.status != 400) return std::nullopt;

    try {
        const Value said = tal::json::parsed(tal::text::of(answer.body));
        const Value* error = said.kind() == Kind::object ? said.find("error") : nullptr;
        const std::optional<std::int64_t> code = error != nullptr ? number_at(*error, "code") : std::nullopt;

        if (code) return *code != invalid_key;
    } catch (const tal::Trouble&) {
    }

    return std::nullopt;
}

// The recordings AcoustID hears in `print`, each with its score and the releases it is on, best
// first. Without a key it is refused, as AcoustID answers nothing without one, and so when it
// refuses the key (400). The key is wiped from memory once it was used.
tal::Task<std::vector<Heard>> AcoustidSource::heard(Fingerprint print) {
    std::optional<std::string> key = co_await secrets_->read(std::string{acoustid_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "acoustid: no key"};

    const Wiping forgotten{*key};
    Value found;

    try {
        found = co_await answered(*web_, pace_, lookup(*key, print));
    } catch (const tal::Trouble& why) {
        if (why.kind() == tal::Kind::broken && why.code() == 400) throw tal::Trouble{tal::Kind::refused, "acoustid: 400", "api.acoustid.org", 400};

        throw;
    }

    std::vector<Heard> made;
    const Value* results = array_at(found, "results");

    for (std::size_t at = 0; results != nullptr && at < results->size(); ++at) {
        const Value& result = results->at(at);
        const Value* score = result.kind() == Kind::object ? result.find("score") : nullptr;
        const double scored = score == nullptr ? 0.0 : score->kind() == Kind::number ? score->number() : score->kind() == Kind::integer ? static_cast<double>(score->integer()) : 0.0;
        const Value* recordings = array_at(result, "recordings");

        for (std::size_t one = 0; recordings != nullptr && one < recordings->size(); ++one) {
            Heard heard{text_at(recordings->at(one), "id"), scored, {}};
            const Value* releases = array_at(recordings->at(one), "releases");

            for (std::size_t on = 0; releases != nullptr && on < releases->size(); ++on)
                if (std::string id = text_at(releases->at(on), "id"); !id.empty()) heard.releases.push_back(std::move(id));

            if (!heard.recording.empty()) made.push_back(std::move(heard));
        }
    }

    std::stable_sort(made.begin(), made.end(), [](const Heard& one, const Heard& other) { return one.score > other.score; });

    co_return made;
}

// `text` as a value in the query of an address: letters, digits and "-._~" as they are, the rest
// as %XX of its UTF-8 bytes.
std::string query_encoded(std::string_view text) {
    std::string made;

    for (const char one : text) {
        const auto byte = static_cast<unsigned char>(one);

        if (std::isalnum(byte) != 0 || one == '-' || one == '.' || one == '_' || one == '~') {
            made += one;
        } else {
            char hex[4] = {};

            (void)std::snprintf(hex, sizeof hex, "%%%02X", byte);
            made += hex;
        }
    }

    return made;
}

// The years of `dates` ("1995-12-15", "1995"), each once, in order; what does not begin with a
// year passes.
std::vector<int> years_in(const std::vector<std::string>& dates) {
    std::set<int> made;

    for (const std::string& date : dates) {
        int year = 0;

        if (date.size() < 4) continue;

        const auto [end, fault] = std::from_chars(date.data(), date.data() + 4, year);

        if (fault == std::errc{} && end == date.data() + 4) made.insert(year);
    }

    return {made.begin(), made.end()};
}

// The day "2008-01-20" says; none for a text of another shape or a day that is not one.
std::optional<std::chrono::sys_days> day_read(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return std::nullopt;

    int year = 0;
    unsigned month = 0;
    unsigned day = 0;
    const auto number = [text](std::size_t from, std::size_t size, auto& into) {
        const auto [end, fault] = std::from_chars(text.data() + from, text.data() + from + size, into);

        return fault == std::errc{} && end == text.data() + from + size;
    };

    if (!number(0, 4, year) || !number(5, 2, month) || !number(8, 2, day)) return std::nullopt;

    const std::chrono::year_month_day made{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};

    if (!made.ok()) return std::nullopt;

    return std::chrono::sys_days{made};
}

// The day `day` as "2008-01-20".
std::string day_written(std::chrono::sys_days day) {
    const std::chrono::year_month_day made{day};
    char text[16];

    (void)std::snprintf(text, sizeof text, "%04d-%02u-%02u", static_cast<int>(made.year()), static_cast<unsigned>(made.month()), static_cast<unsigned>(made.day()));

    return text;
}

}
