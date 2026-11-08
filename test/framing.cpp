#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/panels.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "libraries.hpp"
#include "xml.hpp"

#include "approvals.hpp"
#include "drafts.hpp"
#include "serials.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// A drop into a series folder: a video named by an episode code alone (S02E05) is an episode of the
// series the folder is, with the series' approval; a name that says another series, a film and a
// drop outside a series folder go as before. What the series' source does not know (a season it
// lacks, a number past a season's count) goes its own way, with the episode beside it, which the
// person may still keep (`Placement::otherwise`). On screen the pane says why, and Keep the guess
// puts the file into the series.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as UTF-8 with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec over pugixml, for NFO files.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The whole contents of a file; empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// The steps as one line, separated by " | "; the origins of brought files relative to `outside`
// behind "@/".
std::string told(const std::vector<Step>& steps, const stdfs::path& outside) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* brought = std::get_if<Brought>(&one)) made += "@/" + slashed(brought->origin.lexically_relative(outside)) + " => " + slashed(brought->at);
        else if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* wrote = std::get_if<Wrote>(&one)) made += "nfo " + slashed(wrote->at);
        else made += "?";
    }

    return made;
}

// A library in the trials folder, with `.twa`, and beside it a folder of "downloads".
struct Ground {
    stdfs::path root;
    stdfs::path down;
    Library on;

    // Founds a Jellyfin film library named after the trial, next to an empty downloads folder; the
    // library writes no NFO, so a plan brings the files alone.
    explicit Ground(std::string_view name)
        : root(nooked(std::string{name} + "-lib")), down(nooked(std::string{name} + "-dl")),
          on{root, Layout::jellyfin, Realm::film, false} {
        founded(on, twa::codecs::json()).get();
    }
};

// The series 1670 as its source knows it.
Candidate series() {
    Candidate made;

    made.card.identity.kind = Kind::series;
    made.card.identity.title = "1670";
    made.card.identity.years.from = 2023;
    made.source = "tmdb";
    made.id = "236450";

    return made;
}

// A film as its source knows it.
Candidate stalker() {
    Candidate made;

    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Stalker";
    made.card.identity.years.from = 1979;
    made.source = "tmdb";
    made.id = "1398";

    return made;
}

// The series in the library: its first two seasons with an episode each. Approved, the ledger
// keeps the series' approval under the print of its principal file; otherwise its tvshow.nfo names
// it by its id.
void shelved(const Ground& ground, bool approved) {
    put(ground.root, "1670 (2023)/Season 01/1670 S01E01 - Sejmik.mkv", "s1e1");
    put(ground.root, "1670 (2023)/Season 02/1670 S02E01 - Al-Inkluziw.mkv", "s2e1");

    if (!approved) {
        put(ground.root, "1670 (2023)/tvshow.nfo", "<tvshow><title>1670</title><year>2023</year><uniqueid type=\"tmdb\">236450</uniqueid></tvshow>");

        return;
    }

    const std::optional<stdfs::path> file = principal(ground.root, "1670 (2023)");

    OUGHT(file.has_value());

    const std::optional<std::string> print = file ? printed(*file) : std::nullopt;

    OUGHT(print.has_value());

    Ledger ledger;

    ledger.approvals.emplace(print.value_or(std::string{}), approval_of(series()));

    ledger_kept(ground.root, ledger, twa::codecs::json()).get();
}

// A fake series source posing as TMDB: it knows 1670 by its id, counts the episodes of its seasons
// as told (`counts`), and counts the questions about them. It finds nothing by title.
class Shows : public Source {
public:
    // A source with these counts of seasons.
    explicit Shows(std::map<int, int> counts) : counts_(std::move(counts)) {}

    // The source's name.
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    // Pretends to be TMDB.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Finds nothing by title.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override { return talcite::ready(std::vector<Candidate>{}); }

    // Knows 1670 by its TMDB id.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue) override {
        ++identified_;

        const auto found = ids.find("tmdb");

        if (found == ids.end() || found->second != "236450") return talcite::ready(std::vector<Candidate>{});

        return talcite::ready(std::vector<Candidate>{series()});
    }

    // The candidate as it is.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override { return talcite::ready(std::move(one)); }

    // The counts it was given, counting the question.
    [[nodiscard]] talcite::Promise<std::map<int, int>> seasons(Candidate) override {
        ++asked_;

        return talcite::ready(std::map<int, int>{counts_});
    }

    // Has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // How many times the counts of the seasons were asked.
    [[nodiscard]] int asked() const { return asked_.load(); }

    // How many times the source was asked by ids.
    [[nodiscard]] int identifications() const { return identified_.load(); }

private:
    std::map<int, int> counts_;
    std::atomic<int> asked_{0};
    std::atomic<int> identified_{0};
};

// A search with the one source.
Search searching(const std::shared_ptr<Shows>& source) {
    Search made;

    made.sources = {talcite::Seam<Source>{source}};

    return made;
}

