#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "intakeform.hpp"
#include "itempane.hpp"
#include "library.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "suggestions.hpp"

// W12a. What the review suggests: the gaps of a series by its seasons, the ratings of the library
// weighed, the episodes a folder holds, the prints of items and the marks; then the suggestions in
// the window of the review, folded, skipped, copied and shown in the panel.
namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::Mark;
using twa::Marked;
using twa::SeasonGaps;
using twa::Suggested;
using twa::Suggestion;
using twa::Telecast;
using twa::trial::Desk;

// The day `text` ("2002-06-02") says.
std::chrono::sys_days day(std::string_view text) { return *twa::day_read(text); }

// The episodes 1 to `last` of the season `season`, aired on `aired` when given.
std::vector<Telecast> season(int season, int last, std::optional<std::string_view> aired = std::nullopt) {
    std::vector<Telecast> made;

    for (int number = 1; number <= last; ++number) {
        Telecast one;

        one.season = season;
        one.number = number;
        one.title = "E" + std::to_string(number);

        if (aired) one.aired = day(*aired);

        made.push_back(one);
    }

    return made;
}

// `one` and `other` one after the other.
std::vector<Telecast> joined(std::vector<Telecast> one, const std::vector<Telecast>& other) {
    one.insert(one.end(), other.begin(), other.end());

    return one;
}

// The season `number` among `seasons`; it must be there.
const SeasonGaps& of(const std::vector<SeasonGaps>& seasons, int number) {
    for (const SeasonGaps& one : seasons)
        if (one.season == number) return one;

    throw std::logic_error{"no such season"};
}

// A file of the folder `folder` named `name`, of `size` bytes.
tal::fs::Entry file(const std::string& folder, const std::string& name, std::uint64_t size = 1) {
    tal::fs::Entry made;

    made.where = Path{folder} / name;
    made.type = tal::fs::Type::file;
    made.size = size;

    return made;
}

}

// A series that ended: a season owned in part (three of four) is suggested for what it misses; one
// owned none of, whole, as the others are owned 7/8 on average; the specials and a listing twice
// pass. A season owned a quarter of is not, unless the one beside it is whole. A series still
// running counts its last season only up to the latest episode owned; a day of airing decides
// over that, one to come not counted. A season owned none of, beside others owned half, is not
// suggested; nor a series of one season owned none of.
TRIAL("Suggestions: the gaps of a series by its seasons") {
    const std::chrono::sys_days today = day("2026-12-11");
    const std::vector<Telecast> ended = joined(joined(joined(season(1, 4), season(2, 4)), season(3, 4)), joined(season(0, 2), season(2, 1)));
    const twa::Aired owned{{1, 1}, {1, 2}, {1, 3}, {1, 4}, {2, 1}, {2, 3}, {2, 4}};
    const std::vector<SeasonGaps> gaps = twa::season_gaps(ended, owned, true, today);

    SAME(gaps.size(), std::size_t{3});
    SAME(of(gaps, 1).expected, std::size_t{4});
    SAME(of(gaps, 1).owned, std::size_t{4});
    OUGHT(!of(gaps, 1).suggested);
    SAME(of(gaps, 2).owned, std::size_t{3});
    SAME(of(gaps, 2).missing.size(), std::size_t{1});
    SAME(of(gaps, 2).missing.front().number, 2);
    OUGHT(of(gaps, 2).suggested && !of(gaps, 2).whole);
    SAME(of(gaps, 3).owned, std::size_t{0});
    OUGHT(of(gaps, 3).suggested && of(gaps, 3).whole);

    const std::vector<SeasonGaps> quarter = twa::season_gaps(joined(season(1, 4), season(2, 4)), {{1, 1}, {2, 1}, {2, 2}, {2, 3}, {2, 4}}, true, today);

    OUGHT(of(quarter, 1).suggested);
    OUGHT(!twa::season_gaps(joined(season(1, 4), season(2, 4)), {{1, 1}, {2, 1}, {2, 2}, {2, 3}}, true, today).front().suggested);

    const std::vector<Telecast> running = joined(season(1, 3), season(2, 5));
    const std::vector<SeasonGaps> now = twa::season_gaps(running, {{1, 1}, {1, 3}, {2, 1}, {2, 3}}, false, today);

    SAME(of(now, 1).expected, std::size_t{3});
    SAME(of(now, 2).expected, std::size_t{2});
    SAME(of(now, 2).missing.front().number, 2);

    const std::vector<Telecast> dated = joined(season(1, 2, "2026-10-01"), season(1, 3, "2027-01-15"));
    const std::vector<SeasonGaps> by_day = twa::season_gaps(dated, {{1, 1}}, false, today);

    SAME(of(by_day, 1).expected, std::size_t{2});
    SAME(of(by_day, 1).missing.front().number, 2);
    OUGHT(of(by_day, 1).suggested);

    const std::vector<SeasonGaps> half = twa::season_gaps(joined(joined(season(1, 4), season(2, 4)), season(3, 4)), {{1, 1}, {1, 2}, {2, 1}, {2, 2}}, true, today);

    OUGHT(!of(half, 3).suggested);
    OUGHT(twa::season_gaps(season(1, 4), {}, true, today).size() == 1 && !twa::season_gaps(season(1, 4), {}, true, today).front().suggested);
}

