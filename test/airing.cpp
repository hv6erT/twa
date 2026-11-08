#include "twa/plan.hpp"

#include <algorithm>
#include <regex>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "assent.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// Series from disk: recognizing loose episodes, season packs and files holding several episodes; a
// plan that gathers a series from several places into one item and arranges it in season
// directories; clashes of single episodes; execution with undo; dropping a series in from outside.
// The plan runs on the pool and never returns to the loop, so the trials wait on the promises
// directly (`get`).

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

// The XML codec the planner reads NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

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

// Whether anything exists at the path under the root, a dangling link included.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(root / pathed(relative), why));
}

// A film library at the root, in the Jellyfin layout unless told otherwise.
Library film(const stdfs::path& root, Layout layout = Layout::jellyfin) { return Library{root, layout, Realm::film}; }

// The plan for the library, waited for.
Plan plan(const Library& on) { return planned(on, coded()).get(); }

// The history of the library at the root.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The identity recognized for the path; a recognition is expected, and its absence fails the trial.
Identity guess(const stdfs::path& path, const Library& on) {
    const std::optional<Identity> made = guessed(path, on);

    OUGHT(made.has_value());

    return made.value_or(Identity{});
}

// The steps as one line, separated by " | ", for comparison. Absolute origins of brought files are
// written relative to `outside` behind "@/".
std::string told(const std::vector<Step>& steps, const stdfs::path& outside = {}) {
    std::string made;

    const auto side = [&outside](const stdfs::path& one) {
        return outside.empty() || !one.is_absolute() ? slashed(one) : "@/" + slashed(one.lexically_relative(outside));
    };

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trashed " + slashed(trashed->from);
        else if (const auto* brought = std::get_if<Brought>(&one)) made += side(brought->origin) + " => " + slashed(brought->at);
        else if (const auto* wrote = std::get_if<Wrote>(&one)) made += (wrote->fresh ? "nfo " : "nfo+ ") + slashed(wrote->at);
        else made += "?";
    }

    return made;
}

// The placement whose source is the relative path, or null.
const Placement* at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return &one;

    return nullptr;
}

// The sources of all placements as one line, separated by " | ".
std::string froms(const Plan& from) {
    std::string made;

    for (const Placement& one : from.placements) made += (made.empty() ? "" : " | ") + slashed(one.from);

    return made;
}

// A survey of the tree without .twa: the path, whether it is a directory, and a file's contents.
using Survey = std::map<std::string, std::tuple<bool, std::string>>;

// Surveys the tree under the root, skipping the .twa directory.
Survey scanned(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (auto at = stdfs::recursive_directory_iterator{root, why}; at != stdfs::recursive_directory_iterator{};
         at.increment(why)) {
        const stdfs::path relative = at->path().lexically_relative(root);

        if (*relative.begin() == ".twa") {
            at.disable_recursion_pending();

            continue;
        }

        const bool folder = at->is_directory(why);

        made[slashed(relative)] = {folder, folder ? std::string{} : inside(at->path())};
    }

    return made;
}

// The plan as the window returns it: the ticked items as certain.
Plan ticked(Plan plan) {
    for (Placement& one : plan.placements)
        if (one.standing != Standing::clashing && one.standing != Standing::tidy) one.standing = Standing::certain;

    plan.clashes.clear();

    return plan;
}

// A library in the trial directory, with its .twa, and next to it a directory of "downloads".
struct Ground {
    stdfs::path root;
    stdfs::path down;
    Library on;

    // Creates both directories and founds the library.
    explicit Ground(std::string_view name)
        : root(nooked(std::string{name} + "-lib")), down(nooked(std::string{name} + "-dl")),
          on{root, Layout::jellyfin, Realm::film, true} {
        founded(on, twa::codecs::json()).get();
    }

    // The library writing no NFO, so an approval brings the files alone.
    [[nodiscard]] Library quiet() const {
        Library made = on;

        made.described = false;

        return made;
    }
};

// A fake film source that finds nothing and counts the questions.
class Counted : public Source {
public:
    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "atrapa"; }

    // The fake poses as TMDB.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // The fake knows films only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Counts the question and answers with no candidates.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        calls.fetch_add(1);

        return talcite::ready(std::vector<Candidate>{});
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
};

// A fake series source: candidates for every series, details with a range of years and the original
// language, season episodes with a title in the language and an original one. It counts the
// questions; `failing` makes the details refuse.
class Showing : public Source {
public:
    explicit Showing(std::vector<Candidate> found, std::string id = "tvmaze") : found_(std::move(found)), id_(std::move(id)) {}

    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "TVmaze"; }

    // The id given at construction.
    [[nodiscard]] std::string_view id() const override { return id_; }

    // The fake knows series only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::series; }

    // Counts the question and answers with the candidates given at construction.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        sought.fetch_add(1);

        return talcite::ready(std::vector<Candidate>(found_));
    }

    // Counts the request and answers with the candidate's card, its years 2008-2013 (open-ended
    // while `ongoing`) and English as the original language; refuses while `failing`.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate one, Tongue) {
        detailed.fetch_add(1);

        const bool refusing = failing;
        const bool running = ongoing;

        return talcite::run(talcite::io(), [one, refusing, running]() -> Card {
            if (refusing) {
                throw SourceTrouble{SourceTrouble::Why::broken, "The fake is silent."};
            }

            Card made = one.card;

            made.identity.years = Years{2008, running ? std::nullopt : std::optional<int>{2013}};
            made.description.set(Trait::language, std::string{"en"});

            return made;
        });
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // Counts the request, halts `stopping` if set, and answers with three episodes of the season;
    // the original titles come only when the show's card knows its language.
    [[nodiscard]] talcite::Promise<Episodes> episodes(Candidate show, int season, Tongue tongue) override {
        aired.fetch_add(1);

        if (stopping) stopping->halted.store(true);

        const bool knew = show.card.description.has(Trait::language);

        return talcite::run(talcite::io(), [season, tongue, knew]() -> Episodes {
            Episodes made;

            // The source knows the third episode of every season, but without a title.
            for (int number = 1; number <= 3; ++number) {
                Card one;

                one.identity.kind = Kind::episode;
                one.identity.number = number;

                if (number == 3) {
                    made.cards.push_back(std::move(one));

                    continue;
                }

                one.identity.title = "Odcinek " + std::to_string(season) + "-" + std::to_string(number) + " (" + tongue.language + ")";

                if (knew) one.description.set(Trait::original, "Episode " + std::to_string(season) + "x" + std::to_string(number));

                made.cards.push_back(std::move(one));
            }

            return made;
        });
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    std::atomic<int> sought{0};
    std::atomic<int> detailed{0};
    std::atomic<int> aired{0};
    bool failing = false;
    bool ongoing = false;
    std::shared_ptr<Tally> stopping;

private:
    std::vector<Candidate> found_;
    std::string id_;
};

// A TVmaze candidate for a series with the given id, title and first year.
Candidate show_candidate(std::string id, std::string title, int year) {
    Candidate made;

    made.source = "tvmaze";
    made.id = std::move(id);
    made.card.identity.kind = Kind::series;
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// A search over the one fake, in Polish with English as the fallback.
Search shown(const std::shared_ptr<Showing>& source) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{source});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

struct Shown : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::ReviewDialog> window;

    // Opens the plan window over a modal layer and renders it once at 120 by 30.
    explicit Shown(Plan plan, std::optional<Search> search = std::nullopt)
        : window(std::make_shared<twa::ui::ReviewDialog>(defaults(), std::move(plan), std::move(search))) {
        children().add(modals);
        (void)render({{0, 0}, {120, 30}});
        modals->open(window);
        (void)render({{0, 0}, {120, 30}});
    }

    // Renders the stage and returns what it shows.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {120, 30}}); }
};

}

// --- Recognition ---------------------------------------------------------------------------------

// A loose episode in the root carries the series from the name before the code (with the year when
// the name has one), and a title taken from a messy name loses the release tail, also with dashes
// for spaces. A tidy name stays
// as it is: "Into the Web" is a title. A code alone, with no name before it, gives no series and
// stays a film; so does S1m0ne.
TRIAL("Series: a loose episode carries the series from the name before the code, and the title loses the release tail") {
    const stdfs::path root = nooked("twa-seriale-luzem");
    const Library on = film(root);

    const Identity pilot = guess(put(root, "Breaking.Bad.S01E01.Pilot.720p.HDTV.x264-GRP.mkv"), on);

    SAME(pilot.kind, Kind::episode);
    SAME(pilot.title, std::string{"Pilot"});
    SAME(pilot.number, std::optional<int>{1});
    OUGHT(!pilot.through.has_value());
    SAME(pilot.parent->kind, Kind::season);
    SAME(pilot.parent->number, std::optional<int>{1});
    SAME(pilot.parent->parent->kind, Kind::series);
    SAME(pilot.parent->parent->title, std::string{"Breaking Bad"});
    OUGHT(!pilot.parent->parent->years.from.has_value());

    const Identity who = guess(put(root, "Doctor.Who.2005.S02E03.720p.WEB-DL.mkv"), on);

    SAME(who.parent->parent->title, std::string{"Doctor Who"});
    SAME(who.parent->parent->years.from, std::optional<int>{2005});
    SAME(who.parent->number, std::optional<int>{2});
    SAME(who.title, std::string{});

    SAME(guess(put(root, "Show S01E08 - Into the Web.mkv"), on).title, std::string{"Into the Web"});
    SAME(guess(put(root, "Show.S01E03.Title.-.720p.mkv"), on).title, std::string{"Title"});

    const Identity dashed = guess(put(root, "Show.S01E05-.mkv"), on);

    SAME(dashed.number, std::optional<int>{5});
    OUGHT(!dashed.through.has_value());
    SAME(guess(put(root, "show.s01e09.the_end.mkv"), on).title, std::string{"the end"});

    const Identity joined = guess(put(root, "Breaking-Bad-S01E02-Cats-in-the-Bag-720p-HDTV-x264-GRP.mkv"), on);

    SAME(joined.kind, Kind::episode);
    SAME(joined.title, std::string{"Cats in the Bag"});
    SAME(joined.number, std::optional<int>{2});
    SAME(joined.parent->parent->title, std::string{"Breaking Bad"});

    const Identity bare = guess(put(root, "S01E01.mkv"), on);

    SAME(bare.kind, Kind::movie);

    const Identity simone = guess(put(root, "S1m0ne (2002).mkv"), on);

    SAME(simone.kind, Kind::movie);
    SAME(simone.title, std::string{"S1m0ne"});

    put(root, "The.S.Word.2010/the.s.word.mkv");
    put(root, "Bugs3 (2005)/bugs3.mkv");

    SAME(guess(root / "The.S.Word.2010", on).kind, Kind::movie);
    SAME(guess(root / "Bugs3 (2005)", on).kind, Kind::movie);
}

