#include "twa/source.hpp"

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "twa/codecs.hpp"

#include "tvmaze/tvmaze.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The TVmaze source on a fake fetcher: answers by request target, and a target without a recording
// gets 404. The response shapes come from the TVmaze documentation, cut down to what the source
// reads. Nothing goes to the network.

using namespace twa::shelf;

namespace {

namespace tvmaze = twa::sources::tvmaze;

// A response with the status and the body.
talcite::net::Response answer(int status, const std::string& body) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);

    return made;
}

// A fake fetcher that answers from recordings by request target and keeps every request.
class Recorded : public Fetcher {
public:
    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    // Records the answers for a target, given in turn; the last one repeats.
    void said(const std::string& target, std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[target] = std::move(answers);
    }

    // Keeps the request and answers with the next recording for its target, or 404 without one.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        talcite::net::Response got = answer(404, "{}");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(request);

            const auto found = answers_.find(request.url.target);

            if (found != answers_.end() && !found->second.empty()) {
                got = found->second.front();

                if (found->second.size() > 1) found->second.erase(found->second.begin());
            }
        }

        return talcite::ready(talcite::net::Response(got));
    }

    std::vector<talcite::net::Request> requests;

private:
    std::mutex guard_;
    std::map<std::string, std::vector<talcite::net::Response>> answers_;
};

struct Stage {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Source> source =
        tvmaze::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(), tvmaze::Setting{1, 3, std::chrono::milliseconds{1}});
};

const Tongue polish{"pl-PL", "en-US"};

// A series identity with the title.
Identity series(std::string title) {
    Identity made;

    made.kind = Kind::series;
    made.title = std::move(title);

    return made;
}

constexpr const char* searched = R"json([
  {"score": 0.9, "show": {"id": 179, "name": "The Wire", "language": "English", "genres": ["Drama", "Crime"],
   "status": "Ended", "premiered": "2002-06-02", "ended": "2008-03-09",
   "summary": "<p>Policja &amp; <b>Baltimore</b>:\n  handel   narkotykami.</p>",
   "network": {"id": 8, "name": "HBO", "country": {"name": "United States"}}, "webChannel": {"name": "Max"},
   "externals": {"tvrage": 4877, "thetvdb": 79126, "imdb": "tt0306414"},
   "image": {"medium": "https://static.tvmaze.com/uploads/images/medium_portrait/1/2.jpg",
             "original": "https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg"}}},
  {"score": 0.5, "show": {"id": 180, "name": "The Wire (2025)", "status": "Running", "premiered": "2025-01-01",
   "ended": "2026-01-01", "summary": "Bez < zamknięcia", "webChannel": {"name": "Sieć", "country": null}, "image": {"medium": "https://static.tvmaze.com/uploads/images/medium_portrait/9/9.jpg"}}},
  {"score": 0.4, "show": {"id": 181, "name": "Bez obrazu", "status": "Ended", "premiered": "2010-01-01", "ended": "2009-01-01", "image": null}},
  {"score": 0.1, "show": {"name": "bez numeru"}},
  {"score": 0.1}
])json";

constexpr const char* episodes = R"([
  {"id": 2, "name": "The Detail", "season": 1, "number": 2, "airdate": "2002-06-09", "runtime": 60, "summary": "<p>Drugi.</p>"},
  {"id": 1, "name": "The Target", "season": 1, "number": 1, "airdate": "2002-06-02", "runtime": 60, "summary": "<p>Pierwszy.</p>"},
  {"id": 99, "name": "Specjalny", "season": 1, "number": null, "type": "significant_special"},
  {"id": 13, "name": "Ebb Tide", "season": 2, "number": 1, "airdate": "2003-06-01", "runtime": 0, "summary": null},
  {"id": 14, "name": "", "season": 2, "number": 0}
])";

// The TVmaze candidate for The Wire, id 179.
Candidate wire() {
    Candidate made;

    made.source = "tvmaze";
    made.id = "179";
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "The Wire";

    return made;
}

}