// The drop plan into a folder of the library, with the approvals the library keeps.
Plan dropping(const Ground& ground, const std::vector<std::string>& names, const std::string& into) {
    std::vector<stdfs::path> these;

    for (const std::string& one : names) these.push_back(put(ground.down, one, one));

    return with_approvals(dropped(ground.on, these, ground.root / pathed(into), false, coded()).get(), twa::codecs::json(), true).get();
}

// The item that starts at the dropped file of that name, or null.
const Placement* from(const Plan& plan, const Ground& ground, const std::string& name) {
    for (const Placement& one : plan.placements)
        if (one.from == ground.down / pathed(name)) return &one;

    return nullptr;
}

}

// An episode code alone, dropped into a season folder of a series, is an episode of that series;
// an episode named after the same series joins it. The item is known by the series folder and
// takes the series' approval: certain, recognized from the folder's name. Only the episode the
// folder named is framed.
TRIAL("Framing: an episode code dropped into a series folder is an episode of that series, with its approval") {
    const Ground ground{"twa-ramka-kod"};

    shelved(ground, true);

    const Plan made = dropping(ground, {"S02E05.mkv", "1670.S02E06.1080p.mkv"}, "1670 (2023)/Season 02");

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    SAME(slashed(one.context), std::string{"1670 (2023)"});
    OUGHT(approved(one));
    SAME(one.standing, Standing::certain);
    SAME(one.recognition->evidence.front(), Evidence::folder);
    SAME(one.parts.size(), std::size_t{2});
    SAME(told(one.steps, ground.down), std::string{"@/S02E05.mkv => 1670 (2023)/Season 02/1670 S02E05.mkv"
                                                   " | @/1670.S02E06.1080p.mkv => 1670 (2023)/Season 02/1670 S02E06.mkv"});

    for (const Part& part : one.parts) SAME(part.framed, part.from.filename() == "S02E05.mkv");

    // Named after the series alone, the item is still known by the series folder, but recognized by
    // its name.
    const Plan named = dropping(ground, {"1670.S02E07.mkv"}, "1670 (2023)/Season 02");

    SAME(slashed(named.placements.front().context), std::string{"1670 (2023)"});
    SAME(named.placements.front().recognition->evidence.front(), Evidence::name);
}

// What a series folder does not frame goes as it always did: a name that says another series, a
// film, an episode code dropped into the root and one dropped into a film's folder.
TRIAL("Framing: another series, a film and a drop outside a series folder go as before") {
    const Ground ground{"twa-ramka-obok"};

    shelved(ground, true);
    put(ground.root, "Heat (1995)/Heat (1995).mkv", "heat");

    const Plan made = dropping(ground, {"Friends.S01E01.720p.mkv", "Stalker.1979.1080p.mkv"}, "1670 (2023)/Season 02");

    SAME(made.placements.size(), std::size_t{2});

    const Placement* friends = from(made, ground, "Friends.S01E01.720p.mkv");
    const Placement* film = from(made, ground, "Stalker.1979.1080p.mkv");

    OUGHT(friends != nullptr && film != nullptr);

    if (friends == nullptr || film == nullptr) return;

    SAME(friends->recognition->identity.title, std::string{"Friends"});
    OUGHT(friends->context.empty());
    OUGHT(!approved(*friends));
    SAME(film->recognition->identity.kind, Kind::movie);
    OUGHT(film->context.empty() && film->parts.empty());

    for (const std::string& into : {std::string{}, std::string{"Heat (1995)"}}) {
        const Plan loose = dropping(ground, {"S02E07.mkv"}, into);

        SAME(loose.placements.size(), std::size_t{1});
        OUGHT(loose.placements.front().parts.empty());
        OUGHT(loose.placements.front().context.empty());
    }
}

