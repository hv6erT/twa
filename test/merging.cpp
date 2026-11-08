#include "twa/match.hpp"
#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/inquiry.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Several sources at once: candidates of one work from different sources merge into one, the order
// of the sources sets precedence and stops the questions once something decides, and the cache of
// answers is kept per source. The sources are fakes with a table of answers; nothing goes to the
// network.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

using Ids = std::map<std::string, std::string>;

// A candidate of the given source with a title, a first year, identifiers and a kind.
Candidate made(std::string source, std::string id, std::string title, std::optional<int> year, Ids ids = {},
               Kind kind = Kind::movie) {
    Candidate one;

    one.source = std::move(source);
    one.id = std::move(id);
    one.card.identity.kind = kind;
    one.card.identity.title = std::move(title);
    one.card.identity.years.from = year;

    if (!ids.empty()) one.card.description.set(Trait::ids, std::move(ids));

    return one;
}

// The candidate's identifiers, or null when it has none.
const Ids* ids_of(const Candidate& one) { return one.card.description.get<Ids>(Trait::ids); }

// A fake source with the given name: it answers from a table by the recognized title and counts the
// questions.
class Named : public Source {
public:
    Named(std::string id, std::map<std::string, std::vector<Candidate>> answers)
        : id_(std::move(id)), answers_(std::move(answers)) {}

    // The display name, which is the same as the id.
    [[nodiscard]] std::string_view name() const override { return id_; }

    // The id given at construction.
    [[nodiscard]] std::string_view id() const override { return id_; }

    // The fake knows films only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Counts the question and answers with the table row for the title, or with nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);
        const std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::ready(std::vector<Candidate>(given));
    }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    std::atomic<int> calls{0};

private:
    std::string id_;
    std::map<std::string, std::vector<Candidate>> answers_;
};

// A search over the given fakes in the given order, in Polish with English as the fallback,
// optionally offline.
Search search(std::vector<std::shared_ptr<Named>> sources, bool offline = false) {
    Search made;

    for (const std::shared_ptr<Named>& one : sources) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};
    made.offline = offline;

    return made;
}

// A film library in the Jellyfin layout at the root.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The plan for the root, matched against the sources of the search.
Plan hunted(const stdfs::path& root, Search given) {
    return matched(planned(film(root), twa::codecs::Xml{talcite::adapters::pugixml::codec()}).get(), std::move(given),
                   twa::codecs::json())
        .get();
}

// The contents of the library's match cache, .twa/matches.json.
std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

}

TRIAL("Merging: a shared identifier joins, a different one separates, and the kind must agree") {
    const Candidate tmdb = made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}});
    const Candidate wiki = made("wikidata", "Q496255", "Heat", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    OUGHT(alike(tmdb, wiki));
    OUGHT(alike(wiki, tmdb));

    // A shared key with a different value decides the other way, though title and year agree.
    OUGHT(!alike(made("tmdb", "1", "Heat", 1995, {{"tmdb", "1"}}), made("wikidata", "Q1", "Heat", 1995, {{"tmdb", "2"}})));

    // TMDB numbers films and series separately: the same number with another kind is another work.
    OUGHT(!alike(made("tmdb", "1399", "Gra o tron", 2011, {{"tmdb", "1399"}}),
                 made("wikidata", "Q23572", "Game of Thrones", 2011, {{"tmdb", "1399"}}, Kind::series)));

    // An empty value is not a shared key.
    OUGHT(!alike(made("tmdb", "1", "Heat", 1995, {{"imdb", ""}}), made("wikidata", "Q1", "Gorączka", 1995, {{"imdb", ""}})));
}

