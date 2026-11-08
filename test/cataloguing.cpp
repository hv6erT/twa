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

#include "wikidata/wikidata.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The Wikidata source over a fake fetcher: answers are chosen by the request's target, and a target
// with nothing recorded gets 404. The responses of the action API (wbsearchentities, wbgetentities)
// are cut down to what the source reads. Nothing goes to the network; real responses are checked by
// the live run.

using namespace twa::shelf;

namespace {

namespace wikidata = twa::sources::wikidata;

// A response with the given status and body.
talcite::net::Response answer(int status, const std::string& body) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);

    return made;
}

class Recorded : public Fetcher {
public:
    // The fake fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    // Records the answers for a target, given out in order; the last one repeats.
    void said(const std::string& target, std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[target] = std::move(answers);
    }

    // Notes the request and answers with the next recorded response for its target, or 404.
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

    // The targets of all requests so far, in order.
    std::vector<std::string> targets() {
        const std::lock_guard<std::mutex> held{guard_};

        std::vector<std::string> made;

        for (const talcite::net::Request& one : requests) made.push_back(one.url.target);

        return made;
    }

    std::vector<talcite::net::Request> requests;

private:
    std::mutex guard_;
    std::map<std::string, std::vector<talcite::net::Response>> answers_;
};

struct Stage {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Source> source = wikidata::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(),
                                                      wikidata::Setting{1, 3, std::chrono::milliseconds{1}});
};

const Tongue polish{"pl-PL", "en-US"};

// What to look for: a title of the given kind.
Identity wanted(std::string title, Kind kind = Kind::movie) {
    Identity made;

    made.kind = kind;
    made.title = std::move(title);

    return made;
}

// The target of a wbsearchentities request for a title in a language.
std::string searched(const std::string& title, const std::string& language) {
    return "/w/api.php?action=wbsearchentities&format=json&type=item&limit=20&language=" + language + "&uselang=" + language +
           "&search=" + title;
}

// The target of a wbgetentities request for the ids, properties and languages.
std::string entities(const std::string& ids, const std::string& props = "labels%7Cclaims",
                     const std::string& languages = "pl%7Cen") {
    return "/w/api.php?action=wbgetentities&format=json&props=" + props + "&languages=" + languages + "&ids=" + ids;
}

// A claim whose value is an item, in the API's shape.
std::string item(const std::string& id, const std::string& rank = "normal") {
    return R"({"mainsnak": {"snaktype": "value", "datavalue": {"type": "wikibase-entityid", "value": {"entity-type": "item", "id": ")" +
           id + R"("}}}, "rank": ")" + rank + R"("})";
}

// A claim whose value is a string, in the API's shape.
std::string text(const std::string& value, const std::string& rank = "normal") {
    return R"({"mainsnak": {"snaktype": "value", "datavalue": {"type": "string", "value": ")" + value + R"("}}, "rank": ")" +
           rank + R"("})";
}

// A claim whose value is a time with day precision, in the API's shape.
std::string when(const std::string& time, const std::string& rank = "normal") {
    return R"({"mainsnak": {"snaktype": "value", "datavalue": {"type": "time", "value": {"time": ")" + time +
           R"(", "precision": 11}}}, "rank": ")" + rank + R"("})";
}

// A claim whose value is an English monolingual text, in the API's shape.
std::string titled(const std::string& value, const std::string& rank = "normal") {
    return R"({"mainsnak": {"snaktype": "value", "datavalue": {"type": "monolingualtext", "value": {"text": ")" + value +
           R"(", "language": "en"}}}, "rank": ")" + rank + R"("})";
}

// A claim whose value is a quantity in the given unit, in the API's shape.
std::string lasting(const std::string& amount, const std::string& unit) {
    return R"({"mainsnak": {"snaktype": "value", "datavalue": {"type": "quantity", "value": {"amount": ")" + amount +
           R"(", "unit": "http://www.wikidata.org/entity/)" + unit + R"("}}}, "rank": "normal"})";
}

