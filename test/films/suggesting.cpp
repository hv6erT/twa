#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/meta.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "countrynames.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "imdb.hpp"
#include "intakeform.hpp"
#include "itempane.hpp"
#include "library.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sounds.hpp"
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

    SAME(twa::review_memory_read(twa::review_memory_written(twa::ReviewMemory{marks, {}})).marks, marks);
    OUGHT(twa::review_memory_read("[]").marks.empty());
    OUGHT(twa::review_memory_read("not json").marks.empty());
    OUGHT(twa::review_memory_read(R"({"version": 3, "marks": [{"place": "a", "mark": "keep"}]})").marks.empty());
    SAME(twa::review_memory_read(R"({"version": 1, "marks": [{"place": "a", "mark": "love"}, {"mark": "keep"}, {"place": "b", "mark": "skip", "suggestion": "x"}]})").marks.size(), std::size_t{1});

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

// A release of a film `wide` by `high`, its picture of `codec` at `megabits` a second, its origin
// `origin`, its sound `sound`, `minutes` long, of `gigabytes`.
twa::Release release(std::uint32_t wide, std::uint32_t high, std::string codec, double megabits, std::optional<twa::Origin> origin, twa::Sound sound, int minutes, double gigabytes) {
    twa::Release made;

    made.wide = wide;
    made.high = high;
    made.depth = 8;
    made.codec = std::move(codec);
    made.picture_bitrate = static_cast<std::uint32_t>(megabits * 1e6);
    made.frames = 24000.0 / 1001.0;
    made.origin = origin;
    made.sound = sound;
    made.length = std::chrono::seconds{minutes * 60};
    made.size = static_cast<std::uint64_t>(gigabytes * 1e9);

    return made;
}

}

