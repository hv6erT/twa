#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/meta.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "talcite/skin.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/shelf.hpp"
#include "twa/skins.hpp"

#include "review.hpp"
#include "reviewrows.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Two copies of one film that come to one place together, dropped in or tidied up: the better one
// goes to its place, and only the other one asks, as another version at that place would.

using namespace twa::shelf;

using twa::ui::Refusal;
using twa::ui::Review;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content) {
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

// A reader of media descriptions that takes the height of a file's picture from its contents, the
// digits it holds: "2160" is a film in 4K, "720" one in HD.
class Heights final : public talcite::MetaProvider {
public:
    Heights() = default;

    // The reader's name.
    [[nodiscard]] std::string_view name() const override { return "heights"; }

    // One video stream as high as the file's digits say.
    [[nodiscard]] std::string describe(talcite::meta::Reader& from, talcite::meta::Description& into) override {
        const talcite::Bytes bytes = from.read(0, static_cast<std::size_t>(from.size()));

        std::string digits;

        for (const std::byte one : bytes) digits.push_back(static_cast<char>(one));

        talcite::meta::Stream video;

        video.kind = talcite::meta::Stream::Kind::video;
        video.codec = "hevc";
        video.height = static_cast<std::uint32_t>(std::stoul(digits));
        video.width = *video.height * 16 / 9;

        into.type = "Matroska";
        into.streams.push_back(video);

        return {};
    }

    // No pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "no picture"; }
};

// The readers of the trials: NFO files over pugixml, and the heights of pictures.
twa::codecs::Readers readers() {
    return twa::codecs::Readers{twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                twa::codecs::Meta{std::make_shared<Heights>()}};
}

// A library in the trials folder, with `.twa`, and beside it a folder of "downloads".
struct Ground {
    stdfs::path root;
    stdfs::path down;
    Library on;

    // Founds a Jellyfin film library named after the trial, next to an empty downloads folder.
    explicit Ground(std::string_view name)
        : root(nooked(std::string{name} + "-lib")), down(nooked(std::string{name} + "-dl")),
          on{root, Layout::jellyfin, Realm::film, true} {
        founded(on, twa::codecs::json()).get();
    }
};

// A TMDB candidate for Heat (1995).
Candidate heat() {
    Candidate made;

    made.source = "tmdb";
    made.id = "949";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Heat";
    made.card.identity.years.from = 1995;

    return made;
}

// The plan of a drop with every item following Heat (1995), decided by the person.
Plan heated(const Ground& ground, const std::vector<stdfs::path>& things) {
    Plan made = dropped(ground.on, things, ground.root, false, readers()).get();

    for (Placement& one : made.placements) one.candidates = {Ranked{heat(), 1.0}};

    for (std::size_t at = 0; at < made.placements.size(); ++at) made = chosen(made, at, 0).get();

    return made;
}

// The item of the plan from that source.
std::size_t item_of(const Plan& plan, const stdfs::path& from) {
    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        if (plan.placements[at].from == from) return at;

    return plan.placements.size();
}

// Whether the steps contain this one, traces aside.
bool has(const std::vector<Step>& steps, const Step& wanted) {
    const auto untraced = [](Step step) {
        std::visit(
            [](auto& one) {
                if constexpr (requires { one.trace; }) one.trace.reset();
            },
            step);

        return step;
    };

    return std::any_of(steps.begin(), steps.end(), [&](const Step& one) { return untraced(one) == untraced(wanted); });
}

// Whether any step sends something to the trash.
bool trashing(const std::vector<Step>& steps) {
    return std::any_of(steps.begin(), steps.end(), [](const Step& one) { return std::holds_alternative<Trashed>(one); });
}

// What the review asks the pool for, computed there as the window would have it, and given back.
void computed(Review& review) {
    std::optional<twa::ui::Redraw> wanted = review.redraw();

    if (!wanted) return;

    OUGHT(review.drawn(wanted->token, drawn(wanted->plan, wanted->changes, Search{}, twa::codecs::json()).get()));
}

// The history of the library at `root`.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The first button with this text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The selects under the node, in the order of the tree.
void selects_in(talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) selects_in(*under.children()[at], into);
}