// The source's counts of the seasons decide: an episode of a season the series lacks, or past the
// count of its season (the last one counted stays), goes its own way, recognized by its name, with
// the episode it was dropped as kept beside it; the rest stays with the series. The counts go into
// the episode cache, and a drop the cache already answers asks nothing.
TRIAL("Framing: what the series' source does not know goes its own way, with the episode beside it") {
    const Ground ground{"twa-ramka-zrodlo"};

    shelved(ground, true);

    const auto source = std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}});

    const Plan made = unframed(dropping(ground, {"01x09.mkv", "S02E05.mkv", "S02E08.mkv", "S04E01.mkv", "S02E09.mkv", "1670.S02E10.mkv"}, "1670 (2023)/Season 02"),
                               searching(source), twa::codecs::json())
                          .get();

    SAME(source->asked(), 1);
    SAME(made.placements.size(), std::size_t{4});
    OUGHT(made.hitches.empty());

    // The item started at the first file, which went its own way; it starts at the next one now.
    const Placement* kept = from(made, ground, "1670.S02E10.mkv");
    const Placement* first = from(made, ground, "01x09.mkv");
    const Placement* fourth = from(made, ground, "S04E01.mkv");
    const Placement* ninth = from(made, ground, "S02E09.mkv");

    OUGHT(kept != nullptr && first != nullptr && fourth != nullptr && ninth != nullptr);

    if (kept == nullptr || first == nullptr || fourth == nullptr || ninth == nullptr) return;

    // An episode named after the series is not the folder's guess and stays, whatever the counts.
    SAME(kept->parts.size(), std::size_t{3});
    SAME(told(kept->steps, ground.down), std::string{"@/S02E05.mkv => 1670 (2023)/Season 02/1670 S02E05.mkv"
                                                    " | @/S02E08.mkv => 1670 (2023)/Season 02/1670 S02E08.mkv"
                                                    " | @/1670.S02E10.mkv => 1670 (2023)/Season 02/1670 S02E10.mkv"});

    for (const Placement* loose : {first, fourth, ninth}) {
        OUGHT(loose->parts.empty());
        SAME(loose->recognition->identity.kind, Kind::movie);
        SAME(slashed(loose->context), std::string{"1670 (2023)"});
        OUGHT(loose->print.has_value());
        OUGHT(!approved(*loose));
        OUGHT(loose->otherwise != nullptr && loose->otherwise->parts.size() == 1 && loose->otherwise->chosen.has_value());
    }

    OUGHT(told(fourth->otherwise->steps, ground.down).find("@/S04E01.mkv => 1670 (2023)/Season 04/1670 S04E01.mkv") != std::string::npos);
    OUGHT(inside(ground.root / ".twa" / "episodes.json").find("\"sizes\"") != std::string::npos);

    const Plan again = unframed(dropping(ground, {"S02E08.mkv"}, "1670 (2023)/Season 02"), searching(source), twa::codecs::json()).get();

    SAME(source->asked(), 1);
    SAME(again.placements.size(), std::size_t{1});
    SAME(again.placements.front().parts.size(), std::size_t{1});
}

// A cache that lists the episodes of a season, without its count, answers for it as well, and the
// episode takes its title from it.
TRIAL("Framing: a season the episode cache lists needs no question") {
    const Ground ground{"twa-ramka-lista"};

    shelved(ground, true);

    std::string episodes;

    for (int number = 1; number <= 8; ++number)
        episodes += (number > 1 ? "," : "") + std::string{"{\"number\":"} + std::to_string(number) + ",\"title\":\"T\",\"original\":\"T\"}";

    put(ground.root, ".twa/episodes.json",
        "{\"version\":1,\"shows\":{\"tmdb:236450\":{\"asked\":0,\"language\":\"pl\",\"seasons\":{\"2\":{\"tongue\":\"en\",\"episodes\":[" +
            episodes + "]}}}}}");

    const auto source = std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}});

    const Plan made = unframed(dropping(ground, {"S02E08.mkv"}, "1670 (2023)/Season 02"), searching(source), twa::codecs::json()).get();

    SAME(source->asked(), 0);
    SAME(made.placements.size(), std::size_t{1});
    SAME(made.placements.front().parts.size(), std::size_t{1});
    SAME(told(made.placements.front().steps, ground.down), std::string{"@/S02E08.mkv => 1670 (2023)/Season 02/1670 S02E08 - T.mkv"});

    const Plan past = unframed(dropping(ground, {"S02E09.mkv"}, "1670 (2023)/Season 02"), searching(source), twa::codecs::json()).get();

    SAME(source->asked(), 1);
    OUGHT(past.placements.front().parts.empty());
}

// Nothing says the source lacks an episode without its counts: a source that gives none, or no
// asking at all without the network. The framed episode then stays with the series.
TRIAL("Framing: without counts of the seasons nothing is let go") {
    const Ground ground{"twa-ramka-bez"};

    shelved(ground, true);

    const auto silent = std::make_shared<Shows>(std::map<int, int>{});

    const Plan made = unframed(dropping(ground, {"S04E01.mkv"}, "1670 (2023)/Season 02"), searching(silent), twa::codecs::json()).get();

    SAME(silent->asked(), 1);
    SAME(made.placements.size(), std::size_t{1});
    SAME(made.placements.front().parts.size(), std::size_t{1});

    Search offline = searching(silent);

    offline.offline = true;

    const Plan quiet = unframed(dropping(ground, {"S04E02.mkv"}, "1670 (2023)/Season 02"), offline, twa::codecs::json()).get();

    SAME(silent->asked(), 1);
    SAME(quiet.placements.front().parts.size(), std::size_t{1});
}