// The quality of a release: a remux of UHD near the top, a WEB-DL of 1080p below it, a DVD lower,
// a recording in a cinema lowest (its origin 0.08); a film cut to half costs the share to the fourth
// power, one at PAL's speed nothing. A factor not known is left out, then taken as is usual. The
// ceiling of a film from 2014 is a remux of UHD; of a series before 2005 a DVD.
TRIAL("Suggestions: the quality of a release, its factors and its ceiling") {
    const twa::Sound lossless{"truehd", 8, true, 0};
    const twa::Sound stereo{"aac", 2, false, 128'000};
    const twa::Quality remux = twa::quality_of(release(3840, 2160, "hevc", 60, twa::Origin::remux, lossless, 120, 60), std::chrono::minutes{120});
    const twa::Quality web = twa::quality_of(release(1920, 1080, "h264", 6, twa::Origin::web_dl, twa::Sound{"eac3", 6, false, 640'000}, 120, 6), std::chrono::minutes{120});
    const twa::Quality dvd = twa::quality_of(release(720, 576, "mpeg2", 5, twa::Origin::dvd, twa::Sound{"ac3", 2, false, 192'000}, 120, 4), std::chrono::minutes{120});
    twa::Release cam_release = release(1280, 720, "h264", 2, std::nullopt, stereo, 120, 1);

    cam_release.bootleg = true;

    const twa::Quality cam = twa::quality_of(cam_release, std::chrono::minutes{120});

    OUGHT(remux.score > 95.0);
    OUGHT(web.score > dvd.score && web.score < remux.score);
    OUGHT(dvd.score > cam.score);
    OUGHT(cam.score < 40.0);
    SAME(cam.parts[static_cast<std::size_t>(twa::Factor::origin)], 0.08);

    const twa::Quality cut = twa::quality_of(release(1920, 1080, "h264", 6, twa::Origin::web_dl, stereo, 60, 3), std::chrono::minutes{120});
    const twa::Quality pal = twa::quality_of(release(1920, 1080, "h264", 6, twa::Origin::web_dl, stereo, 115, 3), std::chrono::minutes{120});

    SAME(cut.parts[static_cast<std::size_t>(twa::Factor::whole)], 0.0625);
    SAME(pal.parts[static_cast<std::size_t>(twa::Factor::whole)], 1.0);

    twa::Release bare;

    bare.wide = 1920;
    bare.high = 1080;

    const twa::Quality known_little = twa::quality_of(bare, std::nullopt);

    OUGHT(known_little.known[static_cast<std::size_t>(twa::Factor::picture)] && !known_little.known[static_cast<std::size_t>(twa::Factor::bits)]);

    const std::array<double, twa::factors> usual = twa::factors_usual({remux, web, dvd});
    const twa::Quality filled = twa::quality_filled(known_little, usual);

    SAME(filled.parts[static_cast<std::size_t>(twa::Factor::bits)], usual[static_cast<std::size_t>(twa::Factor::bits)]);
    OUGHT(!filled.known[static_cast<std::size_t>(twa::Factor::bits)]);

    const twa::Release top = twa::ceiling_of(twa::Form::film, 2016);
    const twa::Release old = twa::ceiling_of(twa::Form::series, 1999);

    OUGHT(top.wide == 3840 && top.hdr && top.origin == twa::Origin::remux);
    OUGHT(old.wide == 720 && old.origin == twa::Origin::dvd);
}

// The robust median and spread, the spread kept from nought; the chance of keeping falling with a
// copy and a recording in a cinema and rising with a classic; the genres a library leans to against
// IMDb's shares, nought without them; a classic by its age, rating and votes.
TRIAL("Suggestions: spreads, the chance of keeping, genres and classics") {
    SAME(twa::median_of({3.0, 1.0, 2.0}), 2.0);
    SAME(twa::median_of({4.0, 1.0, 2.0, 3.0}), 2.5);

    const twa::Spread spread = twa::spread_of({1.0, 2.0, 3.0, 4.0, 100.0}, 0.1);

    SAME(spread.median, 3.0);
    SAME(spread.scale, 1.4826);
    SAME(twa::spread_of({5.0, 5.0, 5.0}, 0.25).scale, 0.25);
    SAME(twa::robust_z(6.0, twa::Spread{3.0, 1.5}), 2.0);

    const double plain = twa::keep_chance(twa::KeepFeatures{}, twa::keep_start);

    OUGHT(plain > 0.85);
    OUGHT(twa::keep_chance(twa::KeepFeatures{0.0, 0.0, 0.0, true, false, false}, twa::keep_start) < 0.3);
    OUGHT(twa::keep_chance(twa::KeepFeatures{0.0, 0.0, 0.0, false, true, false}, twa::keep_start) < 0.3);
    OUGHT(twa::keep_chance(twa::KeepFeatures{0.0, 0.0, 0.0, false, false, true}, twa::keep_start) > plain);
    OUGHT(twa::keep_chance(twa::KeepFeatures{-2.0, -2.0, 1.0, false, false, false}, twa::keep_start) < 0.3);

    std::vector<std::uint32_t> counted(29, 10);

    counted[0] = 1000;

    const std::uint32_t horror = std::uint32_t{1} << 14;
    const std::uint32_t drama = std::uint32_t{1} << 8;
    const std::array<double, 28> affinity = twa::genre_affinity({horror, horror, horror, drama}, counted);

    OUGHT(affinity[14] > affinity[8] && affinity[8] > affinity[0]);
    OUGHT(twa::genre_lift(horror | drama, affinity) == 0.4 * affinity[14]);
    SAME(twa::genre_lift(0, affinity), 0.0);
    SAME(twa::genre_affinity({horror}, {})[14], 0.0);
    OUGHT(twa::classic_title(1972, 2026, 8.9, 2'000'000));
    OUGHT(!twa::classic_title(2010, 2026, 8.9, 2'000'000));
    OUGHT(!twa::classic_title(1972, 2026, 7.0, 2'000'000));
    OUGHT(!twa::classic_title(1972, 2026, 8.9, 1'000));
}

// The weights of keeping as the decisions teach them: the starting ones without any; copies kept
// raise the weight of a copy, plain titles removed lower the bias, one decision moves them little;
// the order of the decisions does not matter. The lessons written with the marks and read back,
// one without its features left out; a memory of version 1 read with its marks alone.
TRIAL("Suggestions: the weights of keeping learned from decisions, written and read") {
    using twa::KeepFeatures;
    using twa::KeepLesson;

    SAME(twa::keep_learned({}), twa::keep_start);

    const KeepFeatures copy{0.0, 0.0, 0.0, true, false, false};
    const KeepFeatures plain{};
    std::vector<KeepLesson> lessons;

    for (int at = 0; at < 6; ++at) lessons.push_back(KeepLesson{copy, true, "Copy " + std::to_string(at), {}});

    const twa::KeepWeights copies = twa::keep_learned(lessons);

    OUGHT(copies.copy > twa::keep_start.copy + 1.0);
    OUGHT(twa::keep_chance(copy, copies) > twa::keep_chance(copy, twa::keep_start));
    OUGHT(std::abs(copies.value - twa::keep_start.value) < 1e-9 && std::abs(copies.classic - twa::keep_start.classic) < 1e-9);

    for (int at = 0; at < 6; ++at) lessons.push_back(KeepLesson{plain, false, "Plain " + std::to_string(at), {}});

    const twa::KeepWeights both = twa::keep_learned(lessons);

    OUGHT(both.bias < twa::keep_start.bias);
    OUGHT(twa::keep_chance(plain, both) < twa::keep_chance(plain, twa::keep_start));

    std::vector<KeepLesson> reversed(lessons.rbegin(), lessons.rend());
    const twa::KeepWeights again = twa::keep_learned(reversed);

    OUGHT(std::abs(again.bias - both.bias) < 1e-9 && std::abs(again.copy - both.copy) < 1e-9 && std::abs(again.value - both.value) < 1e-9);

    const twa::KeepWeights one = twa::keep_learned({KeepLesson{plain, false, "Plain", {}}});

    OUGHT(one.bias < twa::keep_start.bias && one.bias > twa::keep_start.bias - 1.0);

    const twa::ReviewMemory memory{{twa::Marked{"Heat (1995)", twa::Mark::keep, {}, {}, "Heat"}},
                                   {KeepLesson{KeepFeatures{1.25, -0.5, 0.75, true, false, true}, true, "Heat (1995)", "Heat"}, KeepLesson{plain, false, "Upał (1995)", "Upał"}}};

    SAME(twa::review_memory_read(twa::review_memory_written(memory)), memory);
    SAME(twa::review_memory_read(R"({"version": 2, "marks": [], "lessons": [{"place": "a", "kept": true}, {"place": "b", "kept": false, "features": {"value": 1, "quality": 0, "size": 0, "copy": false, "bootleg": false, "classic": false}}]})").lessons.size(), std::size_t{1});

    const twa::ReviewMemory first = twa::review_memory_read(R"({"version": 1, "marks": [{"place": "a", "mark": "keep"}]})");

    OUGHT(first.marks.size() == 1 && first.lessons.empty());
}

// A library weighed together: of two copies of Heat the one without Polish sound is the copy,
// suggested to remove with where the better lies; a recording in a cinema to remove; a film on DVD
// of 2010 to replace, its ceiling above it; the series Lost, its seventh episode of season 1 far
// below the rest, to replace on its own; the releases measured written and read back.
TRIAL("Suggestions: a library weighed, copies, bootlegs, replacing and an episode out of line") {
    const twa::Sound polish{"ac3", 6, false, 448'000};
    std::vector<twa::Appraised> titles;
    const auto film = [&titles](std::string place, std::vector<std::string> keys, twa::Release one, std::optional<int> year) {
        twa::Appraised made;

        made.item = titles.size();
        made.place = place;
        made.name = place;
        made.keys = std::move(keys);
        made.year = year;
        made.reference = std::chrono::minutes{120};
        made.rated = twa::Rated{7.5, 200'000};
        made.release = std::move(one);
        titles.push_back(std::move(made));
    };
    twa::Release heat = release(1920, 1080, "h264", 12, twa::Origin::bluray, polish, 120, 12);
    twa::Release upal = heat;

    heat.sounds = {"pl", "en"};
    upal.sounds = {"en"};
    upal.size += 1'000'000;

    twa::Release cam = release(1280, 720, "h264", 2, std::nullopt, polish, 120, 2);

    cam.bootleg = true;
    film("Heat (1995)", {"tmdb:949"}, heat, 1995);
    film("Upał (1995)", {"tmdb:949"}, upal, 1995);
    film("Wróg (2010)", {"tmdb:1"}, cam, 2010);
    film("Incepcja (2010)", {"tmdb:2"}, release(720, 576, "mpeg2", 4, twa::Origin::dvd, twa::Sound{"ac3", 2, false, 192'000}, 120, 4), 2010);

    for (int at = 0; at < 6; ++at) film("Film " + std::to_string(at), {"tmdb:" + std::to_string(100 + at)}, release(1920, 1080, "h264", 12, twa::Origin::bluray, polish, 120, 12), 2000);

    twa::Appraised lost;

    lost.item = titles.size();
    lost.place = "Lost (2004)";
    lost.name = "Lost";
    lost.form = twa::Form::series;
    lost.year = 2004;
    lost.rated = twa::Rated{8.3, 600'000};

    for (int number = 1; number <= 10; ++number) {
        twa::Episodic episode;

        episode.place = "Lost (2004)/Season 01/Lost S01E" + std::string{number < 10 ? "0" : ""} + std::to_string(number) + ".mkv";
        episode.season = 1;
        episode.number = number;
        episode.release = number == 7 ? release(720, 404, "mpeg4", 1, twa::Origin::hdtv, twa::Sound{"mp3", 2, false, 128'000}, 42, 0.3)
                                      : release(1920, 1080, "h264", 8, twa::Origin::web_dl, polish, 42, 2);
        lost.episodes.push_back(episode);
    }

    titles.push_back(lost);

    const std::vector<twa::Suggestion> made = twa::appraisals_suggested(titles, twa::RatingPrior{7.5, 1000}, {}, {}, 2026);
    const auto find = [&made](const std::string& key) -> const twa::Suggestion* {
        for (const twa::Suggestion& one : made)
            if (one.key == key) return &one;

        return nullptr;
    };
    const twa::Suggestion* copy = find("remove:Upał (1995)");

    OUGHT(copy != nullptr && copy->assessed && copy->assessed->copy && copy->assessed->copy_of == "Heat (1995)" && copy->group == Suggested::remove);
    OUGHT(find("remove:Heat (1995)") == nullptr);
    OUGHT(find("remove:Wróg (2010)") != nullptr);

    const twa::Suggestion* dvd = find("upgrade:Incepcja (2010)");

    OUGHT(dvd != nullptr && dvd->assessed && dvd->assessed->ceiling && *dvd->assessed->ceiling - dvd->assessed->quality.score >= 15.0);
    OUGHT(find("upgrade:Film 0") == nullptr);

    const twa::Suggestion* outlying = find("upgrade:Lost (2004)/Season 01/Lost S01E07.mkv");

    OUGHT(outlying != nullptr && outlying->assessed && outlying->assessed->episode == "Lost (2004)/Season 01/Lost S01E07.mkv" && outlying->name == "Lost · S01E07");
    OUGHT(outlying != nullptr && outlying->place == "Lost (2004)" && outlying->item == lost.item);
    OUGHT(find("upgrade:Lost (2004)/Season 01/Lost S01E06.mkv") == nullptr);

    const std::vector<twa::MeasuredRelease> measured{{"Lost (2004)/Season 01/Lost S01E07.mkv", 300, 42, lost.episodes[6].release}};
    std::vector<twa::MeasuredRelease> back = twa::measured_read(twa::measured_written(measured));

    SAME(back.size(), std::size_t{1});

    if (!back.empty()) {
        twa::Release expected = lost.episodes[6].release;

        expected.size = 300;
        SAME(back[0].release, expected);
        SAME(back[0].modified, std::int64_t{42});
    }

    OUGHT(twa::measured_read("{}").empty());
    OUGHT(twa::bootleg_named("Film.2024.HDCAM.x264") && twa::bootleg_named("Film TS") && !twa::bootleg_named("Stats") && !twa::bootleg_named("Film.2024.1080p"));
}

namespace {

// The track `number` of the disc `disc` titled `title`, lasting `seconds`.
twa::Track track(int number, const std::string& title, int seconds, std::optional<int> disc = std::nullopt) {
    twa::Track made;

    made.where = Path{"/Muzyka/Album/" + std::to_string(number) + ".flac"};
    made.title = title;
    made.number = number;
    made.disc = disc;
    made.length = std::chrono::milliseconds{seconds * 1000};

    return made;
}

// A release `id` of the year `year` holding the tracks `tracks` (title and seconds), on as many
// discs as `discs` cuts them into (the tracks of each in turn).
twa::AlbumRelease edition(const std::string& id, int year, const std::vector<std::pair<std::string, int>>& tracks, std::vector<std::size_t> discs = {}, const std::string& status = "Official") {
    twa::AlbumRelease made;

    made.id = id;
    made.group_id = "g-ok";
    made.title = "OK Computer";
    made.artist = "Radiohead";
    made.year = year;
    made.medium = "CD";
    made.status = status;

    if (discs.empty()) discs = {tracks.size()};

    made.discs = static_cast<int>(discs.size());

    std::size_t at = 0;

    for (std::size_t disc = 0; disc < discs.size(); ++disc)
        for (std::size_t number = 1; number <= discs[disc] && at < tracks.size(); ++number, ++at)
            made.tracks.push_back(twa::Released{static_cast<int>(disc + 1), static_cast<int>(number), tracks[at].first, {}, std::chrono::milliseconds{tracks[at].second * 1000}, {}, {}});

    return made;
}

// The tracks of OK Computer as its first CD has them.
const std::vector<std::pair<std::string, int>> computer{{"Airbag", 284}, {"Paranoid Android", 383}, {"Subterranean Homesick Alien", 267}, {"Exit Music (For a Film)", 264},
                                                        {"Let Down", 299}, {"Karma Police", 261}};

}

// W12c. The titles of tracks without what marks a version; the tracks of an album fitted to the
// editions of its group: the standard edition rather than the one with eleven tracks over or the
// Japanese with a bonus, a gap in the middle and a track cut short told, a disc missing whole, the
// unknown not recognized, a tie broken by the official then the oldest. The gaps of the tags alone;
// the suggestion made of it all; the tracks measured written and read.
TRIAL("Suggestions: the tracks of an album fitted to the editions of its group") {
    SAME(twa::track_title_normalized("Airbag (Remastered)"), std::string{"airbag"});
    SAME(twa::track_title_normalized("Paranoid Android - 2009 Remaster"), std::string{"paranoid android"});
    SAME(twa::track_title_normalized("Exit Music (For a Film)"), std::string{"exit music for a film"});
    SAME(twa::track_title_normalized("Wódka feat. Kayah"), std::string{"wodka"});
    SAME(twa::title_likeness("Karma Police", "Karma Police (Live)"), 1.0 - 5.0 / 17.0);

    std::vector<std::pair<std::string, int>> deluxe = computer;

    for (const char* title : {"Lift", "I Promise", "Man of War", "Lull", "Pearly"}) deluxe.emplace_back(title, 200);

    std::vector<std::pair<std::string, int>> japanese = computer;

    japanese.emplace_back("Polyethylene (Parts 1 & 2)", 263);

    const std::vector<twa::AlbumRelease> editions{edition("r-ox", 2017, deluxe), edition("r-gb", 1997, computer), edition("r-jp", 1998, japanese)};
    const std::vector<twa::Track> owned{track(1, "Airbag", 284), track(2, "Paranoid Android (Remastered)", 383), track(3, "Subterranean Homesick Alien", 267), track(5, "Let Down", 299),
                                        track(6, "Karma Police", 150)};
    const twa::AlbumFit fitted = twa::album_fitted(owned, editions);

    OUGHT(fitted.recognized && fitted.best.has_value());
    SAME(fitted.editions.size(), std::size_t{3});

    if (!fitted.best) return;

    SAME(fitted.best->fit.release, std::size_t{1});
    SAME(fitted.best->fit.matched, std::size_t{5});
    SAME(fitted.editions[1].release, std::size_t{2});
    SAME(fitted.editions[2].release, std::size_t{0});
    OUGHT(!fitted.best->tracks[3].local.has_value());
    OUGHT(fitted.best->tracks[5].local == std::optional<std::size_t>{4} && fitted.best->tracks[5].cut);
    OUGHT(fitted.best->tracks[4].local == std::optional<std::size_t>{3} && !fitted.best->tracks[4].cut);
    OUGHT(fitted.best->extra.empty());

    const std::vector<twa::AlbumRelease> two{edition("r-2cd", 1999, computer, {3, 3})};
    std::vector<twa::Track> first;

    for (int number = 1; number <= 3; ++number) first.push_back(track(number, computer[static_cast<std::size_t>(number - 1)].first, computer[static_cast<std::size_t>(number - 1)].second, 1));

    const twa::AlbumFit halved = twa::album_fitted(first, two);

    OUGHT(halved.recognized && halved.best.has_value());

    if (halved.best) {
        SAME(halved.best->fit.matched, std::size_t{3});
        OUGHT(std::none_of(halved.best->tracks.begin() + 3, halved.best->tracks.end(), [](const twa::PairedTrack& one) { return one.local.has_value(); }));
    }

    const twa::AlbumFit unknown = twa::album_fitted({track(1, "Hej", 200), track(2, "Wódka", 180)}, editions);

    OUGHT(!unknown.recognized);
    OUGHT(twa::album_fitted({}, editions).editions.empty());

    const std::vector<twa::AlbumRelease> tied{edition("r-late", 1999, computer), edition("r-boot", 1990, computer, {}, "Bootleg"), edition("r-early", 1997, computer)};
    const twa::AlbumFit broken = twa::album_fitted(owned, tied);

    OUGHT(broken.best.has_value() && broken.best->fit.release == 2);

    std::vector<twa::Track> tagged{track(1, "Hej", 200), track(2, "Wódka", 180), track(4, "Arahja", 240), track(1, "Ballada", 200, 2), track(3, "Koniec", 200, 2)};

    tagged[0].numbers = 5;
    SAME(twa::gaps_tagged(tagged), (std::vector<std::pair<int, int>>{{1, 3}, {1, 5}, {2, 2}}));
    OUGHT(twa::gaps_tagged({track(1, "Hej", 200), track(2, "Wódka", 180)}).empty());
    SAME(twa::track_code(2, 4, true), std::string{"2-04"});
    SAME(twa::track_code(1, 12, false), std::string{"12"});

    twa::AlbumGaps gaps;

    gaps.artist = "radiohead";
    gaps.title = "ok computer";
    gaps.local = owned;
    gaps.editions = editions;
    gaps.fit = fitted;
    gaps.tagged = twa::gaps_tagged(owned);

    const std::optional<Suggestion> made = twa::album_suggested("Radiohead/OK Computer (1997)", gaps);

    OUGHT(made.has_value());

    if (made) {
        SAME(made->key, std::string{"album:Radiohead/OK Computer (1997)"});
        SAME(made->name, std::string{"Radiohead · OK Computer"});
        SAME(made->group, Suggested::complete);
        OUGHT(made->album && made->album->owned == 4 && made->album->total == 6);
        SAME(made->priority, 4.0 / 6.0);
    }

    twa::AlbumGaps whole = gaps;

    whole.local.insert(whole.local.begin() + 3, track(4, "Exit Music", 264));
    whole.local.back().length = std::chrono::milliseconds{261000};
    whole.fit = twa::album_fitted(whole.local, editions);
    whole.tagged.clear();
    OUGHT(!twa::album_suggested("Radiohead/OK Computer (1997)", whole).has_value());

    twa::AlbumGaps by_tags;

    by_tags.artist = "Kult";
    by_tags.title = "Spokojnie";
    by_tags.local = {track(1, "Hej", 200), track(2, "Wódka", 180), track(4, "Arahja", 240)};
    by_tags.fit = twa::album_fitted(by_tags.local, editions);
    by_tags.tagged = twa::gaps_tagged(by_tags.local);

    const std::optional<Suggestion> told = twa::album_suggested("Kult/Spokojnie (1988)", by_tags);

    OUGHT(told && told->name == "Kult · Spokojnie" && told->album && told->album->owned == 3 && told->album->total == 4);

    twa::AlbumMeasured measured{"Kult/Spokojnie (1988)", "abc", by_tags.local, {"01 Hej.mp3", "CD2/02 Wódka.mp3", "04 Arahja.mp3"}};

    measured.tracks[1].numbers = 9;
    measured.tracks[1].release_id = "r-1";
    measured.tracks[1].bitrate = 320000;
    measured.tracks[1].codec = "mp3";
    measured.tracks[1].rate = 44100;
    measured.tracks[1].encoder = "LAME3.100";
    measured.tracks[1].lowpass = 19500;
    measured.tracks[1].recording_id = "rec-2";
    measured.tracks[2].codec = "aac";
    measured.tracks[2].profile = "HE-AAC";
    measured.tracks[0].lossless = true;

    for (twa::Track& one : measured.tracks) one.where = Path{};

    const std::vector<twa::AlbumMeasured> back = twa::albums_measured_read(twa::measured_written({}, {measured}));

    SAME(back.size(), std::size_t{1});

    if (!back.empty()) SAME(back.front(), measured);

    OUGHT(twa::albums_measured_read("{}").empty());
    OUGHT(twa::albums_measured_read(twa::measured_written({})).empty());
}

namespace {

// A track `title` by `artist` of the recording `recording`, `seconds` long, in `codec` at `kilobits`
// (lossless for FLAC), its encoder `encoder` with the lowpass `lowpass` (Hz) when given.
twa::Track sounding(const std::string& title, const std::string& codec, unsigned kilobits, const std::string& recording, int seconds, const std::string& artist = "Queen",
                    std::optional<std::uint32_t> lowpass = std::nullopt, const std::string& encoder = "LAME3.100") {
    twa::Track made;

    made.where = Path{"/Muzyka/" + artist + "/" + title + "." + (codec == "flac" ? "flac" : "mp3")};
    made.title = title;
    made.artist = artist;
    made.codec = codec;
    made.lossless = codec == "flac";
    made.bitrate = kilobits * 1000;
    made.rate = 44100;
    made.encoder = codec == "flac" ? std::string{} : encoder;
    made.lowpass = lowpass;
    made.recording_id = recording;
    made.length = std::chrono::milliseconds{seconds * 1000};

    return made;
}

}

// W12d. The lowpass of an encoder's settings; the q of a bitrate and of a lowpass; of a track by
// its codec (AAC by its profile, Opus, lossless) bounded by its lowpass; an album mixed of sources
// or not, its weakest; compilations; recordings doubled on two albums, a remaster of another length
// apart. Then what the sound of a library suggests: a compilation held whole elsewhere to remove,
// an album partly doubled (weaker than the library usually is, so also to replace), a weak album to
// replace, not one as good as the library usually is nor a lossless one. An album marked complete
// as it can be is not marked at its best, nor the other way round.
TRIAL("Suggestions: the quality of music, albums mixed, recordings doubled") {
    SAME(twa::lowpass_read("-V 0 -q 0 -lowpass 19.5"), std::optional<std::uint32_t>{19500});
    SAME(twa::lowpass_read("-b 128 -lowpass 17"), std::optional<std::uint32_t>{17000});
    OUGHT(!twa::lowpass_read("-b 320").has_value());
    OUGHT(std::abs(twa::bitrate_q(128.0) - 0.6097) < 0.001);
    OUGHT(std::abs(twa::bitrate_q(320.0) - 0.9592) < 0.001);
    SAME(twa::bitrate_q(10.0), 0.05);
    SAME(twa::lowpass_kilobits(16000), 128.0);
    OUGHT(std::abs(twa::lowpass_kilobits(18000) - (160.0 + 32.0 / 1.5)) < 1e-9);
    SAME(twa::lowpass_kilobits(21000), 320.0);
    SAME(twa::lowpass_kilobits(5500), 32.0);

    twa::Track aac = sounding("A", "aac", 96, "", 200);
    twa::Track he = aac;

    he.profile = "HE-AAC";
    SAME(twa::track_q(sounding("F", "flac", 900, "", 200)), std::optional<double>{1.0});
    SAME(twa::track_q(sounding("L", "mp3", 320, "", 200, "Queen", 16000)), std::optional<double>{twa::bitrate_q(128.0)});
    SAME(twa::track_q(aac), std::optional<double>{twa::bitrate_q(96.0 * 1.3)});
    SAME(twa::track_q(he), std::optional<double>{twa::bitrate_q(96.0 * 1.8)});
    SAME(twa::track_q(sounding("O", "opus", 96, "", 200)), std::optional<double>{twa::bitrate_q(96.0 * 1.9)});

    twa::Track unknown = aac;

    unknown.bitrate.reset();
    OUGHT(!twa::track_q(unknown).has_value());

    const twa::AlbumSound mixed = twa::album_sounded({sounding("Pigs", "mp3", 320, "", 200, "Pink Floyd", 20500, "LAME3.99"), sounding("Dogs", "mp3", 320, "", 200, "Pink Floyd", 16000, "LAME3.90"),
                                                      sounding("Sheep", "flac", 900, "", 200, "Pink Floyd")});

    OUGHT(mixed.mixed);
    SAME(mixed.sources.size(), std::size_t{3});
    SAME(mixed.weakest, std::vector<std::size_t>{1});
    OUGHT(mixed.q && std::abs(*mixed.q - twa::bitrate_q(320.0)) < 1e-9);
    OUGHT(std::abs(mixed.spread - (1.0 - twa::bitrate_q(320.0))) < 1e-9);

    const twa::AlbumSound plain = twa::album_sounded({sounding("Hej", "mp3", 128, "", 200, "Kult"), sounding("Arahja", "mp3", 128, "", 200, "Kult")});

    OUGHT(!plain.mixed && plain.weakest.empty() && plain.q && std::abs(*plain.q - twa::bitrate_q(128.0)) < 1e-9);
    OUGHT(!twa::album_sounded({unknown}).q.has_value());
    OUGHT(twa::compilation({sounding("A", "mp3", 192, "", 200, "Queen"), sounding("B", "mp3", 192, "", 200, "Kult")}));
    OUGHT(!twa::compilation({sounding("A", "mp3", 192, "", 200, "Queen"), sounding("B", "mp3", 192, "", 200, "queen")}));

    const std::vector<twa::Track> studio{sounding("Bohemian Rhapsody", "flac", 900, "r1", 355), sounding("Killer Queen", "flac", 900, "r2", 180), sounding("Love of My Life", "flac", 900, "r3", 219)};
    std::vector<twa::Track> hits{sounding("Bohemian Rhapsody", "mp3", 192, "r1", 356), sounding("Killer Queen", "mp3", 192, "r2", 181)};

    hits[1].artist = "Queen & Friends";

    const std::vector<twa::Track> live{sounding("Bohemian Rhapsody", "mp3", 320, "r1", 362)};
    const std::vector<twa::Track> partly{sounding("Love of My Life", "mp3", 192, "r3", 220), sounding("Mustapha", "mp3", 192, "r4", 180)};
    const std::vector<twa::Track> weak{sounding("Hej", "mp3", 128, "", 200, "Kult"), sounding("Arahja", "mp3", 128, "", 200, "Kult")};
    const std::vector<twa::Track> good{sounding("Pigs", "flac", 900, "", 200, "Pink Floyd"), sounding("Dogs", "flac", 900, "", 200, "Pink Floyd")};
    const std::vector<twa::Track> fair{sounding("Teo", "mp3", 320, "", 200, "Myslovitz"), sounding("Peggy", "mp3", 320, "", 200, "Myslovitz")};
    const std::vector<std::vector<twa::RecordingDouble>> doubled =
        twa::recordings_doubled({studio, hits, live, partly}, {twa::album_sounded(studio), twa::album_sounded(hits), twa::album_sounded(live), twa::album_sounded(partly)});

    SAME(doubled[0], std::vector<twa::RecordingDouble>{});
    SAME(doubled[1], (std::vector<twa::RecordingDouble>{{0, 0, 0}, {1, 0, 1}}));
    SAME(doubled[2], std::vector<twa::RecordingDouble>{});
    SAME(doubled[3], (std::vector<twa::RecordingDouble>{{0, 0, 2}}));

    const auto album = [](std::size_t item, const std::string& place, const std::vector<twa::Track>& tracks, std::optional<std::size_t> editions = std::nullopt) {
        twa::MusicAlbum made;

        made.item = item;
        made.place = place;
        made.print = "p" + place;
        made.name = place;
        made.tracks = tracks;
        made.sizes = std::vector<std::uint64_t>(tracks.size(), 10'000'000);
        made.editions = editions;

        return made;
    };
    const std::vector<Suggestion> made = twa::music_suggested({album(0, "Studio", studio, 20), album(1, "Hits", hits, 3), album(2, "Partly", partly), album(3, "Weak", weak, 1),
                                                               album(4, "Good", good, 5), album(5, "Fair", fair, 2)});
    std::vector<std::string> keys;

    for (const Suggestion& one : made) keys.push_back(one.key);

    SAME(keys, (std::vector<std::string>{"remove:Hits", "doubles:Partly", "upgrade:Partly", "upgrade:Weak"}));

    if (made.size() == 4) {
        OUGHT(made[0].group == Suggested::remove && made[0].sounded && made[0].sounded->doubled.size() == 2 && made[0].item == std::optional<std::size_t>{1});
        SAME(made[0].sounded->doubled[0].place, std::string{"Studio"});
        SAME(made[0].priority, 0.02);
        SAME(made[1].sounded->doubled_bytes(), std::uint64_t{10'000'000});
        SAME(made[1].priority, 0.01);
        OUGHT(made[3].group == Suggested::upgrade && made[3].sounded && made[3].sounded->library_q);
        OUGHT(made[3].priority > 0.0 && made[3].sounded->value_z < 0.0);
        OUGHT(made[2].sounded && made[2].sounded->value_z == 0.0);
        SAME(twa::doubled_places(Path{"/Muzyka"}, *made[1].sounded), std::vector<std::string>{"Queen/Love of My Life.mp3"});

        Suggestion gapped;

        gapped.key = "album:Weak";
        gapped.place = "Weak";
        gapped.album = twa::AlbumGaps{};

        const std::vector<Marked> complete{{"Weak", Mark::best, "pWeak", "album:Weak", "Weak"}};
        const std::vector<Marked> best{{"Weak", Mark::best, "pWeak", {}, "Weak"}};

        OUGHT(twa::marked_away(complete, gapped, "pWeak") && !twa::marked_away(complete, made[3], "pWeak"));
        OUGHT(twa::marked_away(best, made[3], "pWeak") && !twa::marked_away(best, gapped, "pWeak"));
    }
}

namespace {

// Spectra at `rate` of `frames` frames of 4096 samples, each bin's power in dB as `power` says of
// its frequency and its frame.
tal::meta::Spectra spectra_of(std::uint32_t rate, std::size_t frames, const std::function<double(double, std::size_t)>& power, std::uint16_t depth = 16, std::uint16_t used = 16) {
    tal::meta::Spectra made;

    made.rate = rate;
    made.depth = depth;
    made.used = used;
    made.size = 4096;

    for (std::size_t frame = 0; frame < frames; ++frame) {
        std::vector<float> bins(2049);

        for (std::size_t at = 0; at < bins.size(); ++at) bins[at] = static_cast<float>(power(static_cast<double>(at) * rate / 4096.0, frame));

        made.frames.push_back(std::move(bins));
    }

    return made;
}

}

// W12e. What spectra tell: a band whole, the wall of an encoder at 16 kHz with the band over it
// gone in every frame, a gentle analogue fall, a CD's own filter near 22 kHz, sound resampled up to
// 96 kHz and 16 bits written as 24; albums by their tracks' logits and their bands together. Then
// a library's albums heard: a FLAC album lossy once is to replace (its q from its cutoff), a false
// hi-res one when it takes over twice what it needs, not a true one; and what was heard is kept.
TRIAL("Suggestions: spectra judged, albums lossy once and false hi-res") {
    const twa::SpectrumJudged whole = twa::spectrum_judged(spectra_of(44100, 6, [](double, std::size_t frame) { return -60.0 + static_cast<double>(frame % 2); }));

    OUGHT(!whole.cutoff.has_value() && whole.slope == 0.0 && whole.lossy < 0.15 && !whole.upsampled && !whole.padded);
    SAME(whole.bands.size(), twa::spectrum_bands);

    const twa::SpectrumJudged wall = twa::spectrum_judged(spectra_of(44100, 6, [](double hertz, std::size_t) { return hertz < 16000.0 ? -60.0 : -160.0; }));

    OUGHT(wall.cutoff && std::abs(*wall.cutoff - 16000.0) < 300.0);
    OUGHT(wall.marked && wall.slope > 60.0 && wall.holes == 1.0 && wall.lossy > twa::lossy_from);

    const twa::SpectrumJudged analogue = twa::spectrum_judged(spectra_of(44100, 6, [](double hertz, std::size_t) { return -60.0 - 50.0 * hertz / 22050.0; }));

    OUGHT(analogue.lossy < 0.3);

    const twa::SpectrumJudged cd = twa::spectrum_judged(spectra_of(44100, 6, [](double hertz, std::size_t) { return hertz < 21500.0 ? -60.0 : -160.0; }));

    OUGHT(cd.slope == 0.0 && cd.lossy < 0.15);

    const twa::SpectrumJudged upsampled = twa::spectrum_judged(spectra_of(96000, 6, [](double hertz, std::size_t) { return hertz < 22050.0 ? -60.0 : -160.0; }, 24, 24));

    OUGHT(upsampled.upsampled && !upsampled.padded);

    const twa::SpectrumJudged padded = twa::spectrum_judged(spectra_of(44100, 6, [](double, std::size_t) { return -60.0; }, 24, 16));

    OUGHT(padded.padded && !padded.upsampled);
    OUGHT(twa::lossy_together({wall, wall, whole}) > 0.5 && twa::lossy_together({wall, whole, whole}) < 0.5);
    SAME(twa::lossy_together({}), 0.0);
    SAME(twa::bands_together({whole, whole}).size(), twa::spectrum_bands);
    OUGHT(twa::bands_together({}).empty());

    twa::Track flac = sounding("One More Time", "flac", 900, "", 320, "Daft Punk");

    flac.where = Path{"/Muzyka/Daft Punk/Discovery (2001)/01.flac"};

    twa::Track hires = flac;

    hires.where = Path{"/Muzyka/Daft Punk/Alive (2007)/01.flac"};

    const auto album = [](const std::string& place, const twa::Track& track, std::vector<twa::SpectrumJudged> heard) {
        twa::MusicAlbum made;

        made.place = place;
        made.print = "p" + place;
        made.name = place;
        made.tracks = {track, track};
        made.sizes = {40'000'000, 40'000'000};
        made.heard = std::move(heard);

        return made;
    };
    const std::vector<Suggestion> made =
        twa::music_suggested({album("Discovery", flac, {wall, wall}), album("Alive", hires, {upsampled, upsampled}), album("True", flac, {whole}), album("Padded", flac, {padded})});
    std::vector<std::string> keys;

    for (const Suggestion& one : made) keys.push_back(one.key);

    SAME(keys, (std::vector<std::string>{"upgrade:Discovery", "upgrade:Alive"}));

    if (made.size() == 2) {
        OUGHT(made[0].sounded && made[0].sounded->lossy && *made[0].sounded->lossy > twa::lossy_from);
        OUGHT(made[0].sounded->sound.q && std::abs(*made[0].sounded->sound.q - twa::bitrate_q(twa::lowpass_kilobits(16000))) < 0.02);
        OUGHT(made[1].sounded && made[1].sounded->upsampled && made[1].sounded->reclaim > 40'000'000);
    }

    twa::AlbumMeasured measured{"Discovery", "p", {flac}, {"01.flac"}, {0}, {wall}};
    const std::vector<twa::AlbumMeasured> back = twa::albums_measured_read(twa::measured_written({}, {measured}));

    SAME(back.size(), std::size_t{1});

    if (!back.empty()) {
        SAME(back.front().heard_tracks, std::vector<std::size_t>{0});
        SAME(back.front().heard.size(), std::size_t{1});

        if (!back.front().heard.empty()) {
            OUGHT(back.front().heard.front().cutoff == wall.cutoff && back.front().heard.front().marked && back.front().heard.front().bands.size() == twa::spectrum_bands);
            OUGHT(std::abs(back.front().heard.front().lossy - wall.lossy) < 1e-9);
        }
    }
}

namespace {

// A library of series at /Seriale: The Wire, numbered 1438 at TMDB by its description, of whose
// three seasons TMDB lists four, two and three episodes, all aired; the folder holds the first
// season but its third episode, the second whole and nothing of the third.
void stock_series(Desk& desk) {
    desk.make_folder("/Seriale");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Seriale"}, twa::Library{}));

    const std::string root = "/Seriale/The Wire (2002)";

    desk.make_folder(root + "/Season 01");
    desk.make_folder(root + "/Season 02");
    desk.write_file(root + "/tvshow.nfo", R"(<?xml version="1.0"?><tvshow><title>The Wire</title><uniqueid type="tmdb">1438</uniqueid></tvshow>)");

    for (const std::string name : {"Season 01/The Wire S01E01.mkv", "Season 01/The Wire S01E02.mkv", "Season 01/The Wire S01E04.mkv", "Season 02/The Wire S02E01.mkv",
                                   "Season 02/The Wire S02E02.mkv"})
        desk.write_file(root + "/" + name, "episode " + name);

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

// A screen over the disk of `desk`, home at `home`, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, Path home = Path{"/Seriale"}) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, std::move(home), std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
    }

    // Alt+U, the review and its suggestions counted whole: its window, or none.
    twa::IntakeForm* review() {
        scene_.press(*Key::from_string("Alt+U"));
        settle();
        window = dynamic_cast<twa::IntakeForm*>(layers->top());

        if (window == nullptr || window->suggestions() == nullptr) return nullptr;

        UNTIL(desk_.loop, !window->intake()->recognizing() && !window->suggestions()->counting());
        scene_.wait(0ms);

        return window;
    }

    // Settles the loop and the scene.
    void settle() {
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
    void move_to(std::size_t row) {
        window->list().focus();
        window->list().current = row;
        settle();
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

    stock_series(desk);

    Shown shown{desk, scene};
    twa::IntakeForm* window = shown.review();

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

    shown.move_to(*first);

    SAME(window->suggestion()->key, std::string{"missing:tmdb:1438:S01"});
    SAME(window->heading(), std::string{"The Wire"});
    OUGHT(std::find(window->detail().begin(), window->detail().end(), "S01E03  Episode 3") != window->detail().end());
    const std::string letters = twa::said::review::letters();
    const auto upper = [&letters](std::size_t at) { return std::string(1, static_cast<char>(letters.at(at) - 'a' + 'A')); };

    OUGHT(scene.where(twa::said::review::keys_suggestion(upper(2), upper(3)).substr(0, 10)).has_value());

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    OUGHT(desk.clipboard->held.has_value());
    SAME(desk.clipboard->held.value_or(""), std::string{"The Wire S01E03 – Episode 3\n"});

    const std::optional<std::size_t> heading = shown.row(twa::IntakeForm::Line::Kind::group, "complete");

    shown.move_to(*heading);
    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), "The Wire S01E03 – Episode 3\n" + twa::said::review::whole_listed("The Wire S03") + "\n");

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(scene.where("▸ " + twa::said::review::complete() + " · 2").has_value());
    OUGHT(!shown.row(twa::IntakeForm::Line::Kind::suggestion).has_value());
    SAME(window->line()->group, std::string{"complete"});
    SAME(library_of(desk).folded, (std::vector<std::string>{"complete"}));

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(shown.row(twa::IntakeForm::Line::Kind::suggestion).has_value());
    OUGHT(library_of(desk).folded.empty());

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion) + 1);
    scene.press(Key{static_cast<char32_t>(letters.at(2))});
    shown.settle();

    SAME(suggestions.all().size(), std::size_t{1});
    SAME(suggestions.marks().size(), std::size_t{1});
    OUGHT(scene.where("▾ " + twa::said::review::marked() + " · 1").has_value());
    OUGHT(scene.where("The Wire · S03 · " + twa::said::review::mark_skip()).has_value());
    OUGHT(text_of(desk, "/Seriale/.twa/suggestions.json").find("season:tmdb:1438:3") != std::string::npos);

    scene.press(Key{Code::escape});
    shown.settle();

    window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->suggestions()->all().size(), std::size_t{1});
    SAME(window->suggestions()->marks().size(), std::size_t{1});

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::mark));
    scene.press(*Key::from_string("Space"));
    shown.settle();

    SAME(window->suggestions()->all().size(), std::size_t{2});
    OUGHT(window->suggestions()->marks().empty());

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion));
    scene.press(Key{static_cast<char32_t>(letters.at(3))});
    shown.settle();

    OUGHT(shown.layers->top() != window);
    SAME(shown.folder().folder().text(), Path{"/Seriale"}.text());
    SAME(shown.folder().current()->where.name(), std::string_view{"The Wire (2002)"});
}

namespace {

// A release of OK Computer `id` as MusicBrainz tells it, of the year `year` and the country
// `country`, in the group g-ok, its tracks `tracks` (title and seconds).
std::string brainz_edition(const std::string& id, int year, const std::string& country, const std::vector<std::pair<std::string, int>>& tracks) {
    std::string listed;

    for (std::size_t at = 0; at < tracks.size(); ++at)
        listed += (listed.empty() ? "" : ", ") + std::string{R"({"position": )"} + std::to_string(at + 1) + R"(, "number": ")" + std::to_string(at + 1) + R"(", "title": ")" + tracks[at].first +
                  R"(", "length": )" + std::to_string(tracks[at].second * 1000) + R"(, "recording": {"id": "rec-)" + std::to_string(at + 1) + "\"}}";

    return R"({"id": ")" + id + R"(", "title": "OK Computer", "date": ")" + std::to_string(year) + R"(", "country": ")" + country + R"(", "status": "Official",
               "artist-credit": [{"name": "Radiohead", "artist": {"id": "a-r"}}], "release-group": {"id": "g-ok", "title": "OK Computer", "first-release-date": "1997"},
               "media": [{"position": 1, "format": "CD", "tracks": [)" + listed + "]}]}";
}

// A library of music at /Muzyka: OK Computer, its tracks naming the release r-gb, without its
// fourth track and its sixth cut short, the group of r-gb having three editions; Spokojnie, known by
// its tags alone, without its third track.
void stock_albums(Desk& desk) {
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    const std::string computer_at = "/Muzyka/Radiohead/OK Computer (1997)";
    const std::string spokojnie_at = "/Muzyka/Kult/Spokojnie (1988)";

    desk.make_folder(computer_at);
    desk.make_folder(spokojnie_at);

    for (const std::size_t at : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{5}}) {
        const std::string number = std::to_string(at + 1);
        const std::chrono::milliseconds length{(at == 5 ? 150 : computer[at].second) * 1000};

        desk.write_file(computer_at + "/0" + number + " - " + computer[at].first + ".mp3",
                  twa::trial::mp3({{"TPE2", "Radiohead"}, {"TALB", "OK Computer"}, {"TIT2", computer[at].first}, {"TRCK", number}, {"TDRC", "1997"}, {"TXXX", std::string{"MusicBrainz Album Id\0r-gb", 25}}},
                                  length));
    }

    for (const auto& [number, title] : std::vector<std::pair<std::string, std::string>>{{"1", "Hej"}, {"2", "Wódka"}, {"4", "Arahja"}})
        desk.write_file(spokojnie_at + "/0" + number + " - " + title + ".mp3",
                  twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}}, 200000ms));

    std::vector<std::pair<std::string, int>> japanese = computer;
    std::vector<std::pair<std::string, int>> deluxe = computer;

    japanese.emplace_back("Polyethylene (Parts 1 & 2)", 263);

    for (const std::string title : {"Lift", "I Promise", "Man of War", "Lull", "Pearly"}) deluxe.emplace_back(title, 200);

    desk.web->script = {{"/ws/2/release/r-gb?", 200, brainz_edition("r-gb", 1997, "GB", computer)},
                        {"release-group=g-ok", 200,
                         R"({"release-count": 3, "releases": [)" + brainz_edition("r-ox", 2017, "XW", deluxe) + ", " + brainz_edition("r-gb", 1997, "GB", computer) + ", " +
                             brainz_edition("r-jp", 1998, "JP", japanese) + "]}"}};
}

}

// W12c. The review of a library of music suggests what its albums lack: Spokojnie by its tags (it
// has the more of itself, first), OK Computer by the edition its tracks fit best among those of its
// group, each a line with its figure. The pane of OK Computer weighs the editions and lists the
// tracks of the best, the missing and the cut marked; Ctrl+C copies them. The letter of the best
// marks it complete as it can be; the tracks and the editions are kept, a second review not asking
// for the editions anew.
TRIAL("Reviewing: the gaps of albums suggested by their editions and by their tags") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_albums(desk);

    Shown shown{desk, scene, Path{"/Muzyka"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Suggestions& suggestions = *window->suggestions();
    const auto completing = [&suggestions] {
        std::vector<std::string> made;

        for (const Suggestion& one : suggestions.all())
            if (one.group == Suggested::complete) made.push_back(one.key);

        return made;
    };
    const auto row_of = [&window, &suggestions](const std::string& key) {
        for (std::size_t at = 0; at < window->lines().size(); ++at)
            if (window->lines()[at].kind == twa::IntakeForm::Line::Kind::suggestion && suggestions.all()[window->lines()[at].at].key == key) return at;

        return window->lines().size();
    };

    SAME(completing(), (std::vector<std::string>{"album:Kult/Spokojnie (1988)", "album:Radiohead/OK Computer (1997)"}));
    OUGHT(scene.where("Kult · Spokojnie · " + twa::said::review::album_gaps("3")).has_value());
    OUGHT(scene.where("75%").has_value());
    OUGHT(scene.where("Radiohead · OK Computer · 4/6").has_value());
    OUGHT(scene.where("67%").has_value());

    if (completing().size() != 2) return;

    shown.move_to(row_of("album:Kult/Spokojnie (1988)"));

    const auto has = [&window](const std::string& start, const std::string& inside) {
        return std::any_of(window->detail().begin(), window->detail().end(), [&](const std::string& line) { return line.starts_with(start) && line.find(inside) != std::string::npos; });
    };

    OUGHT(has(twa::said::review::tagged_missing("03"), ""));
    OUGHT(has(twa::said::review::tagged_note(), ""));

    shown.move_to(row_of("album:Radiohead/OK Computer (1997)"));

    SAME(window->heading(), std::string{"Radiohead · OK Computer"});
    OUGHT(has("── " + twa::said::review::fit_heading(), ""));
    OUGHT(has("1997 · CD · " + twa::country_named("GB"), twa::said::review::fit_best()));
    OUGHT(has("1998 · CD · " + twa::country_named("JP"), "7"));
    OUGHT(has("✕ 04", "Exit Music (For a Film)"));
    OUGHT(has("✂ 06", "Karma Police"));
    OUGHT(has("✔ 05", "Let Down"));

    const std::string letters = twa::said::review::letters();
    const auto upper = [&letters](std::size_t at) { return std::string(1, static_cast<char>(letters.at(at) - 'a' + 'A')); };

    OUGHT(scene.where(twa::said::review::keys_album(upper(0), upper(2), upper(3)).substr(0, 10)).has_value());

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), "Radiohead · OK Computer – 04 Exit Music (For a Film)\nRadiohead · OK Computer – 06 Karma Police (" + twa::said::review::track_cut() + ")\n");

    scene.press(Key{static_cast<char32_t>(letters.at(0))});
    shown.settle();

    SAME(completing(), std::vector<std::string>{"album:Kult/Spokojnie (1988)"});
    OUGHT(std::any_of(suggestions.all().begin(), suggestions.all().end(), [](const Suggestion& one) { return one.key == "upgrade:Radiohead/OK Computer (1997)"; }));
    SAME(suggestions.marks().size(), std::size_t{1});

    if (!suggestions.marks().empty()) SAME(suggestions.marks().front().mark, Mark::best);

    OUGHT(scene.where(("Radiohead · OK Computer · " + twa::said::review::mark_complete()).substr(0, 32)).has_value());

    const std::string cache = text_of(desk, "/Muzyka/.twa/suggestions-cache.json");

    OUGHT(cache.find("Radiohead/OK Computer (1997)") != std::string::npos && cache.find("Karma Police") != std::string::npos);

    const std::size_t asked = desk.web->asked.size();

    scene.press(Key{Code::escape});
    shown.settle();

    window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(std::count_if(window->suggestions()->all().begin(), window->suggestions()->all().end(), [](const Suggestion& one) { return one.group == Suggested::complete; }), std::ptrdiff_t{1});

    const std::size_t asked_after = static_cast<std::size_t>(std::count_if(desk.web->asked.begin() + static_cast<std::ptrdiff_t>(asked), desk.web->asked.end(), [](const tal::net::Request& one) {
        return one.url.text().find("release-group=") != std::string::npos;
    }));

    SAME(asked_after, std::size_t{0});
}

// An album whose release is not known suggested by its playlist: what it misses past the last of
// its numbers, with the title, and a track cut short, the gap its tags tell too said once. The pane
// lists the tracks of the playlist as it does those of an edition; Ctrl+C copies those missing with
// their titles. Kept with the tracks, the playlist is not read again by the next review.
TRIAL("Reviewing: the gaps of an album suggested by its playlist") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_albums(desk);
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/kult.m3u8",
                    "#EXTM3U\n#EXTINF:200,Kult - Hej\n01 - Hej.mp3\n#EXTINF:300,Kult - Wódka\n02 - Wódka.mp3\n#EXTINF:240,Kult - Axe\n03 - Axe.mp3\n"
                    "#EXTINF:200,Kult - Arahja\n04 - Arahja.mp3\n#EXTINF:150,Kult - Krew\n05 - Krew.mp3\n");

    Shown shown{desk, scene, Path{"/Muzyka"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const std::vector<Suggestion>& all = window->suggestions()->all();
    const auto found = std::find_if(all.begin(), all.end(), [](const Suggestion& one) { return one.key == "album:Kult/Spokojnie (1988)"; });

    OUGHT(found != all.end() && found->album.has_value());

    if (found == all.end() || !found->album) return;

    SAME(found->album->owned, std::size_t{2});
    SAME(found->album->total, std::size_t{5});
    OUGHT(found->album->tagged.empty());
    OUGHT(scene.where("Kult · Spokojnie · " + twa::said::review::album_gaps("3, 5")).has_value());

    for (std::size_t at = 0; at < window->lines().size(); ++at)
        if (window->lines()[at].kind == twa::IntakeForm::Line::Kind::suggestion && window->suggestions()->all()[window->lines()[at].at].key == "album:Kult/Spokojnie (1988)") {
            shown.move_to(at);

            break;
        }

    const auto has = [&window](const std::string& start, const std::string& inside) {
        return std::any_of(window->detail().begin(), window->detail().end(), [&](const std::string& line) { return line.starts_with(start) && line.find(inside) != std::string::npos; });
    };

    OUGHT(has("── " + twa::said::review::playlist_heading("kult.m3u8"), ""));
    OUGHT(has("✔ 01", "Hej") && has("✂ 02", "Wódka") && has("✕ 03", "Axe") && has("✔ 04", "Arahja") && has("✕ 05", "Krew"));
    OUGHT(!has(twa::said::review::tagged_note(), ""));
    OUGHT(scene.where(twa::said::review::playlist_chip()).has_value());
    OUGHT(!scene.where(twa::said::review::tagged_chip()).has_value());

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), "Kult · Spokojnie – 02 Wódka (" + twa::said::review::track_cut() + ")\nKult · Spokojnie – 03 Axe\nKult · Spokojnie – 05 Krew\n");
    OUGHT(text_of(desk, "/Muzyka/.twa/suggestions-cache.json").find("Krew") != std::string::npos);
    OUGHT(std::none_of(window->intake()->items().begin(), window->intake()->items().end(), [](const twa::Intake::Item& one) { return std::find(one.flaws.begin(), one.flaws.end(), twa::Flaw::junk) != one.flaws.end(); }));

    scene.press(Key{Code::escape});
    shown.settle();
    window = shown.review();

    OUGHT(window != nullptr && scene.where("Kult · Spokojnie · " + twa::said::review::album_gaps("3, 5")).has_value());
}

namespace {

// A library of music at /Muzyka of three albums of Queen in MP3 128 (their tracks shortened), their
// recordings named by MusicBrainz: A Night at the Opera (1975) with Bohemian Rhapsody and Love of
// My Life; Greatest Hits (1981) with Bohemian Rhapsody alone; Live Killers (1979) with Love of My
// Life and Mustapha.
void stock_queen(Desk& desk) {
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    const auto track = [&desk](const std::string& album, int year, const std::string& number, const std::string& title, const std::string& recording, int seconds) {
        const std::string folder = "/Muzyka/Queen/" + album + " (" + std::to_string(year) + ")";

        desk.make_folder(folder);

        const std::string sound = twa::trial::mp3({{"TPE2", "Queen"}, {"TPE1", "Queen"}, {"TALB", album}, {"TIT2", title}, {"TRCK", number}, {"TDRC", std::to_string(year)},
                                                   {"UFID", std::string{"http://musicbrainz.org"} + std::string(1, '\0') + recording}},
                                                  std::chrono::milliseconds{seconds * 1000});

        desk.write_file(folder + "/0" + number + " - " + title + ".mp3", sound + std::string(static_cast<std::size_t>(seconds) * 16000, '\0'));
    };

    track("A Night at the Opera", 1975, "1", "Bohemian Rhapsody", "r1", 35);
    track("A Night at the Opera", 1975, "2", "Love of My Life", "r3", 21);
    track("Greatest Hits", 1981, "1", "Bohemian Rhapsody", "r1", 36);
    track("Live Killers", 1979, "1", "Love of My Life", "r3", 22);
    track("Live Killers", 1979, "2", "Mustapha", "r4", 18);
}

}

// W12d. The review of a library of music suggests removing Greatest Hits, whose one recording A
// Night at the Opera holds as well, and the double of Live Killers; and replacing the albums in MP3
// 128. The pane of Live Killers lists its double: Tab goes to it, Space marks it, Esc goes back;
// Space on Greatest Hits marks it whole. Put right, Greatest Hits and the double go into the
// library's trash, the rest of Live Killers stays.
TRIAL("Reviewing: music to replace and recordings doubled, removed whole and in part") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_queen(desk);

    Shown shown{desk, scene, Path{"/Muzyka"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Suggestions& suggestions = *window->suggestions();
    std::vector<std::string> keys;

    for (const Suggestion& one : suggestions.all()) keys.push_back(one.key);

    SAME(keys, (std::vector<std::string>{"remove:Queen/Greatest Hits (1981)", "doubles:Queen/Live Killers (1979)", "upgrade:Queen/Live Killers (1979)",
                                         "upgrade:Queen/A Night at the Opera (1975)"}));
    OUGHT(scene.where("Queen · Greatest Hits · " + twa::said::review::doubles(1, "1")).has_value());
    OUGHT(scene.where("Queen · A Night at the Opera · MP3 128").has_value());
    OUGHT(scene.where(twa::said::review::figure_q("61")).has_value());

    const auto row_of = [&window, &suggestions](const std::string& key) {
        for (std::size_t at = 0; at < window->lines().size(); ++at)
            if (window->lines()[at].kind == twa::IntakeForm::Line::Kind::suggestion && suggestions.all()[window->lines()[at].at].key == key) return at;

        return window->lines().size();
    };

    if (keys.size() != 4) return;

    shown.move_to(row_of("doubles:Queen/Live Killers (1979)"));

    SAME(window->heading(), std::string{"Queen · Live Killers"});
    OUGHT(scene.where(twa::said::review::partly_doubled("1", "").substr(0, 12)).has_value());

    scene.press(Key{Code::tab});
    shown.settle();

    SAME(window->pane().focused(), twa::ItemPane::Part::doubles);
    OUGHT(scene.where(twa::said::review::keys_doubled()).has_value());

    scene.press(*Key::from_string("Space"));
    shown.settle();

    const twa::Intake::Item& live = window->intake()->items()[*suggestions.all()[1].item];

    SAME(live.doubled, std::vector<std::string>{"Queen/Live Killers (1979)/01 - Love of My Life.mp3"});
    OUGHT(live.chosen);

    OUGHT(shown.layers->top() == window);
    SAME(window->pane().focused(), twa::ItemPane::Part::doubles);

    scene.press(Key{Code::escape});
    shown.settle();

    if (shown.layers->top() != window) {
        OUGHT(false);

        return;
    }

    SAME(window->pane().focused(), twa::ItemPane::Part::other);

    shown.move_to(row_of("upgrade:Queen/A Night at the Opera (1975)"));

    SAME(window->heading(), std::string{"Queen · A Night at the Opera"});
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with(twa::said::review::upgrade_priority("").substr(0, 8)); }));

    shown.move_to(row_of("remove:Queen/Greatest Hits (1981)"));
    scene.press(*Key::from_string("Space"));
    shown.settle();

    OUGHT(window->intake()->items()[*suggestions.all()[0].item].removed);

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{"/Muzyka/Queen/Greatest Hits (1981)"})).has_value());
    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{"/Muzyka/Queen/Live Killers (1979)/01 - Love of My Life.mp3"})).has_value());
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/Muzyka/Queen/Live Killers (1979)/02 - Mustapha.mp3"})).has_value());
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/Muzyka/Queen/A Night at the Opera (1975)/01 - Bohemian Rhapsody.mp3"})).has_value());
}