// A file with several episodes (S01E01E02, S01E01-E02, S01E01-02) has the last one in `through`; a
// descending range or four digits after the dash are no range. The name from the layout carries the
// range, and the identity makes sure that only an episode has `through`, and only past its first.
TRIAL("Series: a file with several episodes has the last in through, and the name carries the range") {
    const stdfs::path root = nooked("twa-seriale-podwojne");
    const Library on = film(root);

    SAME(guess(put(root, "Show.S01E01E02.mkv"), on).through, std::optional<int>{2});

    const Identity twin = guess(put(root, "Show S01E03-E04 - Twin.mkv"), on);

    SAME(twin.number, std::optional<int>{3});
    SAME(twin.through, std::optional<int>{4});
    SAME(twin.title, std::string{"Twin"});

    SAME(guess(put(root, "Show.S01E05-06.720p.mkv"), on).through, std::optional<int>{6});
    SAME(guess(put(root, "Show.1x07-08.mkv"), on).through, std::optional<int>{8});
    const Identity backwards = guess(put(root, "Show.S01E09-05.mkv"), on);

    SAME(backwards.kind, Kind::episode);
    OUGHT(!backwards.through.has_value());
    OUGHT(!guess(put(root, "Show.S01E10-2010.mkv"), on).through.has_value());
    OUGHT(!guess(put(root, "Show.S01E11E11.mkv"), on).through.has_value());

    SAME(named(twin, on, ".mkv"), std::string{"Show S01E03-E04 - Twin.mkv"});
    SAME(slashed(placed(twin, on)), std::string{"Show/Season 01"});

    Identity film_ = twin;

    film_.kind = Kind::movie;
    film_.number.reset();
    film_.parent.reset();

    OUGHT(!valid(film_));

    Identity same_ = twin;

    same_.through = 3;

    OUGHT(!valid(same_));
    OUGHT(valid(twin));

    Identity album;

    album.kind = Kind::album;
    album.title = "Album";

    Identity track;

    track.kind = Kind::track;
    track.title = "Song";
    track.number = 1;
    track.parent = std::make_shared<const Identity>(album);

    OUGHT(valid(track));

    track.through = 2;

    OUGHT(!valid(track));

    Identity single = twin;

    single.through.reset();

    OUGHT(!(single == twin));
    SAME(named(single, on, ".mkv"), std::string{"Show S01E03 - Twin.mkv"});
}

// A season pack (The.Office.US.S02.1080p.WEB) is a season under the series from its name, and the
// episodes in it are episodes of that season. A range of seasons (S01-S03) is no pack but a series.
// Inside a series directory, S02 is a season too, and so is a pack put in as it came; a film
// directory stays a film.
TRIAL("Series: a season pack is a season under the series from its name, and S02 inside a series is a season") {
    const stdfs::path root = nooked("twa-seriale-paczki");
    const Library on = film(root);

    const stdfs::path pack = root / "The.Office.US.S02.1080p.WEB";

    put(pack, "The.Office.US.S02E01.The.Dundies.mkv");

    const Identity season = guess(pack, on);

    SAME(season.kind, Kind::season);
    SAME(season.number, std::optional<int>{2});
    SAME(season.parent->title, std::string{"The Office US"});

    const Identity first = guess(pack / "The.Office.US.S02E01.The.Dundies.mkv", on);

    SAME(first.kind, Kind::episode);
    SAME(first.title, std::string{"The Dundies"});
    SAME(first.parent->number, std::optional<int>{2});

    put(root, "Show.S01-S03/Show.S01E01.mkv");

    SAME(guess(root / "Show.S01-S03", on).kind, Kind::series);

    put(root, "Show (2005)/S02/Show.S02E01.mkv");
    put(root, "Show (2005)/Show.S03.720p/Show.S03E01.mkv");
    put(root, "Show (2005)/Season 1/Show.S01E01.mkv");

    SAME(guess(root / "Show (2005)", on).kind, Kind::series);
    SAME(guess(root / "Show (2005)" / "S02", on).number, std::optional<int>{2});
    SAME(guess(root / "Show (2005)" / "Show.S03.720p", on).number, std::optional<int>{3});

    put(root, "Alien (1979)/alien.mkv");

    SAME(guess(root / "Alien (1979)", on).kind, Kind::movie);

    // "Season 2" spelled out; a range only when a second season follows the dash; a release of one
    // episode in a directory. A directory with subtitles only is neither a pack nor a release. A
    // series is also recognized by an S01 directory inside.
    put(root, "Show Season 2/Show S02E01.mkv");
    put(root, "Show.S04-1080p/Show.S04E01.mkv");
    put(root, "Show.S05E03.720p/Show.S05E03.720p.mkv");
    put(root, "Show.S02.Subs/Show.S02E01.srt");
    put(root, "Show.S02E07.Subs/Show.S02E07.srt");
    put(root, "Other (2001)/S01/Other.S01E01.mkv");

    SAME(guess(root / "Show Season 2", on).number, std::optional<int>{2});
    SAME(guess(root / "Show.S04-1080p", on).number, std::optional<int>{4});

    const Identity single = guess(root / "Show.S05E03.720p", on);

    SAME(single.kind, Kind::season);
    SAME(single.number, std::optional<int>{5});
    SAME(single.parent->title, std::string{"Show"});

    OUGHT(!guessed(root / "Show.S02.Subs", on).has_value());
    OUGHT(!guessed(root / "Show.S02E07.Subs", on).has_value());
    SAME(guess(root / "Other (2001)", on).kind, Kind::series);
}

// --- Plan ----------------------------------------------------------------------------------------

// A series from several places is one item. A series directory that already stands under its name
// (also without the dash a layout with a range of years wants) takes in the second season's pack
// whole, a loose episode with subtitles into the existing season, and a special into a new season
// zero directory. An episode already in its place does not move; a hidden file (._ from macOS) and
// episode zero are no episodes. The year from the directory name makes the recognition certain; the
// series still waits for approval.
TRIAL("Series: a series directory, a pack and loose episodes make one item") {
    const stdfs::path root = nooked("twa-seriale-plan");

    put(root, "Breaking Bad (2008)/Season 01/Breaking Bad S01E01 - Pilot.mkv");
    put(root, "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv");
    put(root, "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.en.srt");
    put(root, "Breaking.Bad.S02.1080p/Breaking.Bad.S02E01.Seven.Thirty-Seven.1080p.mkv");
    put(root, "Breaking.Bad.S02.1080p/Breaking.Bad.S02E02.Grilled.1080p.mkv");
    put(root, "Breaking.Bad.S02.1080p/RARBG.txt");
    put(root, "Breaking.Bad.S02.1080p/._Breaking.Bad.S02E03.mkv");
    put(root, "Breaking Bad (2008)/Season 01/Breaking.Bad.S01E00.mkv");
    put(root, "breaking.bad.s00e01.minisode.mkv");
    put(root, "Heat (1995)/Heat (1995).mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Breaking Bad (2008) | Heat (1995)"});

    const Placement* show = at(made, "Breaking Bad (2008)");

    SAME(slashed(show->to), std::string{"Breaking Bad (2008)"});
    SAME(show->standing, Standing::doubtful);
    SAME(show->parts.size(), std::size_t{5});
    SAME(show->recognition->identity.kind, Kind::series);
    SAME(show->recognition->identity.title, std::string{"Breaking Bad"});
    SAME(show->recognition->certainty, Certainty::high);
    OUGHT(show->recognition->evidence == std::vector<Evidence>{Evidence::folder});
    SAME(told(show->steps),
         std::string{"Breaking.Bad.S02.1080p -> Breaking Bad (2008)/Season 02"
                     " | made Breaking Bad (2008)/Season 00"
                     " | breaking.bad.s00e01.minisode.mkv -> Breaking Bad (2008)/Season 00/Breaking Bad S00E01 - minisode.mkv"
                     " | Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv -> Breaking Bad (2008)/Season 01/Breaking Bad S01E02 - Cats in the Bag.mkv"
                     " | Breaking.Bad.S01E02.Cats.in.the.Bag.720p.en.srt -> Breaking Bad (2008)/Season 01/Breaking Bad S01E02 - Cats in the Bag.en.srt"
                     " | Breaking Bad (2008)/Season 02/Breaking.Bad.S02E01.Seven.Thirty-Seven.1080p.mkv -> Breaking Bad (2008)/Season 02/Breaking Bad S02E01 - Seven Thirty-Seven.mkv"
                     " | Breaking Bad (2008)/Season 02/Breaking.Bad.S02E02.Grilled.1080p.mkv -> Breaking Bad (2008)/Season 02/Breaking Bad S02E02 - Grilled.mkv"});
    OUGHT(made.clashes.empty());
}

// A plan lays itself out again after every choice in the window. A series works out its steps from
// the disk once, for the series it follows, and the next layout takes them from memory: the disk
// counts as standing still while the plan is open, as it does for the whole plan.
TRIAL("Series: the steps of a series are worked out once while the plan stands") {
    const stdfs::path root = nooked("twa-seriale-pamiec");

    put(root, "Breaking Bad (2008)/Season 01/Breaking Bad S01E01 - Pilot.mkv");
    put(root, "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv");

    const Plan made = plan(film(root));

    std::size_t index = made.placements.size();

    for (std::size_t one = 0; one < made.placements.size(); ++one)
        if (slashed(made.placements[one].from) == "Breaking Bad (2008)") index = one;

    OUGHT(index < made.placements.size());

    if (index == made.placements.size()) return;

    const Placement& show = made.placements[index];

    OUGHT(show.shelving != nullptr);

    std::error_code why;

    stdfs::remove(root / "Breaking.Bad.S01E02.Cats.in.the.Bag.720p.mkv", why);

    const Plan again = chosen(made, index, std::nullopt).get();

    OUGHT(again.placements[index].shelving == show.shelving);
    SAME(told(again.placements[index].steps), told(show.steps));
}

// The same series means the same title key (ignoring case and the characters between letters, so
// "The.Office.US" and "The Office (US)" are one) and an agreeing year. Letters outside ASCII are
// part of the key: "Żmija" and "Ćmija" are two series. Two different years are two series.
TRIAL("Series: one series is one title key and an agreeing year") {
    const stdfs::path root = nooked("twa-seriale-klucz");

    put(root, "The.Office.US.S01E01.mkv");
    put(root, "The Office (US) S01E02.mkv");
    put(root, "Żmija.S01E01.mkv");
    put(root, "Ćmija.S01E01.mkv");
    put(root, "Show.2005.S01E01.mkv");
    put(root, "Show.2010.S01E01.mkv");
    put(root, "Show.S01E02.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Show.2005.S01E01.mkv | Show.2010.S01E01.mkv | The Office (US) S01E02.mkv"
                                  " | Ćmija.S01E01.mkv | Żmija.S01E01.mkv"});
    SAME(at(made, "Show.2005.S01E01.mkv")->parts.size(), std::size_t{2});
    SAME(at(made, "Show.2010.S01E01.mkv")->parts.size(), std::size_t{1});

    // The episodes carry the item's series, not the one from their own name.
    const Placement* office = at(made, "The Office (US) S01E02.mkv");

    SAME(office->parts.size(), std::size_t{2});

    for (const Part& one : office->parts) SAME(one.identity.parent->parent->title, std::string{"The Office (US)"});
}

