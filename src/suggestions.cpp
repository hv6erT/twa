#include "suggestions.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <numeric>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/trouble.hpp"

#include "imdb.hpp"
#include "imdbsource.hpp"
#include "library.hpp"

// What the review suggests beyond the rules of the library (`Suggestions`): for now the episodes and
// the seasons a series lacks, ranked by what the series is worth and how near it is to whole; and
// the marks put on suggestions, kept in the library's `.twa/suggestions.json`.
namespace twa {

namespace {

constexpr std::int64_t marks_version = 1;

// The share of its seasons' coverage a missing season must stand among for the whole of it to be
// suggested, and the coverage from which a season's missing episodes are.
constexpr double whole_season_from = 0.8;
constexpr double episodes_from = 0.5;

// The fewest votes that weigh a rating as much as the library's mean does.
constexpr double least_prior_votes = 500.0;

// The days the episodes of a series kept from a source are trusted: of one that ended, and of one
// still running.
constexpr std::chrono::days ended_fresh{30};
constexpr std::chrono::days running_fresh{7};

// The words of `Mark` in suggestions.json.
constexpr std::array<std::pair<Mark, std::string_view>, 3> mark_words{{{Mark::best, "best"}, {Mark::keep, "keep"}, {Mark::skip, "skip"}}};

// The identity of IMDb among `known`, or none.
std::optional<std::string> imdb_of(const std::vector<Identity>& known) {
    for (const Identity& one : known)
        if (one.kind == "imdb") return one.id;

    return std::nullopt;
}

// The numbers a recognized item is known by: its own, then those of the best candidate the sources
// gave when they are certain of it (the candidate's own first), each once.
std::vector<Identity> numbers_of(const Recognized& one) {
    std::vector<Identity> made = one.known;
    const auto add = [&made](const Identity& number) {
        if (!number.id.empty() && std::find(made.begin(), made.end(), number) == made.end()) made.push_back(number);
    };
    const bool certain = one.consulted && one.consulted->judged.verdict == Verdict::certain;

    if (const Candidate* best = certain ? one.consulted->best() : nullptr) {
        add(Identity{best->source, best->id});

        for (const Identity& number : best->numbers) add(number);
    }

    return made;
}

}

// "S03" for the season `season`.
std::string season_code(int season) {
    char made[16];

    (void)std::snprintf(made, sizeof made, "S%02d", season);

    return made;
}

// How much of what has been aired the series holds, over all its seasons: 0 without any.
double SeriesGaps::covered() const {
    std::size_t expected = 0;
    std::size_t owned = 0;

    for (const SeasonGaps& one : seasons) {
        expected += one.expected;
        owned += one.owned;
    }

    return expected == 0 ? 0.0 : static_cast<double>(owned) / static_cast<double>(expected);
}

// The seasons of the episodes `listed` (by a source) against those `owned`, by the day `today`:
// each season (but the specials, season 0) with how many of its episodes have been aired, how many
// of those are owned and which are missing. An episode counts as aired by its day where the source
// gives one; without a day, every episode of a series that `ended`, else every one before the last
// season listed and, of the last, those after which a later one is owned. The missing episodes of a
// season are suggested when half of it is owned or a season beside it is whole; a season none of
// whose episodes is owned is suggested whole when the other seasons are owned, on average, four
// fifths at least.
std::vector<SeasonGaps> season_gaps(const std::vector<Telecast>& listed, const Aired& owned, bool ended, std::chrono::sys_days today) {
    int last = 0;
    std::map<int, int> latest_owned;

    for (const Telecast& one : listed)
        if (one.season > 0 && one.number > 0) last = std::max(last, one.season);

    for (const auto& [season, number] : owned) latest_owned[season] = std::max(latest_owned[season], number);

    std::map<int, std::vector<Telecast>> aired;
    std::set<std::pair<int, int>> seen;

    for (const Telecast& one : listed) {
        if (one.season <= 0 || one.number <= 0 || !seen.insert({one.season, one.number}).second) continue;

        bool due = false;

        if (one.aired) due = *one.aired <= today;
        else if (ended || one.season < last) due = true;
        else due = latest_owned.contains(one.season) && latest_owned.at(one.season) > one.number;

        if (due) aired[one.season].push_back(one);
    }

    std::vector<SeasonGaps> made;

    for (auto& [season, episodes] : aired) {
        SeasonGaps one;

        one.season = season;
        one.expected = episodes.size();

        std::sort(episodes.begin(), episodes.end(), [](const Telecast& a, const Telecast& b) { return a.number < b.number; });

        for (const Telecast& episode : episodes) {
            if (owned.contains({episode.season, episode.number})) ++one.owned;
            else one.missing.push_back(episode);
        }

        made.push_back(std::move(one));
    }

    const auto coverage = [](const SeasonGaps& one) { return static_cast<double>(one.owned) / static_cast<double>(one.expected); };

    for (std::size_t at = 0; at < made.size(); ++at) {
        SeasonGaps& one = made[at];

        if (one.owned == one.expected) continue;

        if (one.owned > 0) {
            const bool whole_beside = std::any_of(made.begin(), made.end(), [&one](const SeasonGaps& other) {
                return (other.season == one.season - 1 || other.season == one.season + 1) && other.owned == other.expected;
            });

            one.suggested = coverage(one) >= episodes_from || whole_beside;

            continue;
        }

        if (made.size() < 2) continue;

        double others = 0.0;

        for (std::size_t other = 0; other < made.size(); ++other)
            if (other != at) others += coverage(made[other]);

        one.whole = one.suggested = others / static_cast<double>(made.size() - 1) >= whole_season_from;
    }

    return made;
}

// The mean rating `library` has and the votes that weigh as much as it does: the quarter of the
// titles with the fewest votes, but no fewer than 500. Without any rating, a mean of nought.
RatingPrior rating_prior(std::vector<Rated> library) {
    RatingPrior made;

    if (library.empty()) return made;

    std::sort(library.begin(), library.end(), [](const Rated& a, const Rated& b) { return a.votes < b.votes; });

    double sum = 0.0;

    for (const Rated& one : library) sum += one.rating;

    made.mean = sum / static_cast<double>(library.size());
    made.votes = std::max(least_prior_votes, static_cast<double>(library[(library.size() - 1) / 4].votes));

    return made;
}

// The rating of `one` weighed by its votes against the library's (`prior`): v/(v+m)·R + m/(v+m)·C;
// the library's mean for a title without one.
double weighted_rating(const std::optional<Rated>& one, const RatingPrior& prior) {
    if (!one) return prior.mean;

    const double votes = static_cast<double>(one->votes);

    return votes / (votes + prior.votes) * one->rating + prior.votes / (votes + prior.votes) * prior.mean;
}

// The suggestions of the series `name` at `place` lacking what `series` says: one for each season
// whose missing episodes are suggested ("missing:<id>:S03"), one for each season suggested whole
// ("season:<id>:3"); each ranked by the series' weighted rating times how much of it is owned.
std::vector<Suggestion> gaps_suggested(const std::string& place, const std::string& name, const SeriesGaps& series) {
    std::vector<Suggestion> made;

    for (const SeasonGaps& one : series.seasons) {
        if (!one.suggested) continue;

        Suggestion suggested;

        suggested.group = Suggested::complete;
        suggested.key = one.whole ? "season:" + series.id + ":" + std::to_string(one.season) : "missing:" + series.id + ":" + season_code(one.season);
        suggested.place = place;
        suggested.name = name;
        suggested.season = one.season;
        suggested.priority = series.weighted * series.covered();
        suggested.series = series;
        made.push_back(std::move(suggested));
    }

    return made;
}

// The episodes the video files among `files` are by their names (`named`, `now` the year), a file of
// several ("S01E01-E02") counting for each.
Aired episodes_owned(const std::vector<tal::fs::Entry>& files, int now) {
    Aired made;

    for (const tal::fs::Entry& one : files) {
        if (one.type == tal::fs::Type::folder || !video(one.where.name())) continue;

        const Named name = named(one.where, now);

        if (!name.season || !name.episode) continue;

        for (int number = *name.episode; number <= std::max(*name.episode, name.last_episode.value_or(*name.episode)); ++number) made.insert({*name.season, number});
    }

    return made;
}

// The print of an item made of `files`: the first sixteen hexadecimal digits of SHA-256 over their
// places, sizes and times of change, in the order of their places; another when any of them changes.
std::string item_print(std::vector<PrintedFile> files) {
    std::sort(files.begin(), files.end(), [](const PrintedFile& a, const PrintedFile& b) { return a.place < b.place; });

    std::string text;

    for (const PrintedFile& one : files) text += one.place + "\t" + std::to_string(one.size) + "\t" + std::to_string(one.modified) + "\n";

    const tal::Bytes sum = tal::crypto::summed(tal::crypto::Sum::sha256, tal::bytes(text));
    std::string made;
    char digits[4];

    for (std::size_t at = 0; at < 8 && at < sum.size(); ++at) {
        (void)std::snprintf(digits, sizeof digits, "%02x", static_cast<unsigned>(sum[at]));
        made += digits;
    }

    return made;
}

// Where the library at `root` keeps the marks of its suggestions.
tal::Path suggestions_file(const tal::Path& root) { return root / den / suggestions_name; }

// suggestions.json of `marks`, its version first.
std::string marks_written(const std::vector<Marked>& marks) {
    tal::json::Value list = tal::json::Value::array();

    for (const Marked& one : marks) {
        tal::json::Value each = tal::json::Value::object();
        const auto word = std::find_if(mark_words.begin(), mark_words.end(), [&one](const auto& pair) { return pair.first == one.mark; });

        each.put("place", one.place);
        each.put("mark", std::string{word->second});

        if (!one.print.empty()) each.put("print", one.print);

        if (!one.suggestion.empty()) each.put("suggestion", one.suggestion);

        each.put("name", one.name);
        list.push(std::move(each));
    }

    tal::json::Value made = tal::json::Value::object();

    made.put("version", marks_version);
    made.put("marks", std::move(list));

    return tal::json::written(made, true) + "\n";
}

// The marks suggestions.json `text` holds; none of a text that is not one of this version, and a
// mark without a place or of an unknown word passes.
std::vector<Marked> marks_read(std::string_view text) {
    std::vector<Marked> made;
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return made;
    }