// The text of an item's row, every cell of it.
std::string row_of(const Review& review, std::size_t item) {
    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    std::string made;

    for (const talcite::ui::TableCell& cell : twa::ui::item_row(review, item, skin, 0)) made += cell.text + " | ";

    return made;
}

}

// Two downloads of one film dropped in together aim at one place. The better one, 4K against HD,
// goes there, though it comes later by name; the other one faces it as another version at that
// place, set to join beside it under a label, and waits for an answer, without a clash. The folder
// is made once, by the better one.
TRIAL("Two copies: dropped in together, the better one goes to its place and only the other one asks") {
    const Ground ground{"twa-dwie-kopie"};

    const stdfs::path worse = put(ground.down, "heat.1995.a.mkv", "720");
    const stdfs::path better = put(ground.down, "heat.1995.b.mkv", "2160");

    const Plan plan = heated(ground, {worse, better});
    const Placement& leader = plan.placements[item_of(plan, better)];
    const Placement& follower = plan.placements[item_of(plan, worse)];

    OUGHT(plan.clashes.empty());
    OUGHT(leader.standing == Standing::certain);
    OUGHT(!leader.rival.has_value());
    OUGHT(!leader.coming.has_value());
    OUGHT(has(leader.steps, Made{pathed("Heat (1995)")}));
    OUGHT(has(leader.steps, Brought{better, pathed("Heat (1995)/Heat (1995).mkv"), false}));

    OUGHT(follower.standing == Standing::doubtful);
    SAME(follower.rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(follower.coming == std::optional<Coming>{Coming{better, better}});
    OUGHT(follower.rivalry == Rivalry::version);
    OUGHT(!has(follower.steps, Made{pathed("Heat (1995)")}));
    OUGHT(!has(follower.steps, Brought{worse, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(!follower.suggested.empty());
    OUGHT(follower.suggested.parent_path() == pathed("Heat (1995)"));
}

// Two downloads of one film whose names differ only by what the site left in them are no versions:
// the first by name goes to its place under the layout's name alone, and the other one faces it
// and waits for an answer from the clash window, without a label made of the noise.
TRIAL("Two copies: names that differ only by noise make two copies, not two versions") {
    const Ground ground{"twa-dwie-kopie-szum"};

    const std::string noise = " - Bajeczki24, ogl\xC4\x85" "daj za darmo_2026-11-01_";
    const stdfs::path first = put(ground.down, "Heat (1995)" + noise + "15-20-58-copy.mkv", "1080");
    const stdfs::path second = put(ground.down, "Heat (1995)" + noise + "19-14-40-copy.mkv", "1080");

    const Plan plan = heated(ground, {second, first});

    SAME(plan.placements.size(), std::size_t{2});
    OUGHT(plan.clashes.empty());

    const Placement& leader = plan.placements[item_of(plan, first)];
    const Placement& follower = plan.placements[item_of(plan, second)];

    OUGHT(!leader.rival.has_value());
    OUGHT(has(leader.steps, Brought{first, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(follower.standing == Standing::doubtful);
    SAME(follower.rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(follower.coming == std::optional<Coming>{Coming{first, first}});
    OUGHT(talcite::fs::to_string(follower.suggested).find("Bajeczki24") == std::string::npos);
}

// Tidying up a film folder that holds a file and its copy under names that differ only by noise:
// the first by name takes the layout's name, and the other one faces it and waits for an answer.
TRIAL("Two copies: a folder with a film and its copy under noisy names asks when tidied up") {
    const Ground ground{"twa-dwie-kopie-szum-porzadek"};

    const std::string noise = " - Bajeczki24, ogl\xC4\x85" "daj za darmo_2026-11-01_";

    put(ground.root, "Heat (1995)/Heat (1995)" + noise + "15-20-58-copy.mkv", "1080");
    put(ground.root, "Heat (1995)/Heat (1995)" + noise + "19-14-40-copy.mkv", "1080");

    const Plan plan = planned(ground.on, readers()).get();

    const std::string stem = "Heat (1995)/Heat (1995)" + noise;
    const std::size_t leader = item_of(plan, pathed(stem + "15-20-58-copy.mkv"));
    const std::size_t follower = item_of(plan, pathed(stem + "19-14-40-copy.mkv"));

    SAME(plan.placements.size(), std::size_t{2});
    OUGHT(plan.clashes.empty());

    if (leader >= plan.placements.size() || follower >= plan.placements.size()) return;

    OUGHT(!plan.placements[leader].rival.has_value());
    OUGHT(has(plan.placements[leader].steps, Moved{pathed(stem + "15-20-58-copy.mkv"), pathed("Heat (1995)/Heat (1995).mkv")}));
    OUGHT(plan.placements[follower].standing == Standing::doubtful);
    SAME(plan.placements[follower].rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(plan.placements[follower].coming.has_value());

    // A file beside its copy made by the system: the word of a copy is noise too.
    const Ground copied{"twa-dwie-kopie-kopia-porzadek"};

    // Of a film's size, so that the copies of the library would find them too, were they not files
    // of one film in one folder.
    const std::string film(2u << 20, 'x');

    put(copied.root, "Heat (1995)/Heat (1995).mkv", film);
    put(copied.root, "Heat (1995)/Heat (1995) - kopia.mkv", film);

    const Plan again = planned(copied.on, readers()).get();
    const std::size_t copy = item_of(again, pathed("Heat (1995)/Heat (1995) - kopia.mkv"));

    SAME(again.placements.size(), std::size_t{2});

    if (copy < again.placements.size()) {
        SAME(again.placements[copy].rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
        OUGHT(!again.placements[copy].twin.has_value());
    }
}

// The clash window of a film and its copy in one folder says that the folder holds two files of
// the film, both in the library: this file and the other one, neither of them new.
TRIAL("Two copies: the clash window of a film and its copy in one folder says both stand there") {
    talcite::Loop loop;

    const Ground ground{"twa-dwie-kopie-szum-okno"};

    const std::string noise = " - Bajeczki24, ogl\xC4\x85" "daj za darmo_2026-11-01_";

    put(ground.root, "Heat (1995)/Heat (1995)" + noise + "15-20-58-copy.mkv", "1080");
    put(ground.root, "Heat (1995)/Heat (1995)" + noise + "19-14-40-copy.mkv", "1080");

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), planned(ground.on, readers()).get());

    modals->open(window);

    (void)top.render({{0, 0}, {120, 40}});

    // Enter on the row that waits for its answer, below the first copy's.
    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};
    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(down));
    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "holds two files"); }));

    const talcite::Snapshot asked = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(asked, "The folder \xE2\x80\x9CHeat (1995)\xE2\x80\x9D holds two files of this film"));
    OUGHT(anywhere(asked, "THIS FILE"));
    OUGHT(anywhere(asked, "THE OTHER"));
    OUGHT(!anywhere(asked, "ALSO THERE"));
    OUGHT(!anywhere(asked, "ALSO NEW"));
    OUGHT(anywhere(asked, "in the library"));
    OUGHT(anywhere(asked, "The same file: the bytes match."));
}

// Two files of one episode in a season, when tidying up: Enter on the series opens the clash
// window, which says which season holds the episode twice and names the other file, compares this
// file with the other one in their words, recommends To the trash for an identical second file,
// and Enter, which stands on it, sends the file there.
TRIAL("Two copies: the clash window of two files of one episode sends the second one to the trash") {
    talcite::Loop loop;

    const Ground ground{"twa-dwa-pliki-odcinka-okno"};

    put(ground.root, "Show (2005)/Season 01/Show S01E03 - Pilot.mkv", "1080");
    put(ground.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.mkv", "1080");

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), planned(ground.on, readers()).get());

    modals->open(window);

    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "two files of an episode: S01E03"));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "holds two files of episode"); }));

    const talcite::Snapshot asked = top.render({{0, 0}, {120, 40}});

    stdfs::path season = pathed("Show (2005)/Season 01");

    season.make_preferred();

    OUGHT(anywhere(asked, "The season \xE2\x80\x9C" + talcite::fs::to_string(season) + "\xE2\x80\x9D holds two files of episode S01E03; "
                          "the other is \xE2\x80\x9CShow S01E03 - Pilot.mkv\xE2\x80\x9D."));
    OUGHT(anywhere(asked, "THIS FILE"));
    OUGHT(anywhere(asked, "THE OTHER"));
    OUGHT(anywhere(asked, "The same file: the bytes match."));
    OUGHT(anywhere(asked, "To the trash: this file and its subtitles go to the library\xE2\x80\x99s trash"));

    OUGHT(anywhere(asked, "To the trash ] [ Replace ] [ Keep both\xE2\x80\xA6 ] [ Skip ] [ What is it\xE2\x80\xA6 ]"));

    // Enter stands on the recommendation.
    OUGHT(top.dispatch(enter));

    OUGHT(awaited(loop, [&window] { return !window->plan().placements.empty() && !window->plan().placements.front().rulings.empty(); }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));

    const Placement& one = window->plan().placements.front();

    OUGHT(has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show.2005.S01E03.720p.mkv")}));
    OUGHT(!has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show S01E03 - Pilot.mkv")}));

    // Of two files that differ, the verdict says this file and the other one, not the new one.
    const Ground apart{"twa-dwa-pliki-odcinka-okno-rozne"};

    put(apart.root, "Show (2005)/Season 01/Show S01E03 - Pilot.mkv", "1080 dluzszy");
    put(apart.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.mkv", "720");

    stdfs::last_write_time(apart.root / "Show (2005)" / "Season 01" / "Show.2005.S01E03.720p.mkv",
                           stdfs::last_write_time(apart.root / "Show (2005)" / "Season 01" / "Show S01E03 - Pilot.mkv"));

    const auto second = std::make_shared<twa::ui::ReviewDialog>(defaults(), planned(apart.on, readers()).get());

    modals->open(second);

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "This file is smaller."); }));
    OUGHT(!anywhere(top.render({{0, 0}, {120, 40}}), "The new file"));
}