TRIAL("Merging: without a shared identifier the title and the same year decide, and different years stay apart") {
    Candidate tvmaze = made("tvmaze", "169", "Breaking Bad", 2008, {{"tvmaze", "169"}}, Kind::series);
    const Candidate tmdb = made("tmdb", "1396", "Breaking Bad", 2008, {{"tmdb", "1396"}}, Kind::series);

    OUGHT(alike(tvmaze, tmdb));

    // The original title on one side matches the plain title on the other, after normalizing.
    Candidate polish = made("tmdb", "949", "Gorączka", 1995);

    polish.card.description.set(Trait::original, std::string{"Heat"});

    OUGHT(alike(polish, made("wikidata", "Q1", "HEAT!", 1995)));

    // A remake: the same title, another year.
    OUGHT(!alike(made("tmdb", "593", "Solaris", 1972), made("wikidata", "Q2", "Solaris", 2002)));

    // Without a year on either side there is no guessing.
    OUGHT(!alike(made("tmdb", "593", "Solaris", std::nullopt), made("wikidata", "Q2", "Solaris", 1972)));

    // An empty title, including one that normalizes to nothing, joins nothing.
    OUGHT(!alike(made("tmdb", "1", "", 1995), made("wikidata", "Q1", "", 1995)));
    OUGHT(!alike(made("tmdb", "1", "?!", 1995), made("wikidata", "Q1", "…", 1995)));

    tvmaze.card.identity.kind = Kind::movie;

    OUGHT(!alike(tvmaze, tmdb));
}

TRIAL("Merging: the earlier source leads, the later one fills the gaps, and the absorbed keys stay") {
    Candidate tmdb = made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}});

    tmdb.poster = "/949.jpg";

    Candidate wiki = made("wikidata", "Q496255", "Heat", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    wiki.card.description.set(Trait::original, std::string{"Heat"});
    wiki.card.description.set(Trait::director, std::vector<std::string>{"Michael Mann"});

    const std::vector<std::string> order{"tmdb", "wikidata"};

    // The order of the answers does not matter; the order from the settings leads. The leader's
    // poster stays, even if the absorbed candidate has its own.
    Candidate pictured = wiki;

    pictured.poster = "/inny.jpg";

    const std::vector<Candidate> one = merged({pictured, tmdb}, order);

    SAME(one.size(), std::size_t{1});
    SAME(one.front().source, std::string{"tmdb"});
    SAME(one.front().card.identity.title, std::string{"Gorączka"});
    SAME(one.front().poster, std::string{"/949.jpg"});
    SAME(*one.front().card.description.get<std::string>(Trait::original), std::string{"Heat"});
    SAME(*one.front().card.description.get<std::vector<std::string>>(Trait::director),
         std::vector<std::string>{"Michael Mann"});
    SAME(*ids_of(one.front()), (Ids{{"tmdb", "949"}, {"imdb", "tt0113277"}}));
    SAME(one.front().also, std::vector<std::string>{"wikidata:Q496255"});

    // The reverse order: Wikidata leads, and TMDB only fills the gaps.
    const std::vector<std::string> back{"wikidata", "tmdb"};
    const std::vector<Candidate> two = merged({tmdb, wiki}, back);

    SAME(two.size(), std::size_t{1});
    SAME(two.front().source, std::string{"wikidata"});
    SAME(two.front().card.identity.title, std::string{"Heat"});

    // A leader without a poster takes the absorbed one's poster together with the name of its
    // source, since only that source can fetch it.
    SAME(two.front().poster, std::string{"/949.jpg"});
    SAME(two.front().pictured, std::string{"tmdb"});
    SAME(two.front().also, std::vector<std::string>{"tmdb:949"});

    // A source outside the order goes last; the third absorbed candidate adds its key.
    const Candidate other = made("inne", "7", "Gorączka", 1995, {{"tmdb", "949"}});
    const std::vector<Candidate> three = merged({other, wiki, tmdb}, order);

    SAME(three.size(), std::size_t{1});
    SAME(three.front().source, std::string{"tmdb"});
    SAME(three.front().also, (std::vector<std::string>{"wikidata:Q496255", "inne:7"}));

    // Different works stay apart, in the order of the sources.
    const std::vector<Candidate> apart = merged({made("wikidata", "Q2", "Solaris", 2002), made("tmdb", "593", "Solaris", 1972)}, order);

    SAME(apart.size(), std::size_t{2});
    SAME(apart.front().source, std::string{"tmdb"});
}