// The search goes to search/shows with the encoded name (TVmaze does not take a year); a candidate
// is a series with its premiere year, a range only for a finished one (a running series with an end
// date gets no range, and neither does an end before the start), an outline without HTML tags (an
// unclosed tag cuts off the rest), genres, the network (or, without one, the web channel) as the
// studio, the network's country, IMDb and TVDB ids, and the poster in the original size, or
// without it the medium one. A result without an id drops out. The title is also the original
// title. A kind other than a series and an empty name ask nothing.
TRIAL("TVmaze: a series search gives candidates") {
    Stage stage;

    stage.web->said("/search/shows?q=The%20Wire", {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(series("The Wire"), polish).get();

    SAME(stage.web->requests.size(), std::size_t{1});
    SAME(stage.web->requests.front().url.host, std::string{"api.tvmaze.com"});
    OUGHT(stage.web->requests.front().url.secure);
    SAME(found.size(), std::size_t{3});

    const Card& card = found.front().card;

    SAME(found.front().id, std::string{"179"});
    SAME(found.front().source, std::string{"tvmaze"});
    SAME(card.identity.kind, Kind::series);
    SAME(card.identity.title, std::string{"The Wire"});
    SAME(card.identity.years, (Years{2002, 2008}));
    SAME(*card.description.get<std::string>(Trait::original), std::string{"The Wire"});
    SAME(*card.description.get<std::string>(Trait::plot), std::string{"Policja & Baltimore : handel narkotykami."});
    SAME(*card.description.get<std::string>(Trait::status), std::string{"Ended"});
    SAME(*card.description.get<std::vector<std::string>>(Trait::genre), (std::vector<std::string>{"Drama", "Crime"}));
    SAME(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"HBO"}));
    SAME(*card.description.get<std::vector<std::string>>(Trait::country), (std::vector<std::string>{"United States"}));

    const auto& ids = *card.description.get<std::map<std::string, std::string>>(Trait::ids);

    SAME(ids.at("tvmaze"), std::string{"179"});
    SAME(ids.at("imdb"), std::string{"tt0306414"});
    SAME(ids.at("tvdb"), std::string{"79126"});
    SAME(found.front().poster, std::string{"https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg"});

    SAME(found[1].card.identity.years, (Years{2025, std::nullopt}));
    SAME(*found[1].card.description.get<std::string>(Trait::plot), std::string{"Bez"});
    SAME(*found[1].card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"Sieć"}));
    OUGHT(!found[1].card.description.has(Trait::country));
    SAME(found[1].poster, std::string{"https://static.tvmaze.com/uploads/images/medium_portrait/9/9.jpg"});
    SAME(found[2].card.identity.years, (Years{2010, std::nullopt}));
    SAME(found[2].poster, std::string{});

    Identity film = series("The Wire");

    film.kind = Kind::movie;

    OUGHT(stage.source->seek(film, polish).get().empty());
    OUGHT(stage.source->seek(series(""), polish).get().empty());
    SAME(stage.web->requests.size(), std::size_t{1});
    OUGHT(stage.source->suits(Kind::series));
    OUGHT(!stage.source->suits(Kind::movie));
    SAME(stage.source->name(), std::string_view{"TVmaze"});
    SAME(stage.source->id(), std::string_view{"tvmaze"});
}