    const tal::json::Value* version = document.kind() == tal::json::Kind::object ? document.find("version") : nullptr;
    const tal::json::Value* marks = version != nullptr ? document.find("marks") : nullptr;

    if (version == nullptr || version->kind() != tal::json::Kind::integer || version->integer() != marks_version || marks == nullptr || marks->kind() != tal::json::Kind::array) return made;

    const auto text_of = [](const tal::json::Value& one, std::string_view name) {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::string ? field->string() : std::string{};
    };

    for (std::size_t at = 0; at < marks->size(); ++at) {
        const tal::json::Value& one = marks->at(at);

        if (one.kind() != tal::json::Kind::object) continue;

        const std::string word = text_of(one, "mark");
        const auto found = std::find_if(mark_words.begin(), mark_words.end(), [&word](const auto& pair) { return pair.second == word; });
        Marked each;

        each.place = text_of(one, "place");
        each.print = text_of(one, "print");
        each.suggestion = text_of(one, "suggestion");
        each.name = text_of(one, "name");

        if (each.place.empty() || found == mark_words.end()) continue;

        each.mark = found->first;
        made.push_back(std::move(each));
    }

    return made;
}

// Whether `marks` put the suggestion `one` (of an item whose print is `print`) away: skipped, by
// its key; an item kept, of a suggestion to remove it; an item at its best, while its print stays,
// of a suggestion to change it for a better one.
bool marked_away(const std::vector<Marked>& marks, const Suggestion& one, const std::string& print) {
    return std::any_of(marks.begin(), marks.end(), [&one, &print](const Marked& mark) {
        switch (mark.mark) {
            case Mark::skip: return mark.suggestion == one.key;
            case Mark::keep: return one.group == Suggested::remove && mark.place == one.place;
            case Mark::best: return one.group == Suggested::upgrade && mark.place == one.place && mark.print == print;
        }

        return false;
    });
}

