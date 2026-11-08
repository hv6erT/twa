#include "twa/match.hpp"
#include "twa/plan.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The other readings of a film's name as hypotheses: the recognition carries them
// (`Recognition::alternatives`), the match weighs a candidate by the reading it fits best, and
// the sources hear another reading only while the likeliest one does not decide. The sources are
// fakes with a table of answers; nothing goes to the network.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A film candidate of the given source with a title and a first year.
Candidate film(std::string source, std::string id, std::string title, std::optional<int> year) {
    Candidate one;

    one.source = std::move(source);
    one.id = std::move(id);
    one.card.identity.kind = Kind::movie;
    one.card.identity.title = std::move(title);
    one.card.identity.years.from = year;

    return one;
}

// The identity of a film with a title and a first year.
Identity titled_film(std::string title, std::optional<int> year) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// A fake source of films: it answers from a table by the title asked, whatever the year, as a
// search that found nothing with the year answers without it, and counts the questions.
class Tabled : public Source {
public:
    explicit Tabled(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

    // The display name, which is the same as the id.
    [[nodiscard]] std::string_view name() const override { return "tmdb"; }

    // The id of the source the candidates come from.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // The fake knows films only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Counts the question and answers with the table row for the title, or with nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);

        return talcite::ready(found == answers_.end() ? std::vector<Candidate>{} : std::vector<Candidate>(found->second));
    }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override { return talcite::ready(talcite::Bytes{}); }

    std::atomic<int> calls{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

// A search over the fake, in Polish with English as the fallback.
Search search(const std::shared_ptr<Tabled>& source) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{source});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// A film library in the Jellyfin layout at the root.
Library films(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The XML codec the planner reads NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under the root, creating its directories, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "wideo") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The recognition of the path, which must exist; an empty one after a failed check.
Recognition known(const stdfs::path& path, const Library& on) {
    const std::optional<Recognition> made = recognition(path, on, twa::codecs::Readers{coded()});

    OUGHT(made.has_value());

    return made.value_or(Recognition{});
}

// The titles of the alternatives, each with its year after a bar, nothing after it for no year.
std::vector<std::string> titles(const Recognition& one) {
    std::vector<std::string> made;

    for (const Identity& each : one.alternatives)
        made.push_back(each.title + "|" + (each.years.from ? std::to_string(*each.years.from) : ""));

    return made;
}

// The plan for the root, matched against the fake.
Plan hunted(const stdfs::path& root, const std::shared_ptr<Tabled>& source) {
    return matched(planned(films(root), coded()).get(), search(source), twa::codecs::json()).get();
}

}

// A film read from a release name carries the other readings of the name, a loose file and a file
// in its folder alike; a tidy name has none, and an NFO that names the film drops them.
TRIAL("Readings: a recognition from a release name carries the other readings") {
    const stdfs::path root = nooked("twa-odczyty-rozpoznanie");
    const Library on = films(root);

    const Recognition loose = known(put(root, "Blade.Runner.2049.1080p.BluRay.mkv"), on);

    SAME(loose.identity.title, std::string{"Blade Runner"});
    SAME(loose.identity.years.from, std::optional<int>{2049});
    OUGHT(titles(loose) == std::vector<std::string>{"Blade Runner 2049|"});

    const Recognition inside = known(put(root, "Death Race 2000/Death Race 2000.mkv"), on);

    OUGHT(titles(inside) == std::vector<std::string>{"Death Race 2000|"});

    OUGHT(known(put(root, "Heat (1995).mkv"), on).alternatives.empty());

    put(root, "Class of 1984/Class of 1984.nfo", "<movie><title>Class of 1984</title><year>1982</year></movie>");

    const Recognition told = known(put(root, "Class of 1984/Class of 1984.mkv"), on);

    SAME(told.identity.title, std::string{"Class of 1984"});
    OUGHT(told.alternatives.empty());
}

// The match weighs each candidate by the reading it fits best: the film of 2017 fits "Blade Runner
// 2049" without a year in full, and the film of 1982 fits "Blade Runner" from 2049 only by its
// title.
TRIAL("Readings: the match weighs a candidate by the reading it fits best") {
    Recognition ours;

    ours.identity = titled_film("Blade Runner", 2049);

    const std::vector<Candidate> theirs{film("tmdb", "78", "Blade Runner", 1982), film("tmdb", "335984", "Blade Runner 2049", 2017)};

    SAME(ranked(ours, theirs).front().candidate.id, std::string{"78"});
    OUGHT(!decisive(ranked(ours, theirs)));

    ours.alternatives.push_back(titled_film("Blade Runner 2049", std::nullopt));

    SAME(ranked(ours, theirs).front().candidate.id, std::string{"335984"});
    OUGHT(decisive(ranked(ours, theirs)));
}

// The likeliest reading of "Death Race 2000" is the film "Death Race" from 2000, which the source
// does not know: it answers with the film of 2008, which does not decide, so the source hears the
// other reading too and the film of 1975 decides. For "Blade Runner 2049" the answer to the
// likeliest reading holds the right film already, so the other reading is not asked.
TRIAL("Readings: the sources hear another reading only while the likeliest does not decide") {
    const stdfs::path race = nooked("twa-odczyty-wyscig");

    put(race, "Death.Race.2000.DVDRip.mkv");

    const auto racing = std::make_shared<Tabled>(std::map<std::string, std::vector<Candidate>>{
        {"Death Race", {film("tmdb", "10483", "Death Race", 2008)}},
        {"Death Race 2000", {film("tmdb", "13282", "Death Race 2000", 1975)}}});

    const Plan raced = hunted(race, racing);

    SAME(raced.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(raced.placements.front().candidates.front().candidate.id, std::string{"13282"});
    SAME(racing->calls.load(), 2);

    const stdfs::path runner = nooked("twa-odczyty-lowca");

    put(runner, "Blade.Runner.2049.1080p.BluRay.mkv");

    const auto running = std::make_shared<Tabled>(std::map<std::string, std::vector<Candidate>>{
        {"Blade Runner", {film("tmdb", "78", "Blade Runner", 1982), film("tmdb", "335984", "Blade Runner 2049", 2017)}}});

    const Plan ran = hunted(runner, running);

    SAME(ran.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(ran.placements.front().candidates.front().candidate.id, std::string{"335984"});
    SAME(running->calls.load(), 1);
}

// A search by title finds the titles that start with the words asked, so a reading whose title
// extends one asked is not asked again when that question found nothing ("Class of" finds nothing,
// neither would "Class of 1984"), or was asked with the reading's own year ("Heat" from 1995 holds
// "Heat Extended" from 1995).
TRIAL("Readings: a reading the earlier answers hold is not asked") {
    const stdfs::path school = nooked("twa-odczyty-szkola");

    put(school, "Class.of.1984.DVDRip.mkv");

    const auto nothing = std::make_shared<Tabled>(std::map<std::string, std::vector<Candidate>>{});

    (void)hunted(school, nothing);

    SAME(nothing->calls.load(), 1);

    const stdfs::path heat = nooked("twa-odczyty-goraczka");

    put(heat, "Heat.Extended.1995.1080p.mkv");

    const auto polish = std::make_shared<Tabled>(std::map<std::string, std::vector<Candidate>>{
        {"Heat", {film("tmdb", "949", "Gorączka", 1995)}}});

    const Plan made = hunted(heat, polish);

    OUGHT(!made.placements.front().chosen.has_value());
    SAME(polish->calls.load(), 1);
}