// Details with the cast (embed=cast): the person, the role and the person's photo; a person without
// a name drops out, and there are at most twenty people.
TRIAL("TVmaze: details with the cast") {
    Stage stage;

    std::string crowd;

    for (int at = 0; at < 25; ++at) crowd += R"(, {"person": {"name": "Statysta )" + std::to_string(at) + R"("}, "character": {"name": "Tłum"}})";

    stage.web->said("/shows/179?embed=cast", {answer(200, R"({"id": 179, "name": "The Wire", "premiered": "2002-06-02",
      "_embedded": {"cast": [
        {"person": {"name": "Dominic West", "image": {"medium": "https://static.tvmaze.com/m/1.jpg"}}, "character": {"name": "McNulty"}},
        {"person": {"image": null}, "character": {"name": "Nikt"}},
        {"person": {"name": "Idris Elba", "image": null}, "character": null})" + crowd + R"(
      ]}})")});

    const Card card = stage.source->detail(wire(), polish).get().card;

    const auto& cast = *card.description.get<std::vector<Actor>>(Trait::cast);

    SAME(cast.size(), std::size_t{20});
    SAME(cast.front().name, std::string{"Dominic West"});
    SAME(cast.front().role, std::string{"McNulty"});
    SAME(cast.front().thumb, std::string{"https://static.tvmaze.com/m/1.jpg"});
    SAME(cast[1].role, std::string{});
    SAME(card.identity.years, (Years{2002, std::nullopt}));
}

// A response recorded live (The Wire, trimmed): the episode runtime comes from runtime, and when the
// series has episodes of different lengths and runtime is empty, from averageRuntime.
TRIAL("TVmaze: a series from a live recording, the episode runtime") {
    Stage stage;

    stage.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "language": "English", "genres": ["Drama", "Crime"], "status": "Ended", "runtime": 60, "averageRuntime": 60, "premiered": "2002-06-02", "ended": "2008-03-09", "network": {"name": "HBO", "country": {"name": "United States"}}, "webChannel": null, "externals": {"imdb": "tt0306414", "thetvdb": 79126}, "summary": "<p>The first season of <b>The Wire</b> (2002) concentrated on the often-futile efforts of police to infiltrate a West Baltimore drug ring headed by Avon Barksda</p>", "_embedded": {"cast": [{"person": {"name": "Lance Reddick"}, "character": {"name": "Lt. Cedric Daniels"}}, {"person": {"name": "Sonja Sohn"}, "character": {"name": "Det. Shakima \"Kima\" Greggs"}}]}})json")});

    const Card card = stage.source->detail(wire(), polish).get().card;

    SAME(card.identity.title, std::string{"The Wire"});
    SAME(card.identity.years, (Years{2002, 2008}));
    SAME(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{60});
    SAME(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"HBO"}));
    SAME(card.description.get<std::vector<Actor>>(Trait::cast)->size(), std::size_t{2});

    Stage uneven;

    uneven.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "premiered": "2002-06-02",
        "runtime": null, "averageRuntime": 58})json")});

    SAME(*uneven.source->detail(wire(), polish).get().card.description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{58});

    Stage none;

    none.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "runtime": 0})json")});

    OUGHT(none.source->detail(wire(), polish).get().card.description.get<std::chrono::minutes>(Trait::runtime) == nullptr);
}

// Episodes come from one list per series: two seasons are one request. An episode without a number
// (a special) or with zero drops out; the order is by number, the title is also the original one,
// the outline has no tags, and a runtime of zero means no runtime. TVmaze does not know season zero,
// and the source does not ask for it.
TRIAL("TVmaze: the episodes of a season from one list per series") {
    Stage stage;

    stage.web->said("/shows/179/episodes", {answer(200, episodes)});

    const std::vector<Card> first = stage.source->episodes(wire(), 1, polish).get().cards;
    const std::vector<Card> second = stage.source->episodes(wire(), 2, polish).get().cards;

    SAME(stage.web->requests.size(), std::size_t{1});
    SAME(first.size(), std::size_t{2});
    SAME(first.front().identity.number, std::optional<int>{1});
    SAME(first.front().identity.title, std::string{"The Target"});
    SAME(*first.front().description.get<std::string>(Trait::original), std::string{"The Target"});
    SAME(*first.front().description.get<std::string>(Trait::plot), std::string{"Pierwszy."});
    SAME(*first.front().description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{60});
    SAME((first.front().description.get<std::map<std::string, std::string>>(Trait::ids)->at("tvmaze")), std::string{"1"});
    SAME(first.front().identity.parent->number, std::optional<int>{1});
    SAME(first.front().identity.parent->parent->title, std::string{"The Wire"});
    SAME(first[1].identity.title, std::string{"The Detail"});
    SAME(second.size(), std::size_t{1});
    OUGHT(!second.front().description.has(Trait::plot));
    OUGHT(!second.front().description.has(Trait::runtime));

    Candidate other = wire();

    other.id = "181";

    OUGHT(stage.source->episodes(other, 0, polish).get().cards.empty());
    SAME(stage.web->requests.size(), std::size_t{1});
}