// The suggestions of the library `intake` reviews, counted once the review has recognized it all
// (the ratings of its titles from `imdb`, when there is an index), by the day of `clock`; its marks
// read at once.
Suggestions::Suggestions(std::shared_ptr<Intake> intake, std::shared_ptr<ImdbSource> imdb, tal::Port<tal::Clock> clock)
    : intake_(std::move(intake)), imdb_(std::move(imdb)), clock_(std::move(clock)) {
    const auto start = [this] {
        if (started_ || intake_->recognizing()) return;

        started_ = true;
        works_.run(counted());
    };

    heard_ = intake_->on<IntakeChanged>([start](IntakeChanged&) { start(); });
    works_.run(marks_recalled());
    start();
}

// Its counting and writing end with it.
Suggestions::~Suggestions() { works_.cancel(); }

// The mark `how` put on the suggestion `one`: on it alone (skip), on its item (keep), on its item
// as its files are now (best); it goes away and the marks are kept.
void Suggestions::mark(const Suggestion& one, Mark how) {
    Marked made;

    made.place = one.place;
    made.mark = how;
    made.print = how == Mark::best ? one.print : std::string{};
    made.suggestion = how == Mark::skip ? one.key : std::string{};
    made.name = one.season > 0 ? one.name + " · " + season_code(one.season) : one.name;
    marks_.push_back(std::move(made));
    sifted();
    told();
    works_.run(marks_kept());
}