const std::string heat = R"({"id": "Q496255", "labels": {"pl": {"language": "pl", "value": "Gorączka"},
    "en": {"language": "en", "value": "Heat"}},
  "claims": {
    "P31": [)" + item("Q11424") + R"(],
    "P1476": [)" + titled("Heat (wrong)", "deprecated") + "," + titled("Heat") + R"(],
    "P577": [)" + when("+1996-02-01T00:00:00Z") + "," + when("+1995-12-15T00:00:00Z") + "," +
                         when("+1990-01-01T00:00:00Z", "deprecated") + R"(],
    "P345": [)" + text("tt0000001") + "," + text("tt0113277", "preferred") + R"(],
    "P4947": [)" + text("949") + R"(],
    "P2047": [)" + lasting("+170", "Q7727") + R"(],
    "P57": [)" + item("Q295964") + R"(],
    "P58": [)" + item("Q295964") + R"(],
    "P136": [)" + item("Q959790") + "," + item("Q130232") + R"(],
    "P495": [)" + item("Q30") + R"(]
  }})";

const std::string person = R"({"id": "Q42", "labels": {"en": {"language": "en", "value": "Heat"}},
  "claims": {"P31": [)" + item("Q5") + R"(]}})";

const std::string show = R"({"id": "Q1079", "labels": {"en": {"language": "en", "value": "Breaking Bad"}},
  "claims": {
    "P31": [)" + item("Q5398426") + R"(],
    "P580": [)" + when("+2008-01-20T00:00:00Z") + R"(],
    "P582": [)" + when("+2013-09-29T00:00:00Z") + R"(],
    "P4983": [)" + text("1396") + R"(],
    "P8600": [)" + text("169") + R"(],
    "P345": [)" + text("tt0903747") + R"(],
    "P2047": [)" + lasting("+1", "Q25235") + R"(]
  }})";

// The identifiers on a candidate's card.
const std::map<std::string, std::string>& ids_of(const Candidate& one) {
    return *one.card.description.get<std::map<std::string, std::string>>(Trait::ids);
}

}

// A search in Polish: the hits go into a single wbgetentities request with labels in the configured
// language and the fallback one; only films (P31) remain, in the order of the hits. The title is the
// Polish label, the original title is P1476 without the deprecated rank, the year is the earliest
// release (P577) that is not deprecated, the runtime is in minutes, and the identifiers are Wikidata,
// IMDb (preferred rank before normal) and TMDB. There is no poster.
TRIAL("Wikidata: a film search gives candidates with the Polish and original titles, year and identifiers") {
    Stage stage;

    stage.web->said(searched("Heat", "pl"),
                    {answer(200, R"({"search": [{"id": "Q496255"}, {"id": "Q42"}, {"id": "Q496255"}, {"id": "Q1079"}, {"label": "bez numeru"}], "success": 1})")});
    stage.web->said(entities("Q496255%7CQ42%7CQ1079"),
                    {answer(200, R"({"entities": {"Q496255": )" + heat + R"(, "Q42": )" + person + R"(, "Q1079": )" + show + "}}")});

    const std::vector<Candidate> found = stage.source->seek(wanted("Heat"), polish).get();

    SAME(stage.web->targets(), (std::vector<std::string>{searched("Heat", "pl"), entities("Q496255%7CQ42%7CQ1079")}));
    SAME(stage.web->requests.front().url.host, std::string{"www.wikidata.org"});
    OUGHT(stage.web->requests.front().url.secure);
    SAME(found.size(), std::size_t{1});

    const Candidate& one = found.front();

    SAME(one.source, std::string{"wikidata"});
    SAME(one.id, std::string{"Q496255"});
    OUGHT(one.poster.empty());
    SAME(one.card.identity.kind, Kind::movie);
    SAME(one.card.identity.title, std::string{"Gorączka"});
    SAME(one.card.identity.years, (Years{1995, std::nullopt}));
    SAME(*one.card.description.get<std::string>(Trait::original), std::string{"Heat"});
    SAME(*one.card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{170});
    SAME(ids_of(one), (std::map<std::string, std::string>{{"wikidata", "Q496255"}, {"imdb", "tt0113277"}, {"tmdb", "949"}}));

    // The same hits searched for a series: only the series remains.
    stage.web->said(searched("Breaking%20Bad", "pl"), {answer(200, R"({"search": [{"id": "Q496255"}, {"id": "Q1079"}]})")});
    stage.web->said(entities("Q496255%7CQ1079"), {answer(200, R"({"entities": {"Q496255": )" + heat + R"(, "Q1079": )" + show + "}}")});

    const std::vector<Candidate> shows = stage.source->seek(wanted("Breaking Bad", Kind::series), polish).get();

    SAME(shows.size(), std::size_t{1});
    SAME(shows.front().id, std::string{"Q1079"});

    OUGHT(stage.source->suits(Kind::movie));
    OUGHT(stage.source->suits(Kind::series));
    OUGHT(!stage.source->suits(Kind::episode));
    SAME(stage.source->name(), std::string_view{"Wikidata"});
    SAME(stage.source->id(), std::string_view{"wikidata"});
}