namespace {

// A library of music at /Muzyka of two albums of FLAC, four tracks each, tagged: Discovery (2001)
// by Daft Punk, white noise that went through MP3 at 64 kb/s on the way; Homework (1997), white
// noise whole to 22 kHz.
void stock_flacs(Desk& desk) {
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    const auto album = [&desk](const std::string& title, int year, std::string_view sound) {
        const std::string folder = "/Muzyka/Daft Punk/" + title + " (" + std::to_string(year) + ")";

        desk.make_folder(folder);

        for (std::uint32_t number = 1; number <= 4; ++number) {
            const std::string name = "Track " + std::to_string(number);
            const Path file{folder + "/0" + std::to_string(number) + " - " + name + ".flac"};
            tal::meta::Edit edit;

            desk.write_file(file.text(), std::string{sound});
            edit.title = name;
            edit.artist = "Daft Punk";
            edit.album_artist = "Daft Punk";
            edit.album = title;
            edit.date = std::to_string(year);
            edit.track = number;
            tal::wait(desk.loop, tal::meta::write_edit(file, edit, {}, tal::Port<tal::fs::Files>{desk.memory}));
        }
    };

    album("Discovery", 2001, twa::sounds::lossy);
    album("Homework", 1997, twa::sounds::band);
}

}