// The mark `at` taken away: what it put away comes back, and the marks are kept.
void Suggestions::unmark(std::size_t at) {
    if (at >= marks_.size()) return;

    marks_.erase(marks_.begin() + static_cast<std::ptrdiff_t>(at));
    sifted();
    told();
    works_.run(marks_kept());
}

// The marks of the library, read once: none when it has no suggestions.json or it cannot be read.
tal::Task<void> Suggestions::marks_recalled() {
    std::vector<Marked> read;

    try {
        const std::optional<tal::Bytes> bytes = co_await intake_->files()->read(suggestions_file(intake_->root()));

        if (bytes) read = marks_read(tal::text::of(*bytes));
    } catch (const tal::Trouble&) {
    }

    read.insert(read.end(), marks_.begin(), marks_.end());
    marks_ = std::move(read);
    recalled_ = true;
    sifted();
    told();
}

// Writes the marks, once at a time (a write asked meanwhile follows); a write that fails is passed.
tal::Task<void> Suggestions::marks_kept() {
    if (writing_) {
        again_ = true;

        co_return;
    }

    writing_ = true;

    do {
        again_ = false;

        try {
            const tal::Path file = suggestions_file(intake_->root());

            co_await intake_->files()->make(file.parent());
            co_await intake_->files()->write(file, tal::bytes(marks_written(marks_)), tal::fs::Writing{tal::fs::Conflict::replace, true});
        } catch (const tal::Trouble&) {
        }
    } while (again_);

    writing_ = false;
}

// The counting, once the review has recognized the library: the series among the items in their
// places (with what they are known by), the ratings of all its titles weighed together (`rating_prior`), then the
// gaps of each series in turn (`gapped`), told as each comes; the episodes asked of the sources kept.
tal::Task<void> Suggestions::counted() {
    std::vector<Series> series;
    std::vector<std::vector<Identity>> titles;

    for (const Intake::Item& one : intake_->items()) {
        if (one.container || one.kept != Kept::none || one.known.standing != Standing::placed) continue;

        std::vector<Identity> known = numbers_of(one.known);

        if (known.empty()) continue;

        titles.push_back(known);

        if (one.known.form() == Form::series) series.push_back(Series{one.entry.where, under(intake_->root(), one.entry.where), one.known.name.title, std::move(known)});
    }

    total_ = series.size();
    told();

    std::vector<Rated> rated;

    if (imdb_ != nullptr)
        for (const std::vector<Identity>& known : titles) {
            const std::optional<std::string> id = imdb_of(known);

            if (!id) continue;

            const std::optional<ImdbTitle> title = co_await imdb_->titled(*id);

            if (title && title->rating) rated.push_back(Rated{*title->rating, title->votes});
        }

    const RatingPrior prior = rating_prior(std::move(rated));

    for (const Series& one : series) {
        co_await gapped(one, prior);
        ++done_;
        told();
    }

    if (const std::shared_ptr<Recognition>& recognition = intake_->recognition(); recognition != nullptr && recognition->inquiry() != nullptr) {
        try {
            co_await recognition->inquiry()->kept();
        } catch (const tal::Trouble&) {
        }
    }

    counted_ = true;
    told();
}

