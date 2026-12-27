#include "comicsources.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "books.hpp"

// The sources of comics: the National Library of Poland (Polish editions, public domain data),
// AniList (manga) and Comic Vine (with the key of the person). Each is asked by the name of a
// series alone.

namespace twa {

namespace {

using tal::json::Kind;
using tal::json::Value;

// How many records the National Library gives at once, and how many times it is asked for more.
constexpr std::size_t most_records = 100;
constexpr int most_pages = 3;

// How many issues Comic Vine gives at once, of how many series they are asked, and how many times
// for each.
constexpr std::size_t most_issues = 100;
constexpr std::size_t most_series = 2;
constexpr int most_issue_pages = 3;

// How many times an hour each resource of Comic Vine may be asked: a little under its 200.
constexpr std::size_t most_an_hour = 190;

// What Comic Vine answers for a key that is none of its own.
constexpr std::int64_t invalid_key = 100;

// The array at `name` in `one`, or none.
const Value* array_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::array ? found : nullptr;
}

// The object at `name` in `one`, or none.
const Value* object_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::object ? found : nullptr;
}

// The whole number at `name` in `one`, or none.
std::optional<std::int64_t> number_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::integer ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
}

// `series` without the marks the catalogue takes for its logic ("|", "-", "!", brackets).
std::string plain_words(const std::string& series) {
    std::string made;

    for (const char one : series) made += std::string_view{"|-!()\"*"}.find(one) == std::string_view::npos ? one : ' ';

    return made;
}

// A key wiped from memory at the end of the scope it is used in.
class Forgetting {
public:
    explicit Forgetting(std::string& one) : one_(one) {}

    ~Forgetting() { tal::crypto::wipe(one_); }

    Forgetting(const Forgetting&) = delete;
    Forgetting& operator=(const Forgetting&) = delete;

private:
    std::string& one_;
};

}

// The catalogue of the National Library through `web`: two questions a second, one at a time.
NationalComicsSource::NationalComicsSource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 2, std::chrono::milliseconds{1000}) {}

// It knows no films: unsupported.
tal::Task<std::vector<Candidate>> NationalComicsSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "bn: no films"};
    co_return std::vector<Candidate>{};
}

// The records of comics and manga by the name `series` in the catalogue `catalogue`, page after
// page, a few at most.
tal::Task<std::vector<Value>> NationalComicsSource::records(std::string catalogue, std::string series) {
    std::vector<Value> made;
    std::int64_t last = 0;

    for (int page = 0; page < most_pages; ++page) {
        std::string address = "https://data.bn.org.pl/api/" + catalogue + "/bibs.json?limit=" + std::to_string(most_records) + "&boolean=true&kind=" + query_encoded("książka") + "&genre=" + query_encoded("Komiks|Manga") +
                              "&title=" + query_encoded(plain_words(series));

        if (page > 0) address += "&sinceId=" + std::to_string(last + 1);

        const Value got = co_await answered(*web_, pace_, request_to(std::move(address)));
        const Value* list = array_at(got, "bibs");

        if (list == nullptr || list->size() == 0) break;

        for (std::size_t at = 0; at < list->size(); ++at) {
            last = std::max(last, number_at(list->at(at), "id").value_or(0));
            made.push_back(list->at(at));
        }

        if (list->size() < most_records || last == 0) break;
    }

    co_return made;
}

// The series of comics the library's own catalogue knows by the name `series`, else those of other
// libraries.
tal::Task<std::vector<ComicEdition>> NationalComicsSource::comics(std::string series) {
    if (words_key(series).empty()) co_return std::vector<ComicEdition>{};

    std::vector<ComicEdition> made = catalogue_comics(co_await records("institutions", series), series);

    if (made.empty()) made = catalogue_comics(co_await records("networks", series), series);

    co_return made;
}

// AniList through `web`: thirty questions a minute, one at a time.
AnilistMangaSource::AnilistMangaSource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 30, std::chrono::milliseconds{60000}) {}

// The films of AniList are of another source: unsupported.
tal::Task<std::vector<Candidate>> AnilistMangaSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "anilist: no films here"};
    co_return std::vector<Candidate>{};
}

// The manga AniList finds by the name `series`.
tal::Task<std::vector<ComicEdition>> AnilistMangaSource::comics(std::string series) {
    Value variables = Value::object();
    Value body = Value::object();
    std::vector<ComicEdition> made;

    if (series.empty()) co_return made;

    variables.put("search", series);
    body.put("query",
             "query($search:String){Page(perPage:5){media(search:$search,type:MANGA,format_in:[MANGA,ONE_SHOT]){id title{romaji english native} synonyms volumes startDate{year} countryOfOrigin siteUrl "
             "staff(perPage:8,sort:RELEVANCE){edges{role node{name{full}}}}}}}");
    body.put("variables", std::move(variables));

    tal::net::Request request = request_to("https://graphql.anilist.co", "POST");

    request.headers.push_back(tal::net::Header{"Content-Type", "application/json"});
    request.body = tal::bytes(tal::json::written(body));

    const Value found = co_await answered(*web_, pace_, std::move(request));
    const Value* data = object_at(found, "data");
    const Value* page = data != nullptr ? object_at(*data, "Page") : nullptr;
    const Value* media = page != nullptr ? array_at(*page, "media") : nullptr;

    for (std::size_t at = 0; media != nullptr && at < media->size(); ++at)
        if (std::optional<ComicEdition> one = manga_edition(media->at(at))) made.push_back(std::move(*one));

    co_return made;
}