// A series: the years it aired (P580–P582), the series' TMDB number (P4983) and TVmaze (P8600).
// Without a Polish label the title is the English one, which is also the original title when P1476
// is missing. A runtime in hours is counted in minutes.
TRIAL("Wikidata: a series with its airing years and TMDB and TVmaze numbers") {
    Stage stage;

    stage.web->said(searched("Breaking%20Bad", "pl"), {answer(200, R"({"search": [{"id": "Q1079"}]})")});
    stage.web->said(entities("Q1079"), {answer(200, R"({"entities": {"Q1079": )" + show + "}}")});

    const std::vector<Candidate> found = stage.source->seek(wanted("Breaking Bad", Kind::series), polish).get();

    SAME(found.size(), std::size_t{1});

    const Card& card = found.front().card;

    SAME(card.identity.kind, Kind::series);
    SAME(card.identity.title, std::string{"Breaking Bad"});
    SAME(*card.description.get<std::string>(Trait::original), std::string{"Breaking Bad"});
    SAME(card.identity.years, (Years{2008, 2013}));
    SAME(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{60});
    SAME(ids_of(found.front()),
         (std::map<std::string, std::string>{{"wikidata", "Q1079"}, {"imdb", "tt0903747"}, {"tmdb", "1396"}, {"tvmaze", "169"}}));

    // Bad data: a P345 number that is not a title in IMDb (a person) gives no IMDb number, and an end
    // of airing before the start is not an end.
    std::string odd = show;

    odd.replace(odd.find("tt0903747"), 9, "nm0186505");
    odd.replace(odd.find("+2013-09-29"), 11, "+2001-09-29");

    stage.web->said(searched("Breaking%20Bad", "pl"), {answer(200, R"({"search": [{"id": "Q1079"}]})")});
    stage.web->said(entities("Q1079"), {answer(200, R"({"entities": {"Q1079": )" + odd + "}}")});

    const std::vector<Candidate> again = stage.source->seek(wanted("Breaking Bad", Kind::series), polish).get();

    SAME(again.size(), std::size_t{1});
    OUGHT(!ids_of(again.front()).contains("imdb"));
    SAME(again.front().card.identity.years, (Years{2008, std::nullopt}));
}

