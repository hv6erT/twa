#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The count of a series: the episodes an item holds against the counts of the seasons a source
// gives (`Source::seasons`), in the scoring, in matching (asked for the leading candidates of an
// undecided item and kept in the memory), and in the places of episodes numbered across the series,
// which the counts tell the seasons of.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as UTF-8 with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// Writes a file under the root, creating its directories, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The contents of a file, empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// The plan of a film library at the root, in the Jellyfin layout, waited for.
Plan plan(const stdfs::path& root) {
    return planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Xml{talcite::adapters::pugixml::codec()}).get();
}

// A series candidate of the fake source with the id and title, without a year.
Candidate show(std::string id, std::string title) {
    Candidate made;

    made.source = "tvmaze";
    made.id = std::move(id);
    made.card.identity.kind = Kind::series;
    made.card.identity.title = std::move(title);

    return made;
}

// A fake series source: the candidates given, their details as they are, no titles of episodes,
// and the counts of the seasons of each candidate by its id. It counts the questions.
class Counting : public Source {
public:
    Counting(std::vector<Candidate> found, std::map<std::string, std::map<int, int>> counts)
        : found_(std::move(found)), counts_(std::move(counts)) {}

    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "TVmaze"; }

    // The fake poses as TVmaze.
    [[nodiscard]] std::string_view id() const override { return "tvmaze"; }

    // The fake knows series only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::series; }

    // Counts the question and answers with the candidates given at construction.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        sought.fetch_add(1);

        return talcite::ready(std::vector<Candidate>(found_));
    }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Counts the question and answers with the counts given for the candidate, none for another.
    [[nodiscard]] talcite::Promise<std::map<int, int>> seasons(Candidate one) override {
        sized.fetch_add(1);

        const auto found = counts_.find(one.id);

        return talcite::ready(found != counts_.end() ? std::map<int, int>(found->second) : std::map<int, int>{});
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override { return talcite::ready(talcite::Bytes{}); }

    std::atomic<int> sought{0};
    std::atomic<int> sized{0};

private:
    std::vector<Candidate> found_;
    std::map<std::string, std::map<int, int>> counts_;
};

// A search over the one fake.
Search searched(const std::shared_ptr<Counting>& source) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{source});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// The recognition of a series without a year holding episodes one to `many` numbered across it.
Recognition holding(int many) {
    Recognition made;

    made.identity.kind = Kind::series;
    made.identity.title = "Stawka większa niż życie";

    for (int number = 1; number <= many; ++number) made.held.push_back(Held{std::nullopt, number});

    return made;
}

// The candidate of the given id with the given counts.
Candidate counted_show(std::string id, std::map<int, int> counts) {
    Candidate made = show(std::move(id), "Stawka większa niż życie");

    made.seasons = std::move(counts);

    return made;
}

// The score of the candidate of the id among the ranked.
double score_of(const std::vector<Ranked>& all, const std::string& id) {
    for (const Ranked& one : all)
        if (one.candidate.id == id) return one.score;

    return -1;
}

// Puts `many` files "E01 - Odcinek" and on into the folder of the series under the root.
void numbered(const stdfs::path& root, int many) {
    for (int number = 1; number <= many; ++number)
        put(root, "Stawka większa niż życie/E" + std::string(number < 10 ? "0" : "") + std::to_string(number) + " - Odcinek.mkv");
}

// The steps as one line, separated by " | ", the moves only.
std::string moves(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps)
        if (const auto* moved = std::get_if<Moved>(&one)) made += (made.empty() ? "" : " | ") + slashed(moved->from) + " -> " + slashed(moved->to);

    return made;
}

}

// A candidate that holds every episode of the item and no more scores above one that holds them
// and more, and that one above one that lacks some; one without counts has no term. The term
// counts only when some candidate holds them all.
TRIAL("Count: the episodes an item holds weigh in the scoring") {
    const std::vector<Ranked> all = ranked(holding(18), {counted_show("1", {{1, 18}}), counted_show("2", {{1, 30}}), counted_show("3", {{1, 10}}),
                                                         show("4", "Stawka większa niż życie")});

    OUGHT(score_of(all, "1") > score_of(all, "2"));
    OUGHT(score_of(all, "2") > score_of(all, "3"));
    SAME(all.front().candidate.id, std::string{"1"});
    OUGHT(score_of(all, "4") > 0.99);

    const std::vector<Ranked> lacking = ranked(holding(18), {counted_show("3", {{1, 10}}), show("4", "Stawka większa niż życie")});

    OUGHT(score_of(lacking, "3") > 0.99);

    Recognition seasoned;

    seasoned.identity = holding(1).identity;
    seasoned.held = {Held{2, 13}, Held{0, 1}};

    const std::vector<Ranked> by_season = ranked(seasoned, {counted_show("1", {{1, 13}, {2, 13}}), counted_show("2", {{1, 13}, {2, 10}})});

    OUGHT(score_of(by_season, "1") > score_of(by_season, "2"));
}