// Comic Vine through `web`, with the key the system keeps in `secrets`: one question a second.
ComicVineSource::ComicVineSource(tal::Port<Web> web, tal::Port<tal::Secrets> secrets) : web_(std::move(web)), secrets_(std::move(secrets)), pace_(1, 1, std::chrono::milliseconds{1000}) {}

// It knows no films twa asks for: unsupported.
tal::Task<std::vector<Candidate>> ComicVineSource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "comicvine: no films"};
    co_return std::vector<Candidate>{};
}

// The request that checks `key` with Comic Vine before it is kept.
tal::net::Request ComicVineSource::checking(std::string_view key) {
    return request_to("https://comicvine.gamespot.com/api/search/?format=json&resources=volume&limit=1&field_list=id&query=a&api_key=" + query_encoded(key));
}

// What `answer` to `checking` says of the key: kept for an answer, refused when Comic Vine says it
// is none of its own; none when it could not be heard.
std::optional<bool> ComicVineSource::accepted(const tal::net::Response& answer) {
    if (answer.status == 401) return false;

    if (answer.status != 200) return std::nullopt;

    try {
        const Value said = tal::json::parsed(tal::text::of(answer.body));

        if (const std::optional<std::int64_t> code = number_at(said, "status_code")) return *code != invalid_key;
    } catch (const tal::Trouble&) {
    }

    return std::nullopt;
}

// The answer of Comic Vine to `address`, a search (`searching`) or a list of issues: neither asked
// more often than it lets in an hour, and refused when it says the key is no key.
tal::Task<Value> ComicVineSource::asked_of(std::string address, bool searching) {
    std::deque<std::chrono::steady_clock::time_point>& hour = searching ? searches_ : issues_;
    const auto now = std::chrono::steady_clock::now();

    while (!hour.empty() && now - hour.front() > std::chrono::hours{1}) hour.pop_front();

    if (hour.size() >= most_an_hour) throw tal::Trouble{tal::Kind::busy, "comicvine: " + std::to_string(most_an_hour) + "/h"};

    hour.push_back(now);

    Value made = co_await answered(*web_, pace_, request_to(std::move(address)));

    if (number_at(made, "status_code") == invalid_key) throw tal::Trouble{tal::Kind::refused, "comicvine: 401", "comicvine.gamespot.com", 401};

    co_return made;
}

// The series Comic Vine finds by the name `series`, those of the very name with their issues.
// Without a key it is refused; the key is wiped from memory once it was used.
tal::Task<std::vector<ComicEdition>> ComicVineSource::comics(std::string series) {
    std::optional<std::string> key = co_await secrets_->read(std::string{comicvine_secret});

    if (!key || key->empty()) throw tal::Trouble{tal::Kind::refused, "comicvine: no key"};

    const Forgetting forgotten{*key};
    const std::string keyed = "&api_key=" + query_encoded(*key);
    const std::string base = "https://comicvine.gamespot.com/api/";
    std::vector<ComicEdition> made;

    if (series.empty()) co_return made;

    const Value found = co_await asked_of(base + "search/?format=json&resources=volume&limit=10&field_list=id,name,start_year,publisher,count_of_issues,site_detail_url&query=" + query_encoded(series) + keyed, true);
    const Value* results = array_at(found, "results");

    for (std::size_t at = 0; results != nullptr && at < results->size(); ++at)
        if (std::optional<ComicEdition> one = vine_edition(results->at(at))) made.push_back(std::move(*one));

    std::size_t asked = 0;

    for (ComicEdition& one : made) {
        if (asked == most_series || words_key(one.title) != words_key(series)) continue;

        ++asked;

        for (int page = 0; page < most_issue_pages; ++page) {
            const std::string offset = page > 0 ? "&offset=" + std::to_string(static_cast<std::size_t>(page) * most_issues) : std::string{};
            const Value got = co_await asked_of(base + "issues/?format=json&limit=" + std::to_string(most_issues) + "&field_list=issue_number,name,cover_date&filter=volume:" + one.id + offset + keyed, false);
            const Value* issues = array_at(got, "results");

            for (std::size_t at = 0; issues != nullptr && at < issues->size(); ++at)
                if (std::optional<ComicVolume> issue = vine_issue(issues->at(at))) one.volumes.push_back(std::move(*issue));

            if (issues == nullptr || issues->size() < most_issues) break;
        }
    }

    co_return made;
}

}