// The series directory sets the title and the years (a range too), even when a loose episode comes
// earlier in name order; the year from an episode stays when the directory has none, and a later
// episode does not shorten the range.
TRIAL("Series: the series directory gives the title and years, without a directory the episode gives the year") {
    const stdfs::path root = nooked("twa-seriale-lata");

    put(root, "DARK.2017.S01E01.mkv");
    put(root, "Dark (2017-2020)/Season 01/Dark S01E02.mkv");
    put(root, "Dark.2017.S01E03.mkv");
    put(root, "LOST.2004.S01E01.mkv");
    put(root, "Lost/Lost.S01E02.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Dark (2017-2020) | Lost"});

    const Placement* dark = at(made, "Dark (2017-2020)");

    SAME(dark->recognition->identity.title, std::string{"Dark"});
    SAME(dark->recognition->identity.years, (Years{2017, 2020}));
    SAME(slashed(dark->to), std::string{"Dark (2017-2020)"});
    SAME(dark->parts.size(), std::size_t{3});

    const Placement* lost = at(made, "Lost");

    SAME(lost->recognition->identity.title, std::string{"Lost"});
    SAME(slashed(lost->to), std::string{"Lost (2004)"});

    // A series under both spellings of its years: the layout's spelling wins (the year alone, since
    // an open range is not written), and the directory with the dash gives up its episodes.
    const stdfs::path twice = nooked("twa-seriale-lata-dwa");

    put(twice, "Twin (1990)/Season 01/Twin S01E01.mkv");
    put(twice, "Twin (1990-)/Season 01/Twin S01E02.mkv");

    const Plan both = plan(film(twice));

    SAME(froms(both), std::string{"Twin (1990)"});
    SAME(told(at(both, "Twin (1990)")->steps),
         std::string{"Twin (1990-)/Season 01/Twin S01E02.mkv -> Twin (1990)/Season 01/Twin S01E02.mkv"
                     " | trashed Twin (1990-)/Season 01 | trashed Twin (1990-)"});

    // A directory with an open range in its name, on its own, keeps its name.
    const stdfs::path old = nooked("twa-seriale-lata-otwarte");

    put(old, "Old (2008-)/Season 01/Old S01E01.mkv");

    const Plan opened = plan(film(old));
    const Placement* kept = at(opened, "Old (2008-)");

    SAME(kept->standing, Standing::doubtful);
    OUGHT(kept->steps.empty());
    SAME(slashed(kept->to), std::string{"Old (2008-)"});
}

// A messy series directory is renamed to the layout's name, and the steps inside already speak of
// the new one: an episode from the series root goes to a new season directory, "Season 2" gets two
// digits. Kodi names season zero "Specials". The tvshow.nfo file travels with the directory.
TRIAL("Series: the series directory is renamed, and the episodes go to season directories") {
    const stdfs::path root = nooked("twa-seriale-nazwa");

    put(root, "The.Wire.2002.720p/tvshow.nfo", "<tvshow><title>The Wire</title></tvshow>");
    put(root, "The.Wire.2002.720p/The.Wire.S01E01.The.Target.mkv");
    put(root, "The.Wire.2002.720p/Season 2/The.Wire.S02E01.mkv");
    put(root, "The.Wire.2002.720p/The.Wire.S00E01.mkv");

    const Plan made = plan(film(root, Layout::kodi));
    const Placement* show = at(made, "The.Wire.2002.720p");

    SAME(slashed(show->to), std::string{"The Wire (2002)"});
    SAME(show->standing, Standing::doubtful);
    SAME(told(show->steps),
         std::string{"The.Wire.2002.720p -> The Wire (2002)"
                     " | The Wire (2002)/Season 2 -> The Wire (2002)/Season 02"
                     " | made The Wire (2002)/Season 01"
                     " | made The Wire (2002)/Specials"
                     " | The Wire (2002)/The.Wire.S00E01.mkv -> The Wire (2002)/Specials/The Wire S00E01.mkv"
                     " | The Wire (2002)/The.Wire.S01E01.The.Target.mkv -> The Wire (2002)/Season 01/The Wire S01E01 - The Target.mkv"
                     " | The Wire (2002)/Season 02/The.Wire.S02E01.mkv -> The Wire (2002)/Season 02/The Wire S02E01.mkv"});
}

// Without a year a series is recognized for sure only when it already has a directory under the
// layout's name, since a person named it; loose episodes without a year and without a directory are
// less sure. The year from a loose episode goes to the series, and a series directory without a year
// is renamed. Sure or not, each waits for approval.
TRIAL("Series: without a year only a series that already has a directory is recognized for sure") {
    const stdfs::path root = nooked("twa-seriale-pewnosc");

    put(root, "Lost/Lost.S01E01.mkv");
    put(root, "Lost/Lost.S01E02.mkv");
    put(root, "Fargo.S01E01.mkv");
    put(root, "Dark/Dark.S01E01.mkv");
    put(root, "Dark.2017.S01E02.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Dark | Fargo.S01E01.mkv | Lost"});

    const Placement* lost = at(made, "Lost");

    SAME(lost->recognition->certainty, Certainty::high);
    SAME(lost->standing, Standing::doubtful);
    SAME(told(lost->steps), std::string{"made Lost/Season 01 | Lost/Lost.S01E01.mkv -> Lost/Season 01/Lost S01E01.mkv"
                                        " | Lost/Lost.S01E02.mkv -> Lost/Season 01/Lost S01E02.mkv"});

    const Placement* fargo = at(made, "Fargo.S01E01.mkv");

    SAME(fargo->standing, Standing::doubtful);
    SAME(fargo->recognition->certainty, Certainty::fair);
    OUGHT(fargo->recognition->evidence == std::vector<Evidence>{Evidence::name});
    SAME(told(fargo->steps), std::string{"made Fargo | made Fargo/Season 01 | Fargo.S01E01.mkv -> Fargo/Season 01/Fargo S01E01.mkv"});

    const Placement* dark = at(made, "Dark");

    SAME(dark->recognition->certainty, Certainty::high);
    SAME(dark->standing, Standing::doubtful);
    SAME(slashed(dark->to), std::string{"Dark (2017)"});
    SAME(told(dark->steps), std::string{"Dark -> Dark (2017)"
                                        " | made Dark (2017)/Season 01"
                                        " | Dark (2017)/Dark.S01E01.mkv -> Dark (2017)/Season 01/Dark S01E01.mkv"
                                        " | Dark.2017.S01E02.mkv -> Dark (2017)/Season 01/Dark S01E02.mkv"});
}

// A clash is a taken file, not a taken directory. The same episode in another release, already in
// place or coming in order after the first, is a contest for the person (`Placement::contests`),
// and the rest of the series goes; a place taken by something else is the episode's clash. A
// series from which nothing goes, because its episodes' places are taken, is a clash. A file or a
// film in place of the series directory blocks the whole series (Kodi writes the year without a
// dash).
TRIAL("Series: a taken episode file is that episode's clash, and the rest of the series goes") {
    const stdfs::path root = nooked("twa-seriale-kolizja");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv", "stary");
    put(root, "Show.2005.S01E01.1080p.mkv", "nowy");
    put(root, "Show.2005.S01E02.1080p.mkv");
    put(root, "Show.2005.S01E03.1080p.mkv");
    put(root, "Show.2005.S01E03.720p.mkv");
    put(root, "Show (2005)/Season 01/Show S01E04.srt", "sierota");
    put(root, "Show.2005.S01E04.mkv");
    put(root, "Show.2005.S01E04.srt");
    put(root, "Show (2005)/Season 02", "plik, nie katalog");
    put(root, "Show.2005.S02E01.mkv");

    const Plan made = plan(film(root));
    const Placement* show = at(made, "Show (2005)");

    // The same episode in two releases: the one in place, or the first in order, keeps it, and the
    // other asks. Subtitles whose place others hold stop the whole episode; a file in place of a
    // season directory stops its episodes.
    SAME(show->standing, Standing::doubtful);
    SAME(told(show->steps), std::string{"Show.2005.S01E02.1080p.mkv -> Show (2005)/Season 01/Show S01E02.mkv"
                                        " | Show.2005.S01E03.1080p.mkv -> Show (2005)/Season 01/Show S01E03.mkv"});
    SAME(show->contests.size(), std::size_t{2});

    if (show->contests.size() == 2) {
        SAME(show->contests.front().incoming, root / pathed("Show.2005.S01E01.1080p.mkv"));
        SAME(slashed(show->contests.front().present), std::string{"Show (2005)/Season 01/Show S01E01.mkv"});
        SAME(show->contests[1].incoming, root / pathed("Show.2005.S01E03.720p.mkv"));
        SAME(slashed(show->contests[1].present), std::string{"Show.2005.S01E03.1080p.mkv"});
        SAME(slashed(show->contests[1].at), std::string{"Show (2005)/Season 01/Show S01E03.mkv"});
    }

    SAME(made.clashes.size(), std::size_t{2});
    OUGHT(made.clashes.front().from == std::vector<stdfs::path>{pathed("Show.2005.S01E04.mkv")});
    OUGHT(made.clashes.back().from == std::vector<stdfs::path>{pathed("Show.2005.S02E01.mkv")});

    const stdfs::path other = nooked("twa-seriale-kolizja-cala");

    put(other, "Show (2005)/Season 01/Show S01E01.srt", "sierota");
    put(other, "Show.2005.S01E01.1080p.mkv");
    put(other, "Show.2005.S01E01.1080p.srt");

    const Plan whole = plan(film(other));

    SAME(at(whole, "Show (2005)")->standing, Standing::clashing);
    OUGHT(at(whole, "Show (2005)")->steps.empty());

    const stdfs::path blocked = nooked("twa-seriale-kolizja-plik");

    put(blocked, "Show (2005)", "plik, nie katalog");
    put(blocked, "Show.2005.S01E01.mkv");

    const Plan file = plan(film(blocked, Layout::kodi));

    SAME(at(file, "Show.2005.S01E01.mkv")->standing, Standing::clashing);
    SAME(slashed(file.clashes.front().at), std::string{"Show (2005)"});

    // A film under the series name blocks it too: seasons are not added to a film directory.
    const stdfs::path movie = nooked("twa-seriale-kolizja-film");

    put(movie, "Fargo (2014)/Fargo (2014).mkv");
    put(movie, "Fargo.2014.S01E01.mkv");

    const Plan filmed = plan(film(movie, Layout::kodi));

    SAME(at(filmed, "Fargo.2014.S01E01.mkv")->standing, Standing::clashing);
    SAME(slashed(filmed.clashes.front().at), std::string{"Fargo (2014)"});
}

// From a pack whose season already exists the episodes go one by one, and a pack emptied completely
// goes to the trash together with an empty subdirectory; a pack with something still inside (a
// file, a subdirectory with something in it, a link) stays. The directory of a one-episode release
// is not a season directory by its name, so it does not go whole, only its episode does. A second
// directory of the same series (without a year) is not a season: its episodes go to the seasons,
// and the emptied directory itself to the trash.
TRIAL("Series: an emptied pack and a second series directory go to the trash, a non-empty pack stays") {
    const stdfs::path root = nooked("twa-seriale-kosz");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv");
    put(root, "Show.S01.720p/Show.S01E02.mkv");
    put(root, "Show.S01.720p/Show.S01E02.srt");
    put(root, "Show.S01.1080p/Show.S01E03.mkv");
    put(root, "Show.S01.1080p/RARBG.txt");
    put(root, "Show/Season 1/Show.S01E04.mkv");
    put(root, "Show.S03E01.720p/Show.S03E01.720p.mkv");
    put(root, "Show.S01.WEB/Show.S01E06.mkv");
    put(root, "Show.S01.WEB/Sample/show.s01e06.sample.mkv");
    put(root, "Show.S01.LNK/Show.S01E07.mkv");

    // A link stays in the directory, so the directory will not be empty, even a link to an empty
    // directory. Where links may not be created (Windows without the privilege), the directory
    // empties like any other.
    stdfs::create_directories(root / ".pusty");

    const bool linked = symlinked(root / "Show.S01.LNK" / "link", root / ".pusty", true);

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Show (2005)"});
    SAME(told(at(made, "Show (2005)")->steps),
         std::string{"made Show (2005)/Season 03"
                     " | Show.S01.720p/Show.S01E02.mkv -> Show (2005)/Season 01/Show S01E02.mkv"
                     " | Show.S01.720p/Show.S01E02.srt -> Show (2005)/Season 01/Show S01E02.srt"
                     " | Show.S01.1080p/Show.S01E03.mkv -> Show (2005)/Season 01/Show S01E03.mkv"
                     " | Show/Season 1/Show.S01E04.mkv -> Show (2005)/Season 01/Show S01E04.mkv"
                     " | Show.S01.WEB/Show.S01E06.mkv -> Show (2005)/Season 01/Show S01E06.mkv"
                     " | Show.S01.LNK/Show.S01E07.mkv -> Show (2005)/Season 01/Show S01E07.mkv"
                     " | Show.S03E01.720p/Show.S03E01.720p.mkv -> Show (2005)/Season 03/Show S03E01.mkv"
                     " | trashed Show/Season 1"
                     " | trashed Show"
                     " | trashed Show.S01.720p" +
                     std::string{linked ? "" : " | trashed Show.S01.LNK"} +
                     " | trashed Show.S03E01.720p"});
}