// Without hits in the configured language the search runs a second time in English; without any hits
// the entities are not requested. With English configured there is a single search. The Brazilian
// variant has its own code in Wikidata. An empty title and a kind the source does not know make no
// request at all.
TRIAL("Wikidata: without hits in the configured language it searches in English, and without any it requests no entities") {
    Stage stage;

    stage.web->said(searched("Heat", "pl"), {answer(200, R"({"search": []})")});
    stage.web->said(searched("Heat", "en"), {answer(200, R"({"search": [{"id": "Q496255"}]})")});
    stage.web->said(entities("Q496255"), {answer(200, R"({"entities": {"Q496255": )" + heat + "}}")});

    SAME(stage.source->seek(wanted("Heat"), polish).get().size(), std::size_t{1});
    SAME(stage.web->targets(), (std::vector<std::string>{searched("Heat", "pl"), searched("Heat", "en"), entities("Q496255")}));

    Stage empty;

    empty.web->said(searched("Nic", "pl"), {answer(200, R"({"search": []})")});
    empty.web->said(searched("Nic", "en"), {answer(200, R"({"search": []})")});

    OUGHT(empty.source->seek(wanted("Nic"), polish).get().empty());
    SAME(empty.web->requests.size(), std::size_t{2});

    Stage english;

    english.web->said(searched("Nic", "en"), {answer(200, R"({"search": []})")});

    OUGHT(english.source->seek(wanted("Nic"), Tongue{"en-US", "en-US"}).get().empty());
    SAME(english.web->requests.size(), std::size_t{1});

    Stage brazil;

    brazil.web->said(searched("Nic", "pt-br"), {answer(200, R"({"search": [{"id": "Q496255"}]})")});
    brazil.web->said(entities("Q496255", "labels%7Cclaims", "pt-br%7Cpl%7Cen"), {answer(200, R"({"entities": {"Q496255": )" + heat + "}}")});

    const std::vector<Candidate> found = brazil.source->seek(wanted("Nic"), Tongue{"pt-BR", "pl-PL"}).get();

    SAME(found.size(), std::size_t{1});
    SAME(found.front().card.identity.title, std::string{"Gorączka"});

    OUGHT(english.source->seek(wanted(""), polish).get().empty());
    OUGHT(english.source->seek(wanted("Heat", Kind::episode), polish).get().empty());
    SAME(english.web->requests.size(), std::size_t{1});
}

// Details: the entity again, plus one request for the labels of the directors, writers, genres and
// countries, in the configured language or else in English; the same person in two roles is one label
// to fetch. An entity that is neither a film nor a series is a trouble.
TRIAL("Wikidata: details with directors, writers, genres and countries in the configured language") {
    Stage stage;

    stage.web->said(entities("Q496255"), {answer(200, R"({"entities": {"Q496255": )" + heat + "}}")});
    stage.web->said(entities("Q295964%7CQ959790%7CQ130232%7CQ30", "labels"), {answer(200, R"({"entities": {
        "Q295964": {"labels": {"en": {"language": "en", "value": "Michael Mann"}}},
        "Q959790": {"labels": {"pl": {"language": "pl", "value": "film kryminalny"}, "en": {"language": "en", "value": "crime film"}}},
        "Q130232": {"labels": {}},
        "Q30": {"labels": {"pl": {"language": "pl", "value": "Stany Zjednoczone"}}}}})")});

    Candidate one;

    one.source = "wikidata";
    one.id = "Q496255";

    const Card card = stage.source->detail(one, polish).get().card;

    SAME(card.identity.title, std::string{"Gorączka"});
    SAME(*card.description.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});
    SAME(*card.description.get<std::vector<std::string>>(Trait::writer), std::vector<std::string>{"Michael Mann"});
    SAME(*card.description.get<std::vector<std::string>>(Trait::genre), std::vector<std::string>{"film kryminalny"});
    SAME(*card.description.get<std::vector<std::string>>(Trait::country), std::vector<std::string>{"Stany Zjednoczone"});
    SAME(stage.web->requests.size(), std::size_t{2});

    Stage human;

    human.web->said(entities("Q42"), {answer(200, R"({"entities": {"Q42": )" + person + "}}")});

    one.id = "Q42";

    THREW((void)human.source->detail(one, polish).get());

    // An entity that points at no other items makes no request for labels.
    Stage bare;

    bare.web->said(entities("Q1079"), {answer(200, R"({"entities": {"Q1079": )" + show + "}}")});

    one.id = "Q1079";

    SAME(bare.source->detail(one, polish).get().card.identity.title, std::string{"Breaking Bad"});
    SAME(bare.web->requests.size(), std::size_t{1});
}