TRIAL("Merging: two entries of one source stay apart, also through a third") {
    const std::vector<std::string> order{"tvmaze", "wikidata"};

    const std::vector<Candidate> same_source =
        merged({made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014)}, order);

    SAME(same_source.size(), std::size_t{2});

    // Wikidata fits both; the first absorbs it, and the second TVmaze entry does not join the first
    // through it.
    const std::vector<Candidate> bridged = merged(
        {made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014), made("wikidata", "Q1", "Fargo", 2014)}, order);

    SAME(bridged.size(), std::size_t{2});
    SAME(bridged.front().also, std::vector<std::string>{"wikidata:Q1"});
    OUGHT(bridged.back().also.empty());

    // Wikidata leads: it absorbs the first TVmaze entry but not the second, since the absorbed one
    // stands in `also`.
    const std::vector<std::string> first{"wikidata", "tvmaze"};

    const std::vector<Candidate> led = merged(
        {made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014), made("wikidata", "Q1", "Fargo", 2014)}, first);

    SAME(led.size(), std::size_t{2});
    SAME(led.front().source, std::string{"wikidata"});
    SAME(led.front().also, std::vector<std::string>{"tvmaze:1"});
    SAME(led.back().id, std::string{"2"});
}

// The same entry of one source twice is one candidate, completed from the second: so is an entry
// a candidate of another source already absorbed. Entries without an id (entered by hand) are each
// their own.
TRIAL("Merging: the same entry twice is one candidate") {
    const std::vector<std::string> order{"tmdb", "wikidata"};

    Candidate later = made("tmdb", "790", "Agatha Christie's Poirot", 1989);

    later.card.description.set(Trait::original, std::string{"Agatha Christie's Poirot"});

    const std::vector<Candidate> twice = merged({made("tmdb", "790", "Agatha Christie's Poirot", 1989), later}, order);

    SAME(twice.size(), std::size_t{1});
    OUGHT(twice.front().also.empty());
    OUGHT(twice.front().card.description.get<std::string>(Trait::original) != nullptr);

    const std::vector<Candidate> absorbed =
        merged({made("tmdb", "790", "Poirot", 1989), made("wikidata", "Q1", "Poirot", 1989), made("wikidata", "Q1", "Poirot", 1989)}, order);

    SAME(absorbed.size(), std::size_t{1});
    SAME(absorbed.front().also, std::vector<std::string>{"wikidata:Q1"});

    SAME(merged({made("entered", "", "Poirot", 1989), made("entered", "", "Poirot", 1990)}, order).size(), std::size_t{2});
}

// A source that finds the same entry under two readings of a name gives it once: the window lists
// what the source knows, not how many times it was asked.
TRIAL("Sources: the same entry found under two readings of a name is one candidate") {
    const auto tmdb = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                          {"Poirot", {made("tmdb", "790", "Agatha Christie's Poirot", 1989)}},
                                                          {"Hercule Poirot", {made("tmdb", "790", "Agatha Christie's Poirot", 1989)}}});

    Question question;
    question.from = stdfs::path{"/pobrane/Poirot.mkv"};
    question.known.identity.kind = Kind::movie;
    question.known.identity.title = "Poirot";
    question.known.identity.years.from = 1995;

    Identity other;
    other.kind = Kind::movie;
    other.title = "Hercule Poirot";
    question.known.alternatives.push_back(other);

    const Answer got = inquired(search({tmdb}), question, {}).get();

    SAME(tmdb->calls.load(), 2);
    SAME(got.candidates.size(), std::size_t{1});
}