// Keeping the guess: a change that follows the series turns the file let go back into the episode,
// with its place in the series; a change that follows a film turns it back into a thing of its own,
// and the episode waits beside it again.
TRIAL("Framing: following the series turns the file back into the episode, a film turns it back again") {
    const Ground ground{"twa-ramka-zwrot"};

    shelved(ground, true);

    const auto source = std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}});

    Plan made = unframed(dropping(ground, {"S04E01.mkv"}, "1670 (2023)/Season 02"), searching(source), twa::codecs::json()).get();

    SAME(made.placements.size(), std::size_t{1});
    OUGHT(made.placements.front().parts.empty());

    Change keep;
    keep.item = 0;
    keep.candidates = {Ranked{series(), 1.0, 1.0}};
    keep.chosen = 0;
    keep.confirmed = true;
    keep.approval = approval_of(series());

    made = drawn(std::move(made), {keep}, searching(source), twa::codecs::json()).get();

    const Placement& episode = made.placements.front();

    SAME(episode.parts.size(), std::size_t{1});
    OUGHT(episode.otherwise != nullptr && episode.otherwise->parts.empty());
    SAME(episode.from, ground.down / "S04E01.mkv");
    OUGHT(told(episode.steps, ground.down).find("@/S04E01.mkv => 1670 (2023)/Season 04/1670 S04E01.mkv") != std::string::npos);

    Change film;
    film.item = 0;
    film.candidates = {Ranked{stalker(), 1.0, 1.0}};
    film.chosen = 0;
    film.confirmed = true;
    film.approval = approval_of(stalker());

    made = drawn(std::move(made), {film}, searching(source), twa::codecs::json()).get();

    const Placement& thing = made.placements.front();

    OUGHT(thing.parts.empty());
    OUGHT(thing.otherwise != nullptr && thing.otherwise->parts.size() == 1);
    OUGHT(told(thing.steps, ground.down).find("Stalker (1979)") != std::string::npos);

    // Another series does not turn it: only the one the episode follows does.
    Candidate other = series();

    other.id = "999";

    Change elsewhere = keep;

    elsewhere.candidates = {Ranked{other, 1.0, 1.0}};
    elsewhere.approval = approval_of(other);

    made = drawn(std::move(made), {elsewhere}, searching(source), twa::codecs::json()).get();

    OUGHT(made.placements.front().parts.empty());

    // Back to the episode, and following nothing turns it into a thing of its own again.
    made = drawn(std::move(made), {keep}, searching(source), twa::codecs::json()).get();

    SAME(made.placements.front().parts.size(), std::size_t{1});

    Change none;
    none.item = 0;
    none.candidates = {Ranked{series(), 1.0, 1.0}};

    made = drawn(std::move(made), {none}, searching(source), twa::codecs::json()).get();

    OUGHT(made.placements.front().parts.empty());
}

// A series the ledger does not approve but its tvshow.nfo names by an id: the item carries the id
// and is approved by it, and the source is asked by the id for the series whose counts decide.
TRIAL("Framing: a series named by the id in its tvshow.nfo is asked by that id") {
    const Ground ground{"twa-ramka-nfo"};

    shelved(ground, false);

    const auto source = std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}});

    const Plan dropped_in = dropping(ground, {"S02E05.mkv", "S04E01.mkv"}, "1670 (2023)/Season 02");

    SAME(dropped_in.placements.size(), std::size_t{1});
    OUGHT(approved(dropped_in.placements.front()));
    SAME(dropped_in.placements.front().recognition->ids.at("tmdb"), std::string{"236450"});

    const Plan made = unframed(dropped_in, searching(source), twa::codecs::json()).get();

    SAME(source->identifications(), 1);
    SAME(source->asked(), 1);
    SAME(made.placements.size(), std::size_t{2});

    const Placement* fourth = from(made, ground, "S04E01.mkv");

    OUGHT(fourth != nullptr && fourth->otherwise != nullptr && fourth->otherwise->chosen.has_value());
}

namespace {

// The frame of 1670 with the season given, for the trials that read names alone.
Frame frame_of_show(std::optional<int> season) {
    Identity show;

    show.kind = Kind::series;
    show.title = "1670";
    show.years.from = 2023;

    return Frame{pathed("1670 (2023)"), show, std::nullopt, season};
}

// The episode a name gives in the frame, as "season x number[-through]", or "-" for none.
std::string read_as(const std::string& name, const Frame& frame) {
    const std::optional<Serial> found = framed(pathed("/pobrane") / pathed(name), frame);

    if (!found || found->parts.size() != 1) return "-";

    const Identity& episode = found->parts.front().identity;

    OUGHT(found->parts.front().framed);

    return std::to_string(*episode.parent->number) + "x" + std::to_string(*episode.number) +
           (episode.through ? "-" + std::to_string(*episode.through) : std::string{});
}

// The episodes of a framed thing as "season x number" by file name, sorted.
std::string episodes_of(const Serial& one) {
    std::vector<std::string> made;

    for (const Part& part : one.parts) {
        OUGHT(part.framed);

        made.push_back(slashed(part.from.filename()) + "=" + std::to_string(*part.identity.parent->number) + "x" + std::to_string(*part.identity.number));
    }

    std::sort(made.begin(), made.end());

    std::string joined;

    for (const std::string& each : made) joined += (joined.empty() ? "" : " ") + each;

    return joined;
}

}