// A broken exchange: an API error with Wikidata's message, a response that is not JSON, one without
// results or without entities, and 404. A 429 is retried by the queue. Wikidata has no posters.
TRIAL("Wikidata: an API error, non-JSON and 404 are a broken exchange, 429 is retried, there are no posters") {
    const auto why = [](auto promise) -> std::optional<SourceTrouble::Why> {
        try {
            (void)std::move(promise).get();
        } catch (const SourceTrouble& trouble) {
            return trouble.why();
        } catch (...) {
            return std::nullopt;
        }

        return std::nullopt;
    };

    Stage stage;

    stage.web->said(searched("Blad", "pl"), {answer(200, R"({"error": {"code": "badvalue", "info": "Unrecognized value."}})")});
    stage.web->said(searched("Smieci", "pl"), {answer(200, "<html>")});
    stage.web->said(searched("Puste", "pl"), {answer(200, R"({"success": 1})")});
    stage.web->said(searched("Wpisy", "pl"), {answer(200, R"({"search": [{"id": "Q1"}]})")});
    stage.web->said(entities("Q1"), {answer(200, R"({"success": 1})")});

    SAME(why(stage.source->seek(wanted("Blad"), polish)), std::optional{SourceTrouble::Why::broken});
    SAME(why(stage.source->seek(wanted("Smieci"), polish)), std::optional{SourceTrouble::Why::broken});
    SAME(why(stage.source->seek(wanted("Puste"), polish)), std::optional{SourceTrouble::Why::broken});
    SAME(why(stage.source->seek(wanted("Wpisy"), polish)), std::optional{SourceTrouble::Why::broken});
    SAME(why(stage.source->seek(wanted("Brak"), polish)), std::optional{SourceTrouble::Why::broken});

    std::string said;

    try {
        (void)stage.source->seek(wanted("Blad"), polish).get();
    } catch (const SourceTrouble& trouble) {
        said = trouble.what();
    }

    OUGHT(said.find("Unrecognized value.") != std::string::npos);

    stage.web->said(searched("Tlok", "pl"), {answer(429, ""), answer(200, R"({"search": []})")});
    stage.web->said(searched("Tlok", "en"), {answer(200, R"({"search": []})")});

    OUGHT(stage.source->seek(wanted("Tlok"), polish).get().empty());

    Candidate one;

    one.source = "wikidata";
    one.id = "Q496255";

    SAME(why(stage.source->poster(one)), std::optional{SourceTrouble::Why::broken});
}

// A Wikidata address names the entry, by its page as `address` writes it or by its entity URI. It
// does not say the kind, so it is the kind looked for, when Wikidata serves it. Another page, an
// id of another shape or another host point at nothing, and nothing is asked.
TRIAL("Wikidata: an address of an entry points at it in the kind looked for, other addresses at nothing") {
    Stage stage;

    const std::optional<std::vector<Candidate>> film = linked_by(*stage.source, "https://www.wikidata.org/wiki/Q190050", Kind::movie);

    OUGHT(film.has_value() && film->size() == 1);
    SAME(film->front().id, std::string{"Q190050"});
    SAME(film->front().source, std::string{"wikidata"});
    SAME(film->front().card.identity.kind, Kind::movie);

    SAME(linked_by(*stage.source, "http://www.wikidata.org/entity/Q1079", Kind::series)->front().card.identity.kind, Kind::series);
    SAME(linked_by(*stage.source, "https://m.wikidata.org/wiki/Q193406", Kind::album)->front().card.identity.kind, Kind::album);

    OUGHT(!linked_by(*stage.source, "https://www.wikidata.org/wiki/Q190050", Kind::episode));
    OUGHT(!linked_by(*stage.source, "https://www.wikidata.org/wiki/Property:P345", Kind::movie));
    OUGHT(!linked_by(*stage.source, "https://www.wikidata.org/wiki/Q", Kind::movie));
    OUGHT(!linked_by(*stage.source, "https://www.wikidata.org/wiki/Q19x", Kind::movie));
    OUGHT(!linked_by(*stage.source, "https://en.wikipedia.org/wiki/Q190050", Kind::movie));
    SAME(stage.web->requests.size(), std::size_t{0});
}