// The counts of the seasons come from the same list as the episodes, asked once: an episode without
// a number (a special) and one numbered zero are not counted.
TRIAL("TVmaze: the counts of the seasons from the list of episodes") {
    Stage stage;

    stage.web->said("/shows/179/episodes", {answer(200, episodes)});

    OUGHT(stage.source->seasons(wire()).get() == (std::map<int, int>{{1, 2}, {2, 1}}));
    SAME(stage.source->episodes(wire(), 1, polish).get().cards.size(), std::size_t{2});
    SAME(stage.web->requests.size(), std::size_t{1});
}

// A response other than 200 is a broken exchange; without a key there is no key refusal. The queue
// retries 429 and 5xx. A response that is not a list is broken too.
TRIAL("TVmaze: 404 and a non-list are a broken exchange, 429 is retried") {
    Stage stage;

    try {
        (void)stage.source->detail(wire(), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/search/shows?q=Lost", {answer(429, "{}"), answer(200, "[]")});

    OUGHT(stage.source->seek(series("Lost"), polish).get().empty());

    stage.web->said("/search/shows?q=Odd", {answer(200, "{}")});

    try {
        (void)stage.source->seek(series("Odd"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/shows/180/episodes", {answer(200, "{}")});

    Candidate other = wire();

    other.id = "180";

    try {
        (void)stage.source->episodes(other, 1, polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/search/shows?q=Bad", {answer(200, "nie JSON")});

    try {
        (void)stage.source->seek(series("Bad"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
    }
}

// A poster only from the TVmaze image host, over HTTPS, at the path from the address; a foreign
// address, one with "..", or one with characters outside the allowed set is rejected without
// asking.
TRIAL("TVmaze: a poster from the image host, a foreign address is rejected") {
    Stage stage;

    stage.web->said("/uploads/images/original_untouched/1/2.jpg", {answer(200, "obraz")});

    Candidate one = wire();

    one.poster = "https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg";

    SAME(talcite::text(stage.source->poster(one).get()), std::string{"obraz"});
    SAME(stage.web->requests.front().url.host, std::string{"static.tvmaze.com"});
    OUGHT(stage.web->requests.front().url.secure);

    for (const char* address : {"https://evil.example/uploads/images/a.jpg", "https://static.tvmaze.com/uploads/images/../x.jpg",
                                "https://static.tvmaze.com/uploads/images/a b.jpg", "https://static.tvmaze.com/uploads/images/",
                                "http://static.tvmaze.com/uploads/images/a.jpg"}) {
        one.poster = address;

        try {
            (void)stage.source->poster(one).get();

            OUGHT(false);
        } catch (const SourceTrouble& trouble) {
            SAME(trouble.why(), SourceTrouble::Why::broken);
        }
    }

    SAME(stage.web->requests.size(), std::size_t{1});
}

// A TVmaze address names the series, as the site shows it and as `address` writes it, whatever kind
// is looked for; an episode, a person or another host point at nothing, and nothing is asked.
TRIAL("TVmaze: an address of a series points at it, other addresses at nothing") {
    Stage stage;

    const std::optional<std::vector<Candidate>> show = linked_by(*stage.source, "https://www.tvmaze.com/shows/169/breaking-bad", Kind::movie);

    OUGHT(show.has_value() && show->size() == 1);
    SAME(show->front().id, std::string{"169"});
    SAME(show->front().source, std::string{"tvmaze"});
    SAME(show->front().card.identity.kind, Kind::series);

    OUGHT(linked_by(*stage.source, "tvmaze.com/shows/169", Kind::series).has_value());
    OUGHT(!linked_by(*stage.source, "https://www.tvmaze.com/episodes/12192/breaking-bad-1x01-pilot", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://www.tvmaze.com/people/14245/bryan-cranston", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://www.tvmaze.com/shows/breaking-bad", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://api.tvmaze.com/shows/169", Kind::series));
    SAME(stage.web->requests.size(), std::size_t{0});
}