// In a season the drop goes into, a name without a code gives its episode by its number: alone,
// after a word of an episode in the languages of twa, before a title, after the series' title, and
// as 第5話 or 5화; a file of two episodes keeps both. Another title, a year, a tag, a disc, a part
// of a film, zero and a long number give none, and without a known season nothing but a code does.
TRIAL("Framing: in a known season a name without a code gives its episode by its number") {
    const Frame season = frame_of_show(2);

    for (const auto& [name, read] : std::vector<std::pair<std::string, std::string>>{
             {"Odcinek 5.mkv", "2x5"},
             {"05.mkv", "2x5"},
             {"07 - Krak\xC3\xB3w.mkv", "2x7"},
             {"1670 - 08.mkv", "2x8"},
             {"1670.09.mkv", "2x9"},
             {"E10.mkv", "2x10"},
             {"Ep. 11.mkv", "2x11"},
             {"Episode 12 (720p).mkv", "2x12"},
             {"Folge 13.mkv", "2x13"},
             {"\xD0\xA1\xD0\xB5\xD1\x80\xD0\xB8\xD1\x8F 14.mkv", "2x14"},
             {"\xE7\xAC\xAC" "15" "\xE8\xA9\xB1.mkv", "2x15"},
             {"16" "\xED\x99\x94.mkv", "2x16"},
             {"Odc.17.mkv", "2x17"},
             {"05-06.mkv", "2x5-6"},
             {"06-05.mkv", "2x6"},
             {"\xC3\x89pisode 18.mkv", "2x18"},
             {"Epilog 3.mkv", "-"},
             {"S03E04.mkv", "3x4"},
             {"Rambo 2.mkv", "-"},
             {"Heat 1995.mkv", "-"},
             {"720p.mkv", "-"},
             {"CD1.mkv", "-"},
             {"cz. 2.mkv", "-"},
             {"Odcinek 0.mkv", "-"},
             {"Odcinek 1234.mkv", "-"},
             {"5x.mkv", "-"},
             {"1670.mkv", "-"},
         })
        SAME(read_as(name, season), read);

    const Frame unknown = frame_of_show(std::nullopt);

    SAME(read_as("Odcinek 5.mkv", unknown), std::string{"-"});
    SAME(read_as("S03E04.mkv", unknown), std::string{"3x4"});
}

// A folder dropped into a series named as a season is that season: its videos give their episodes
// by their codes, which win over the folder's name, by their numbers, and the rest by their
// sequence. A folder named as a disc takes the season the drop goes into, and without one is none;
// so is a folder of another name, and one whose codes name another series.
TRIAL("Framing: a folder named as a season or a disc is a season of the series") {
    const Ground ground{"twa-ramka-katalogi"};

    put(ground.down, "Sezon 2/Odcinek 5.mkv", "e5");
    put(ground.down, "Sezon 2/06 - Krak\xC3\xB3w.mkv", "e6");
    put(ground.down, "Sezon 2/S03E01.mkv", "s3e1");
    put(ground.down, "Sezon 2/Napisy.txt", "x");
    put(ground.down, "P\xC5\x82yta 1/Kulisy 1.mkv", "k1");
    put(ground.down, "P\xC5\x82yta 1/Kulisy 2.mkv", "k2");
    put(ground.down, "P\xC5\x82yta 1/Kulisy 3.mkv", "k3");
    put(ground.down, "DVD2/01.mkv", "d1");
    put(ground.down, "Friends/Odcinek 5.mkv", "f5");
    put(ground.down, "Season 4/Friends.S01E01.mkv", "f11");
    put(ground.down, "DVD2 Bonus/01.mkv", "b1");

    for (const char* name : {"Seria 1 - 01.mkv", "Seria 1 - 02.mkv", "Seria 2 - 01.mkv", "Seria 2 - 02.mkv"}) put(ground.down, std::string{"Sezon 5/"} + name, "s");

    const std::optional<Serial> named = framed_folder(ground.down / "Sezon 2", frame_of_show(std::nullopt));

    OUGHT(named.has_value());

    if (named) {
        SAME(episodes_of(*named), std::string{"06 - Krak\xC3\xB3w.mkv=2x6 Odcinek 5.mkv=2x5 S03E01.mkv=3x1"});
        SAME(named->path, ground.down / "Sezon 2");
        SAME(named->show.title, std::string{"1670"});
    }

    const std::optional<Serial> disc = framed_folder(ground.down / pathed("P\xC5\x82yta 1"), frame_of_show(3));

    OUGHT(disc.has_value());

    if (disc) SAME(episodes_of(*disc), std::string{"Kulisy 1.mkv=3x1 Kulisy 2.mkv=3x2 Kulisy 3.mkv=3x3"});

    const std::optional<Serial> dvd = framed_folder(ground.down / "DVD2", frame_of_show(2));

    OUGHT(dvd.has_value());

    if (dvd) SAME(episodes_of(*dvd), std::string{"01.mkv=2x1"});

    OUGHT(!framed_folder(ground.down / "DVD2", frame_of_show(std::nullopt)).has_value());
    OUGHT(!framed_folder(ground.down / "DVD2 Bonus", frame_of_show(2)).has_value());

    // Names that give their own seasons win over the folder's; so do they among loose files.
    const std::optional<Serial> mixed = framed_folder(ground.down / "Sezon 5", frame_of_show(std::nullopt));

    OUGHT(mixed.has_value());

    if (mixed) SAME(episodes_of(*mixed), std::string{"Seria 1 - 01.mkv=1x1 Seria 1 - 02.mkv=1x2 Seria 2 - 01.mkv=2x1 Seria 2 - 02.mkv=2x2"});

    std::vector<stdfs::path> loose;

    for (const char* name : {"Seria 1 - 01.mkv", "Seria 1 - 02.mkv", "Seria 2 - 01.mkv", "Seria 2 - 02.mkv"}) loose.push_back(ground.down / "Sezon 5" / name);

    const std::optional<Serial> sequence = sequence_framed(loose, frame_of_show(5));

    OUGHT(sequence.has_value());

    if (sequence) SAME(episodes_of(*sequence), std::string{"Seria 1 - 01.mkv=1x1 Seria 1 - 02.mkv=1x2 Seria 2 - 01.mkv=2x1 Seria 2 - 02.mkv=2x2"});

    OUGHT(!sequence_framed(loose, frame_of_show(std::nullopt)).has_value());
    OUGHT(!framed_folder(ground.down / "Friends", frame_of_show(2)).has_value());
    OUGHT(!framed_folder(ground.down / "Season 4", frame_of_show(2)).has_value());
}