// W12e. The review of a library of FLAC listens to its albums after counting: Discovery, whose
// spectrum is cut where MP3 cut it, is suggested to replace as fake, with its spectrum and the
// evidence in the pane; Homework, whole to 22 kHz, is not. What was heard is kept, so a second
// review hears nothing anew.
TRIAL("Reviewing: FLAC heard, a fake one suggested to replace with its spectrum") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_flacs(desk);

    Shown shown{desk, scene, Path{"/Muzyka"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    UNTIL(desk.loop, !window->suggestions()->listening());
    shown.settle();

    const twa::Suggestions& suggestions = *window->suggestions();
    std::vector<std::string> keys;

    for (const Suggestion& one : suggestions.all()) keys.push_back(one.key);

    SAME(keys, std::vector<std::string>{"upgrade:Daft Punk/Discovery (2001)"});
    SAME(suggestions.to_hear(), std::size_t{2});
    OUGHT(scene.where("Daft Punk · Discovery · " + twa::said::review::fake_lossless()).has_value());
    OUGHT(scene.where(twa::said::review::figure_fake()).has_value());

    if (keys.size() != 1) return;

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion));

    SAME(window->heading(), std::string{"Daft Punk · Discovery"});

    const auto has = [&window](const std::string& start) {
        return std::any_of(window->detail().begin(), window->detail().end(), [&start](const std::string& line) { return line.starts_with(start); });
    };

    OUGHT(has("── " + twa::said::review::spectrum_heading()));
    OUGHT(has("── " + twa::said::review::evidence_heading()));
    OUGHT(has(twa::said::review::evidence_slope()));
    OUGHT(has(twa::said::review::lossy_verdict("").substr(0, 12)));

    const std::string cache = text_of(desk, "/Muzyka/.twa/suggestions-cache.json");

    OUGHT(cache.find("\"heard\"") != std::string::npos && cache.find("\"lossy\"") != std::string::npos);

    scene.press(Key{Code::escape});
    shown.settle();

    window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    UNTIL(desk.loop, !window->suggestions()->listening());

    SAME(window->suggestions()->all().size(), std::size_t{1});
}