// Two candidates alike by title do not decide; their counts, asked of the source, do, and the
// memory keeps them, so the next run asks nobody.
TRIAL("Count: an undecided series asks the counts of its leading candidates, and the memory keeps them") {
    const stdfs::path root = nooked("twa-liczba-pytanie");

    numbered(root, 18);

    const auto source = std::make_shared<Counting>(std::vector<Candidate>{show("1", "Stawka większa niż życie"), show("2", "Stawka większa niż życie")},
                                                   std::map<std::string, std::map<int, int>>{{"1", {{1, 18}}}, {"2", {{1, 6}}}});

    const Plan made = matched(plan(root), searched(source), twa::codecs::json()).get();
    const Placement& one = made.placements.front();

    SAME(one.chosen, std::optional<std::size_t>{0});
    SAME(one.candidates.front().candidate.id, std::string{"1"});
    OUGHT(one.candidates.front().candidate.seasons == (std::map<int, int>{{1, 18}}));
    SAME(source->sought.load(), 1);
    SAME(source->sized.load(), 2);
    OUGHT(one.doubts.empty());
    OUGHT(inside(root / ".twa" / "matches.json").find("\"seasons\"") != std::string::npos);

    const Plan again = matched(plan(root), searched(source), twa::codecs::json()).get();

    SAME(again.placements.front().candidates.front().candidate.id, std::string{"1"});
    SAME(source->sought.load(), 1);
    SAME(source->sized.load(), 2);
}

// Episodes numbered across the series take their seasons from the counts of the series they follow:
// the fourteenth of two seasons of thirteen is the first of the second. Holding the whole series,
// the season is no longer a guess. A candidate that decides at once has no counts from matching, so
// the episode run asks for them, and the cache keeps them.
TRIAL("Count: the counts of the seasons place episodes numbered across the series") {
    const stdfs::path root = nooked("twa-liczba-sezony");

    numbered(root, 26);

    const auto source = std::make_shared<Counting>(std::vector<Candidate>{show("7", "Stawka większa niż życie")},
                                                   std::map<std::string, std::map<int, int>>{{"7", {{1, 13}, {2, 13}}}});

    const Plan made = matched(plan(root), searched(source), twa::codecs::json()).get();
    const Placement& one = made.placements.front();

    SAME(one.chosen, std::optional<std::size_t>{0});
    SAME(source->sized.load(), 1);
    OUGHT(one.doubts.empty());

    const std::string steps = moves(one.steps);

    OUGHT(steps.find("Stawka większa niż życie/E13 - Odcinek.mkv -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E13 - Odcinek.mkv") !=
          std::string::npos);
    OUGHT(steps.find("Stawka większa niż życie/E14 - Odcinek.mkv -> Stawka większa niż życie/Season 02/Stawka większa niż życie S02E01 - Odcinek.mkv") !=
          std::string::npos);
    OUGHT(steps.find("Stawka większa niż życie/E26 - Odcinek.mkv -> Stawka większa niż życie/Season 02/Stawka większa niż życie S02E13 - Odcinek.mkv") !=
          std::string::npos);
    OUGHT(inside(root / ".twa" / "episodes.json").find("\"sizes\"") != std::string::npos);

    const Plan again = matched(plan(root), searched(source), twa::codecs::json()).get();

    SAME(source->sized.load(), 1);
    OUGHT(moves(again.placements.front().steps) == steps);
}

// Holding a part of a series of several seasons, the counts place the episodes, but the season
// stays a guess: only the person knows whether the files start at the series' beginning. A series
// of one season settles it.
TRIAL("Count: a part of a series of several seasons stays a guess, a series of one season does not") {
    const stdfs::path several = nooked("twa-liczba-czesc");

    numbered(several, 12);

    const auto parted = std::make_shared<Counting>(std::vector<Candidate>{show("7", "Stawka większa niż życie")},
                                                   std::map<std::string, std::map<int, int>>{{"7", {{1, 10}, {2, 10}}}});

    const Plan made = matched(plan(several), searched(parted), twa::codecs::json()).get();
    const Placement& one = made.placements.front();

    OUGHT(one.doubts == std::vector<Doubt>{Doubt::season_guessed});
    OUGHT(moves(one.steps).find("E11 - Odcinek.mkv -> Stawka większa niż życie/Season 02/Stawka większa niż życie S02E01 - Odcinek.mkv") !=
          std::string::npos);

    const stdfs::path single = nooked("twa-liczba-jeden");

    numbered(single, 12);

    const auto whole = std::make_shared<Counting>(std::vector<Candidate>{show("8", "Stawka większa niż życie")},
                                                  std::map<std::string, std::map<int, int>>{{"8", {{1, 18}}}});

    const Plan settled_plan = matched(plan(single), searched(whole), twa::codecs::json()).get();

    OUGHT(settled_plan.placements.front().doubts.empty());
}

// Following no candidate, the episodes go back under the first season with their own numbers, and
// the guess with them.
TRIAL("Count: without a candidate the episodes stand under the first season again") {
    const stdfs::path root = nooked("twa-liczba-bez");

    numbered(root, 14);

    const auto source = std::make_shared<Counting>(std::vector<Candidate>{show("7", "Stawka większa niż życie")},
                                                   std::map<std::string, std::map<int, int>>{{"7", {{1, 13}, {2, 13}}}});

    const Plan made = matched(plan(root), searched(source), twa::codecs::json()).get();

    OUGHT(moves(made.placements.front().steps).find("Season 02/Stawka większa niż życie S02E01") != std::string::npos);

    const Plan none = chosen(made, 0, std::nullopt).get();
    const Placement& one = none.placements.front();

    OUGHT(one.doubts == std::vector<Doubt>{Doubt::season_guessed});
    OUGHT(moves(one.steps).find("E14 - Odcinek.mkv -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E14 - Odcinek.mkv") !=
          std::string::npos);
}