// A directory under the layout's name (in Kodi without a dash) already exists but is no series,
// because it is empty: the messy series directory is not renamed but adds its seasons to it (a
// season directory whole, an episode from the root one by one) and, once emptied, goes to the
// trash. A loose episode is added the same way; a taken directory is no clash. An empty directory
// under the other spelling of the years (Show (2005) with Jellyfin) is no anchor; only a series
// is an anchor.
TRIAL("Series: an existing directory with the layout's name takes in the series") {
    const stdfs::path root = nooked("twa-seriale-pusty");

    stdfs::create_directories(root / "Show (2005)");
    put(root, "Show.2005.720p/Show.S01E01.mkv");
    put(root, "Show.2005.720p/Season 2/Show.S02E01.mkv");

    const Plan made = plan(film(root, Layout::kodi));

    SAME(froms(made), std::string{"Show (2005) | Show.2005.720p"});

    const Placement* show = at(made, "Show.2005.720p");

    SAME(show->standing, Standing::doubtful);
    SAME(slashed(show->to), std::string{"Show (2005)"});
    SAME(told(show->steps), std::string{"Show.2005.720p/Season 2 -> Show (2005)/Season 02"
                                        " | made Show (2005)/Season 01"
                                        " | Show.2005.720p/Show.S01E01.mkv -> Show (2005)/Season 01/Show S01E01.mkv"
                                        " | Show (2005)/Season 02/Show.S02E01.mkv -> Show (2005)/Season 02/Show S02E01.mkv"
                                        " | trashed Show.2005.720p"});

    const stdfs::path loose = nooked("twa-seriale-pusty-luzem");

    stdfs::create_directories(loose / "Show (2005)");
    put(loose, "Show.2005.S01E01.mkv");

    const Plan alone = plan(film(loose, Layout::kodi));
    const Placement* episode = at(alone, "Show.2005.S01E01.mkv");

    SAME(episode->standing, Standing::doubtful);
    SAME(told(episode->steps), std::string{"made Show (2005)/Season 01 | Show.2005.S01E01.mkv -> Show (2005)/Season 01/Show S01E01.mkv"});
}

// Details of the steps: an episode under a wrong name in its own season directory is only renamed,
// and the directory stays; "Season 1" next to "Season 01" gives up its episodes and goes to the
// trash, also inside a series directory that is renamed, where the trash gets it under the new
// name; a pack with two seasons is no season directory, so its episodes go one by one. "Extras" is
// not a season; a directory with only a tvshow.nfo is a series; a pack without coded episodes is
// no item.
TRIAL("Series: details of the steps") {
    const stdfs::path root = nooked("twa-seriale-szczegoly");

    put(root, "Tale (2010)/Season 01/tale.s01e01.mkv");
    put(root, "Tale (2010)/Season 1/Tale.S01E02.mkv");
    put(root, "Tale (2010)/Extras/Tale.S00E01.mkv");
    put(root, "Myth.2012.720p/S01/Myth.S01E01.mkv");
    put(root, "Myth.2012.720p/Season 1/Myth.S01E02.mkv");
    put(root, "Myth.S03.WEB/Myth.S03E01.mkv");
    put(root, "Myth.S03.WEB/Myth.S04E01.mkv");
    put(root, "Zed.1999.720p/tvshow.nfo");
    put(root, "Zed.1999.720p/poster.jpg");
    put(root, "Quux.S01.Extras/Bonus.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Myth.2012.720p | Tale (2010) | Zed.1999.720p"});

    const Placement* tale = at(made, "Tale (2010)");

    SAME(tale->parts.size(), std::size_t{2});
    SAME(told(tale->steps), std::string{"Tale (2010)/Season 01/tale.s01e01.mkv -> Tale (2010)/Season 01/Tale S01E01.mkv"
                                        " | Tale (2010)/Season 1/Tale.S01E02.mkv -> Tale (2010)/Season 01/Tale S01E02.mkv"
                                        " | trashed Tale (2010)/Season 1"});

    SAME(told(at(made, "Myth.2012.720p")->steps),
         std::string{"Myth.2012.720p -> Myth (2012)"
                     " | Myth (2012)/S01 -> Myth (2012)/Season 01"
                     " | made Myth (2012)/Season 03"
                     " | made Myth (2012)/Season 04"
                     " | Myth (2012)/Season 01/Myth.S01E01.mkv -> Myth (2012)/Season 01/Myth S01E01.mkv"
                     " | Myth (2012)/Season 1/Myth.S01E02.mkv -> Myth (2012)/Season 01/Myth S01E02.mkv"
                     " | Myth.S03.WEB/Myth.S03E01.mkv -> Myth (2012)/Season 03/Myth S03E01.mkv"
                     " | Myth.S03.WEB/Myth.S04E01.mkv -> Myth (2012)/Season 04/Myth S04E01.mkv"
                     " | trashed Myth (2012)/Season 1"
                     " | trashed Myth.S03.WEB"});

    SAME(told(at(made, "Zed.1999.720p")->steps), std::string{"Zed.1999.720p -> Zed (1999)"});
}

// The plan writes nothing, and a series carried out and undone comes back byte for byte: the pack
// from the trash, the series directory under its old name, the episodes under their old names in
// their old directories.
TRIAL("Series: execution and undo come back byte for byte") {
    const stdfs::path root = nooked("twa-seriale-cofniecie");

    put(root, "Show.2005.720p/Show.S01E01.mkv", "jeden");
    put(root, "Show.2005.720p/Season 2/Show.S02E01.mkv", "dwa");
    put(root, "Show.S03.1080p/Show.S03E01.Third.mkv", "trzy");
    put(root, "Show.S03.1080p/Show.S03E01.Third.pl.srt", "napisy");
    put(root, "Show.S01.720p/Show.S01E02.mkv", "cztery");
    put(root, "Show.S04E01E02.mkv", "piec");

    const Survey before = scanned(root);
    const Plan made = plan(film(root));

    OUGHT(scanned(root) == before);

    History history = chronicle(root);

    const Entry entry = carried(history, ticked(made)).get().value();

    OUGHT(entry.missed.empty());
    SAME(entry.starts.size(), std::size_t{1});
    SAME(inside(root / "Show (2005)" / "Season 01" / "Show S01E01.mkv"), std::string{"jeden"});
    SAME(inside(root / "Show (2005)" / "Season 01" / "Show S01E02.mkv"), std::string{"cztery"});
    SAME(inside(root / "Show (2005)" / "Season 02" / "Show S02E01.mkv"), std::string{"dwa"});
    SAME(inside(root / "Show (2005)" / "Season 03" / "Show S03E01 - Third.mkv"), std::string{"trzy"});
    SAME(inside(root / "Show (2005)" / "Season 03" / "Show S03E01 - Third.pl.srt"), std::string{"napisy"});
    SAME(inside(root / "Show (2005)" / "Season 04" / "Show S04E01-E02.mkv"), std::string{"piec"});
    OUGHT(!there(root, "Show.S01.720p"));
    OUGHT(!there(root, "Show.S03.1080p"));

    const Survey after = scanned(root);

    OUGHT(plan(film(root)).placements.front().steps.empty());

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(scanned(root) == before);

    OUGHT(carried(history, reversed(history, undone).get()).get().value().missed.empty());
    OUGHT(scanned(root) == after);
}

// Matching does not ask sources that know no series about a series, and does not save an empty
// answer in the cache, so a series source added later asks afresh.
TRIAL("Series: matching does not ask film sources about a series and does not cache emptiness") {
    const stdfs::path root = nooked("twa-seriale-dopasowanie");

    put(root, "Fargo.S01E01.mkv");
    put(root, "zodiac.mkv");

    const auto source = std::make_shared<Counted>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});

    const auto tally = std::make_shared<Tally>();
    const Plan made = matched(plan(film(root)), search, twa::codecs::json(), tally).get();

    SAME(source->calls.load(), 1);
    SAME(tally->done.load(), std::size_t{2});
    SAME(at(made, "Fargo.S01E01.mkv")->standing, Standing::doubtful);

    const std::string memory = inside(root / ".twa" / "matches.json");

    OUGHT(memory.find("zodiac.mkv") != std::string::npos);
    OUGHT(memory.find("Fargo") == std::string::npos);

    // A film source knows no episodes: it answers with an empty list, not a refusal.
    OUGHT(source->episodes(Candidate{}, 1, Tongue{}).get().cards.empty());
}

// The plan window says of a series, in the pane, how many episodes it carries and how many stay put
// because their place is taken, before anyone approves it. A series without clashes does not mention
// them, even when a film clashes in the plan, and a series from which nothing goes says the same
// sentence, not "target taken". Two files of one episode are no clash: the row names the episode.
TRIAL("Series: the plan window tells of the series' episodes and clashes") {
    const stdfs::path root = nooked("twa-seriale-okno");

    put(root, "Show (2005)/Season 01/Show S01E01.srt", "sierota");
    put(root, "Show.2005.S01E01.1080p.mkv");
    put(root, "Show.2005.S01E01.1080p.srt");
    put(root, "Show.2005.S01E02.1080p.mkv");

    Shown stage{plan(film(root))};

    const talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "Carry out 0 · 1 waiting >"));
    OUGHT(!listed(seen, "[ ]", native("Show (2005)/")).empty());
    OUGHT(anywhere(seen, "Show (2005) · recognized from the folder name · 2 episodes · stay put, their target is taken: 1"));

    const stdfs::path other = nooked("twa-seriale-okno-czysto");

    put(other, "Show.2005.S01E01.mkv");
    put(other, "Show.2005.S01E02.mkv");
    put(other, "Heat.1995.1080p.mkv");
    put(other, "Heat.1995.720p/Heat.1995.720p.mkv");

    Shown clean{plan(film(other))};

    OUGHT(anywhere(clean.seen(), "target taken"));
    OUGHT(pressed(clean, talcite::ui::Code::end));
    OUGHT(anywhere(clean.seen(), "Show (2005) · recognized from the file name · 2 episodes"));
    OUGHT(!anywhere(clean.seen(), "stay put"));

    const stdfs::path full = nooked("twa-seriale-okno-pelno");

    put(full, "Show (2005)/Season 01/Show S01E01.srt", "sierota");
    put(full, "Show.2005.S01E01.1080p.mkv");
    put(full, "Show.2005.S01E01.1080p.srt");

    Shown blocked{plan(film(full))};

    OUGHT(anywhere(blocked.seen(), "Show (2005) · recognized from the folder name · 1 episode · stay put, their target is taken: 1"));

    // Two files of one episode wait for an answer, named by the episode's code, and the pane says
    // what Enter does.
    const stdfs::path twice = nooked("twa-seriale-okno-dwa");

    put(twice, "Show (2005)/Season 01/Show S01E01.mkv", "ten");
    put(twice, "Show (2005)/Season 01/Show.2005.S01E01.720p.mkv", "drugi");

    Shown doubled{plan(film(twice))};

    OUGHT(anywhere(doubled.seen(), "two files of an episode: S01E01"));
    OUGHT(anywhere(doubled.seen(), "Some episodes have two files in their season: Enter says what to do with them."));
}

