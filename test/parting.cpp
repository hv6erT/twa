#include <algorithm>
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
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"

#include "xml.hpp"

#include "approvals.hpp"
#include "review.hpp"

#include "proving.hpp"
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
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

}

// Tidying up, a folder of numbered films is one series; held apart, it is a folder of films, each
// an item of its own, and the plan knows it holds the folder apart.
TRIAL("Apart: tidying up draws a folder held apart as films") {
    const stdfs::path root = nooked("twa-osobno-porzadek");

    numbered(root);

    const Plan whole = planned(shelved(root), twa::codecs::Readers{}).get();

    ought(kinds(whole) == std::vector<Kind>{Kind::series});

    const Plan apart = planned(shelved(root), twa::codecs::Readers{}, {root / "Rambo"}).get();

    ought(kinds(apart) == (std::vector<Kind>{Kind::movie, Kind::movie, Kind::movie}));
    same(slashed(apart.placements.front().from), std::string{"Rambo/Rambo 1.mkv"});
    same(apart.placements.front().recognition->identity.title, std::string{"Rambo 1"});
    ought(apart.apart.contains(root / "Rambo"));
}

// Dropping in, the same folder is one series; held apart, its films come one by one, under the
// folder they lie in.
TRIAL("Apart: a drop-in gives the films of a folder held apart, under the folder") {
    const stdfs::path root = nooked("twa-osobno-wrzut-lib");
    const stdfs::path down = nooked("twa-osobno-wrzut-dl");

    founded(shelved(root), twa::codecs::json()).get();

    numbered(down);

    const Plan whole = dropped(shelved(root), {down / "Rambo"}, root, true, twa::codecs::Readers{}).get();

    ought(kinds(whole) == std::vector<Kind>{Kind::series});

    const Plan apart = dropped(shelved(root), {down / "Rambo"}, root, true, twa::codecs::Readers{}, {down / "Rambo"}).get();

    ought(kinds(apart) == (std::vector<Kind>{Kind::movie, Kind::movie, Kind::movie}));

    for (const Placement& one : apart.placements) ought(one.container == down / "Rambo");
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

    ought(heat && ran);

    if (!heat || !ran) return;

    same(before.tick(*heat), twa::ui::Refusal::none);

    before.asked(*ran, 1, plan.placements[*ran].recognition->identity);

    Answer told;
    told.from = "Ran.1985.mkv";
    told.known = *plan.placements[*ran].recognition;

    ought(before.answered(told, 1));

    const twa::ui::Resumed held = before.resumed();

    ought(held.ticks.at("Heat.1995.mkv"));
    ought(!held.ticks.at("Ran.1985.mkv"));
    ought(held.answered.contains("Ran.1985.mkv"));
    ought(std::any_of(held.changes.begin(), held.changes.end(), [](const auto& one) { return one.first == "Heat.1995.mkv"; }));

    put(root, "Alien.1979.mkv", "alien");

    const Plan grown = with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get();

    twa::ui::Review after{grown};

    after.resume(held);

    ought(after.ticked(*after.item_of("Heat.1995.mkv")));
    ought(!after.ticked(*after.item_of("Ran.1985.mkv")));
    same(after.asking(*after.item_of("Ran.1985.mkv")), twa::ui::Asking::answered);
    same(after.asking(*after.item_of("Alien.1979.mkv")), twa::ui::Asking::none);
    ought(!after.ticked(*after.item_of("Alien.1979.mkv")));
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
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    ought(!anywhere(stage.seen(), "Separate films, not episodes"));
    ought(pressed(stage, talcite::ui::Code::escape));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    ought(anywhere(stage.seen(), "Separate films, not episodes"));

    for (int at = 0; at < 8 && !anywhere(stage.seen(), "The plan is drawn again with each film"); ++at)
        ought(pressed(stage, talcite::ui::Code::down));

    ought(anywhere(stage.seen(), "The plan is drawn again with each film"));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(held.has_value());
    ought(held == root / "Rambo");
    ought(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) == nullptr);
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

    ought(turned(loop, *one.left(), root));
    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return planning(one) != nullptr; }));

    twa::ui::ReviewDialog* first = planning(one);

    ought(first != nullptr && kinds(first->plan()) == std::vector<Kind>{Kind::series});

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr; }));

    for (int at = 0; at < 8 && !anywhere(one.render({{0, 0}, {100, 30}}), "The plan is drawn again with each film"); ++at)
        ought(pressed(one, talcite::ui::Code::down));

    ought(pressed(one, talcite::ui::Code::enter));

    ought(awaited(loop, [&one, first] { return planning(one) != nullptr && planning(one) != first; }));

    if (twa::ui::ReviewDialog* again = planning(one); again != nullptr) {
        ought(kinds(again->plan()) == (std::vector<Kind>{Kind::movie, Kind::movie, Kind::movie}));
        ought(again->plan().apart.contains(root / "Rambo"));
    }
}