// The library's ratings: their mean, and the votes of its quarter with the fewest, but no fewer
// than 500; a rating weighed by them, the mean for a title without one. The episodes a folder
// holds by the names of its videos, a file of two counting for both, other files passing. The
// print of an item the same in any order, another once a file changes. The suggestions of the gaps
// of a series keyed by its season, missing episodes or a season whole, ranked by the weighted
// rating times what of the series is owned.
TRIAL("Suggestions: ratings weighed, episodes owned, prints and suggestions made") {
    const twa::RatingPrior prior = twa::rating_prior({{8.0, 100}, {6.0, 2000}, {7.0, 4000}, {9.0, 900'000}, {5.0, 3000}});

    SAME(prior.mean, 7.0);
    SAME(prior.votes, 2000.0);
    SAME(twa::rating_prior({{8.0, 10}, {6.0, 20}}).votes, 500.0);
    SAME(twa::rating_prior({}), twa::RatingPrior{});
    SAME(twa::weighted_rating(twa::Rated{9.0, 2000}, prior), 8.0);
    SAME(twa::weighted_rating(std::nullopt, prior), 7.0);

    const std::string folder = "/Seriale/The Wire (2002)/Season 01";
    const std::vector<tal::fs::Entry> files{file(folder, "The Wire S01E01.mkv"), file(folder, "The Wire S01E02-E03.mkv"), file(folder, "The Wire S01E04.nfo"), file(folder, "poster.jpg")};

    SAME(twa::episodes_owned(files, 2026), (twa::Aired{{1, 1}, {1, 2}, {1, 3}}));

    const std::vector<twa::PrintedFile> printed{{"a/b.mkv", 10, 5}, {"a/c.mkv", 20, 6}};
    const std::string print = twa::item_print(printed);

    SAME(print.size(), std::size_t{16});
    SAME(twa::item_print({printed[1], printed[0]}), print);
    OUGHT(twa::item_print({{"a/b.mkv", 11, 5}, {"a/c.mkv", 20, 6}}) != print);

    twa::SeriesGaps series;

    series.id = "tt0306414";
    series.seasons = twa::season_gaps(joined(joined(season(1, 4), season(2, 4)), season(3, 4)), {{1, 1}, {1, 2}, {1, 3}, {1, 4}, {2, 1}, {2, 2}, {2, 4}}, true, day("2026-12-11"));
    series.weighted = 8.0;

    const std::vector<Suggestion> made = twa::gaps_suggested("The Wire (2002)", "The Wire", series);

    SAME(made.size(), std::size_t{2});
    SAME(made[0].key, std::string{"missing:tt0306414:S02"});
    SAME(made[0].group, Suggested::complete);
    SAME(made[0].place, std::string{"The Wire (2002)"});
    SAME(made[0].season, 2);
    SAME(made[0].priority, 8.0 * (7.0 / 12.0));
    SAME(made[1].key, std::string{"season:tt0306414:3"});
}

// The marks written and read back as they were, a text that is not theirs read as none, a mark of
// an unknown word or without a place left out. A skip puts away the one suggestion it names; a
// keep the suggestions to remove its item, no other; a best those to change its item for a better
// one while its print stays.
TRIAL("Suggestions: marks written and read, what they put away") {
    const std::vector<Marked> marks{{"Heat (1995)", Mark::keep, {}, {}, "Heat"},
                                    {"Alien (1979)", Mark::best, "0123456789abcdef", {}, "Alien"},
                                    {"The Wire (2002)", Mark::skip, {}, "missing:tt0306414:S02", "The Wire · S02"}};

    SAME(twa::marks_read(twa::marks_written(marks)), marks);
    OUGHT(twa::marks_read("[]").empty());
    OUGHT(twa::marks_read("not json").empty());
    OUGHT(twa::marks_read(R"({"version": 2, "marks": [{"place": "a", "mark": "keep"}]})").empty());
    SAME(twa::marks_read(R"({"version": 1, "marks": [{"place": "a", "mark": "love"}, {"mark": "keep"}, {"place": "b", "mark": "skip", "suggestion": "x"}]})").size(), std::size_t{1});

    Suggestion gap;

    gap.key = "missing:tt0306414:S02";
    gap.place = "The Wire (2002)";

    Suggestion other = gap;

    other.key = "missing:tt0306414:S03";

    Suggestion removing;

    removing.group = Suggested::remove;
    removing.place = "Heat (1995)";

    Suggestion upgrading;

    upgrading.group = Suggested::upgrade;
    upgrading.place = "Alien (1979)";

    Suggestion upgrading_kept = upgrading;

    upgrading_kept.place = "Heat (1995)";

    OUGHT(twa::marked_away(marks, gap, {}));
    OUGHT(!twa::marked_away(marks, other, {}));
    OUGHT(twa::marked_away(marks, removing, {}));
    OUGHT(!twa::marked_away(marks, upgrading_kept, {}));
    OUGHT(twa::marked_away(marks, upgrading, "0123456789abcdef"));
    OUGHT(!twa::marked_away(marks, upgrading, "fedcba9876543210"));
}

namespace {

// A library of series at /Seriale: The Wire, numbered 1438 at TMDB by its description, of whose
// three seasons TMDB lists four, two and three episodes, all aired; the folder holds the first
// season but its third episode, the second whole and nothing of the third.
void series(Desk& desk) {
    desk.folder("/Seriale");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Seriale"}, twa::Library{}));

    const std::string root = "/Seriale/The Wire (2002)";

    desk.folder(root + "/Season 01");
    desk.folder(root + "/Season 02");
    desk.file(root + "/tvshow.nfo", R"(<?xml version="1.0"?><tvshow><title>The Wire</title><uniqueid type="tmdb">1438</uniqueid></tvshow>)");

    for (const std::string name : {"Season 01/The Wire S01E01.mkv", "Season 01/The Wire S01E02.mkv", "Season 01/The Wire S01E04.mkv", "Season 02/The Wire S02E01.mkv",
                                   "Season 02/The Wire S02E02.mkv"})
        desk.file(root + "/" + name, "episode " + name);

    const auto episodes = [](int last, const std::string& aired) {
        std::string made;

        for (int number = 1; number <= last; ++number)
            made += (made.empty() ? "" : ", ") + std::string{R"({"episode_number": )"} + std::to_string(number) + R"(, "name": "Episode )" + std::to_string(number) + R"(", "air_date": ")" + aired + R"("})";

        return R"({"episodes": [)" + made + "]}";
    };

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/tv/1438/season/1", 200, episodes(4, "2002-06-02")},
                        {"/tv/1438/season/2", 200, episodes(2, "2003-06-01")},
                        {"/tv/1438/season/3", 200, episodes(3, "2004-09-19")},
                        {"/tv/1438/", 200, R"({"posters": [], "backdrops": []})"},
                        {"/tv/1438", 200, R"({"id": 1438, "name": "The Wire", "first_air_date": "2002-06-02", "seasons": [{"season_number": 1}, {"season_number": 2}, {"season_number": 3}]})"}};
}

// A screen over the disk of `desk`, home at /Seriale, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Seriale"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled();
    }

    // Alt+U, the review and its suggestions counted whole: its window, or none.
    twa::IntakeForm* reviewed() {
        scene_.press(*Key::from_string("Alt+U"));
        settled();
        window = dynamic_cast<twa::IntakeForm*>(layers->top());

        if (window == nullptr || window->suggestions() == nullptr) return nullptr;

        UNTIL(desk_.loop, !window->intake()->recognizing() && !window->suggestions()->counting());
        scene_.wait(0ms);

        return window;
    }

    // Settles the loop and the scene.
    void settled() {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
    }

    // The row of the list of the window on which a line of `kind` is; the first when `at` is none,
    // else the one about the place `at` (a group by its word).
    [[nodiscard]] std::optional<std::size_t> row(twa::IntakeForm::Line::Kind kind, const std::string& group = {}) const {
        for (std::size_t at = 0; at < window->lines().size(); ++at)
            if (window->lines()[at].kind == kind && (group.empty() || window->lines()[at].group == group)) return at;

        return std::nullopt;
    }

    // The cursor on the row `row` of the list, the focus there.
    void at(std::size_t row) {
        window->list().focus();
        window->list().current = row;
        settled();
    }

    // The folder card of the active pane.
    [[nodiscard]] twa::FolderCard& folder() const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().active()->card()); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
    twa::IntakeForm* window = nullptr;

private:
    Desk& desk_;
    Scene& scene_;
};