// A disc of a series is named by a word of a medium, in any language twa knows, with its number and
// nothing more; a word of a work's part is not one, since "Part 2" of a series is a half of a
// season, not a disc.
TRIAL("Framing: a disc is any medium's word, a work's part is not a disc") {
    const Ground ground{"twa-ramka-plyty"};

    for (const char* folder : {"BD1", "Disque 2", "\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA 3", "Disc.4", "Part 2", "Cz\xC4\x99\xC5\x9B\xC4\x87 2", "Part 1 of 2"})
        put(ground.down, std::string{folder} + "/01.mkv", "e");

    for (const char* folder : {"BD1", "Disque 2", "\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA 3", "Disc.4"}) {
        const std::optional<Serial> disc = framed_folder(ground.down / pathed(folder), frame_of_show(2));

        OUGHT(disc.has_value());

        if (disc) SAME(episodes_of(*disc), std::string{"01.mkv=2x1"});
    }

    OUGHT(!framed_folder(ground.down / "Part 2", frame_of_show(2)).has_value());
    OUGHT(!framed_folder(ground.down / "Part 1 of 2", frame_of_show(2)).has_value());
    OUGHT(!framed_folder(ground.down / pathed("Cz\xC4\x99\xC5\x9B\xC4\x87 2"), frame_of_show(2)).has_value());
}

// The season a drop goes into: the season folder dropped into, or, into the series folder, the one
// season the series has; a series of two seasons gives none. Into a season, loose files with
// numbers and a loose sequence join the series as its episodes, a film's name goes as before, and
// the names on disk are the codes; a folder named as a season goes into the series as that season,
// the folder itself staying outside. An episode the season already holds under whatever name is
// another version of it, for the person to settle; one the season holds in a file of several is a
// clash, since replacing that file would cost the other episodes; one part of it the season lacks
// is neither.
TRIAL("Framing: numbered files and season folders dropped into a series join it") {
    const Ground ground{"twa-ramka-numery"};

    shelved(ground, true);

    const Plan into_season = dropping(ground, {"Odcinek 5.mkv", "06 - Krak\xC3\xB3w.mkv", "Rambo 2.mkv"}, "1670 (2023)/Season 02");

    SAME(into_season.placements.size(), std::size_t{2});

    const Placement* series = nullptr;

    for (const Placement& one : into_season.placements)
        if (!one.parts.empty()) series = &one;

    OUGHT(series != nullptr);

    if (series != nullptr) {
        SAME(slashed(series->context), std::string{"1670 (2023)"});
        OUGHT(approved(*series));
        SAME(told(series->steps, ground.down), std::string{"@/Odcinek 5.mkv => 1670 (2023)/Season 02/1670 S02E05.mkv"
                                                           " | @/06 - Krak\xC3\xB3w.mkv => 1670 (2023)/Season 02/1670 S02E06.mkv"});
    }

    const Placement* rambo = from(into_season, ground, "Rambo 2.mkv");

    OUGHT(rambo != nullptr && rambo->parts.empty());

    // Into the series folder of two seasons, a number names no season: the file goes as before.
    const Plan into_series = dropping(ground, {"Odcinek 7.mkv"}, "1670 (2023)");

    SAME(into_series.placements.size(), std::size_t{1});
    OUGHT(into_series.placements.front().parts.empty());

    // Three names of one sequence, loose, into the season.
    const Plan sequence = dropping(ground, {"Kulisy 1.mkv", "Kulisy 2.mkv", "Kulisy 3.mkv"}, "1670 (2023)/Season 02");

    SAME(sequence.placements.size(), std::size_t{1});
    SAME(sequence.placements.front().parts.size(), std::size_t{3});

    // A season folder into the series folder.
    put(ground.down, "Sezon 2/Odcinek 8.mkv", "e8");
    put(ground.down, "Sezon 2/Odcinek 9.mkv", "e9");

    const Plan folder = with_approvals(dropped(ground.on, {ground.down / "Sezon 2"}, ground.root / "1670 (2023)", false, coded()).get(),
                                       twa::codecs::json(), true)
                            .get();

    SAME(folder.placements.size(), std::size_t{1});

    if (!folder.placements.empty()) {
        const Placement& one = folder.placements.front();

        SAME(one.from, ground.down / "Sezon 2");
        SAME(told(one.steps, ground.down), std::string{"@/Sezon 2/Odcinek 8.mkv => 1670 (2023)/Season 02/1670 S02E08.mkv"
                                                       " | @/Sezon 2/Odcinek 9.mkv => 1670 (2023)/Season 02/1670 S02E09.mkv"});
    }

    // A disc numbered anew: its 01 is the season's first episode, which the season holds already,
    // and its 05 lies in the season's file of episodes 4 and 5.
    put(ground.root, "1670 (2023)/Season 02/1670 S02E04-E05.mkv", "s2e45");
    put(ground.down, "P\xC5\x82yta 2/01.mkv", "d1");
    put(ground.down, "P\xC5\x82yta 2/02.mkv", "d2");
    put(ground.down, "P\xC5\x82yta 2/05.mkv", "d5");

    const Plan disc = with_approvals(dropped(ground.on, {ground.down / pathed("P\xC5\x82yta 2")}, ground.root / "1670 (2023)" / "Season 02", false, coded()).get(),
                                     twa::codecs::json(), true)
                          .get();

    SAME(disc.placements.size(), std::size_t{1});
    OUGHT(std::none_of(disc.clashes.begin(), disc.clashes.end(), [](const Clash& one) { return slashed(one.at) == "1670 (2023)/Season 02/1670 S02E01.mkv"; }));
    OUGHT(std::any_of(disc.clashes.begin(), disc.clashes.end(), [](const Clash& one) { return slashed(one.at) == "1670 (2023)/Season 02/1670 S02E05.mkv"; }));

    if (!disc.placements.empty()) {
        const std::vector<Contest>& contests = disc.placements.front().contests;

        SAME(contests.size(), std::size_t{1});

        if (!contests.empty()) SAME(slashed(contests.front().present), std::string{"1670 (2023)/Season 02/1670 S02E01 - Al-Inkluziw.mkv"});
    }

    if (!disc.placements.empty()) SAME(told(disc.placements.front().steps, ground.down), std::string{"@/P\xC5\x82yta 2/02.mkv => 1670 (2023)/Season 02/1670 S02E02.mkv"});
}