// Keep the better for the rest of a series' second files, when tidying up: the same or the worse
// second file goes to the trash without asking, as To the trash would send it.
TRIAL("Two copies: keep the better sends the rest of a series' identical second files to the trash") {
    talcite::Loop loop;

    const Ground ground{"twa-dwa-pliki-odcinka-lepszy"};

    put(ground.root, "Show (2005)/Season 01/Show S01E03.mkv", "trzeci");
    put(ground.root, "Show (2005)/Season 01/Show.2005.S01E03.720p.mkv", "trzeci");
    put(ground.root, "Show (2005)/Season 01/Show S01E04.mkv", "czwarty");
    put(ground.root, "Show (2005)/Season 01/Show.2005.S01E04.720p.mkv", "czwarty");

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), planned(ground.on, readers()).get());

    modals->open(window);
    (void)top.render({{0, 0}, {120, 40}});

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "holds two files of episode S01E03"); }));

    std::vector<talcite::ui::Select*> rest;

    selects_in(*modals->current(), rest);

    OUGHT(rest.size() == 1);

    if (rest.size() != 1) return;

    rest.front()->which(2);

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&window] { return !window->plan().placements.empty() && window->plan().placements.front().rulings.size() == 2; }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));

    const Placement& one = window->plan().placements.front();

    OUGHT(has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show.2005.S01E03.720p.mkv")}));
    OUGHT(has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show.2005.S01E04.720p.mkv")}));
}

// A film the library holds twice, byte for byte, in two folders: the copy waits as a copy for the
// trash. Replace from its clash window keeps it and sends the other one to the trash in its place,
// ticked; Keep both keeps both, and nothing goes.
TRIAL("Two copies: a film held twice answers Replace and Keep both from the clash window") {
    for (const bool replacing : {true, false}) {
        const Ground ground{replacing ? "twa-kopie-zamiast" : "twa-kopie-obie"};

        const std::string bytes(2u << 20, 'x');

        put(ground.root, "Heat (1995)/Heat (1995).mkv", bytes);
        put(ground.root, "Heat kopia/Heat (1995).mkv", bytes);

        Review review{planned(ground.on, readers()).get()};

        const std::size_t copy = item_of(review.plan(), pathed("Heat kopia"));
        const std::size_t kept = item_of(review.plan(), pathed("Heat (1995)"));

        OUGHT(copy < review.plan().placements.size());
        OUGHT(kept < review.plan().placements.size());

        if (copy >= review.plan().placements.size() || kept >= review.plan().placements.size()) return;

        SAME(review.plan().placements[copy].twin, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});

        review.twinned(copy, replacing ? Twinned::replacing : Twinned::kept);

        computed(review);

        const Plan& now = review.plan();

        OUGHT(!now.placements[copy].twin.has_value());
        OUGHT(now.placements[copy].steps.empty());

        if (replacing) {
            SAME(now.placements[kept].twin, std::optional<stdfs::path>{pathed("Heat kopia/Heat (1995).mkv")});
            OUGHT(has(now.placements[kept].steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));
            OUGHT(review.ticked(kept));
        } else {
            OUGHT(!now.placements[kept].twin.has_value());
            OUGHT(!has(now.placements[kept].steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));
        }
    }
}