// --- Drop in -------------------------------------------------------------------------------------

// A season pack dropped onto a library that already has the series adds its episodes, approved, to
// the series' season directory, though the pack does not know the year and the directory does. The
// pack's litter stays among the downloads.
TRIAL("Series: a dropped pack adds episodes to a series that already exists") {
    const Ground ground{"twa-seriale-wrzut-paczka"};

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv");

    const stdfs::path pack = ground.down / "Show.S01.720p";

    put(pack, "Show.S01E02.720p.mkv");
    put(pack, "Show.S01E02.720p.en.srt");
    put(pack, "RARBG.txt");

    const Plan made = approving(dropped(ground.quiet(), {pack}, ground.root, false, coded()).get());

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    SAME(one.standing, Standing::certain);
    SAME(one.recognition->identity.years.from, std::optional<int>{2005});
    OUGHT(one.recognition->evidence == std::vector<Evidence>{Evidence::folder});
    SAME(told(one.steps, ground.down),
         std::string{"@/Show.S01.720p/Show.S01E02.720p.mkv => Show (2005)/Season 01/Show S01E02.mkv"
                     " | @/Show.S01.720p/Show.S01E02.720p.en.srt => Show (2005)/Season 01/Show S01E02.en.srt"});
}

// Dropping in after a candidate: a tvshow.nfo that comes with the dropped directory is filled in, and
// the episode's NFO file is created new, under the code alone, since the title in the name is not
// the source's.
TRIAL("Series: dropping in after a candidate fills in the brought tvshow.nfo") {
    const Ground ground{"twa-seriale-wrzut-nfo"};

    const stdfs::path home = ground.down / "Firefly (2002-2003)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, "Season 1/Firefly S01E01 - Serenity.mkv", "pierwszy");

    Plan made = dropped(ground.on, {home}, ground.root, true, coded()).get();

    Candidate firefly = show_candidate("1", "Firefly", 2002);

    firefly.card.identity.years.to = 2003;

    made.placements.front().candidates = {Ranked{firefly, 1.0}};

    const std::string steps = told(chosen(std::move(made), 0, 0).get().placements.front().steps, ground.down);

    OUGHT(steps.find("nfo+ Firefly (2002-2003)/tvshow.nfo") != std::string::npos);
    OUGHT(steps.find("nfo Firefly (2002-2003)/Season 01/Firefly S01E01.nfo") != std::string::npos);
}

// A series directory and a loose episode dropped together are one item: approved, the directories
// are created, the episodes go to the seasons, and the series directory brings its own files and
// those of its seasons. Execution with F6 moves them, and undo puts the brought files in the trash.
TRIAL("Series: a dropped series directory with a loose episode is one item") {
    const Ground ground{"twa-seriale-wrzut-katalog"};

    const stdfs::path home = ground.down / "Firefly (2002-2003)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, "Season 1/Firefly S01E01 - Serenity.mkv", "pierwszy");
    put(home, "Season 1/poster.jpg", "plakat");

    const stdfs::path loose = put(ground.down, "Firefly.S01E02.mkv", "drugi");

    const Survey before = scanned(ground.root);
    const Plan made = approving(dropped(ground.quiet(), {home, loose}, ground.root, true, coded()).get());

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    OUGHT(one.from == home);
    SAME(one.standing, Standing::certain);
    SAME(one.parts.size(), std::size_t{2});
    SAME(told(one.steps, ground.down),
         std::string{"made Firefly (2002-2003)"
                     " | made Firefly (2002-2003)/Season 01"
                     " | @/Firefly (2002-2003)/Season 1/Firefly S01E01 - Serenity.mkv => Firefly (2002-2003)/Season 01/Firefly S01E01.mkv"
                     " | @/Firefly.S01E02.mkv => Firefly (2002-2003)/Season 01/Firefly S01E02.mkv"
                     " | @/Firefly (2002-2003)/tvshow.nfo => Firefly (2002-2003)/tvshow.nfo"
                     " | @/Firefly (2002-2003)/Season 1/poster.jpg => Firefly (2002-2003)/Season 01/poster.jpg"});

    History history = chronicle(ground.root);

    const Entry entry = carried(history, made).get().value();

    OUGHT(entry.missed.empty());
    SAME(inside(ground.root / "Firefly (2002-2003)" / "Season 01" / "Firefly S01E02.mkv"), std::string{"drugi"});
    OUGHT(!stdfs::exists(home));
    OUGHT(!stdfs::exists(loose));

    OUGHT(carried(history, reversed(history, entry).get()).get().value().missed.empty());
    OUGHT(scanned(ground.root) == before);
}

// Dropping in a series without a year that the library does not have needs confirming: each thing
// waits at the place the layout gives it, separately, the two never blocking each other's approval,
// and brought in, goes as it is. An episode the season of an approved series already holds in
// another version waits for the person's answer (`contests`), and the rest of the drop is laid out
// meanwhile; one held byte for byte is there already.
TRIAL("Series: an uncertain drop waits at its place or goes as it is, and a held episode waits for an answer") {
    const Ground ground{"twa-seriale-wrzut-niepewne"};

    const stdfs::path first = put(ground.down, "Lost.S01E01.mkv");
    const stdfs::path second = put(ground.down, "Lost.S01E02.mkv");

    const Plan doubtful = dropped(ground.on, {first, second}, ground.root, false, coded()).get();

    SAME(doubtful.placements.size(), std::size_t{2});
    OUGHT(doubtful.clashes.empty());

    for (const Placement& one : doubtful.placements) {
        SAME(one.standing, Standing::doubtful);
        OUGHT(std::holds_alternative<Made>(one.steps.front()));
    }

    // Approving one makes the series folder, and the other, waiting, still finds no clash in it.
    const Plan one_approved = approving(doubtful, {first});

    OUGHT(one_approved.clashes.empty());
    OUGHT(std::none_of(one_approved.placements.begin(), one_approved.placements.end(),
                       [](const Placement& one) { return one.standing == Standing::clashing; }));

    const Plan both_approved = approving(doubtful);

    OUGHT(both_approved.clashes.empty());

    for (const Placement& one : brought_in(doubtful).placements) {
        SAME(one.standing, Standing::doubtful);
        SAME(one.steps.size(), std::size_t{1});
        OUGHT(std::holds_alternative<Brought>(one.steps.front()));
    }

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv", "stary");

    const stdfs::path taken = put(ground.down, "Show.2005.S01E01.mkv", "nowy");
    const stdfs::path free = put(ground.down, "Show.2005.S01E03.mkv");

    const Plan held = approving(dropped(ground.quiet(), {taken, free}, ground.root, false, coded()).get());

    SAME(held.placements.size(), std::size_t{1});
    SAME(held.placements.front().standing, Standing::doubtful);
    SAME(told(held.placements.front().steps, ground.down), std::string{"@/Show.2005.S01E03.mkv => Show (2005)/Season 01/Show S01E03.mkv"});
    OUGHT(held.clashes.empty());
    SAME(held.placements.front().contests.size(), std::size_t{1});

    if (!held.placements.front().contests.empty()) {
        const Contest& contest = held.placements.front().contests.front();

        SAME(contest.incoming, taken);
        SAME(slashed(contest.present), std::string{"Show (2005)/Season 01/Show S01E01.mkv"});
        SAME(contest.disc, std::optional<int>{1});
        SAME(contest.number, std::optional<int>{1});
    }

    // The same bytes: the episode is there already, nothing to ask.
    const stdfs::path copy = put(ground.down, "kopia/Show.2005.S01E01.mkv", "stary");
    const Plan again = approving(dropped(ground.quiet(), {copy}, ground.root, false, coded()).get());

    OUGHT(again.placements.front().contests.empty());
    OUGHT(again.clashes.empty());

    // Of its companions only what is new comes: a subtitle the season holds byte for byte stays.
    put(ground.root, "Show (2005)/Season 01/Show S01E01.en.srt", "napisy");

    const stdfs::path known = put(ground.down, "znowu/Show.2005.S01E01.mkv", "stary");

    put(ground.down, "znowu/Show.2005.S01E01.en.srt", "napisy");
    put(ground.down, "znowu/Show.2005.S01E01.pl.srt", "polskie");

    const Plan companioned = approving(dropped(ground.quiet(), {known}, ground.root, false, coded()).get());

    SAME(told(companioned.placements.front().steps, ground.down),
         std::string{"@/znowu/Show.2005.S01E01.pl.srt => Show (2005)/Season 01/Show S01E01.pl.srt"});
}

