#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/inquiry.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/source.hpp"

#include "xml.hpp"

#include "approvals.hpp"
#include "review.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// A folder of numbered films held apart: "Separate films, not episodes" in the plan window, a plan
// drawn again with the folder as a folder of films, when tidying and when dropping in, and a window
// over it that takes over what the one before held.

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

// Writes a file under the root, creating its directories.
void put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

// A film library at the root, in the Jellyfin layout.
Library shelved(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// Puts three numbered films without years into the folder "Rambo" under the root.
void numbered(const stdfs::path& root) {
    for (int number = 1; number <= 3; ++number) put(root, "Rambo/Rambo " + std::to_string(number) + ".mkv", std::to_string(number));
}

// The kinds of the placements' recognitions, in their order.
std::vector<Kind> kinds(const Plan& plan) {
    std::vector<Kind> made;

    for (const Placement& one : plan.placements)
        if (one.recognition) made.push_back(one.recognition->identity.kind);

    return made;
}

// Waits until the panel stands in this folder and has listed its entries and, in a library, its
// shelf items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The plan window on top of the panels, or null.
twa::ui::ReviewDialog* planning(twa::ui::Panels& one) { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()); }

// A TMDB film candidate with the id, title and year.
Candidate film(std::string id, std::string title, int year) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// The collection of the three Rambo films, in the order of their years.
Collection rambo() {
    return Collection{"tmdb", "5039", "Rambo", {film("1368", "First Blood", 1982), film("1369", "Rambo: First Blood Part II", 1985),
                                                 film("1370", "Rambo III", 1988)}};
}

// A fake TMDB that finds no film or series and knows the Rambo collection; it counts the questions
// about collections.
class Collecting : public Source {
public:
    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The fake poses as TMDB.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Films and series, as TMDB.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series; }

    // Nothing found by title.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override { return talcite::ready(std::vector<Candidate>{}); }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Counts the question and answers with the Rambo collection.
    [[nodiscard]] talcite::Promise<std::vector<Collection>> collections(Identity, Tongue) override {
        asked.fetch_add(1);

        return talcite::ready(std::vector<Collection>{rambo()});
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override { return talcite::ready(talcite::Bytes{}); }

    std::atomic<int> asked{0};
};

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    twa::Settings settings;
    std::shared_ptr<twa::ui::ReviewDialog> window;

    // Opens the plan window for the plan.
    explicit Stage(Plan plan) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});

        window = std::make_shared<twa::ui::ReviewDialog>(settings, std::move(plan));

        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
};

}

// Tidying up, a folder of numbered films is one series; held apart, it is a folder of films, each
// an item of its own, and the plan knows it holds the folder apart.
TRIAL("Apart: tidying up draws a folder held apart as films") {
    const stdfs::path root = nooked("twa-osobno-porzadek");

    numbered(root);

    const Plan whole = planned(shelved(root), twa::codecs::Readers{}).get();

    OUGHT(kinds(whole) == std::vector<Kind>{Kind::series});

    const Plan apart = planned(shelved(root), twa::codecs::Readers{}, {root / "Rambo"}).get();

    OUGHT(kinds(apart) == (std::vector<Kind>{Kind::movie, Kind::movie, Kind::movie}));
    SAME(slashed(apart.placements.front().from), std::string{"Rambo/Rambo 1.mkv"});
    SAME(apart.placements.front().recognition->identity.title, std::string{"Rambo 1"});
    OUGHT(apart.apart.contains(root / "Rambo"));
}

// Dropping in, the same folder is one series; held apart, its films come one by one, under the
// folder they lie in.
TRIAL("Apart: a drop-in gives the films of a folder held apart, under the folder") {
    const stdfs::path root = nooked("twa-osobno-wrzut-lib");
    const stdfs::path down = nooked("twa-osobno-wrzut-dl");

    founded(shelved(root), twa::codecs::json()).get();

    numbered(down);

    const Plan whole = dropped(shelved(root), {down / "Rambo"}, root, true, twa::codecs::Readers{}).get();

    OUGHT(kinds(whole) == std::vector<Kind>{Kind::series});

    const Plan apart = dropped(shelved(root), {down / "Rambo"}, root, true, twa::codecs::Readers{}, {down / "Rambo"}).get();

    OUGHT(kinds(apart) == (std::vector<Kind>{Kind::movie, Kind::movie, Kind::movie}));

    for (const Placement& one : apart.placements) OUGHT(one.container == down / "Rambo");
}