// W12f. A collection of three parts, two owned: the third, out and rated within 1,0 of the mean of
// the two, is missing ("collection:264"), ranked by that mean times the share owned; a weaker
// third is no gap, nor one not out yet; one part owned is not enough. Of a library without ratings
// the parts are weighed against their own mean. TMDB's word for a collection goes from its name.
TRIAL("Suggestions: the parts of a collection the library lacks") {
    const std::chrono::sys_days today = day("2026-12-11");
    const twa::RatingPrior prior{7.0, 500.0};
    const auto part = [](const std::string& id, const std::string& title, std::optional<std::chrono::sys_days> out, double rating, std::uint32_t votes) {
        return twa::CollectionPart{id, title, out, rating, votes};
    };
    twa::FilmCollection future{"264", "Powrót do przyszłości - Kolekcja",
                               {part("105", "Powrót do przyszłości", day("1985-07-03"), 8.3, 20'000), part("165", "Powrót do przyszłości II", day("1989-11-22"), 7.8, 13'000),
                                part("196", "Powrót do przyszłości III", day("1990-05-25"), 7.5, 11'000), part("999", "Powrót do przyszłości IV", day("2027-07-01"), 0.0, 0)}};
    const std::vector<twa::OwnedPart> owned{{"105", "Powrót do przyszłości (1985)", 3}, {"165", "Powrót do przyszłości II (1989)", 5}};
    const std::optional<twa::Suggestion> made = twa::collection_suggested(future, owned, prior, today);

    OUGHT(made.has_value());

    if (!made || !made->collection) return;

    const twa::CollectionGaps& gaps = *made->collection;

    SAME(made->key, std::string{"collection:264"});
    SAME(made->group, twa::Suggested::complete);
    SAME(made->name, std::string{"Powrót do przyszłości"});
    SAME(made->place, std::string{"Powrót do przyszłości (1985)"});
    SAME(made->item, std::optional<std::size_t>{3});
    SAME(gaps.parts.size(), std::size_t{3});
    SAME(gaps.owned(), std::size_t{2});
    OUGHT(!gaps.parts[0].missing && !gaps.parts[1].missing && gaps.parts[2].missing);
    SAME(gaps.parts[1].place, std::string{"Powrót do przyszłości II (1989)"});

    const double first = (20'000.0 * 8.3 + 500.0 * 7.0) / 20'500.0;
    const double second = (13'000.0 * 7.8 + 500.0 * 7.0) / 13'500.0;

    OUGHT(std::abs(gaps.owned_mean - (first + second) / 2.0) < 1e-9);
    OUGHT(std::abs(made->priority - gaps.owned_mean * 2.0 / 3.0) < 1e-9);

    const std::optional<twa::Suggestion> unrated = twa::collection_suggested(future, owned, twa::RatingPrior{0.0, 500.0}, today);

    OUGHT(unrated && unrated->collection && std::abs(unrated->collection->prior.mean - (8.3 + 7.8 + 7.5) / 3.0) < 1e-9);

    future.parts[2].rating = 6.0;
    OUGHT(!twa::collection_suggested(future, owned, prior, today).has_value());
    OUGHT(!twa::collection_suggested(future, {owned.front()}, prior, today).has_value());

    future.parts[2].released.reset();
    OUGHT(!twa::collection_suggested(future, owned, prior, today).has_value());

    SAME(twa::collection_title("Back to the Future Collection"), std::string{"Back to the Future"});
    SAME(twa::collection_title("Ojciec chrzestny – kolekcja"), std::string{"Ojciec chrzestny"});
    SAME(twa::collection_title("Kolekcja"), std::string{"Kolekcja"});
}

namespace {

// A library of films at /Filmy: Back to the Future and its second part, numbered 105 and 165 at
// TMDB by their descriptions, and Heat (949) of no collection; TMDB puts the two in its collection
// 264 of three parts.
void stock_collection(Desk& desk) {
    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    for (const auto& [name, id] : std::vector<std::pair<std::string, std::string>>{{"Powrót do przyszłości (1985)", "105"}, {"Powrót do przyszłości II (1989)", "165"}, {"Heat (1995)", "949"}}) {
        desk.make_folder("/Filmy/" + name);
        desk.write_file("/Filmy/" + name + "/" + name + ".mkv", "film " + name);
        desk.write_file("/Filmy/" + name + "/movie.nfo", R"(<?xml version="1.0"?><movie><title>)" + name.substr(0, name.size() - 7) + R"(</title><uniqueid type="tmdb">)" + id + "</uniqueid></movie>");
    }

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/movie/105?", 200, R"({"id": 105, "belongs_to_collection": {"id": 264, "name": "Powrót do przyszłości - Kolekcja"}})"},
                        {"/movie/165?", 200, R"({"id": 165, "belongs_to_collection": {"id": 264, "name": "Powrót do przyszłości - Kolekcja"}})"},
                        {"/movie/949?", 200, R"({"id": 949, "belongs_to_collection": null})"},
                        {"/collection/264?", 200,
                         R"({"id": 264, "name": "Powrót do przyszłości - Kolekcja", "parts": [
                             {"id": 105, "title": "Powrót do przyszłości", "release_date": "1985-07-03", "vote_average": 8.3, "vote_count": 20000},
                             {"id": 165, "title": "Powrót do przyszłości II", "release_date": "1989-11-22", "vote_average": 7.8, "vote_count": 13000},
                             {"id": 196, "title": "Powrót do przyszłości III", "release_date": "1990-05-25", "vote_average": 7.5, "vote_count": 11000}]})"}};
}

// How many questions to the web `desk` holds whose address holds `piece`.
std::size_t asked(Desk& desk, std::string_view piece) {
    return static_cast<std::size_t>(std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [piece](const tal::net::Request& one) { return one.url.text().find(piece) != std::string::npos; }));
}

}

// The review of a library of films asks TMDB for the collection of each film and for each
// collection of two of them for its parts: the third part of Back to the Future is missing, a
// line of its own with the parts owned out of three, the pane showing each part. Ctrl+C copies its
// title and year. A review again asks nothing anew.
TRIAL("Reviewing: the parts a collection misses suggested and copied") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_collection(desk);

    Shown shown{desk, scene, Path{"/Filmy"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const std::vector<twa::Suggestion>& all = window->suggestions()->all();
    const auto found = std::find_if(all.begin(), all.end(), [](const twa::Suggestion& one) { return one.key == "collection:264"; });

    OUGHT(found != all.end());
    SAME(asked(desk, "/collection/264"), std::size_t{1});
    SAME(asked(desk, "/movie/949?"), std::size_t{1});
    OUGHT(scene.where("Powrót do przyszłości · " + twa::said::review::parts_missing("1")).has_value());

    if (found == all.end()) return;

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion, "complete"));

    SAME(window->suggestion()->key, std::string{"collection:264"});
    SAME(window->heading(), std::string{"Powrót do przyszłości"});
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with("◌ 1990  Powrót do przyszłości III"); }));
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with("✔ 1985  Powrót do przyszłości "); }));

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), std::string{"Powrót do przyszłości III (1990)\n"});

    scene.press(Key{Code::escape});
    shown.settle();
    window = shown.review();

    OUGHT(window != nullptr);
    SAME(asked(desk, "/collection/264"), std::size_t{1});

    if (window == nullptr) return;

}