// Without merging, the same work from two sources would stand on the list twice with equal scores,
// neither would lead and nothing would decide, both in a manual search, which asks all sources, and
// in the cache, which keeps the answers of both. The later source also adds the original title, so a
// candidate that did not decide alone decides once merged.
TRIAL("Sources: the same work from two sources is one candidate and decides") {
    const auto tmdb = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                          {"Heat", {made("tmdb", "949", "Heat", 1995, {{"tmdb", "949"}})}}});

    Candidate wiki_heat = made("wikidata", "Q496255", "Gorączka", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    wiki_heat.card.description.set(Trait::original, std::string{"Heat"});

    const auto wiki =
        std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {wiki_heat}}});

    Identity wanted;

    wanted.title = "Heat";
    wanted.years.from = 1995;

    const std::vector<Ranked> found = sought(search({tmdb, wiki}), wanted).get();

    SAME(found.size(), std::size_t{1});
    OUGHT(decisive(found));
    SAME(*ids_of(found.front().candidate), (Ids{{"tmdb", "949"}, {"imdb", "tt0113277"}}));

    // The first source gives only the Polish title without the original, which is too weak; Wikidata
    // adds the original.
    const stdfs::path root = nooked("twa-zrodla-dwa");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto polish = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                            {"Heat", {made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}})}}});
    const auto bridge = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {wiki_heat}}});

    const Plan both = hunted(root, search({polish, bridge}));

    SAME(both.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(both.placements.front().candidates.size(), std::size_t{1});
    SAME(both.placements.front().candidates.front().candidate.source, std::string{"tmdb"});
    SAME(polish->calls.load(), 1);
    SAME(bridge->calls.load(), 1);
}

TRIAL("Sources: when an earlier one decides, the later ones are not asked, and the cache does not ask them later") {
    const stdfs::path root = nooked("twa-zrodla-kolejnosc");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto first = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                           {"Heat", {made("tmdb", "949", "Heat", 1995)}}});
    const auto second = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{
                                                                {"Heat", {made("wikidata", "Q1", "Heat", 1995)}}});

    const Plan once = hunted(root, search({first, second}));

    SAME(once.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(first->calls.load(), 1);
    SAME(second->calls.load(), 0);

    // The second run: the cache decides, so no source hears a question, neither the one that answered
    // nor the one that was not asked.
    const Plan again = hunted(root, search({first, second}));

    SAME(again.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(first->calls.load(), 1);
    SAME(second->calls.load(), 0);

    // The reverse order: the cache still decides, and what was remembered leads.
    (void)hunted(root, search({second, first}));

    SAME(second->calls.load(), 0);
}

TRIAL("Cache: a source added later is asked on its own, and the others' answers stay") {
    const stdfs::path root = nooked("twa-zrodla-dolozone");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto first = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});
    const auto later = std::make_shared<Named>(
        "wikidata", std::map<std::string, std::vector<Candidate>>{{"solaris", {made("wikidata", "Q1", "Solaris", 1972)}}});

    (void)hunted(root, search({first}));

    SAME(first->calls.load(), 1);

    // A remake: nothing decides, so the added source is asked on its own, and the first one's answers
    // come from the cache.
    const Plan grown = hunted(root, search({first, later}));

    SAME(first->calls.load(), 1);
    SAME(later->calls.load(), 1);
    SAME(grown.placements.front().candidates.size(), std::size_t{2});
    OUGHT(remembered(root).find("\"answered\"") != std::string::npos);
    OUGHT(remembered(root).find("Q1") != std::string::npos);
    OUGHT(remembered(root).find("2103") != std::string::npos);

    // Both have answered, so the third run asks nobody and does not rewrite the entry: the time of the
    // question, set back by hand here, stays.
    const std::string before = std::regex_replace(remembered(root), std::regex{"\"asked\" *: *[0-9]+"}, "\"asked\": 7");

    OUGHT(before.find("\"asked\": 7") != std::string::npos);

    std::ofstream{root / ".twa" / "matches.json", std::ios::binary | std::ios::trunc} << before;

    (void)hunted(root, search({first, later}));

    SAME(first->calls.load(), 1);
    SAME(later->calls.load(), 1);
    SAME(remembered(root), before);
}