// The text of the file `where` of the memory of `desk`, empty when there is none.
std::string text_of(Desk& desk, std::string_view where) {
    const std::optional<tal::Bytes> got = tal::wait(desk.loop, desk.memory->read(Path{std::string{where}}));

    return got ? tal::text::of(*got) : std::string{};
}

// What library.json at /Seriale says.
twa::Library library_of(Desk& desk) { return tal::wait(desk.loop, twa::shelf_at(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Seriale"})).library; }

}

// The review of a library of series suggests what The Wire lacks, after what is to be put right:
// the third episode of its first season, the third season whole; each a line with its figure, the
// first in detail in the pane with its seasons and what is missing. Ctrl+C copies what a suggestion
// misses, on the heading of the group what all miss. Enter on the heading folds the group, the
// library keeping it, and opens it again. The letter of skipping marks a suggestion, which goes to
// the marks with a line of its own and stays put away in another review; Space on the mark brings
// it back. The letter of showing closes the window, the folder card showing the series.
TRIAL("Reviewing: the gaps of a series suggested, folded, skipped, copied and shown") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    series(desk);

    Shown shown{desk, scene};
    twa::IntakeForm* window = shown.reviewed();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Suggestions& suggestions = *window->suggestions();

    SAME(suggestions.all().size(), std::size_t{2});
    SAME(suggestions.all()[0].key, std::string{"missing:tmdb:1438:S01"});
    SAME(suggestions.all()[1].key, std::string{"season:tmdb:1438:3"});
    OUGHT(scene.where("▾ " + twa::said::review::complete() + " · 2").has_value());
    OUGHT(scene.where("The Wire · " + twa::said::review::missing_episodes("S01", "1", "4")).has_value());
    OUGHT(scene.where("75%").has_value());
    OUGHT(scene.where("The Wire · " + twa::said::review::missing_season("3")).has_value());
    OUGHT(scene.where("2/3").has_value());

    const std::optional<std::size_t> first = shown.row(twa::IntakeForm::Line::Kind::suggestion);

    OUGHT(first.has_value());

    if (!first) return;

    shown.at(*first);

    SAME(window->suggestion()->key, std::string{"missing:tmdb:1438:S01"});
    SAME(window->heading(), std::string{"The Wire"});
    OUGHT(std::find(window->detail().begin(), window->detail().end(), "S01E03  Episode 3") != window->detail().end());
    const std::string letters = twa::said::review::letters();
    const auto upper = [&letters](std::size_t at) { return std::string(1, static_cast<char>(letters.at(at) - 'a' + 'A')); };

    OUGHT(scene.where(twa::said::review::keys_suggestion(upper(2), upper(3)).substr(0, 10)).has_value());

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settled();

    OUGHT(desk.clipboard->held.has_value());
    SAME(desk.clipboard->held.value_or(""), std::string{"The Wire S01E03 – Episode 3\n"});

    const std::optional<std::size_t> heading = shown.row(twa::IntakeForm::Line::Kind::group, "complete");

    shown.at(*heading);
    scene.press(*Key::from_string("Ctrl+C"));
    shown.settled();

    SAME(desk.clipboard->held.value_or(""), "The Wire S01E03 – Episode 3\n" + twa::said::review::whole_listed("The Wire S03") + "\n");

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(scene.where("▸ " + twa::said::review::complete() + " · 2").has_value());
    OUGHT(!shown.row(twa::IntakeForm::Line::Kind::suggestion).has_value());
    SAME(window->line()->group, std::string{"complete"});
    SAME(library_of(desk).folded, (std::vector<std::string>{"complete"}));

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.row(twa::IntakeForm::Line::Kind::suggestion).has_value());
    OUGHT(library_of(desk).folded.empty());

    shown.at(*shown.row(twa::IntakeForm::Line::Kind::suggestion) + 1);
    scene.press(Key{static_cast<char32_t>(letters.at(2))});
    shown.settled();

    SAME(suggestions.all().size(), std::size_t{1});
    SAME(suggestions.marks().size(), std::size_t{1});
    OUGHT(scene.where("▾ " + twa::said::review::marked() + " · 1").has_value());
    OUGHT(scene.where("The Wire · S03 · " + twa::said::review::mark_skip()).has_value());
    OUGHT(text_of(desk, "/Seriale/.twa/suggestions.json").find("season:tmdb:1438:3") != std::string::npos);

    scene.press(Key{Code::escape});
    shown.settled();

    window = shown.reviewed();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->suggestions()->all().size(), std::size_t{1});
    SAME(window->suggestions()->marks().size(), std::size_t{1});

    shown.at(*shown.row(twa::IntakeForm::Line::Kind::mark));
    scene.press(*Key::from_string("Space"));
    shown.settled();

    SAME(window->suggestions()->all().size(), std::size_t{2});
    OUGHT(window->suggestions()->marks().empty());

    shown.at(*shown.row(twa::IntakeForm::Line::Kind::suggestion));
    scene.press(Key{static_cast<char32_t>(letters.at(3))});
    shown.settled();

    OUGHT(shown.layers->top() != window);
    SAME(shown.folder().folder().text(), Path{"/Seriale"}.text());
    SAME(shown.folder().current()->where.name(), std::string_view{"The Wire (2002)"});
}