// A series of one season takes a numbered file dropped into its folder into that season.
TRIAL("Framing: into the folder of a series of one season, a number is an episode of that season") {
    const Ground ground{"twa-ramka-jeden"};

    put(ground.root, "Dark (2017)/Season 01/Dark S01E01.mkv", "e1");
    put(ground.root, "Dark (2017)/tvshow.nfo", "<tvshow><title>Dark</title><year>2017</year><uniqueid type=\"tmdb\">70523</uniqueid></tvshow>");

    const Plan made = dropping(ground, {"Odcinek 2.mkv"}, "Dark (2017)");

    SAME(made.placements.size(), std::size_t{1});

    if (!made.placements.empty()) SAME(told(made.placements.front().steps, ground.down), std::string{"@/Odcinek 2.mkv => Dark (2017)/Season 01/Dark S01E02.mkv"});
}

// Two copies of episodes dropped into a season, one with its code glued to the series' name: they
// make one item of the series, whose row says it holds two files and two episodes of the season and
// comes unfolded, each file in view with its place; what followed the code ("-copy") is no title,
// so both come in under the code alone.
TRIAL("Framing: copies dropped into a season come in under the code alone, both in view") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-ramka-kopie"};

    shelved(ground, true);

    put(ground.down, "1670 S02E05-copy.mp4", "e5");
    put(ground.down, "1670S02E06-copy.mp4", "e6");

    const stdfs::path season = ground.root / "1670 (2023)" / "Season 02";

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}})}}};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), season);

    OUGHT(awaited(loop, [&one, &ground] { return one.left()->where() == ground.down && !one.left()->entries().empty(); }));
    OUGHT(awaited(loop, [&one, &season] { return one.right()->where() == season; }));

    (void)one.render({{0, 0}, {120, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    SAME(one.left()->marked().size(), std::size_t{2});
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {120, 30}});

        return anywhere(seen, "Drop in 1 >") && !anywhere(seen, "computing");
    }));

    const talcite::Snapshot seen = one.render({{0, 0}, {120, 30}});

    OUGHT(anywhere(seen, "2 files: "));
    OUGHT(anywhere(seen, "1670 (2023) · season 2 · 2 episodes"));
    OUGHT(anywhere(seen, native("1670 (2023)/Season 02/1670 S02E05.mp4")));
    OUGHT(anywhere(seen, native("1670 (2023)/Season 02/1670 S02E06.mp4")));
    OUGHT(!anywhere(seen, "S02E05 - copy"));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "Dropped in 1 of 1 item."); }));
    SAME(inside(season / "1670 S02E05.mp4"), std::string{"e5"});
    SAME(inside(season / "1670 S02E06.mp4"), std::string{"e6"});

    one.modals()->close();
    settled(loop);
}