// The gaps of the series `one`, weighed against the library's ratings `prior`: its episodes as the
// sources list them (asked anew after 30 days for a series that ended by IMDb, after 7 for another),
// those its folder holds, and what of them is suggested. Nothing without sources, or when they or
// the folder fail.
tal::Task<void> Suggestions::gapped(Series one, RatingPrior prior) {
    const std::shared_ptr<Recognition>& recognition = intake_->recognition();
    const std::shared_ptr<Inquiry> inquiry = recognition != nullptr ? recognition->inquiry() : nullptr;

    if (inquiry == nullptr) co_return;

    std::optional<ImdbTitle> title;
    const std::optional<std::string> id = imdb_of(one.known);

    if (imdb_ != nullptr && id) title = co_await imdb_->titled(*id);

    const bool ended = title && title->end.has_value();
    std::vector<Telecast> listed;
    std::vector<tal::fs::Entry> files;

    try {
        listed = co_await inquiry->telecasts(one.known, ended ? ended_fresh : running_fresh);
        files = co_await intake_->files()->walk(one.where);
    } catch (const tal::Trouble&) {
        co_return;
    }

    const auto now = clock_->calendar();
    const std::chrono::sys_days today = std::chrono::floor<std::chrono::days>(now);
    const int year = static_cast<int>(std::chrono::year_month_day{today}.year());
    SeriesGaps gaps;

    gaps.id = id.value_or(one.known.front().kind + ":" + one.known.front().id);
    gaps.seasons = season_gaps(listed, episodes_owned(files, year), ended, today);

    if (title && title->rating) gaps.rated = Rated{*title->rating, title->votes};

    gaps.prior = prior;
    gaps.weighted = weighted_rating(gaps.rated, prior);

    std::vector<PrintedFile> printed;

    for (const tal::fs::Entry& file : files)
        if (file.type != tal::fs::Type::folder)
            printed.push_back(PrintedFile{under(intake_->root(), file.where), file.size, static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(file.modified.time_since_epoch()).count())});

    const std::string print = item_print(std::move(printed));

    for (Suggestion& suggested : gaps_suggested(one.place, one.name, gaps)) {
        suggested.print = print;
        found_.push_back(std::move(suggested));
    }

    sifted();
}

// The suggestions shown: those found that no mark puts away, by group, then the highest first (then
// the series owned the most, the fewest missing, by name and season).
void Suggestions::sifted() {
    shown_.clear();

    for (const Suggestion& one : found_)
        if (!marked_away(marks_, one, one.print)) shown_.push_back(one);

    const auto missing = [](const Suggestion& one) {
        if (!one.series) return std::size_t{0};

        const auto found = std::find_if(one.series->seasons.begin(), one.series->seasons.end(), [&one](const SeasonGaps& season) { return season.season == one.season; });

        return found == one.series->seasons.end() ? std::size_t{0} : found->missing.size();
    };
    const auto covered = [](const Suggestion& one) { return one.series ? one.series->covered() : 0.0; };

    std::stable_sort(shown_.begin(), shown_.end(), [&](const Suggestion& a, const Suggestion& b) {
        if (a.group != b.group) return a.group < b.group;

        if (a.priority != b.priority) return a.priority > b.priority;

        if (covered(a) != covered(b)) return covered(a) > covered(b);

        if (missing(a) != missing(b)) return missing(a) < missing(b);

        if (a.name != b.name) return a.name < b.name;

        return a.season < b.season;
    });
}

// Tells that the suggestions or the counting changed.
void Suggestions::told() {
    SuggestionsChanged telling;

    bell_.ring(telling);
}

}