// What a window holds goes over to a window over the plan drawn anew, by the paths of the items:
// the decisions, the ticks and the answers that came; an item the window before did not know starts
// as any item does.
TRIAL("Apart: a new window takes over the ticks, decisions and answers") {
    const stdfs::path root = nooked("twa-osobno-wznowienie");

    put(root, "Heat.1995.mkv", "heat");
    put(root, "Ran.1985.mkv", "ran");

    const Plan plan = with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get();

    twa::ui::Review before{plan};

    const std::optional<std::size_t> heat = before.item_of("Heat.1995.mkv");
    const std::optional<std::size_t> ran = before.item_of("Ran.1985.mkv");

    OUGHT(heat && ran);

    if (!heat || !ran) return;

    SAME(before.tick(*heat), twa::ui::Refusal::none);

    before.asked(*ran, 1, plan.placements[*ran].recognition->identity);

    Answer told;
    told.from = "Ran.1985.mkv";
    told.known = *plan.placements[*ran].recognition;

    OUGHT(before.answered(told, 1));

    const twa::ui::Resumed held = before.resumed();

    OUGHT(held.ticks.at("Heat.1995.mkv"));
    OUGHT(!held.ticks.at("Ran.1985.mkv"));
    OUGHT(held.answered.contains("Ran.1985.mkv"));
    OUGHT(std::any_of(held.changes.begin(), held.changes.end(), [](const auto& one) { return one.first == "Heat.1995.mkv"; }));

    put(root, "Alien.1979.mkv", "alien");

    const Plan grown = with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get();

    twa::ui::Review after{grown};

    after.resume(held);

    OUGHT(after.ticked(*after.item_of("Heat.1995.mkv")));
    OUGHT(!after.ticked(*after.item_of("Ran.1985.mkv")));
    SAME(after.asking(*after.item_of("Ran.1985.mkv")), twa::ui::Asking::answered);
    SAME(after.asking(*after.item_of("Alien.1979.mkv")), twa::ui::Asking::none);
    OUGHT(!after.ticked(*after.item_of("Alien.1979.mkv")));
}

// A series the plan made of numbered names offers "Separate films, not episodes"; taken, the window
// says which folder it holds apart (`ApartEvent`) and closes. A series with episode codes does not
// offer it.
TRIAL("Apart: the plan window offers separate films for a series of numbered names") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-osobno-okno");

    numbered(root);
    put(root, "Fargo (2014)/Fargo S01E01.mkv");

    Stage stage{with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get()};

    std::optional<stdfs::path> held;

    stage.window->keep(stage.window->on<twa::ui::ApartEvent>([&held](twa::ui::ApartEvent& what) {
        held = what.folder();

        return true;
    }));

    // Alphabetically Fargo comes first: no offer of separate films for it.
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    OUGHT(!anywhere(stage.seen(), "Separate films, not episodes"));
    OUGHT(pressed(stage, talcite::ui::Code::escape));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    OUGHT(anywhere(stage.seen(), "Separate films, not episodes"));

    for (int at = 0; at < 8 && !anywhere(stage.seen(), "The plan is drawn again with each film"); ++at)
        OUGHT(pressed(stage, talcite::ui::Code::down));

    OUGHT(anywhere(stage.seen(), "The plan is drawn again with each film"));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(held.has_value());
    OUGHT(held == root / "Rambo");
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) == nullptr);
}