// The answers about an episode the season holds in another version. Replace sends the old video and
// its subtitles to the library's trash and gives its NFO the new name; undoing brings it all back.
// Skip brings nothing of the episode. Keep both, which only Plex shows as versions, brings the new
// one beside the old under the proposal; in Jellyfin it brings nothing.
TRIAL("Series: Replace, Skip and Keep both for an episode the season holds") {
    const Ground ground{"twa-seriale-wrzut-wersja"};

    put(ground.root, "Show (2005)/Season 01/Show S01E01 - Pilot.mkv", "stary");
    put(ground.root, "Show (2005)/Season 01/Show S01E01 - Pilot.nfo", "<episodedetails/>");
    put(ground.root, "Show (2005)/Season 01/Show S01E01 - Pilot.pl.srt", "napisy");

    const stdfs::path video = put(ground.down, "Show.2005.S01E01.1080p.mkv", "nowy");

    const Plan plan = approving(dropped(ground.quiet(), {video}, ground.root, false, coded()).get());

    SAME(plan.placements.front().contests.size(), std::size_t{1});
    OUGHT(plan.placements.front().contests.empty() || plan.placements.front().contests.front().suggested.empty());

    Plan replaced = ruled(plan, 0, {Ruling{video, Ruling::Way::replace}}).get();

    SAME(told(replaced.placements.front().steps, ground.down),
         std::string{"trashed Show (2005)/Season 01/Show S01E01 - Pilot.mkv"
                     " | Show (2005)/Season 01/Show S01E01 - Pilot.nfo -> Show (2005)/Season 01/Show S01E01.nfo"
                     " | trashed Show (2005)/Season 01/Show S01E01 - Pilot.pl.srt"
                     " | @/Show.2005.S01E01.1080p.mkv => Show (2005)/Season 01/Show S01E01.mkv"});
    OUGHT(replaced.clashes.empty());

    History history = chronicle(ground.root);

    const Entry entry = carried(history, ticked(replaced), {}, coded()).get().value();

    OUGHT(entry.missed.empty());
    SAME(inside(ground.root / "Show (2005)" / "Season 01" / "Show S01E01.mkv"), std::string{"nowy"});
    SAME(inside(ground.root / "Show (2005)" / "Season 01" / "Show S01E01.nfo"), std::string{"<episodedetails/>"});
    OUGHT(!stdfs::exists(ground.root / "Show (2005)" / "Season 01" / "Show S01E01 - Pilot.mkv"));
    OUGHT(!stdfs::exists(ground.root / "Show (2005)" / "Season 01" / "Show S01E01 - Pilot.pl.srt"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    OUGHT(undone.missed.empty());
    SAME(inside(ground.root / "Show (2005)" / "Season 01" / "Show S01E01 - Pilot.mkv"), std::string{"stary"});
    SAME(inside(ground.root / "Show (2005)" / "Season 01" / "Show S01E01 - Pilot.nfo"), std::string{"<episodedetails/>"});
    SAME(inside(ground.root / "Show (2005)" / "Season 01" / "Show S01E01 - Pilot.pl.srt"), std::string{"napisy"});
    OUGHT(!stdfs::exists(ground.root / "Show (2005)" / "Season 01" / "Show S01E01.mkv"));

    const Plan skipped = ruled(plan, 0, {Ruling{video, Ruling::Way::skip}}).get();

    OUGHT(skipped.placements.front().steps.empty());

    // Not even under a name the person gave.
    const Plan jellyfin = ruled(plan, 0, {Ruling{video, Ruling::Way::both, "Show S01E01 - inny.mkv"}}).get();

    OUGHT(jellyfin.placements.front().steps.empty());

    Library plex = ground.quiet();

    plex.layout = Layout::plex;

    const Plan in_plex = approving(dropped(plex, {video}, ground.root, false, coded()).get());

    OUGHT(!in_plex.placements.front().contests.empty());

    if (!in_plex.placements.front().contests.empty()) {
        const stdfs::path proposed = in_plex.placements.front().contests.front().suggested;

        OUGHT(slashed(proposed.filename()).find(" - 1080p") != std::string::npos);

        const Plan both = ruled(in_plex, 0, {Ruling{video, Ruling::Way::both}}).get();

        SAME(told(both.placements.front().steps, ground.down), "@/Show.2005.S01E01.1080p.mkv => " + slashed(proposed));
    }
}

// Details of dropping in, approved: two releases of the same episode, where the first goes and the second
// finds its place taken; subtitles with a taken place stop the episode; so does a file in place of
// the season directory. A series directory brings its files, but not hidden ones, not those already
// in the library, and not an episode from its own root a second time; of two first-season
// directories, a file of the same name comes once.
TRIAL("Series: details of dropping in") {
    const Ground ground{"twa-seriale-wrzut-szczegoly"};

    put(ground.root, "Show (2005)/Season 01/Show S01E05.srt", "sierota");
    put(ground.root, "Show (2005)/Season 03", "plik, nie katalog");
    put(ground.root, "Show (2005)/tvshow.nfo", "<tvshow/>");

    const stdfs::path first = put(ground.down, "Show.2005.S01E04.1080p.mkv");
    const stdfs::path second = put(ground.down, "Show.2005.S01E04.720p.mkv");
    const stdfs::path subtitled = put(ground.down, "Show.2005.S01E05.mkv");

    put(ground.down, "Show.2005.S01E05.srt");

    const stdfs::path third = put(ground.down, "Show.2005.S03E01.mkv");

    const Plan made = approving(dropped(ground.quiet(), {first, second, subtitled, third}, ground.root, false, coded()).get());

    SAME(made.placements.size(), std::size_t{1});
    SAME(told(made.placements.front().steps, ground.down),
         std::string{"@/Show.2005.S01E04.1080p.mkv => Show (2005)/Season 01/Show S01E04.mkv"});
    SAME(made.clashes.size(), std::size_t{3});
    OUGHT(made.clashes[0].from == std::vector<stdfs::path>{second});
    OUGHT(made.clashes[1].from == std::vector<stdfs::path>{subtitled});
    OUGHT(made.clashes[2].from == std::vector<stdfs::path>{third});

    const stdfs::path home = ground.down / "Show (2005)";

    put(home, "tvshow.nfo", "<tvshow/>");
    put(home, ".DS_Store");
    put(home, "Show.S01E06.mkv");
    put(home, "S01/folder.jpg", "pierwszy");
    put(home, "Season 1/folder.jpg", "drugi");

    const Plan folder = approving(dropped(ground.quiet(), {home}, ground.root, false, coded()).get());

    SAME(told(folder.placements.front().steps, ground.down),
         std::string{"@/Show (2005)/Show.S01E06.mkv => Show (2005)/Season 01/Show S01E06.mkv"
                     " | @/Show (2005)/S01/folder.jpg => Show (2005)/Season 01/folder.jpg"});
}

// An approved drop from which nothing will arrive, because every episode's place is taken, is a
// clash. A series nobody approved shows the clashes of its episodes, as approving it would meet
// them, but waits, doubtful; brought in, it goes as it is and collects none. A series in the
// library is an anchor only when it is a series under the layout's name: a film of the same title is
// not, so its folder is a taken target, and neither is a messy series directory, which lends no
// year. A pack without coded episodes is no series.
TRIAL("Series: a clash of the whole drop, anchors, and a pack without episodes") {
    const Ground ground{"twa-seriale-wrzut-kotwice"};

    // The episode's place is taken by something that is no video of it.
    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv/inne.txt");

    const stdfs::path taken = put(ground.down, "Show.2005.S01E01.mkv");
    const Plan blocked = approving(dropped(ground.quiet(), {taken}, ground.root, false, coded()).get());

    SAME(blocked.placements.front().standing, Standing::clashing);

    const stdfs::path pack = ground.down / "Lost.S01.Mix";

    put(pack, "Lost.S01E01.720p.mkv");
    put(pack, "Lost.S01E01.1080p.mkv");

    const Plan doubtful = dropped(ground.on, {pack}, ground.root, false, coded()).get();

    SAME(doubtful.placements.front().standing, Standing::doubtful);
    SAME(doubtful.clashes.size(), std::size_t{1});

    const Plan brought = brought_in(doubtful);

    SAME(brought.placements.front().standing, Standing::doubtful);
    OUGHT(brought.clashes.empty());

    put(ground.root, "Fargo (2014)/Fargo (2014).mkv");
    put(ground.root, "Breaking.Bad.2008.720p/Breaking.Bad.S01E01.mkv");

    const stdfs::path fargo = put(ground.down, "Fargo.2014.S01E01.mkv");
    const Plan movie = approving(dropped(ground.quiet(), {fargo}, ground.root, false, coded()).get());

    SAME(movie.placements.front().recognition->identity.kind, Kind::series);
    SAME(movie.placements.front().standing, Standing::clashing);

    const stdfs::path bad = put(ground.down, "Breaking.Bad.S03E01.mkv");
    const Plan unkempt = dropped(ground.on, {bad}, ground.root, false, coded()).get();

    SAME(unkempt.placements.front().standing, Standing::doubtful);
    OUGHT(!unkempt.placements.front().recognition->identity.years.from.has_value());

    const stdfs::path extras = ground.down / "Quux.S01.Extras";

    put(extras, "Bonus.mkv");

    const Plan bonus = dropped(ground.on, {extras}, ground.root, false, coded()).get();

    SAME(bonus.placements.front().standing, Standing::unknown);
    OUGHT(!bonus.placements.front().recognition.has_value());
}

// --- Episodes from the source --------------------------------------------------------------------

// A series following a candidate takes from the source the range of years of a finished series and
// the episode titles in the original language; a file with two episodes takes the first one's title,
// an episode without a title at the source keeps the title from disk. The progress counts the
// questions. The episode cache in .twa/episodes.json makes a second match ask the source about
// neither the series nor the seasons (and leaves the cache unwritten); an episode the cache does not
// know, and another language, ask about their season afresh, and an episode the source does not know
// either keeps its name from disk. A candidate of a source absent from the run takes what the cache
// knows and asks nobody.
TRIAL("Series: a candidate from the source gives years and episode titles, and the cache saves questions") {
    const stdfs::path root = nooked("twa-seriale-zrodlo");

    put(root, "Breaking.Bad.S01E01.720p.mkv");
    put(root, "Breaking.Bad.S01E02E03.mkv");
    put(root, "Breaking.Bad.S02E01.mkv");
    put(root, "Breaking.Bad.S02E03.Own.Title.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("169", "Breaking Bad", 2008)});
    const auto counted = std::make_shared<Tally>();

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json(), counted).get();
    const Placement& one = made.placements.front();

    const std::string wanted = "made Breaking Bad (2008-2013)"
                               " | made Breaking Bad (2008-2013)/Season 01"
                               " | made Breaking Bad (2008-2013)/Season 02"
                               " | Breaking.Bad.S01E01.720p.mkv -> Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01 - Episode 1x1.mkv"
                               " | Breaking.Bad.S01E02E03.mkv -> Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03 - Episode 1x2.mkv"
                               " | Breaking.Bad.S02E01.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Episode 2x1.mkv"
                               " | Breaking.Bad.S02E03.Own.Title.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E03 - Own Title.mkv"
                               " | nfo Breaking Bad (2008-2013)/tvshow.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/season.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/season.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01 - Episode 1x1.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03 - Episode 1x2.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Episode 2x1.nfo"
                               " | nfo Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E03 - Own Title.nfo";

    SAME(one.chosen, std::optional<std::size_t>{0});
    SAME(one.standing, Standing::doubtful);
    SAME(slashed(one.to), std::string{"Breaking Bad (2008-2013)"});
    SAME(told(one.steps), wanted);
    SAME(source->sought.load(), 1);
    SAME(source->detailed.load(), 1);
    SAME(source->aired.load(), 2);
    OUGHT(made.hitches.empty());
    SAME(counted->whole.load(), std::size_t{4});
    SAME(counted->done.load(), std::size_t{4});

    const std::string memory = inside(root / ".twa" / "episodes.json");
    const auto written = stdfs::last_write_time(root / ".twa" / "episodes.json");

    OUGHT(memory.find("tvmaze:169") != std::string::npos);
    OUGHT(memory.find("Episode 1x2") != std::string::npos);

    const auto tally = std::make_shared<Tally>();
    const Plan again = matched(plan(film(root)), shown(source), twa::codecs::json(), tally).get();

    SAME(told(again.placements.front().steps), wanted);
    SAME(source->sought.load(), 1);
    SAME(source->detailed.load(), 1);
    SAME(source->aired.load(), 2);
    OUGHT(stdfs::last_write_time(root / ".twa" / "episodes.json") == written);

    put(root, "Breaking.Bad.S02E07.mkv");

    // Offline (as the lens runs), a new episode does not ask about its season; the cache alone
    // answers.
    Search quiet = shown(source);

    quiet.offline = true;

    (void)matched(plan(film(root)), quiet, twa::codecs::json()).get();

    SAME(source->sought.load(), 1);
    SAME(source->aired.load(), 2);

    // A run without the candidate's source, turned off in the settings: its candidates do not come
    // back from the cache, so the series needs confirming, and the question goes to the source that
    // may be asked. Nobody is asked about episodes.
    const auto other = std::make_shared<Showing>(std::vector<Candidate>{}, "other");
    const Plan without = matched(plan(film(root)), shown(other), twa::codecs::json()).get();

    SAME(without.placements.front().standing, Standing::doubtful);
    OUGHT(without.placements.front().candidates.empty());
    SAME(other->sought.load(), 1);
    SAME(other->detailed.load() + other->aired.load(), 0);
    SAME(source->aired.load(), 2);

    const Plan grown = matched(plan(film(root)), shown(source), twa::codecs::json()).get();

    SAME(source->aired.load(), 3);
    OUGHT(told(grown.placements.front().steps).find("Breaking.Bad.S02E07.mkv -> Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E07.mkv") !=
          std::string::npos);

    Search english = shown(source);

    english.tongue = Tongue{"en-US", "en-US"};

    const Plan translated = matched(plan(film(root)), english, twa::codecs::json()).get();

    SAME(source->aired.load(), 5);
    OUGHT(told(translated.placements.front().steps).find("Breaking Bad S01E01 - Episode 1x1.mkv") != std::string::npos);
}

// A source that refuses the series goes into the plan's hitches, and the episodes come anyway;
// without the original language, the title is the one in the chosen language. The years stay from
// the candidate. Without details, the cache asks again.
TRIAL("Series: a refusal of details is a hitch, and the episode titles come anyway") {
    const stdfs::path root = nooked("twa-seriale-zrodlo-odmowa");

    put(root, "Lost.S01E01.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("123", "Lost", 2004)});

    source->failing = true;

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json()).get();

    SAME(made.hitches.size(), std::size_t{1});
    SAME(made.hitches.front().source, std::string{"TVmaze"});
    SAME(told(made.placements.front().steps),
         std::string{"made Lost (2004) | made Lost (2004)/Season 01 | Lost.S01E01.mkv -> Lost (2004)/Season 01/Lost S01E01 - Odcinek 1-1 (pl-PL).mkv"
                     " | nfo Lost (2004)/tvshow.nfo | nfo Lost (2004)/Season 01/season.nfo"
                     " | nfo Lost (2004)/Season 01/Lost S01E01 - Odcinek 1-1 (pl-PL).nfo"});

    (void)matched(plan(film(root)), shown(source), twa::codecs::json()).get();

    SAME(source->detailed.load(), 2);
}

// Picking a candidate in the plan window also takes the years and episode titles from the source,
// before the window shows the plan; the pane counts the series' NFO files instead of listing them.
TRIAL("Series: picking a candidate in the window gives the episode titles") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-seriale-zrodlo-okno");

    put(root, "Fargo.S01E01.mkv");

    const auto source = std::make_shared<Showing>(
        std::vector<Candidate>{show_candidate("1", "Fargo", 2014), show_candidate("2", "Fargo", 2014)});

    const Plan made = matched(plan(film(root)), shown(source), twa::codecs::json()).get();

    OUGHT(!made.placements.front().chosen.has_value());

    Shown stage{made, shown(source)};

    // The window asks the source again in the background; then Enter offers its candidates, and the
    // first is taken.
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "asking the sources") && !anywhere(stage.seen(), "computing"); }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(anywhere(stage.seen(), "Describe it by hand…"));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "· decided") && !anywhere(stage.seen(), "computing"); }));

    SAME(told(stage.window->plan().placements.front().steps),
         std::string{"made Fargo (2008-2013) | made Fargo (2008-2013)/Season 01"
                     " | Fargo.S01E01.mkv -> Fargo (2008-2013)/Season 01/Fargo S01E01 - Episode 1x1.mkv"
                     " | nfo Fargo (2008-2013)/tvshow.nfo | nfo Fargo (2008-2013)/Season 01/season.nfo"
                     " | nfo Fargo (2008-2013)/Season 01/Fargo S01E01 - Episode 1x1.nfo"});

    // Every NFO is new, and a new one goes unsaid.
    OUGHT(!anywhere(stage.seen(), "NFO new:"));
    OUGHT(!anywhere(stage.seen(), "new NFO"));
    OUGHT(!anywhere(stage.seen(), "NFO filled in"));
}