// An entry written without the list of answering sources does not know who answered; it counts as
// if all of them had.
TRIAL("Cache: an entry without the list of answers does not ask the sources again") {
    const stdfs::path root = nooked("twa-zrodla-dawny-wpis");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});

    (void)hunted(root, search({tmdb}));

    const std::string old = std::regex_replace(remembered(root), std::regex{",\\s*\"answered\"\\s*:\\s*\\[[^\\]]*\\]"}, "");

    OUGHT(old.find("answered") == std::string::npos);
    OUGHT(old.find("2103") != std::string::npos);

    std::ofstream{root / ".twa" / "matches.json", std::ios::binary | std::ios::trunc} << old;

    const Plan again = hunted(root, search({tmdb}));

    SAME(tmdb->calls.load(), 1);
    SAME(again.placements.front().candidates.size(), std::size_t{2});
}

TRIAL("Cache: candidates of a turned-off source do not return, and a source turned back on returns without the network") {
    const stdfs::path root = nooked("twa-zrodla-wylaczone");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});
    const auto wiki = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{});

    const Plan first = hunted(root, search({tmdb}));

    SAME(first.placements.front().candidates.size(), std::size_t{2});

    // TMDB turned off: its candidates are gone, and Wikidata is asked, because it has not answered
    // yet.
    const Plan off = hunted(root, search({wiki}));

    OUGHT(off.placements.front().candidates.empty());
    SAME(wiki->calls.load(), 1);

    // TMDB back on: its answer is in the cache, so nobody asks the network.
    const Plan back = hunted(root, search({tmdb, wiki}));

    SAME(back.placements.front().candidates.size(), std::size_t{2});
    SAME(tmdb->calls.load(), 1);
    SAME(wiki->calls.load(), 1);
}

// The cache keeps the candidates' identifiers, because merging goes by them: two different titles, one
// shared TMDB number.
TRIAL("Cache: merging by identifiers works from the cache too") {
    const stdfs::path root = nooked("twa-zrodla-pamiec-numerow");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                          {"Heat", {made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}})}}});
    const auto wiki = std::make_shared<Named>(
        "wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {made("wikidata", "Q496255", "Fieber", 1995, {{"tmdb", "949"}})}}});

    // Neither title is "Heat", so nothing decides, and each source hears the other reading of the
    // name too: "Heat 1995" without a year.
    const Plan asked = hunted(root, search({tmdb, wiki}));

    SAME(tmdb->calls.load(), 2);
    SAME(wiki->calls.load(), 2);
    SAME(asked.placements.front().candidates.size(), std::size_t{1});

    const Plan again = hunted(root, search({tmdb, wiki}));

    SAME(tmdb->calls.load(), 2);
    SAME(wiki->calls.load(), 2);
    SAME(again.placements.front().candidates.size(), std::size_t{1});
    SAME(*ids_of(again.placements.front().candidates.front().candidate), (Ids{{"tmdb", "949"}}));
}

TRIAL("Offline: the cache answers, and the sources hear no question") {
    const stdfs::path root = nooked("twa-zrodla-bez-sieci");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";
    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"Heat", {made("tmdb", "949", "Heat", 1995)}},
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});

    const Plan offline = hunted(root, search({tmdb}, true));

    SAME(tmdb->calls.load(), 0);

    for (const Placement& one : offline.placements) {
        SAME(one.standing, Standing::doubtful);
        OUGHT(one.candidates.empty());
    }

    (void)hunted(root, search({tmdb}));

    SAME(tmdb->calls.load(), 2);

    // With a cache: offline, what decided before decides, and the rest waits with its candidates.
    const Plan remembered_plan = hunted(root, search({tmdb}, true));

    SAME(tmdb->calls.load(), 2);

    std::size_t settled = 0;

    for (const Placement& one : remembered_plan.placements) {
        if (one.chosen) ++settled;

        OUGHT(!one.candidates.empty());
    }

    SAME(settled, std::size_t{1});

    // Without any source the cache answers too. Nobody turned TMDB off, but it is absent, so its
    // candidates are not shown (just as for a turned-off source).
    const Plan none = hunted(root, search({}, true));

    for (const Placement& one : none.placements) OUGHT(one.candidates.empty());
}