// Without a key TMDB is asked nothing, and the head of the review says so.
TRIAL("Reviewing: collections without a key of TMDB") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_collection(desk);
    desk.secrets->held.clear();

    Shown shown{desk, scene, Path{"/Filmy"}};

    OUGHT(shown.review() != nullptr);
    SAME(asked(desk, "/movie/"), std::size_t{0});
    OUGHT(scene.where(twa::said::review::unasked_keyless()).has_value());
}

// W12f. Names in short; the creators a library likes, of two of its films or more above its mean;
// the films of theirs it lacks worth adding, of votes enough and rated no lower than its mean,
// scored by the affinities of their creators and their genres, at most three of one creator.
TRIAL("Suggestions: the creators a library likes and their films worth adding") {
    SAME(twa::name_short("Francis Ford Coppola"), std::string{"F. F. Coppola"});
    SAME(twa::name_short("Żuławski"), std::string{"Żuławski"});
    SAME(twa::name_short("Andrzej Żuławski"), std::string{"A. Żuławski"});

    const twa::RatingPrior prior{7.0, 1'000.0};
    const std::vector<twa::OwnedFilm> owned{{"Ojciec chrzestny (1972)", 9.0, {{338, true, true}, {1, false, true}}},
                                            {"Ojciec chrzestny II (1974)", 8.8, {{338, true, true}}},
                                            {"Jack (1996)", 6.0, {{338, true, false}, {2, true, false}}},
                                            {"Heat (1995)", 8.2, {{520, true, true}}},
                                            {"Cobra (1986)", 5.8, {{2, true, false}}}};
    const std::vector<twa::CreatorShare> liked = twa::creators_liked(owned, prior);

    SAME(liked.size(), std::size_t{1});

    if (liked.empty()) return;

    SAME(liked.front().person, std::uint32_t{338});
    OUGHT(liked.front().directed && liked.front().wrote);
    SAME(liked.front().owned.size(), std::size_t{3});
    OUGHT(std::abs(liked.front().affinity - std::log(4.0) * ((9.0 + 8.8 + 6.0) / 3.0 - 7.0)) < 1e-9);

    const auto film = [](std::uint32_t number, const std::string& title, double rating, std::uint32_t votes, std::uint32_t genres = 0, twa::Form form = twa::Form::film) {
        twa::ImdbTitle made;

        made.id = twa::imdb_id(number);
        made.title = title;
        made.start = 1974;
        made.rating = rating;
        made.votes = votes;
        made.genres = genres;
        made.form = form;

        return twa::AddedFilm{made, {338}};
    };
    std::array<double, 28> affinity{};

    affinity[25] = 0.5;

    const std::vector<twa::AddedFilm> candidates{film(71360, "The Conversation", 7.8, 120'000, 1U << 25), film(78788, "Apocalypse Now", 8.4, 700'000), film(1, "Few", 9.0, 900),
                                                 film(2, "Weak", 6.5, 50'000),          film(3, "Rumble Fish", 7.2, 80'000),     film(4, "Tetro", 7.1, 30'000),
                                                 film(5, "Series", 8.0, 90'000, 0, twa::Form::series)};
    const std::vector<twa::Suggestion> made = twa::additions_suggested(liked, candidates, prior, affinity);

    SAME(made.size(), std::size_t{3});

    if (made.size() != 3 || !made[0].adding) return;

    SAME(made[0].key, std::string{"add:tt0071360"});
    SAME(made[0].name, std::string{"The Conversation (1974)"});
    SAME(made[0].group, Suggested::add);
    SAME(made[1].key, std::string{"add:tt0078788"});
    SAME(made[2].key, std::string{"add:tt0000003"});

    const double weighted = (120'000.0 * 7.8 + 1'000.0 * 7.0) / 121'000.0;

    OUGHT(std::abs(made[0].adding->score - weighted * (1.0 + liked.front().affinity) * 1.2) < 1e-9);
    OUGHT(std::abs(made[0].adding->lift - 0.2) < 1e-9);
}

namespace {

// IMDb's index and the crew of its films at /settings/twa/imdb (the crew without name.basics when
// not `named`, none when not `crewed`), of the films of /Filmy: three of Coppola's, Heat and Cobra
// owned; The Conversation, Jack and Tetro of his not.
void stock_credits(Desk& desk, bool crewed, bool named) {
    const Path imdb{"/settings/twa/imdb"};
    const std::vector<std::string> texts{"tconst\taverageRating\tnumVotes\n"
                                         "tt0068646\t9.2\t2000000\ntt0071562\t9.0\t1400000\ntt0078788\t8.4\t700000\ntt0113277\t8.3\t700000\n"
                                         "tt0090859\t5.8\t50000\ntt0071360\t8.5\t900000\ntt0116669\t5.0\t900000\ntt1002439\t6.9\t300\n",
                                         "tconst\tparentTconst\tseasonNumber\tepisodeNumber\n",
                                         "tconst\ttitleType\tprimaryTitle\toriginalTitle\tisAdult\tstartYear\tendYear\truntimeMinutes\tgenres\n"
                                         "tt0068646\tmovie\tThe Godfather\tThe Godfather\t0\t1972\t\\N\t175\tCrime,Drama\n"
                                         "tt0071562\tmovie\tThe Godfather Part II\tThe Godfather Part II\t0\t1974\t\\N\t202\tCrime,Drama\n"
                                         "tt0078788\tmovie\tApocalypse Now\tApocalypse Now\t0\t1979\t\\N\t147\tDrama,War\n"
                                         "tt0113277\tmovie\tHeat\tHeat\t0\t1995\t\\N\t170\tCrime,Drama\n"
                                         "tt0090859\tmovie\tCobra\tCobra\t0\t1986\t\\N\t87\tAction\n"
                                         "tt0071360\tmovie\tThe Conversation\tThe Conversation\t0\t1974\t\\N\t113\tDrama,Mystery\n"
                                         "tt0116669\tmovie\tJack\tJack\t0\t1996\t\\N\t113\tComedy\n"
                                         "tt1002439\tmovie\tTetro\tTetro\t0\t2009\t\\N\t127\tDrama\n",
                                         "titleId\tordering\ttitle\tregion\tlanguage\ttypes\tattributes\tisOriginalTitle\n"};

    tal::wait(desk.loop, desk.memory->make(imdb));

    for (std::size_t at = 0; at < twa::imdb_files.size(); ++at) tal::wait(desk.loop, desk.memory->write(imdb / std::string{twa::imdb_files[at]}, tal::archive::gzipped(tal::bytes(texts[at]))));

    tal::wait(desk.loop, twa::build_imdb(tal::Port<tal::fs::Files>{desk.memory}, imdb, "2026-12-09", nullptr, nullptr));

    if (crewed) {
        const std::string crew = "tconst\tdirectors\twriters\n"
                                 "tt0068646\tnm0000338\tnm0000338\ntt0071562\tnm0000338\tnm0000338\ntt0078788\tnm0000338\tnm0000338\n"
                                 "tt0113277\tnm0000520\tnm0000520\ntt0090859\tnm0001074\t\\N\n"
                                 "tt0071360\tnm0000338\tnm0000338\ntt0116669\tnm0000338\t\\N\ntt1002439\tnm0000338\tnm0000338\n";

        tal::wait(desk.loop, desk.memory->write(imdb / std::string{twa::imdb_crew_file}, tal::archive::gzipped(tal::bytes(crew))));

        if (named)
            tal::wait(desk.loop, desk.memory->write(imdb / std::string{twa::imdb_names_file},
                                                    tal::archive::gzipped(tal::bytes("nconst\tprimaryName\tbirthYear\tdeathYear\tprimaryProfession\tknownForTitles\n"
                                                                                     "nm0000338\tFrancis Ford Coppola\t1939\t\\N\tdirector\ttt0068646\n"))));

        tal::wait(desk.loop, twa::build_imdb_crew(tal::Port<tal::fs::Files>{desk.memory}, imdb, "2026-12-09", named, nullptr, nullptr));
    }

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    for (const auto& [name, id] : std::vector<std::pair<std::string, std::string>>{
             {"Ojciec chrzestny (1972)", "tt0068646"}, {"Ojciec chrzestny II (1974)", "tt0071562"}, {"Czas apokalipsy (1979)", "tt0078788"}, {"Heat (1995)", "tt0113277"}, {"Cobra (1986)", "tt0090859"}}) {
        desk.make_folder("/Filmy/" + name);
        desk.write_file("/Filmy/" + name + "/" + name + ".mkv", "film " + name);
        desk.write_file("/Filmy/" + name + "/movie.nfo", R"(<?xml version="1.0"?><movie><title>)" + name.substr(0, name.size() - 7) + R"(</title><uniqueid type="imdb">)" + id + "</uniqueid></movie>");
    }
}

}

// The review of a library of films with the crew of IMDb's films suggests The Conversation, by
// Coppola whose three films it owns, with his name in short; Jack, rated below the library, and
// Tetro, of few votes, are not. The pane shows Coppola with his films; Ctrl+C copies its title.
TRIAL("Reviewing: films worth adding by the creators the library likes") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_credits(desk, true, true);

    Shown shown{desk, scene, Path{"/Filmy"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    std::vector<std::string> added;

    for (const twa::Suggestion& one : window->suggestions()->all())
        if (one.group == Suggested::add) added.push_back(one.key);

    SAME(added, std::vector<std::string>{"add:tt0071360"});
    OUGHT(scene.where("The Conversation (1974) · F. F. Coppola").has_value());
    OUGHT(scene.where(tal::text::number(8.5, 1)).has_value());

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion, "add"));

    SAME(window->heading(), std::string{"The Conversation (1974)"});
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with("Francis Ford Coppola"); }));

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), std::string{"The Conversation (1974)\n"});
}