// When neither copy is better, the first by name goes to its place, and the other one asks.
TRIAL("Two copies: of one quality, the first by name goes to its place") {
    const Ground ground{"twa-dwie-kopie-rowne"};

    const stdfs::path first = put(ground.down, "heat.1995.a.mkv", "1080");
    const stdfs::path second = put(ground.down, "heat.1995.b.mkv", "1080");

    const Plan plan = heated(ground, {second, first});

    OUGHT(plan.clashes.empty());
    OUGHT(!plan.placements[item_of(plan, first)].rival.has_value());
    OUGHT(plan.placements[item_of(plan, second)].coming == std::optional<Coming>{Coming{first, first}});
}

// The window: the better copy comes ticked, the other one waits for its answer. Keep both ticks it,
// and the carry-out brings the better one first, so both stand in the folder, the other one under
// its label. Unticking the better one unticks the other one, which cannot go alone: a tick on it is
// refused until the better one has its tick back.
TRIAL("Two copies: keep both, carried out the better one first, and the other one goes only with it") {
    const Ground ground{"twa-dwie-kopie-obie"};

    const stdfs::path worse = put(ground.down, "heat.1995.a.mkv", "720");
    const stdfs::path better = put(ground.down, "heat.1995.b.mkv", "2160");

    Review review{heated(ground, {worse, better})};

    const std::size_t leader = item_of(review.plan(), better);
    const std::size_t follower = item_of(review.plan(), worse);

    OUGHT(review.ticked(leader));
    OUGHT(!review.ticked(follower));
    OUGHT(review.refusal(follower) == Refusal::version);
    OUGHT(row_of(review, follower).find("another version comes to the same place") != std::string::npos);

    // Unticked, the better one holds the other one back.
    OUGHT(review.tick(leader) == Refusal::none);
    OUGHT(!review.ticked(leader));

    review.versioned(follower, Rivalry::version);

    OUGHT(review.ticked(leader));
    OUGHT(review.ticked(follower));

    computed(review);

    OUGHT(row_of(review, follower).find("beside the other version") != std::string::npos);

    OUGHT(review.tick(leader) == Refusal::none);
    OUGHT(!review.ticked(follower));
    OUGHT(review.tick(follower) == Refusal::leader);
    SAME(twa::ui::refusal_said(Refusal::leader), std::string{"It goes to the same place as another version: that one needs its tick first."});
    OUGHT(review.tick(leader) == Refusal::none);
    OUGHT(review.tick(follower) == Refusal::none);

    const Plan carried_out = review.chosen(false, std::nullopt);

    OUGHT(carried_out.placements.size() == 2);
    OUGHT(carried_out.placements.front().from == better);

    const std::optional<Entry> done = carried(chronicle(ground.root), carried_out, {}, readers().xml).get();

    OUGHT(done.has_value());
    OUGHT(done->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"2160"});
    SAME(inside(ground.root / review.plan().placements[follower].suggested), std::string{"720"});
}