// The whole way in the panels: tidying up the library, the series of numbered names, the offer
// taken in its decision window, and the plan window coming again by itself over the plan drawn
// anew, with the three films of the folder as items of their own.
TRIAL("Apart: in the panels the plan window comes again with the films") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-osobno-panele");

    founded(shelved(root), twa::codecs::json()).get();

    numbered(root);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return planning(one) != nullptr; }));

    twa::ui::ReviewDialog* first = planning(one);

    OUGHT(first != nullptr && kinds(first->plan()) == std::vector<Kind>{Kind::series});

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr; }));

    for (int at = 0; at < 8 && !anywhere(one.render({{0, 0}, {100, 30}}), "The plan is drawn again with each film"); ++at)
        OUGHT(pressed(one, talcite::ui::Code::down));

    OUGHT(pressed(one, talcite::ui::Code::enter));

    // The new window is told by its plan, not by its address: the first one is gone by then, and
    // the new one may take its place in memory (it does with libc++).
    const std::vector<Kind> films{Kind::movie, Kind::movie, Kind::movie};

    OUGHT(awaited(loop, [&one, &films] { return planning(one) != nullptr && kinds(planning(one)->plan()) == films; }));

    if (twa::ui::ReviewDialog* again = planning(one); again != nullptr) OUGHT(again->plan().apart.contains(root / "Rambo"));
}

// A series made of numbered names is asked about collections too, and the memory keeps the answer;
// a series with episode codes is not asked.
TRIAL("Apart: matching asks about collections for a series of numbered names, once") {
    const stdfs::path root = nooked("twa-osobno-kolekcje");

    numbered(root);
    put(root, "Fargo (2014)/Fargo S01E01.mkv");

    const auto source = std::make_shared<Collecting>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});
    search.tongue = Tongue{"pl-PL", "en-US"};

    const auto at = [](const Plan& plan, const std::string& from) -> const Placement* {
        for (const Placement& one : plan.placements)
            if (slashed(one.from) == from) return &one;

        return nullptr;
    };

    const Plan made = matched(planned(shelved(root), twa::codecs::Readers{}).get(), search, twa::codecs::json()).get();

    OUGHT(at(made, "Rambo") != nullptr && at(made, "Rambo")->collections == std::vector<Collection>{rambo()});
    OUGHT(at(made, "Fargo (2014)") != nullptr && at(made, "Fargo (2014)")->collections.empty());
    SAME(source->asked.load(), 1);

    const Plan again = matched(planned(shelved(root), twa::codecs::Readers{}).get(), search, twa::codecs::json()).get();

    OUGHT(at(again, "Rambo") != nullptr && at(again, "Rambo")->collections == std::vector<Collection>{rambo()});
    SAME(source->asked.load(), 1);
}

// A collection the sources found stands among the offers; taken, each video of the folder follows a
// film of it in order, as the person's decision, ticked, and the window holds the folder apart.
TRIAL("Apart: a collection among the offers gives each video its film") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-osobno-kolekcja-okno");

    numbered(root);

    Plan plan = with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get();

    plan.placements.front().collections = {rambo()};

    Stage stage{std::move(plan)};

    std::optional<twa::ui::Resumed> held;

    stage.window->keep(stage.window->on<twa::ui::ApartEvent>([&held](twa::ui::ApartEvent& what) {
        held = what.resumed();

        return true;
    }));

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(anywhere(stage.seen(), "Collection: Rambo · 3 films"));

    for (int at = 0; at < 8 && !anywhere(stage.seen(), "Each film of the folder follows a film of the collection"); ++at)
        OUGHT(pressed(stage, talcite::ui::Code::down));

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(held.has_value());

    if (!held) return;

    const auto follows = [&held](const std::string& from) -> std::string {
        for (const auto& [path, change] : held->changes)
            if (slashed(path) == from && change.chosen && *change.chosen < change.candidates.size())
                return change.candidates[*change.chosen].candidate.id;

        return {};
    };

    SAME(follows("Rambo/Rambo 1.mkv"), std::string{"1368"});
    SAME(follows("Rambo/Rambo 2.mkv"), std::string{"1369"});
    SAME(follows("Rambo/Rambo 3.mkv"), std::string{"1370"});
    OUGHT(held->ticks.at("Rambo/Rambo 2.mkv"));
}