// Without the crew of IMDb's films, the review asks for it in a line of its own; Enter on it opens
// the window of IMDb's files to add the crew, ticked, which says nothing to fetch while the server
// does not answer. Answering, it says the size of title.crew, with name.basics once ticked; the
// download fetches the two alone and makes the crew, with names, and the review held, its window
// shown again, suggests The Conversation without reading the library anew.
TRIAL("Reviewing: the crew of IMDb's films asked for") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_credits(desk, false, false);

    Shown shown{desk, scene, Path{"/Filmy"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(scene.where(twa::said::review::crew_wanted()).has_value());

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion, "add"));
    scene.press(Key{Code::enter});
    shown.settle();

    auto* form = dynamic_cast<twa::ImdbForm*>(shown.layers->top());

    OUGHT(form != nullptr && *form->crew().ticked && !*form->names().ticked);
    OUGHT(form != nullptr && form->said() == twa::said::sources::imdb_unreached() && !form->ready());

    scene.press(Key{Code::escape});
    shown.settle();

    const tal::Bytes crew = tal::archive::gzipped(tal::bytes("tconst\tdirectors\twriters\n"
                                                             "tt0068646\tnm0000338\tnm0000338\ntt0071562\tnm0000338\tnm0000338\ntt0078788\tnm0000338\tnm0000338\n"
                                                             "tt0071360\tnm0000338\tnm0000338\n"));
    const tal::Bytes names = tal::archive::gzipped(tal::bytes("nconst\tprimaryName\tbirthYear\tdeathYear\tprimaryProfession\tknownForTitles\n"
                                                              "nm0000338\tFrancis Ford Coppola\t1939\t\\N\tdirector\ttt0068646\n"));

    for (const auto& [name, packed] : std::vector<std::pair<std::string_view, tal::Bytes>>{{twa::imdb_crew_file, crew}, {twa::imdb_names_file, names}})
        desk.web->script.push_back(twa::trial::ScriptedWeb::Line{std::string{name}, 200, tal::text::of(packed), {tal::net::Header{"Content-Length", std::to_string(packed.size())}}});

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion, "add"));
    scene.press(Key{Code::enter});
    shown.settle();
    form = dynamic_cast<twa::ImdbForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(form->said(), twa::said::sources::imdb_size(tal::text::size(crew.size())));

    form->names().ticked = true;
    form->names().action().run();
    shown.settle();

    OUGHT(*form->names().ticked);
    SAME(form->said(), twa::said::sources::imdb_size(tal::text::size(crew.size() + names.size())));

    scene.press(Key{Code::enter});
    shown.settle();
    UNTIL(desk.loop, !shown.screen->operations().all().empty() && shown.screen->operations().all().back()->finished());
    shown.settle();

    const std::shared_ptr<twa::ImdbCrew> made = tal::wait(desk.loop, twa::ImdbCrew::opened(tal::Port<tal::fs::Files>{desk.memory}, Path{"/settings/twa/imdb"} / std::string{twa::imdb_crew_name}));

    OUGHT(made->named());
    SAME(made->works(338).size(), std::size_t{4});

    scene.press(Key{Code::escape});
    shown.settle();
    window = shown.review();

    OUGHT(window != nullptr);
    OUGHT(scene.where("The Conversation (1974) · F. F. Coppola").has_value());
}