// Replace on a drop: the other copy goes to the place as if alone, the folder made by it, and the
// better one stays outside, as an old version would stay where it was; its row says so.
TRIAL("Two copies: replace on a drop leaves the better one outside") {
    const Ground ground{"twa-dwie-kopie-zamiast"};

    const stdfs::path worse = put(ground.down, "heat.1995.a.mkv", "720");
    const stdfs::path better = put(ground.down, "heat.1995.b.mkv", "2160");

    Review review{heated(ground, {worse, better})};

    const std::size_t leader = item_of(review.plan(), better);
    const std::size_t follower = item_of(review.plan(), worse);

    review.versioned(follower, Rivalry::replace);

    computed(review);

    const Placement& one = review.plan().placements[follower];

    OUGHT(review.plan().clashes.empty());
    OUGHT(review.plan().placements[leader].standing != Standing::clashing);
    OUGHT(one.rivalry == Rivalry::replace);
    OUGHT(has(one.steps, Made{pathed("Heat (1995)")}));
    OUGHT(has(one.steps, Brought{worse, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(!trashing(one.steps));

    OUGHT(review.replaced_by(leader) == std::optional<std::size_t>{follower});
    OUGHT(row_of(review, follower).find("in place of the other version") != std::string::npos);
    OUGHT(row_of(review, leader).find("another version takes its place") != std::string::npos);
    SAME(twa::ui::fate_of(review, leader), std::string{"stays outside the library, heat.1995.a.mkv takes its place"});
    OUGHT(twa::ui::fate_of(review, follower).starts_with(native("In place of Heat (1995)/Heat (1995).mkv, the other version stays outside the library")));

    const Plan carried_out = review.chosen(false, std::nullopt);

    OUGHT(carried_out.placements.size() == 1);
    OUGHT(carried_out.placements.front().from == worse);

    const std::optional<Entry> done = carried(chronicle(ground.root), carried_out, {}, readers().xml).get();

    OUGHT(done.has_value());
    OUGHT(done->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"720"});
    SAME(inside(better), std::string{"2160"});
}

// Tidying up two loose copies and a folder with a third: the best one goes to its place; the loose
// worse one faces it as another version, and the folder, which cannot stand beside it, finds the
// place taken on its own. Keep both carries out the better one first, though it comes later by
// name, and the other one joins it under a label.
TRIAL("Two copies: tidied up, the better one goes first and the other one joins it") {
    const Ground ground{"twa-dwie-kopie-porzadek"};

    put(ground.root, "Heat.1995.a.mkv", "720");
    put(ground.root, "Heat.1995.b.mkv", "2160");
    put(ground.root, "Heat.1995.c/heat.1995.c.mkv", "480");

    const Plan plan = planned(ground.on, readers()).get();

    const std::size_t leader = item_of(plan, pathed("Heat.1995.b.mkv"));
    const std::size_t follower = item_of(plan, pathed("Heat.1995.a.mkv"));
    const std::size_t folder = item_of(plan, pathed("Heat.1995.c"));

    OUGHT(plan.placements[leader].standing != Standing::clashing);
    OUGHT(!plan.placements[leader].rival.has_value());
    OUGHT(plan.placements[follower].standing == Standing::doubtful);
    SAME(plan.placements[follower].rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(!has(plan.placements[follower].steps, Made{pathed("Heat (1995)")}));
    OUGHT(plan.placements[folder].standing == Standing::clashing);
    OUGHT(plan.clashes.size() == 1);
    OUGHT(plan.clashes.front().from == std::vector<stdfs::path>{pathed("Heat.1995.c")});

    Review review{plan};

    review.versioned(follower, Rivalry::version);

    OUGHT(review.ticked(leader));
    OUGHT(review.ticked(follower));

    computed(review);

    const Plan carried_out = review.chosen(false, std::nullopt);

    OUGHT(carried_out.placements.size() == 2);
    OUGHT(carried_out.placements.front().from == pathed("Heat.1995.b.mkv"));

    const std::optional<Entry> done = carried(chronicle(ground.root), carried_out, {}, readers().xml).get();

    OUGHT(done.has_value());
    OUGHT(done->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"2160"});
    SAME(inside(ground.root / review.plan().placements[follower].suggested), std::string{"720"});
}

// Replace when tidying up: the other copy goes to the place as if alone, and the better one, with
// the subtitle that would follow it, goes to the library's trash where it lies, as an old version
// would; it is not carried out itself, and its row says so. Undo brings both back where they lay.
TRIAL("Two copies: replace when tidying up sends the better one to the library's trash") {
    const Ground ground{"twa-dwie-kopie-porzadek-zamiast"};

    put(ground.root, "Heat.1995.a.mkv", "720");
    put(ground.root, "Heat.1995.b.mkv", "2160");
    put(ground.root, "Heat.1995.b.pl.srt", "napisy");

    Review review{planned(ground.on, readers()).get()};

    const std::size_t leader = item_of(review.plan(), pathed("Heat.1995.b.mkv"));
    const std::size_t follower = item_of(review.plan(), pathed("Heat.1995.a.mkv"));

    review.versioned(follower, Rivalry::replace);

    OUGHT(!review.ticked(leader));
    OUGHT(review.ticked(follower));

    computed(review);

    const Placement& one = review.plan().placements[follower];

    OUGHT(has(one.steps, Trashed{pathed("Heat.1995.b.mkv")}));
    OUGHT(has(one.steps, Trashed{pathed("Heat.1995.b.pl.srt")}));
    OUGHT(has(one.steps, Made{pathed("Heat (1995)")}));
    OUGHT(has(one.steps, Moved{pathed("Heat.1995.a.mkv"), pathed("Heat (1995)/Heat (1995).mkv")}));
    OUGHT(review.plan().clashes.empty());
    SAME(twa::ui::fate_of(review, leader), std::string{"to the library's trash, Heat.1995.a.mkv takes its place"});
    OUGHT(twa::ui::fate_of(review, follower).starts_with(native("In place of Heat (1995)/Heat (1995).mkv, the other version to the library's trash")));

    // Ticked or not, the better one is carried out by the other one alone.
    OUGHT(review.tick(leader) == Refusal::none);
    OUGHT(review.ticked_many() == 1);

    const Plan carried_out = review.chosen(false, std::nullopt);

    OUGHT(carried_out.placements.size() == 1);
    OUGHT(carried_out.placements.front().from == pathed("Heat.1995.a.mkv"));

    const std::optional<Entry> done = carried(chronicle(ground.root), carried_out, {}, readers().xml).get();

    OUGHT(done.has_value());
    OUGHT(done->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"720"});
    OUGHT(!stdfs::exists(ground.root / "Heat.1995.b.mkv"));
    OUGHT(!stdfs::exists(ground.root / "Heat.1995.b.pl.srt"));

    const Plan undo = reversed(chronicle(ground.root), *done).get();

    OUGHT(carried(chronicle(ground.root), undo, {}, readers().xml).get().has_value());
    SAME(inside(ground.root / "Heat.1995.a.mkv"), std::string{"720"});
    SAME(inside(ground.root / "Heat.1995.b.mkv"), std::string{"2160"});
    SAME(inside(ground.root / "Heat.1995.b.pl.srt"), std::string{"napisy"});
}

// In the window the other copy waits for its answer; Enter opens the clash window, which says that
// the other version comes to the folder with it, from where, and what Replace does on a drop.
// Replace computes the plan anew: the row of the better copy says another version takes its place.
TRIAL("Two copies: the clash window says the other version comes with it") {
    talcite::Loop loop;

    const Ground ground{"twa-dwie-kopie-okno"};

    const stdfs::path worse = put(ground.down, "heat.1995.a.mkv", "720");
    const stdfs::path better = put(ground.down, "heat.1995.b.mkv", "2160");

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), heated(ground, {worse, better}));

    modals->open(window);

    const talcite::Snapshot seen = top.render({{0, 0}, {120, 40}});

    OUGHT(!listed(seen, "[ ]", "heat.1995.a.mkv").empty());
    OUGHT(!listed(seen, "[x]", "heat.1995.b.mkv").empty());
    OUGHT(anywhere(seen, "another version comes to the same place"));
    OUGHT(!anywhere(seen, "target taken"));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "comes to the folder"); }));

    const talcite::Snapshot asked = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(asked, "ALSO NEW"));
    OUGHT(anywhere(asked, "from twa-dwie-kopie-okno-dl"));
    OUGHT(anywhere(asked, "Heat (1995).mkv"));

    // The window is held while its button closes it, as the key path holds it in the program.
    const auto clash = modals->current()->shared_from_this();

    talcite::ui::Button* replace = button(*clash, "Replace");

    OUGHT(replace != nullptr);

    if (replace != nullptr) replace->pick();

    OUGHT(awaited(loop, [&window, &worse] {
        for (const Placement& one : window->plan().placements)
            if (one.from == worse) return one.rivalry == Rivalry::replace;

        return false;
    }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "in place of the other version"));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "another version takes its place"));
}