// The cache keeps the years of a running series for a week, then asks the source again; for a
// finished one it does not ask any more. A cache from another version is an empty cache. A halt
// stops the questions about episodes. Two files of the same episode under different titles from
// disk are one episode by their code, before the source and after it gives them one title: the
// second asks.
TRIAL("Series: the cache of a running series' years, a halt, and one episode's two files") {
    const auto aged = [](const stdfs::path& root) {
        const stdfs::path where = root / ".twa" / "episodes.json";
        const std::string was = inside(where);

        std::ofstream{where, std::ios::binary} << std::regex_replace(was, std::regex{R"("asked": [0-9]+)"}, R"("asked": 1)");
    };

    const stdfs::path root = nooked("twa-seriale-zrodlo-tydzien");

    put(root, "Dark.S01E01.mkv");

    const auto running = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    running->ongoing = true;

    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).get();
    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).get();

    SAME(running->detailed.load(), 1);

    aged(root);

    (void)matched(plan(film(root)), shown(running), twa::codecs::json()).get();

    SAME(running->detailed.load(), 2);

    const stdfs::path ended = nooked("twa-seriale-zrodlo-koniec");

    put(ended, "Dark.S01E01.mkv");

    const auto finished = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).get();

    aged(ended);

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).get();

    SAME(finished->detailed.load(), 1);

    // A cache from another version is an empty cache.
    const stdfs::path where = ended / ".twa" / "episodes.json";
    const std::string was = inside(where);

    std::ofstream{where, std::ios::binary} << std::regex_replace(was, std::regex{R"("version": 1)"}, R"("version": 2)");

    (void)matched(plan(film(ended)), shown(finished), twa::codecs::json()).get();

    SAME(finished->detailed.load(), 2);

    // A halt during the questions about episodes: the second season is not asked about.
    const stdfs::path halted = nooked("twa-seriale-zrodlo-przerwane");

    put(halted, "Dark.S01E01.mkv");
    put(halted, "Dark.S02E01.mkv");

    const auto stopped = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});
    const auto tally = std::make_shared<Tally>();

    stopped->stopping = tally;

    (void)matched(plan(film(halted)), shown(stopped), twa::codecs::json(), tally).get();

    SAME(stopped->aired.load(), 1);

    // Two releases of the same episode with different titles from disk: one episode, so a contest,
    // with the source's title and without it.
    const stdfs::path twins = nooked("twa-seriale-zrodlo-kolizja");

    put(twins, "Dark.S01E01.Alpha.mkv");
    put(twins, "Dark.S01E01.Beta.mkv");

    const auto source = std::make_shared<Showing>(std::vector<Candidate>{show_candidate("7", "Dark", 2017)});

    const Plan before = plan(film(twins));

    OUGHT(before.clashes.empty());
    SAME(before.placements.size(), std::size_t{1});

    if (!before.placements.empty()) SAME(before.placements.front().contests.size(), std::size_t{1});

    const Plan clashing = matched(plan(film(twins)), shown(source), twa::codecs::json()).get();

    OUGHT(clashing.clashes.empty());
    SAME(clashing.placements.size(), std::size_t{1});

    if (!clashing.placements.empty()) SAME(clashing.placements.front().contests.size(), std::size_t{1});
}

// A second file of an episode under another name than the one in place is no second copy beside
// it: it asks about the place of the file in place (`Placement::contests`); when neither stands in
// place, the first in order keeps the episode. A file of two episodes overlaps each of them and is
// their clash, while two parts of one episode do not overlap.
TRIAL("Series: a second file of an episode under another name asks about the keeper's place") {
    const stdfs::path root = nooked("twa-seriale-dwa-pliki");

    put(root, "Show (2005)/Season 01/Show S01E01.mkv");
    put(root, "Show (2005)/Season 01/Show S01E03 - Pilot.mkv", "ten");
    put(root, "Show (2005)/Season 01/Show.2005.S01E03.720p.mkv", "drugi");
    put(root, "Show (2005)/Season 01/Show.2005.S01E04.mkv");

    const Plan made = plan(film(root));
    const Placement* show = at(made, "Show (2005)");

    OUGHT(show != nullptr);

    if (show == nullptr) return;

    SAME(told(show->steps), std::string{"Show (2005)/Season 01/Show.2005.S01E04.mkv -> Show (2005)/Season 01/Show S01E04.mkv"});
    OUGHT(made.clashes.empty());
    SAME(show->contests.size(), std::size_t{1});

    if (show->contests.size() == 1) {
        SAME(show->contests.front().incoming, root / pathed("Show (2005)/Season 01/Show.2005.S01E03.720p.mkv"));
        SAME(slashed(show->contests.front().present), std::string{"Show (2005)/Season 01/Show S01E03 - Pilot.mkv"});
        SAME(slashed(show->contests.front().at), std::string{"Show (2005)/Season 01/Show S01E03 - Pilot.mkv"});
        SAME(show->contests.front().disc, std::optional<int>{1});
        SAME(show->contests.front().number, std::optional<int>{3});
    }

    const stdfs::path loose = nooked("twa-seriale-dwa-pliki-luzem");

    put(loose, "Show (2005)/Season 01/Show.2005.S01E02.mkv");
    put(loose, "Show (2005)/Season 01/Show.2005.S01E02-E03.mkv");
    put(loose, "Show (2005)/Season 01/Show.2005.S01E03.Final.mkv");

    const Plan both = plan(film(loose));
    const Placement* other = at(both, "Show (2005)");

    OUGHT(other != nullptr);

    if (other == nullptr) return;

    // By order of number and name the file of two episodes comes first and keeps both.
    SAME(told(other->steps), std::string{"Show (2005)/Season 01/Show.2005.S01E02-E03.mkv -> Show (2005)/Season 01/Show S01E02-E03.mkv"});
    SAME(both.clashes.size(), std::size_t{2});

    // Two parts of one episode are no clash: each is a piece of its own.
    const stdfs::path pieces = nooked("twa-seriale-dwa-pliki-czesci");

    put(pieces, "Show (2005)/Season 01/Show S01E05 - part1.mkv");
    put(pieces, "Show (2005)/Season 01/Show.2005.S01E05b.mkv");

    const Plan parted = plan(film(pieces));
    const Placement* halves = at(parted, "Show (2005)");

    OUGHT(halves != nullptr);
    OUGHT(parted.clashes.empty());

    if (halves != nullptr)
        SAME(told(halves->steps), std::string{"Show (2005)/Season 01/Show.2005.S01E05b.mkv -> Show (2005)/Season 01/Show S01E05 - part2.mkv"});
}