// On screen: F5 into a season folder of an approved series. The episode the source knows comes
// ticked; the one it does not waits, and the pane says the series lacks it. Enter offers Keep the
// guess with the place in the series, and taking it puts the file there. The panel the person
// dropped into stays in that folder afterwards; one in the season the drop opened goes up to the
// series when the drop is undone.
TRIAL("Framing: on screen a file the series lacks says so, and Keep the guess puts it into the series") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-ramka-ekran"};

    shelved(ground, true);

    put(ground.down, "S02E05.mkv", "e5");
    put(ground.down, "S04E01.mkv", "e41");

    const stdfs::path season = ground.root / "1670 (2023)" / "Season 02";

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{std::make_shared<Shows>(std::map<int, int>{{1, 8}, {2, 8}})}}};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), season);

    OUGHT(awaited(loop, [&one, &ground] { return one.left()->where() == ground.down && !one.left()->entries().empty(); }));
    OUGHT(awaited(loop, [&one, &season] { return one.right()->where() == season; }));

    (void)one.render({{0, 0}, {110, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    SAME(one.left()->marked().size(), std::size_t{2});
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {110, 30}});

        return anywhere(seen, "Drop in 1 · 1 waiting") && !anywhere(seen, "computing");
    }));

    const auto* window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(std::any_of(window->plan().placements.begin(), window->plan().placements.end(), [&ground](const Placement& each) {
        return each.from == ground.down / "S04E01.mkv" && each.parts.empty() && each.otherwise != nullptr;
    }));

    // The cursor goes to the file the series lacks.
    for (int step = 0; step < 4 && !anywhere(one.render({{0, 0}, {110, 30}}), "1670 (2023): the source has no episode S04E01."); ++step)
        OUGHT(pressed(one, talcite::ui::Code::down));

    OUGHT(anywhere(one.render({{0, 0}, {110, 30}}), "1670 (2023): the source has no episode S04E01."));

    OUGHT(pressed(one, talcite::ui::Code::enter));

    // Below Describe by hand comes the guess with the place in the series, which the pane beside
    // the list gives in full; taking it decides, and the file follows the series.
    OUGHT(anywhere(one.render({{0, 0}, {110, 30}}), "Keep the guess: " + native("1670 (2023)/Season")));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(anywhere(one.render({{0, 0}, {110, 30}}), "Keep the guess: " + native("1670 (2023)/Season 04/1670 S04E01.mkv")));
    OUGHT(anywhere(one.render({{0, 0}, {110, 30}}), "The file goes into the series it was dropped into as that"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &ground] {
        const auto* now = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

        if (now == nullptr || anywhere(one.render({{0, 0}, {110, 30}}), "computing")) return false;

        return std::any_of(now->plan().placements.begin(), now->plan().placements.end(), [&ground](const Placement& each) {
            return each.from == ground.down / "S04E01.mkv" && each.parts.size() == 1;
        });
    }));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Drop in 2 >"); }));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Dropped in 2 of 2 items."); }));
    SAME(inside(season / "1670 S02E05.mkv"), std::string{"e5"});
    SAME(inside(ground.root / "1670 (2023)" / "Season 04" / "1670 S04E01.mkv"), std::string{"e41"});

    one.modals()->close();

    // The panel the person dropped into stays where it stood, read again with what came.
    OUGHT(awaited(loop, [&one] {
        const auto& seen = one.right()->entries();

        return std::any_of(seen.begin(), seen.end(), [](const talcite::fs::Entry& each) { return each.where.filename() == "1670 S02E05.mkv"; });
    }));
    settled(loop);
    SAME(one.right()->where(), season);

    // In the season the drop opened, undoing the drop takes the season away, and the panel goes to
    // the nearest folder that still stands.
    const stdfs::path fourth = ground.root / "1670 (2023)" / "Season 04";

    one.visit(one.right(), fourth);

    OUGHT(awaited(loop, [&one, &fourth] { return one.right()->where() == fourth && !one.right()->entries().empty(); }));
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Undo 2"); }));
    OUGHT(pressed(one, U'U'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Undid 2 of 2 items."); }));
    OUGHT(!stdfs::exists(fourth));

    one.modals()->close();

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root / "1670 (2023)"; }));
    settled(loop);
}

// An episode in two files: a part the season lacks comes in beside the part it holds, while the
// whole episode dropped in is held already.
TRIAL("Framing: a part of an episode the season lacks is no clash, the whole episode is") {
    const Ground ground{"twa-ramka-czesci"};

    shelved(ground, true);
    put(ground.root, "1670 (2023)/Season 02/1670 S02E03 - part1.mkv", "a");

    const Plan part = dropping(ground, {"S02E03b.mkv"}, "1670 (2023)/Season 02");

    OUGHT(part.clashes.empty());
    SAME(part.placements.size(), std::size_t{1});

    const Plan whole = dropping(ground, {"S02E03.mkv"}, "1670 (2023)/Season 02");

    SAME(whole.clashes.size(), std::size_t{1});
}