// W12f. Of an artist of three albums owned or more, the studio albums out and not owned scored by
// their rating (weighed to the artist's mean, the mean of those rated), their releases and the
// albums owned, the three best suggested with the whole discography; an album owned by its group
// or by a title alike; one not out yet, or an artist of two albums, suggests nothing.
TRIAL("Suggestions: the albums an artist's discography adds") {
    const auto album = [](const std::string& id, const std::string& title, int year, double rating, std::uint32_t votes, std::uint32_t releases) {
        return twa::StudioAlbum{id, title, year, rating, votes, releases};
    };
    const std::vector<twa::StudioAlbum> all{album("g-pablo", "Pablo Honey", 1993, 3.6, 10, 14),       album("g-bends", "The Bends", 1995, 4.3, 12, 19),
                                            album("g-ok", "OK Computer", 1997, 4.7, 40, 29),           album("g-kida", "Kid A", 2000, 4.6, 38, 21),
                                            album("g-amn", "Amnesiac", 2001, 4.1, 9, 13),              album("g-hail", "Hail to the Thief", 2003, 4.0, 8, 12),
                                            album("g-rain", "In Rainbows", 2007, 4.5, 20, 18),         album("g-moon", "A Moon Shaped Pool", 2016, 0.0, 0, 11),
                                            album("g-next", "Next", 2030, 0.0, 0, 1)};
    const std::vector<twa::OwnedAlbum> owned{{"g-pablo", "Pablo Honey"}, {"g-bends", "The Bends"}, {"g-ok", "OK Computer"}, {"", "the king of limbs"}};
    const std::vector<twa::Suggestion> made = twa::discography_suggested("Radiohead", all, owned, 2026);

    SAME(made.size(), std::size_t{3});

    if (made.size() != 3 || !made[0].discography) return;

    SAME(made[0].key, std::string{"discography:g-kida"});
    SAME(made[0].name, std::string{"Radiohead · Kid A (2000)"});
    SAME(made[0].group, Suggested::add);
    SAME(made[1].key, std::string{"discography:g-rain"});
    SAME(made[0].discography->chosen, std::string{"g-kida"});
    SAME(made[0].discography->owned, std::size_t{4});
    SAME(made[0].discography->albums.size(), std::size_t{9});

    const twa::Discography& listed = *made[0].discography;
    const double mean = (3.6 + 4.3 + 4.7 + 4.6 + 4.1 + 4.0 + 4.5) / 7.0;
    const auto of = [&listed](const std::string& id) { return *std::find_if(listed.albums.begin(), listed.albums.end(), [&id](const twa::AlbumOwned& one) { return one.album.id == id; }); };

    OUGHT(of("g-ok").owned && !of("g-kida").owned);
    OUGHT(of("g-kida").suggested && !of("g-next").suggested && !of("g-ok").suggested);
    OUGHT(std::abs(of("g-moon").weighted - mean) < 1e-9);
    OUGHT(std::abs(of("g-kida").score - (38.0 / 43.0 * 4.6 + 5.0 / 43.0 * mean) * std::log(22.0) * (1.0 + std::log(4.0))) < 1e-9);
    OUGHT(twa::discography_suggested("Radiohead", all, {owned[0], owned[1]}, 2026).empty());

    const std::vector<twa::Suggestion> titled = twa::discography_suggested("Radiohead", all, {{"", "kid a"}, {"", "Pablo Honey"}, {"", "THE BENDS"}}, 2026);

    OUGHT(std::none_of(titled.begin(), titled.end(), [](const twa::Suggestion& one) { return one.key == "discography:g-kida"; }));
}

namespace {

// A release `id` of the album `title` (group `group`) by Radiohead (a-r), of the year `year`, its one
// track `track` of 200 s.
std::string brainz_album(const std::string& id, const std::string& group, const std::string& title, int year, const std::string& track) {
    return R"({"id": ")" + id + R"(", "title": ")" + title + R"(", "date": ")" + std::to_string(year) + R"(", "country": "GB", "status": "Official",
               "artist-credit": [{"name": "Radiohead", "artist": {"id": "a-r"}}], "release-group": {"id": ")" + group + R"(", "title": ")" + title + R"(", "first-release-date": ")" +
           std::to_string(year) + R"("}, "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "number": "1", "title": ")" + track +
           R"(", "length": 200000, "recording": {"id": "rec-)" + id + R"("}}]}]})";
}

// A library of music at /Muzyka with three albums of Radiohead of one track each, their tracks
// naming their releases; MusicBrainz knows their groups and Radiohead's studio albums: those three,
// Kid A and In Rainbows, and a live album.
void stock_discography(Desk& desk) {
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    const std::vector<std::tuple<std::string, std::string, std::string, int, std::string>> owned{
        {"r-pablo", "g-pablo", "Pablo Honey", 1993, "Creep"}, {"r-bends", "g-bends", "The Bends", 1995, "Fake Plastic Trees"}, {"r-ok", "g-ok", "OK Computer", 1997, "Airbag"}};

    for (const auto& [release, group, title, year, track] : owned) {
        const std::string at = "/Muzyka/Radiohead/" + title + " (" + std::to_string(year) + ")";

        desk.make_folder(at);
        desk.write_file(at + "/01 - " + track + ".mp3",
                  twa::trial::mp3({{"TPE2", "Radiohead"}, {"TALB", title}, {"TIT2", track}, {"TRCK", "1"}, {"TDRC", std::to_string(year)}, {"TXXX", "MusicBrainz Album Id" + std::string(1, '\0') + release}},
                                  200000ms));
        desk.web->script.push_back({"/ws/2/release/" + release + "?", 200, brainz_album(release, group, title, year, track)});
        desk.web->script.push_back({"release-group=" + group, 200, R"({"release-count": 1, "releases": [)" + brainz_album(release, group, title, year, track) + "]}"});
    }

    desk.web->script.push_back({"release-group?fmt=json&limit=100&type=album&inc=ratings&artist=a-r", 200,
                                R"({"release-groups": [
                                    {"id": "g-pablo", "title": "Pablo Honey", "primary-type": "Album", "secondary-types": [], "first-release-date": "1993-02-22", "rating": {"value": 3.6, "votes-count": 10}},
                                    {"id": "g-bends", "title": "The Bends", "primary-type": "Album", "secondary-types": [], "first-release-date": "1995-03-13", "rating": {"value": 4.3, "votes-count": 12}},
                                    {"id": "g-ok", "title": "OK Computer", "primary-type": "Album", "secondary-types": [], "first-release-date": "1997-05-21", "rating": {"value": 4.7, "votes-count": 40}},
                                    {"id": "g-kida", "title": "Kid A", "primary-type": "Album", "secondary-types": [], "first-release-date": "2000-10-02", "rating": {"value": 4.6, "votes-count": 38}},
                                    {"id": "g-rain", "title": "In Rainbows", "primary-type": "Album", "secondary-types": [], "first-release-date": "2007-10-10", "rating": {"value": 4.5, "votes-count": 20}},
                                    {"id": "g-live", "title": "I Might Be Wrong", "primary-type": "Album", "secondary-types": ["Live"], "first-release-date": "2001-11-12", "rating": {"value": 4.0, "votes-count": 5}}]})"});
    desk.web->script.push_back({"release-group/?fmt=json&limit=100&query=", 200,
                                R"({"release-groups": [{"id": "g-pablo", "count": 14}, {"id": "g-bends", "count": 19}, {"id": "g-ok", "count": 29}, {"id": "g-kida", "count": 21},
                                                       {"id": "g-rain", "count": 18}, {"id": "g-live", "count": 4}]})"});
}

}

// The review of a library of music holding three albums of Radiohead suggests the two studio albums
// it lacks, Kid A first, each a line with its rating; the live album is not one. The pane lists the
// discography, the albums owned and missing; Ctrl+C copies the album.
TRIAL("Reviewing: the albums missing of an artist's discography suggested") {
    Desk desk;
    Scene scene{{.screen = {160, 46}}};

    stock_discography(desk);

    Shown shown{desk, scene, Path{"/Muzyka"}};

    scene.press(*Key::from_string("Alt+U"));
    shown.settle();

    twa::IntakeForm* window = dynamic_cast<twa::IntakeForm*>(shown.layers->top());

    shown.window = window;
    OUGHT(window != nullptr && window->suggestions() != nullptr);

    if (window == nullptr || window->suggestions() == nullptr) return;

    // MusicBrainz is asked once a second: eight times here.
    tal::testing::wait_until(__FILE__, __LINE__, "never came: the suggestions counted", desk.loop, [&] { return !window->intake()->recognizing() && !window->suggestions()->counting(); },
                         std::chrono::seconds{30});
    shown.settle();

    std::vector<std::string> added;

    for (const Suggestion& one : window->suggestions()->all())
        if (one.group == Suggested::add) added.push_back(one.key);

    SAME(added, (std::vector<std::string>{"discography:g-kida", "discography:g-rain"}));
    OUGHT(scene.where("Radiohead · Kid A (2000)").has_value());
    OUGHT(scene.where("★" + tal::text::number(4.6, 1)).has_value());

    if (added.empty()) return;

    shown.move_to(*shown.row(twa::IntakeForm::Line::Kind::suggestion, "add"));

    SAME(window->heading(), std::string{"Radiohead · Kid A (2000)"});
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with("✔ 1997  OK Computer"); }));
    OUGHT(std::any_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.starts_with("◌ 2000  Kid A"); }));
    OUGHT(std::none_of(window->detail().begin(), window->detail().end(), [](const std::string& line) { return line.find("I Might Be Wrong") != std::string::npos; }));

    scene.press(*Key::from_string("Ctrl+C"));
    shown.settle();

    SAME(desk.clipboard->held.value_or(""), std::string{"Radiohead · Kid A (2000)\n"});
}