// The answers about a second file of an episode when tidying up. To the trash sends it and its
// subtitles to the library's trash. Replace sends the file in place there instead, all but its
// NFO, and the second one takes its name; undoing brings it all back. Skip leaves both. Keep both,
// which only Plex shows as versions, gives the second one the proposal beside the other; in
// Jellyfin it leaves it as it is.
TRIAL("Series: To the trash, Replace, Skip and Keep both for a second file of an episode") {
    const Ground ground{"twa-seriale-dwa-pliki-odpowiedzi"};

    put(ground.root, "Show (2005)/Season 01/Show S01E03 - Pilot.mkv", "ten");
    put(ground.root, "Show (2005)/Season 01/Show S01E03 - Pilot.nfo", "<episodedetails/>");
    put(ground.root, "Show (2005)/Season 01/Show S01E03 - Pilot.pl.srt", "napisy");

    const stdfs::path other = put(ground.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.mkv", "drugi");

    put(ground.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.en.srt", "subtitles");

    const Plan plan = planned(ground.quiet(), coded()).get();

    OUGHT(plan.placements.size() == 1 && plan.placements.front().contests.size() == 1);

    if (plan.placements.size() != 1 || plan.placements.front().contests.size() != 1) return;

    OUGHT(plan.placements.front().contests.front().suggested.empty());

    const Plan trashed = ruled(plan, 0, {Ruling{other, Ruling::Way::trash}}).get();

    SAME(told(trashed.placements.front().steps), std::string{"trashed Show (2005)/Season 01/Show.2005.S01E03.720p.mkv"
                                                            " | trashed Show (2005)/Season 01/Show.2005.S01E03.720p.en.srt"});

    Plan replaced = ruled(plan, 0, {Ruling{other, Ruling::Way::replace}}).get();

    SAME(told(replaced.placements.front().steps),
         std::string{"trashed Show (2005)/Season 01/Show S01E03 - Pilot.mkv"
                     " | trashed Show (2005)/Season 01/Show S01E03 - Pilot.pl.srt"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.mkv -> Show (2005)/Season 01/Show S01E03 - Pilot.mkv"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.en.srt -> Show (2005)/Season 01/Show S01E03 - Pilot.en.srt"});
    OUGHT(replaced.clashes.empty());

    const stdfs::path season = ground.root / "Show (2005)" / "Season 01";

    History history = chronicle(ground.root);

    const Entry entry = carried(history, ticked(replaced), {}, coded()).get().value();

    OUGHT(entry.missed.empty());
    SAME(inside(season / "Show S01E03 - Pilot.mkv"), std::string{"drugi"});
    SAME(inside(season / "Show S01E03 - Pilot.nfo"), std::string{"<episodedetails/>"});
    SAME(inside(season / "Show S01E03 - Pilot.en.srt"), std::string{"subtitles"});
    OUGHT(!stdfs::exists(season / "Show S01E03 - Pilot.pl.srt"));
    OUGHT(!stdfs::exists(season / "Show.2005.S01E03.720p.mkv"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    OUGHT(undone.missed.empty());
    SAME(inside(season / "Show S01E03 - Pilot.mkv"), std::string{"ten"});
    SAME(inside(season / "Show S01E03 - Pilot.pl.srt"), std::string{"napisy"});
    SAME(inside(season / "Show.2005.S01E03.720p.mkv"), std::string{"drugi"});
    SAME(inside(season / "Show.2005.S01E03.720p.en.srt"), std::string{"subtitles"});

    // A second file that brings its own NFO takes it along, and the keeper's goes to the trash.
    put(ground.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.nfo", "<episodedetails><title>Drugi</title></episodedetails>");

    const Plan noted = ruled(planned(ground.quiet(), coded()).get(), 0, {Ruling{other, Ruling::Way::replace}}).get();

    SAME(told(noted.placements.front().steps),
         std::string{"trashed Show (2005)/Season 01/Show S01E03 - Pilot.mkv"
                     " | trashed Show (2005)/Season 01/Show S01E03 - Pilot.nfo"
                     " | trashed Show (2005)/Season 01/Show S01E03 - Pilot.pl.srt"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.mkv -> Show (2005)/Season 01/Show S01E03 - Pilot.mkv"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.en.srt -> Show (2005)/Season 01/Show S01E03 - Pilot.en.srt"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.nfo -> Show (2005)/Season 01/Show S01E03 - Pilot.nfo"});

    stdfs::remove(season / "Show.2005.S01E03.720p.nfo");

    const Plan skipped = ruled(planned(ground.quiet(), coded()).get(), 0, {Ruling{other, Ruling::Way::skip}}).get();

    OUGHT(skipped.placements.front().steps.empty());

    const Plan jellyfin = ruled(planned(ground.quiet(), coded()).get(), 0, {Ruling{other, Ruling::Way::both}}).get();

    OUGHT(jellyfin.placements.front().steps.empty());

    Library plex = ground.quiet();

    plex.layout = Layout::plex;

    const Plan in_plex = planned(plex, coded()).get();

    OUGHT(in_plex.placements.size() == 1 && in_plex.placements.front().contests.size() == 1);

    if (in_plex.placements.size() != 1 || in_plex.placements.front().contests.size() != 1) return;

    const stdfs::path proposed = in_plex.placements.front().contests.front().suggested;

    SAME(slashed(proposed), std::string{"Show (2005)/Season 01/Show S01E03 - Pilot - 720p.mkv"});

    const Plan both = ruled(in_plex, 0, {Ruling{other, Ruling::Way::both}}).get();

    SAME(told(both.placements.front().steps),
         std::string{"Show (2005)/Season 01/Show.2005.S01E03.720p.mkv -> Show (2005)/Season 01/Show S01E03 - Pilot - 720p.mkv"
                     " | Show (2005)/Season 01/Show.2005.S01E03.720p.en.srt -> Show (2005)/Season 01/Show S01E03 - Pilot - 720p.en.srt"});
}

// A series directory with a Jellyfin or Plex tag ([tvdbid-...], {tvdb-...}) is a layout directory:
// it is not renamed, and a loose episode is added to it instead of creating a second directory
// without the tag next to it.
TRIAL("Series: a series directory with a tag stays and takes in episodes") {
    const stdfs::path root = nooked("twa-seriale-znacznik");

    put(root, "Show (2005) [tvdbid-1]/Season 01/Show S01E01.mkv");
    put(root, "Show.2005.S01E02.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Show (2005) [tvdbid-1]"});

    const Placement* show = at(made, "Show (2005) [tvdbid-1]");

    SAME(slashed(show->to), std::string{"Show (2005) [tvdbid-1]"});
    SAME(told(show->steps), std::string{"Show.2005.S01E02.mkv -> Show (2005) [tvdbid-1]/Season 01/Show S01E02.mkv"});

    // A tag in the middle of the name too: without the tag and the space before it, what is left is
    // the layout's name.
    const stdfs::path middle = nooked("twa-seriale-znacznik-srodek");

    put(middle, "Show {tvdb-1} (2005)/Season 01/Show S01E01.mkv");
    put(middle, "Show.2005.S01E02.mkv");

    const Plan inner = plan(film(middle));

    SAME(froms(inner), std::string{"Show {tvdb-1} (2005)"});
    SAME(slashed(at(inner, "Show {tvdb-1} (2005)")->to), std::string{"Show {tvdb-1} (2005)"});
}

// The title key of a series ignores case outside ASCII too: "ŚWIAT..." and "Świat..." are one
// series.
TRIAL("Series: the title key ignores Unicode case") {
    const stdfs::path root = nooked("twa-seriale-unicode");

    put(root, "Świat.według.Kiepskich.S01E01.mkv");
    put(root, "ŚWIAT.WEDŁUG.KIEPSKICH.S01E02.mkv");

    const Plan made = plan(film(root));

    SAME(made.placements.size(), std::size_t{1});
    SAME(made.placements.front().parts.size(), std::size_t{2});
}

// A series dropped in as people keep it: the folder describes the series in parentheses, the
// seasons carry their year, one episode lies in two files (S02E01a, S02E01b) and the titles carry
// tags in brackets. It is one series with all its seasons; the two files of one episode keep their
// order as its parts. The titles in the names are no titles twa trusts, so without the source the
// episodes come in under their codes. A season folder brings its other files, and a video in a
// folder that is no season stays outside, which the plan tells.
TRIAL("Series: a dropped series with seasons named with a year and an episode in two files") {
    const Ground ground{"twa-seriale-poirot"};

    const stdfs::path home = ground.down / "Poirot (1989-2013, serial)";

    put(home, "Sezon 1 (1989)/S01E01 - Przygoda kucharki [HD].mp4");
    put(home, "Sezon 2 (1990)/S02E01a - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD].mp4");
    put(home, "Sezon 2 (1990)/S02E01b - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 II, HD].mp4");
    put(home, "Sezon 2 (1990)/S02E02 - Dama w woalce [720p].mp4");
    put(home, "Sezon 2 (1990)/Wywiad.mp4");
    put(home, "Dokumenty/Suchet.mp4");

    const Plan made = approving(dropped(ground.quiet(), {home}, ground.root, false, coded()).get());

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    OUGHT(one.recognition && one.recognition->identity.kind == Kind::series);
    SAME(one.recognition->identity.title, std::string{"Poirot"});
    SAME(one.recognition->identity.years.from, std::optional<int>{1989});
    SAME(one.parts.size(), std::size_t{4});
    OUGHT(one.doubts == std::vector<Doubt>{Doubt::strays});

    // Approved, it is certain: on a drop a doubt about the source is told, not weighed.
    OUGHT(one.standing == Standing::certain);
    SAME(told(one.steps, ground.down),
         std::string{"made Poirot (1989) | made Poirot (1989)/Season 01 | made Poirot (1989)/Season 02"
                     " | @/Poirot (1989-2013, serial)/Sezon 1 (1989)/S01E01 - Przygoda kucharki [HD].mp4"
                     " => Poirot (1989)/Season 01/Poirot S01E01.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E01a - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD].mp4"
                     " => Poirot (1989)/Season 02/Poirot S02E01 - part1.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E01b - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 II, HD].mp4"
                     " => Poirot (1989)/Season 02/Poirot S02E01 - part2.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E02 - Dama w woalce [720p].mp4"
                     " => Poirot (1989)/Season 02/Poirot S02E02.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/Wywiad.mp4 => Poirot (1989)/Season 02/Wywiad.mp4"});
}

// The season left behind, dropped in again, goes to the series already on the shelf once the
// source names it, though the dropped folder calls it otherwise.
TRIAL("Series: a season left behind joins the series on the shelf") {
    const Ground ground{"twa-seriale-poirot-reszta"};

    put(ground.root, "Agatha Christie's Poirot (1989-2013)/Season 01/Agatha Christie's Poirot S01E01 - Kucharka.mp4");

    const stdfs::path home = ground.down / "Poirot (1989-2013, serial)";

    put(home, "Sezon 2 (1990)/S02E01a - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD].mp4");
    put(home, "Sezon 2 (1990)/S02E01b - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 II, HD].mp4");
    put(home, "Sezon 2 (1990)/S02E02 - Dama w woalce [720p].mp4");

    Plan made = dropped(ground.quiet(), {home}, ground.root, false, coded()).get();

    SAME(made.placements.size(), std::size_t{1});
    SAME(made.placements.front().parts.size(), std::size_t{3});

    Candidate poirot = show_candidate("790", "Agatha Christie's Poirot", 1989);

    poirot.card.identity.years.to = 2013;

    made.placements.front().candidates = {Ranked{poirot, 1.0}};

    const Placement one = chosen(std::move(made), 0, 0).get().placements.front();

    SAME(slashed(one.to), std::string{"Agatha Christie's Poirot (1989-2013)"});
    OUGHT(one.doubts.empty());
    SAME(told(one.steps, ground.down),
         std::string{"made Agatha Christie's Poirot (1989-2013)/Season 02"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E01a - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD].mp4"
                     " => Agatha Christie's Poirot (1989-2013)/Season 02/Agatha Christie's Poirot S02E01 - part1.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E01b - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 II, HD].mp4"
                     " => Agatha Christie's Poirot (1989-2013)/Season 02/Agatha Christie's Poirot S02E01 - part2.mp4"
                     " | @/Poirot (1989-2013, serial)/Sezon 2 (1990)/S02E02 - Dama w woalce [720p].mp4"
                     " => Agatha Christie's Poirot (1989-2013)/Season 02/Agatha Christie's Poirot S02E02.mp4"});
}
