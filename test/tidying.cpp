#include "twa/plandialog.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/diff.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "annals.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A film recognized as the given title and year, with the given certainty and evidence.
Recognition known(std::string title, int year, Certainty certainty, std::vector<Evidence> evidence) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = certainty;
    made.evidence = std::move(evidence);

    return made;
}

// A plan with every group: two certain items (a loose film with subtitles and a film folder with
// the video inside), one to confirm, a clash, an unknown one and one in order.
Plan drawn() {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};

    Placement alien;
    alien.from = "Alien (1979).mkv";
    alien.to = "Alien (1979)";
    alien.recognition = known("Alien", 1979, Certainty::high, {Evidence::name});
    alien.steps = {Made{"Alien (1979)"}, Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"},
                   Moved{"Alien (1979).srt", "Alien (1979)/Alien (1979).srt"}};
    alien.standing = Standing::certain;

    Placement heat;
    heat.from = "Heat.1995";
    heat.to = "Heat (1995)";
    heat.recognition = known("Heat", 1995, Certainty::fair, {Evidence::folder, Evidence::nfo});
    heat.steps = {Moved{"Heat.1995", "Heat (1995)"}, Moved{"Heat (1995)/Heat.1995.mkv", "Heat (1995)/Heat (1995).mkv"}};
    heat.standing = Standing::certain;

    Placement zodiac;
    zodiac.from = "zodiac.mkv";
    zodiac.to = "Zodiac";
    zodiac.recognition = known("Zodiac", 2007, Certainty::low, {Evidence::name});
    zodiac.steps = {Made{"Zodiac"}, Moved{"zodiac.mkv", "Zodiac/Zodiac.mkv"}};
    zodiac.standing = Standing::doubtful;

    Placement gladiator;
    gladiator.from = "gladiator.mkv";
    gladiator.to = "Gladiator (2000)";
    gladiator.recognition = known("Gladiator", 2000, Certainty::high, {Evidence::name});
    gladiator.steps = {Moved{"gladiator.mkv", "Gladiator (2000)/Gladiator (2000).mkv"}};
    gladiator.standing = Standing::clashing;

    Placement stranger;
    stranger.from = "x.mkv";
    stranger.standing = Standing::unknown;

    Placement tidy;
    tidy.from = "Rocky (1976)";
    tidy.to = "Rocky (1976)";
    tidy.standing = Standing::tidy;

    made.placements = {alien, gladiator, heat, tidy, stranger, zodiac};
    made.clashes = {Clash{"Gladiator (2000)", {"gladiator.mkv", "Gladiator.mkv"}}};

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    // Opens the plan window for the plan on a 100x30 screen.
    explicit Stage(Plan plan) : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan))) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // The screen as it looks now.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

// The first button with the given label in the tree, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Turns the loop until some window is open on the screen.
bool opened(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

// Turns the loop until a window of type `T` is on top.
template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

// Turns the loop until the panel stands in the folder and has read its entries (in a library also
// its shelf items).
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The pool writes the list of libraries into the settings. The trial waits until the file has it;
// otherwise a write late by a few turns would land in the settings file of the next trial.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

}

// The plan window is a list in groups, read from the top: what waits for a decision first and open,
// what is ready folded under its heading (since something waits), the clashes open, the unknown
// folded, and the items in order as just a heading with a count. Every item says in its row what
// becomes of it and how sure the plan is, in a word. The pane below the list says what the item at
// the cursor is and how that is known; the arrow right opens a group or the files of an item.
TRIAL("Plan: the window groups items, decisions first, and the pane follows the cursor") {
    Stage stage{drawn()};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Tidy up: filmy"));
    ought(anywhere(seen, "Now"));
    ought(anywhere(seen, "After"));
    ought(anywhere(seen, "Confidence"));
    ought(anywhere(seen, "To decide: 1 of 1"));
    ought(anywhere(seen, "▸ Ready (2)"));
    ought(anywhere(seen, "▾ Target taken (1)"));
    ought(anywhere(seen, "▸ Unknown (1)"));
    ought(anywhere(seen, "In order (1)"));
    ought(anywhere(seen, "[ ] zodiac.mkv"));
    ought(anywhere(seen, "not found in the sources"));
    ought(!anywhere(seen, "[x] Alien (1979).mkv"));
    ought(anywhere(seen, "Zodiac (2007) · recognized from the file name"));
    ought(anywhere(seen, "stays where it is"));
    ought(button(*stage.window, "Carry out 2 · 1 waiting") != nullptr);

    // The confidence words in the rows: the zodiac's bare title is low, the clash's title and year
    // high.
    ought(row(seen, "[ ] zodiac.mkv").find("low") != std::string::npos);
    ought(row(seen, "gladiator.mkv").find("high") != std::string::npos);

    // Without candidates and sources the waiting item has one choice: to be entered by hand.
    ought(anywhere(seen, "· enter it yourself…"));

    // Past that choice, down to the ready group's heading, whose meaning the pane tells, and open
    // it: the two certain items, ticked.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "They go to their places when carried out."));
    ought(pressed(stage, talcite::ui::Code::right));

    const talcite::View open = stage.seen();

    ought(anywhere(open, "▾ Ready (2)"));
    ought(anywhere(open, "[x] Alien (1979).mkv"));
    ought(anywhere(open, native("[x] Heat.1995/")));
    ought(anywhere(open, native("Alien (1979)/  + subtitles")));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Alien (1979) · recognized from the file name"));
    ought(anywhere(stage.seen(), native("Goes to: Alien (1979)/Alien (1979).mkv")));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Heat (1995) · recognized from the folder name, the NFO file"));
    ought(row(stage.seen(), native("[x] Heat.1995/")).find("medium") != std::string::npos);

    ought(pressed(stage, talcite::ui::Code::right));
    ought(anywhere(stage.seen(), native("Heat.1995/Heat.1995.mkv")));
    ought(anywhere(stage.seen(), native("Heat (1995)/Heat (1995).mkv")));

    // Past the files of Heat and the clashes' heading to the clash.
    for (int step = 0; step < 4; ++step) ought(pressed(stage, talcite::ui::Code::down));

    ought(anywhere(stage.seen(), "Target taken: Gladiator (2000)"));
}

// An item waiting for a decision says in its row why it waits, not where the name on disk would
// take it: that path would look like a decision. Its choices stand open under it, each candidate
// with how well it fits, and the pane says the item stays where it is until something is ticked or
// chosen. Ticking it carries out the moves by its name, and then the pane and its files say where.
TRIAL("Plan: an item waiting says why, offers its candidates in the list, and stays until ticked") {
    Plan plan = drawn();

    Candidate first;

    first.source = "tmdb";
    first.id = "1949";
    first.card.identity.title = "Zodiac";
    first.card.identity.years.from = 2007;

    Candidate second = first;

    second.id = "2";
    second.card.identity.years.from = 1996;

    for (Placement& one : plan.placements)
        if (one.from == "zodiac.mkv") one.candidates = {Ranked{first, 0.7}, Ranked{second, 0.4}};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();
    const auto window = std::make_shared<twa::ui::PlanDialog>(std::move(plan), twa::shelf::Search{});

    top.children().add(modals);
    (void)top.render({{0, 0}, {100, 30}});
    modals->open(window);

    const talcite::View seen = top.render({{0, 0}, {100, 30}});

    ought(anywhere(seen, "To decide: 1 of 1"));
    ought(anywhere(seen, "[ ] zodiac.mkv"));
    ought(anywhere(seen, "nothing fits well"));
    ought(!anywhere(seen, native("Zodiac/Zodiac.mkv")));
    ought(!anywhere(seen, "%"));

    // The choices under the item: the candidates with how well each fits, and none of them; there is
    // no search for another title without sources.
    ought(row(seen, "○ Zodiac (2007)").find("medium") != std::string::npos);
    ought(row(seen, "○ Zodiac (1996)").find("low") != std::string::npos);
    ought(anywhere(seen, "○ none of them"));
    ought(!anywhere(seen, "another title"));

    ought(anywhere(seen, "Zodiac (2007) · recognized from the file name · candidates from TMDB: 2, none decides"));
    ought(anywhere(seen, "stays where it is"));

    // Space on the item ticks it: the moves by its name are carried out, and the pane says where.
    talcite::ui::KeyEvent space = keyed(U' ');

    ought(top.dispatch(space));

    const talcite::View ticked = top.render({{0, 0}, {100, 30}});

    ought(anywhere(ticked, "[x] zodiac.mkv"));
    ought(anywhere(ticked, native("Goes to: Zodiac/Zodiac.mkv")));

    talcite::ui::KeyEvent right{talcite::ui::Key{talcite::ui::Code::right}};

    ought(top.dispatch(right));

    ought(anywhere(top.render({{0, 0}, {100, 30}}), native("Zodiac/Zodiac.mkv")));
}

// Space ticks the item waiting for a decision (its moves by name) and unticks a ready one, the
// button counts as it goes and says what still waits, and Carry out returns a copy of the plan with
// only the ticked items, all as certain, because only certain items are executed.
TRIAL("Plan: the boxes pick items, and chosen returns the ticked ones as certain") {
    Stage stage{drawn()};

    ought(button(*stage.window, "Carry out 2 · 1 waiting") != nullptr);

    ought(pressed(stage, U' '));
    ought(button(*stage.window, "Carry out 3") != nullptr);

    // Past the waiting item's only choice, open the ready group and untick Heat.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::right));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, U' '));
    ought(button(*stage.window, "Carry out 2") != nullptr);

    ought(!stage.window->chosen().has_value());

    ought(pressed(stage, U'o'));

    const std::optional<Plan> chosen = stage.window->chosen();

    ought(chosen.has_value());
    same(chosen->placements.size(), std::size_t{2});
    same(chosen->placements[0].from, stdfs::path{"Alien (1979).mkv"});
    same(chosen->placements[1].from, stdfs::path{"zodiac.mkv"});
    ought(chosen->placements[1].standing == Standing::certain);
    ought(chosen->clashes.empty());
    same(chosen->library.root, stdfs::path{"/filmy"});
    ought(stage.modals->current() == nullptr);
}

// Minus unticks the whole group of the cursor, also folded; with nothing ticked the button is
// disabled. Esc closes without a choice.
TRIAL("Plan: nothing ticked disables the button, and Esc means no choice") {
    Stage stage{drawn()};

    // Past the waiting item's only choice to the ready group.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, U'-'));

    talcite::ui::Button* carry = button(*stage.window, "Carry out 0 · 1 waiting");

    ought(carry != nullptr && !carry->enabled());

    ought(pressed(stage, U'+'));
    ought(button(*stage.window, "Carry out 2 · 1 waiting") != nullptr);

    ought(pressed(stage, talcite::ui::Code::escape));
    ought(!stage.window->chosen().has_value());
    ought(stage.modals->current() == nullptr);
}

// Tidy up on a folder that is not a library but looks like films: Alt+T founds a library without a
// window (.twa and an entry in the list), the plan shows a loose film with subtitles, Carry out
// moves them in the pool, and a message says how much succeeded. A second time on the same folder
// everything is in order, and there is nothing to execute.
TRIAL("Tidy up: Alt+T founds a library, the plan moves the film, and a message tells the result") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(stdfs::exists(where / ".twa" / "library.json"));
    same(twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries")).size(),
         std::size_t{1});

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "Ready (1)"));
    ought(anywhere(plan, native("[x] Alien (1979).mkv")));
    ought(anywhere(plan, "Carry out 1"));

    ought(pressed(one, U'o'));

    // The result stands in the plan window itself, which stays open through the run.
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr);
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).srt"));
    ought(!stdfs::exists(where / "Alien (1979).mkv"));
    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));

    one.modals()->close();

    ought(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Alien (1979)") return true;

        return false;
    }));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View again = one.render({{0, 0}, {100, 30}});

    ought(anywhere(again, "In order (1)"));

    talcite::ui::Button* carry = button(*one.modals()->current(), "Carry out 0");

    ought(carry != nullptr && !carry->enabled());

    ought(stored(loop, settings));
}

// A library that Alt+T founds by itself stands as the first row of its plan: the cursor on it opens
// its layouts, the pane says what each does, and another layout founds the library anew and starts
// tidying up again with it, with the row still there. The first plan carried out settles the
// library, and the next tidying up has no such row.
TRIAL("Tidy up: a library founded by Alt+T offers its layout in the first row") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-uklad");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const auto* first = one.modals()->current();
    const auto screen = [&one] { return one.render({{0, 0}, {100, 30}}); };

    ought(anywhere(screen(), "▸ New library: Films"));
    ought(row(screen(), "New library: Films").find("layout: Neutral") != std::string::npos);
    ought(anywhere(screen(), native("[x] Alien (1979).mkv")));

    // Up past the group heading to the library: its layouts open under it.
    ought(pressed(one, talcite::ui::Code::up));
    ought(pressed(one, talcite::ui::Code::up));
    ought(anywhere(screen(), "▾ New library: Films"));
    ought(anywhere(screen(), "● Neutral"));
    ought(anywhere(screen(), "○ Plex"));
    ought(anywhere(screen(), "This folder became a library just now"));

    // Enter goes to the present layout, which keeps everything as it is.
    ought(pressed(one, talcite::ui::Code::enter));
    ought(anywhere(screen(), "The library keeps the layout Neutral."));
    ought(pressed(one, talcite::ui::Code::enter));
    settled(loop);
    ought(one.modals()->current() == first);
    ought(anywhere(screen(), "The library keeps the layout Neutral."));

    for (int step = 0; step < 4; ++step) ought(pressed(one, talcite::ui::Code::up));

    ought(anywhere(screen(), "Tidying up starts anew with the layout Plex."));
    ought(pressed(one, talcite::ui::Code::enter));

    // A new plan window comes with the new layout in the row.
    ought(awaited(loop, [&one] {
        const talcite::View seen = one.render({{0, 0}, {100, 30}});

        return dynamic_cast<const twa::ui::PlanDialog*>(one.modals()->current()) != nullptr &&
               row(seen, "New library: Films").find("layout: Plex") != std::string::npos && anywhere(seen, "Carry out 1");
    }));

    std::stringstream written;

    written << std::ifstream{where / ".twa" / "library.json"}.rdbuf();

    ought(written.str().find("\"plex\"") != std::string::npos);

    const std::vector<twa::shelf::Library> listed =
        twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries"));

    same(listed.size(), std::size_t{1});
    ought(listed.front().layout == twa::shelf::Layout::plex);

    ought(pressed(one, U'o'));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    one.modals()->close();
    settled(loop);

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(!anywhere(screen(), "New library"));

    one.modals()->close();
    ought(stored(loop, settings));
}

// A folder of books does not become a library: a message says that tidying up is for films and
// music for now, and nothing changes on the disk.
TRIAL("Tidy up: a folder of books gets a message, not a library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-ksiazki");

    std::error_code why;

    stdfs::create_directories(where / "Autor", why);

    std::ofstream{where / "Autor" / "Pierwsza.epub"} << "x";
    std::ofstream{where / "Autor" / "Druga.epub"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    // A message without boxes: the title on the frame, the text right below it, and no Midnight
    // Commander frame inside.
    const talcite::View told = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < told.size().high && title < 0; ++y)
        if (read(told, y).find("═ Tidy up: twa-ksiazki ═") != std::string::npos) title = y;

    ought(title > 0);
    ought(read(told, title + 1).find("Tidying up works") != std::string::npos);

    for (int y = title; y < title + 5; ++y) ought(read(told, y).find("║┌") == std::string::npos);

    ought(!stdfs::exists(where / ".twa"));
    ought(twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries")).empty());
}

// A folder of music becomes a music library, and the plan puts the tracks under names from the
// layout. The panel has no tag seam, so the album and the tracks come from the names.
TRIAL("Tidy up: a folder of music founds a music library, the plan names the tracks, and a message tells the result") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-muzyka");

    std::error_code why;

    stdfs::create_directories(where / "Band" / "Album (1999)", why);

    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.flac"} << "x";
    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.lrc"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const std::vector<twa::shelf::Library> known =
        twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries"));

    same(known.size(), std::size_t{1});

    if (!known.empty()) same(static_cast<int>(known.front().realm), static_cast<int>(Realm::music));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    // An album whose folder stays shows the folder, with its lyrics file as what it carries; the
    // renames of its tracks stand among its files.
    ought(anywhere(plan, "Ready (1)"));
    ought(anywhere(plan, native("[x] Band/Album (1999)/")));
    ought(anywhere(plan, "+ 1 file"));

    ought(pressed(one, U'o'));

    // The result stands in the plan window itself, which stays open through the run.
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr);
    ought(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.flac"));
    ought(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.lrc"));
    ought(!stdfs::exists(where / "Band" / "Album (1999)" / "1 - Song.flac"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// In Polish, Tidy up is under Alt+U and the menu says the same; Undo and Redo stay under Ctrl+Z and
// Ctrl+Y, and the help lists them.
TRIAL("Tidy up: in Polish it is under Alt+U, and the menu and help say the same") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-pl");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    const Bundled tongue{"pl-PL"};

    same(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[4].get());

        ought(wanted != nullptr);
        same(wanted->text(), std::string{"Uporządkuj..."});
        same(wanted->hint(), std::string{"Alt+U"});

        auto* recognized = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[3].get());

        ought(recognized != nullptr);
        same(recognized->text(), std::string{"Rozpoznaj jako..."});

        auto* undo = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[5].get());
        auto* redo = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[6].get());
        auto* history = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[7].get());

        ought(undo != nullptr && redo != nullptr && history != nullptr);
        same(undo->text(), std::string{"Cofnij"});
        same(undo->hint(), std::string{"Ctrl+Z"});
        same(redo->text(), std::string{"Ponów"});
        same(redo->hint(), std::string{"Ctrl+Y"});
        same(history->text(), std::string{"Historia biblioteki..."});

        ought(pressed(one, U'u', talcite::ui::Mods{.alt = true}));
        ought(showing<twa::ui::PlanDialog>(loop, one));
        ought(anywhere(one.render({{0, 0}, {100, 30}}), "Wykonaj 1"));

        one.modals()->close();

        ought(pressed(one, talcite::ui::Code::f1));
        ought(anywhere(one.render({{0, 0}, {100, 54}}), "Alt+U"));
        ought(anywhere(one.render({{0, 0}, {100, 54}}), "Uporządkowanie biblioteki"));
        ought(anywhere(one.render({{0, 0}, {100, 54}}), "Cofnięcie ostatniego porządkowania biblioteki"));
        ought(anywhere(one.render({{0, 0}, {100, 54}}), "Ponowienie tego, co cofnięto"));

        one.modals()->close();

        ought(stored(loop, settings));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// An existing library of books gets a message too, since the plan handles films and music for
// now.
TRIAL("Tidy up: a book library gets a message, not a plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-ksiazki-biblioteka");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    same(outcome(loop, twa::shelf::founded(Library{where, Layout::jellyfin, Realm::book}, twa::codecs::json())),
         std::string{});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    ought(stdfs::exists(where / "Alien (1979).mkv"));
}

TRIAL("Tidy up: aborting, and a panel outside the library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-przerwa");
    const stdfs::path aside = nooked("twa-porzadek-obok");

    std::ofstream{aside / "plik.txt"} << "x";

    for (int one = 0; one < 12; ++one) std::ofstream{where / ("Film " + std::to_string(one) + " (" + std::to_string(1970 + one) + ").mkv")} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);
    one.visit(one.right(), aside);

    ought(turned(loop, *one.left(), where));
    ought(turned(loop, *one.right(), aside));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    ought(pressed(one, U'o'));

    // Execution starts after the choices are saved to the match cache, so the plan window shows
    // its bar and Abort a moment later.
    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr && button(*one.modals()->current(), "Abort") != nullptr;
    }));

    ought(pressed(one, U'A'));

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Stopped after"); }));
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    // The panel reads through the pool: the loop turns so that any move of the panel has time to
    // arrive.
    settled(loop, 60);

    same(one.right()->where(), aside);

    ought(stored(loop, settings));
}

// Esc in the window that waits for the plan stops the planning as Cancel does: no plan window
// comes up later by itself.
TRIAL("Tidy up: Esc while the library is looked through stops it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-esc");

    for (int one = 0; one < 12; ++one) std::ofstream{where / ("Film " + std::to_string(one) + " (" + std::to_string(1970 + one) + ").mkv")} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    settled(loop, 60);

    ought(one.modals()->current() == nullptr);
    ought(stored(loop, settings));
}

// A place taken after the plan was computed skips the item, the rest goes on, and the message says
// so.
TRIAL("Tidy up: a taken place skips the item, and the message says so") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-zajete");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    ought(pressed(one, U'o'));

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Skipped 1"); }));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    ought(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// --- Undo, redo, history --------------------------------------------------------------------------

namespace {

// The XML codec backed by pugixml.
twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A Jellyfin film library at the path.
Library film(const stdfs::path& where) { return Library{where, Layout::jellyfin, Realm::film}; }

// A film library with one tidying up done without the screen.
History tidied_by_hand(const stdfs::path& where) {
    (void)founded(film(where), twa::codecs::json()).get();

    History history{where, twa::codecs::json()};

    (void)carried(history, planned(film(where), xml()).get()).get();

    return history;
}

// Turns the loop until a window is open and the screen shows the text.
bool said_in(talcite::Loop& loop, twa::ui::Panels& one, const std::string& text) {
    return awaited(loop, [&one, &text] {
        return one.modals()->current() != nullptr && anywhere(one.render({{0, 0}, {100, 30}}), text);
    });
}

// Presses Ctrl+Z.
bool undo_pressed(twa::ui::Panels& one) { return pressed(one, U'z', talcite::ui::Mods{.ctrl = true}); }

// Presses Ctrl+Y.
bool redo_pressed(twa::ui::Panels& one) { return pressed(one, U'y', talcite::ui::Mods{.ctrl = true}); }

// The item of the Command menu at the given index: 5 is Undo, 6 Redo, 7 Library history....
talcite::ui::MenuItem* commanded(twa::ui::Panels& one, std::size_t at) {
    return dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[at].get());
}

// Opens the history window from the menu, with the cursor on row `row` (counted from the newest).
bool chronicle_at(talcite::Loop& loop, twa::ui::Panels& one, int row) {
    talcite::ui::MenuItem* wanted = commanded(one, 7);

    if (wanted == nullptr) return false;

    wanted->pick();

    if (!showing<twa::ui::HistoryDialog>(loop, one)) return false;

    (void)one.render({{0, 0}, {100, 30}});

    for (int at = 0; at < row; ++at)
        if (!pressed(one, talcite::ui::Code::down)) return false;

    return true;
}

struct Chronicle : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::HistoryDialog> window;

    // Opens the history window for the entries on a 100x30 screen.
    explicit Chronicle(std::vector<Entry> entries)
        : window(std::make_shared<twa::ui::HistoryDialog>(std::move(entries), "/filmy")) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // The screen as it looks now.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

// A finished history entry with the given number, cause, steps and item boundaries.
Entry entered(std::uint64_t number, Cause cause, std::vector<Step> steps, std::vector<std::size_t> starts) {
    Entry made;

    made.number = number;
    made.cause = cause;
    made.steps = std::move(steps);
    made.starts = std::move(starts);
    made.finished = true;

    return made;
}

// Six entries: a tidying up with item boundaries (a loose film and a folder rename), an undo of the
// second item, a change outside twa, an unfinished tidying up without item boundaries, an
// unfinished redo with a take-out from the bin, and an unfinished tidying up with only a created
// folder and the boundary of an open item at the end.
std::vector<Entry> chronicled() {
    Entry undo = entered(2, Cause::undo,
                         {Moved{"Heat (1995)/Heat (1995).mkv", "Heat (1995)/heat.mkv"}, Moved{"Heat (1995)", "heat"}}, {0});

    undo.reverts = 1;

    Entry legacy = entered(4, Cause::tidy, {Moved{"a.mkv", "A.mkv"}, Moved{"b.mkv", "B.mkv"}}, {});

    legacy.finished = false;

    Entry redo = entered(5, Cause::redo,
                         {Moved{".twa/trash/2/Alien (1979)", "Alien (1979)"},
                          Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"}},
                         {0, 2});

    redo.reverts = 2;
    redo.finished = false;

    Entry open = entered(6, Cause::tidy, {Moved{"c.mkv", "C.mkv"}, Made{"Dom"}}, {0, 1, 2});

    open.finished = false;

    return {entered(1, Cause::tidy,
                    {Made{"Alien (1979)"}, Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"},
                     Moved{"Alien (1979).srt", "Alien (1979)/Alien (1979).srt"}, Moved{"heat", "Heat (1995)"},
                     Moved{"Heat (1995)/heat.mkv", "Heat (1995)/Heat (1995).mkv"}},
                    {0, 3}),
            undo,
            entered(3, Cause::outside, {Seen{Noticed::appeared, "x.mkv"}, Seen{Noticed::vanished, "y.mkv"}}, {}),
            legacy,
            redo,
            open};
}

// An undo plan with an item to undo, one that is gone, and one that is already back.
Plan retraced() {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};
    made.cause = Cause::undo;
    made.reverts = 7;

    Placement back;
    back.from = "Alien (1979)/Alien (1979).mkv";
    back.to = "Alien (1979).mkv";
    back.steps = {Moved{"Alien (1979)/Alien (1979).mkv", "Alien (1979).mkv"}};
    back.standing = Standing::certain;

    Placement gone;
    gone.from = "Heat (1995)/Heat (1995).mkv";
    gone.to = "heat.mkv";
    gone.standing = Standing::unknown;

    Placement home;
    home.from = "Rocky (1976)/Rocky (1976).mkv";
    home.to = "rocky.mkv";
    home.standing = Standing::tidy;

    made.placements = {back, gone, home};

    return made;
}

}

// The undo window is the plan window speaking in its own words: a group to undo, things that are
// gone, and things that are already back; the right side is the state after undo, the pane says
// where a thing goes back to or that it is gone, and the button says Undo. Undo recognizes nothing,
// so it has no confidence column.
TRIAL("Plan: undo speaks in its own groups, and the unknown ones are things that are gone") {
    Stage stage{retraced()};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "To undo (1)"));
    ought(anywhere(seen, "Gone (1)"));
    ought(anywhere(seen, "Already back (1)"));
    ought(anywhere(seen, "After undo"));
    ought(!anywhere(seen, "Confidence"));
    ought(anywhere(seen, "Goes back to: Alien (1979).mkv"));
    ought(button(*stage.window, "Undo 1") != nullptr);

    // The heading of the gone ones says what they are; opened, the item says it too.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "No longer on disk."));
    ought(pressed(stage, talcite::ui::Code::right));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "It is no longer on disk"));
}

// After tidying up the message offers undo: Undo entry opens the plan window with a title saying
// which entry it undoes, the items are to undo and ticked, and the pane says where a thing goes
// back to. After undo the disk is as before, the message (under the History title) offers
// nothing more, and Undo from the menu says there is nothing to undo, since an entry undone in full
// gives a plan with nothing to do.
TRIAL("Undo: the button after tidying up undoes the entry through the plan window, and then there is nothing to undo") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-przycisk");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Tidied up 1 of 1 item."));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "Skipped"));
    ought(button(*one.modals()->current(), "Undo entry") != nullptr);

    ought(pressed(one, U'U'));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "Undo entry 1: Tidy up, items: 1"));
    ought(anywhere(plan, "To undo (1)"));
    ought(anywhere(plan, "After undo"));
    ought(anywhere(plan, native("[x] Alien (1979)/Alien (1979).mkv")));
    ought(anywhere(plan, "Goes back to: Alien (1979).mkv"));
    ought(button(*one.modals()->current(), "Undo 1") != nullptr);

    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 item."));

    // The result stands in the undo window itself, and an undo offers no undo of its own.
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr);
    ought(button(*one.modals()->current(), "Undo entry") == nullptr);
    ought(stdfs::exists(where / "Alien (1979).mkv"));
    ought(stdfs::exists(where / "Alien (1979).srt"));
    ought(!stdfs::exists(where / "Alien (1979)"));

    one.modals()->close();

    ought(commanded(one, 5) != nullptr);

    commanded(one, 5)->pick();

    ought(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();

    ought(stored(loop, settings));
}

// A copy of a film already in the library waits for a decision, unticked, the pane says where the
// other copy lies, and its choice "to the library's trash" ticks it and sends it there.
TRIAL("Tidy up: a byte-for-byte copy of a film goes to the trash only when ticked") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-kopia");
    const std::string heat(1u << 20, 'h');

    stdfs::create_directories(where / "Heat (1995)");
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv", std::ios::binary} << heat;
    std::ofstream{where / "heat.1995.mkv", std::ios::binary} << heat;

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "To decide: 1 of 1"));
    ought(anywhere(plan, "[ ] heat.1995.mkv"));
    ought(anywhere(plan, "copy of Heat (1995).mkv"));
    ought(anywhere(plan, "● stays where it is"));
    ought(anywhere(plan, "○ to the library's trash"));
    ought(anywhere(plan, "Identical copy of: " + native("Heat (1995)/Heat (1995).mkv")));
    ought(!anywhere(plan, "Goes to:"));
    ought(!anywhere(plan, "Target taken"));

    // The second choice sends the copy to the trash, which ticks it.
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    const talcite::View chosen = one.render({{0, 0}, {100, 30}});

    ought(anywhere(chosen, "[x] heat.1995.mkv"));
    ought(anywhere(chosen, "● to the library's trash"));
    ought(anywhere(chosen, "To decide: 0 of 1"));
    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Tidied up 1 of 1 item."));
    ought(!stdfs::exists(where / "heat.1995.mkv"));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    ought(stdfs::exists(where / ".twa" / "trash"));

    one.modals()->close();
}

// Another version of a film whose folder already stands waits, unticked, for a choice in the list:
// skipped until then; "beside" ticks it, and carried out it stands next to the old video under a
// label.
TRIAL("Tidy up: another version of a film in its folder asks, and joins beside the old one") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-wersja");

    stdfs::create_directories(where / "Heat (1995)");
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv", std::ios::binary} << std::string(1u << 20, 'h');
    std::ofstream{where / "Heat (1995).mkv", std::ios::binary} << std::string(1u << 20, 'k');

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "To decide: 1 of 1"));
    ought(anywhere(plan, "[ ] Heat (1995).mkv"));
    ought(anywhere(plan, "another version is in the library"));
    ought(anywhere(plan, "○ beside the old one"));
    ought(anywhere(plan, "○ in place of the old one"));
    ought(anywhere(plan, "● skip"));
    ought(!anywhere(plan, "Target taken"));

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "[x] Heat (1995).mkv"); }));

    const talcite::View chosen = one.render({{0, 0}, {100, 30}});

    ought(anywhere(chosen, "beside the old one, as Heat (1995) - 2.mkv"));
    ought(anywhere(chosen, native("Beside Heat (1995)/Heat (1995).mkv as Heat (1995) - 2.mkv")));
    ought(anywhere(chosen, "● beside the old one"));
    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Tidied up 1 of 1 item."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995) - 2.mkv"));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    ought(!stdfs::exists(where / "Heat (1995).mkv"));

    one.modals()->close();
}

// A tidying up in which nothing succeeded does not offer undo, as there is nothing to undo.
TRIAL("Undo: tidying up with no effect does not offer undo") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-bez-skutku");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Skipped 1"));
    ought(button(*one.modals()->current(), "Undo entry") == nullptr);

    one.modals()->close();

    ought(stored(loop, settings));
}

// Ctrl+Z and Ctrl+Y: undo takes the latest operation, redo the undo made after the latest
// operation. A redone undo has nothing left to redo, and undoing a redo is Ctrl+Z again, and that
// undo can be redone. Taking out of the bin and putting into it is neither the place of an item nor
// a row showing the bin. A new tidying up cuts off the branch of redos, like a new change in the
// editor.
TRIAL("Undo and redo: Ctrl+Z and Ctrl+Y go through the plan window, and a new tidying up cuts off the redos") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-ponow");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 item."));
    ought(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View redo = one.render({{0, 0}, {100, 30}});

    ought(anywhere(redo, "Redo entry 2: Undid entry 1"));
    ought(anywhere(redo, "To redo (1)"));
    ought(anywhere(redo, "After redo"));
    ought(anywhere(redo, native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    ought(button(*one.modals()->current(), "Redo 1") != nullptr);

    ought(pressed(one, talcite::ui::Code::right));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), native("Alien (1979)/")));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Redid 1 of 1 item."));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View back = one.render({{0, 0}, {100, 30}});

    ought(anywhere(back, "Undo entry 3: Redid: undid entry 2"));
    ought(anywhere(back, native("[x] Alien (1979)/Alien (1979).mkv")));
    ought(anywhere(back, "Goes back to: Alien (1979).mkv"));

    ought(pressed(one, talcite::ui::Code::right));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 item."));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Redo entry 4: Undid entry 3"));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    ought(pressed(one, talcite::ui::Code::escape));

    (void)carried(history, planned(film(where), xml()).get()).get();

    ought(commanded(one, 6) != nullptr);

    commanded(one, 6)->pick();

    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    same(history.entries().get().size(), std::size_t{5});
}

// A drop from outside is an operation like tidying up: Ctrl+Z undoes it, and a drop after an undo
// cuts off the branch of redos.
TRIAL("Undo and redo: a drop is an operation") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-wrzucenie");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    const Entry first = history.entries().get().back();

    (void)carried(history, reversed(history, first).get()).get();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "wideo";

    Entry dropped;

    dropped.cause = Cause::drop;
    dropped.steps = {Moved{"heat.mkv", "Heat (1995)/Heat (1995).mkv"}};
    dropped.starts = {0};
    dropped.finished = true;

    (void)recorded(where, dropped);

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(redo_pressed(one));
    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Drop in, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// An entry that another window or computer is still carrying out is nobody else's to undo: Ctrl+Z
// says so, instead of computing a plan against a disk that is still changing.
TRIAL("Undo: an entry still being carried out elsewhere is refused") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-w-toku");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    History::Writing writing = history.opened(Cause::tidy, std::nullopt, {{Moved{"Heat (1995).mkv", "Heat.mkv"}}}).get();

    writing.started(0).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(said_in(loop, one, "Entry 2 is being carried out right now"));
}

// An undo whose only item is a clash shows in the window, so the user learns why nothing will be
// undone, instead of saying there is nothing to undo.
TRIAL("Undo: a lone clash shows in the window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-kolizja");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    (void)tidied_by_hand(where);

    std::ofstream{where / "Alien (1979).mkv"} << "ktoś inny";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Target taken (1)"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// An undo whose film changed after the tidying up shows it to confirm, unticked, and says why; Esc
// leaves it as it is.
TRIAL("Undo: a file changed since the entry waits for a confirmation in the window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-zmiana");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    (void)tidied_by_hand(where);

    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "wideo, wersja reżyserska";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View shown = one.render({{0, 0}, {100, 30}});

    ought(anywhere(shown, "To decide: 1 of 1"));
    ought(!anywhere(shown, "To undo ("));
    ought(anywhere(shown, "file changed since then"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
}

// Outside a library Ctrl+Z and Ctrl+Y do nothing, as there is no history to show.
TRIAL("Undo and redo: nothing happens outside a library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-poza");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(undo_pressed(one));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    ought(redo_pressed(one));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
    ought(!stdfs::exists(where / ".twa"));
}

// The history window: entries from the newest, each in one sentence; below them the items of the
// entry under the cursor, one row each: the name before and where it went, a film in its own folder
// as that folder, with what it carried in words; the arrow right unfolds the item's files (its move
// first: in an undo the last one; a take-out from the bin does not count), the arrow left folds
// them. An item with only a created folder shows that folder; a change outside twa says what
// happened to each thing. An entry from outside twa cannot be undone, and there is no point
// returning to the state after the newest one, so those buttons go dim. The window only picks the
// number of an entry, and the main button is Undo entry.
TRIAL("History: the window shows entries and steps, and the buttons return the chosen entry") {
    {
        Chronicle stage{chronicled()};

        const talcite::View seen = stage.seen();

        ought(anywhere(seen, "History: filmy"));
        ought(anywhere(seen, "Tidy up, items: 2 (unfinished)"));
        ought(anywhere(seen, "Redid: undid entry 2 (unfinished)"));
        ought(anywhere(seen, "Tidy up, moves: 2 (unfinished)"));
        ought(anywhere(seen, "Changes outside twa: 2"));
        ought(anywhere(seen, "Undid entry 1"));
        ought(anywhere(seen, "Tidy up, items: 2"));
        ought(anywhere(seen, "Before"));
        ought(anywhere(seen, "C.mkv"));
        ought(anywhere(seen, native("Dom/")));
        ought(anywhere(seen, "[< Undo entry >]"));

        ought(button(*stage.window, "Undo entry") != nullptr && button(*stage.window, "Undo entry")->enabled());
        ought(button(*stage.window, "Return to this state") != nullptr &&
              !button(*stage.window, "Return to this state")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(row(stage.seen(), "Alien (1979).mkv").find(native("Alien (1979)/")) != std::string::npos);
        ought(!anywhere(stage.seen(), ".twa"));
        ought(button(*stage.window, "Return to this state")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(row(stage.seen(), "a.mkv").find("A.mkv") != std::string::npos);
        ought(row(stage.seen(), "b.mkv").find("B.mkv") != std::string::npos);

        ought(pressed(stage, talcite::ui::Code::down));
        ought(row(stage.seen(), "x.mkv").find("appeared") != std::string::npos);
        ought(row(stage.seen(), "y.mkv").find("vanished") != std::string::npos);
        ought(!button(*stage.window, "Undo entry")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(row(stage.seen(), native("Heat (1995)/")).find(native("heat/")) != std::string::npos);
        ought(button(*stage.window, "Undo entry")->enabled());

        // The first tidying: a film into its folder with its subtitles, and a folder renamed. The
        // arrow right in the list of items unfolds the film's files, with the paths in full.
        ought(pressed(stage, talcite::ui::Code::down));
        ought(row(stage.seen(), "Alien (1979).mkv").find(native("Alien (1979)/  + subtitles")) != std::string::npos);
        ought(row(stage.seen(), "heat").find(native("Heat (1995)/")) != std::string::npos);
        ought(!anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        ought(pressed(stage, talcite::ui::Code::tab));
        ought(pressed(stage, talcite::ui::Code::right));
        ought(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).mkv")));
        ought(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        ought(pressed(stage, talcite::ui::Code::left));
        ought(!anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        ought(pressed(stage, talcite::ui::Code::tab));

        ought(pressed(stage, U'U'));
        same(stage.window->reverting(), std::optional<std::uint64_t>{1});
        ought(!stage.window->returning().has_value());
        ought(stage.modals->current() == nullptr);
    }

    {
        Chronicle stage{chronicled()};

        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, U'R'));
        same(stage.window->returning(), std::optional<std::uint64_t>{3});
        ought(!stage.window->reverting().has_value());
    }

    {
        Chronicle stage{chronicled()};

        ought(pressed(stage, talcite::ui::Code::escape));
        ought(!stage.window->returning().has_value());
        ought(!stage.window->reverting().has_value());
        ought(stage.modals->current() == nullptr);
    }
}

// A library without entries says there is no history yet; outside a library there is no window at
// all.
TRIAL("History: without entries a message, outside a library nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-pusta");
    const stdfs::path aside = nooked("twa-historia-obok");

    same(outcome(loop, founded(film(where), twa::codecs::json())), std::string{});

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), aside);

    ought(awaited(loop, [&one, &aside] { return one.left()->where() == aside; }));
    ought(commanded(one, 7) != nullptr);

    commanded(one, 7)->pick();
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where; }));

    commanded(one, 7)->pick();

    ought(said_in(loop, one, "No history yet."));
}

// A second Ctrl+Z reaches an earlier entry: the latest one is already undone in full, so the search
// goes on. The history window undoes the entry pointed at, even when it is not the newest, and an
// entry undone in full says there is nothing to undo.
TRIAL("Undo: a second Ctrl+Z reaches an earlier entry, and the history window undoes the one pointed at") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-dalej");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).get()).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Tidy up, items: 1"));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 item."));

    one.modals()->close();

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'U'));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// Return to this state: later entries are undone one by one from the newest, each with an entry of
// its own; undoing an undo is a redo, and a change from outside twa (here a film added before the
// second tidying up) is skipped. The window asks once; the message says which state was returned
// to, and the panel sees the new state.
TRIAL("History: returning to a state undoes later entries one by one, undos included") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-powrot");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    const Entry second = carried(history, planned(film(where), xml()).get()).get().value();

    (void)carried(history, reversed(history, second).get()).get();

    ought(stdfs::exists(where / "Heat (1995).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 3? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 3."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();

    ought(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Heat (1995)") return true;

        return false;
    }));

    ought(chronicle_at(loop, one, 4));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 3."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 1."));
    ought(stdfs::exists(where / "Heat (1995).mkv"));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    const std::vector<Entry> all = history.entries().get();

    same(all.size(), std::size_t{8});
    same(all[1].cause, Cause::outside);
    same(all[4].cause, Cause::redo);
    same(all[4].reverts, std::optional<std::uint64_t>{4});
    same(all[5].cause, Cause::undo);
    same(all[5].reverts, std::optional<std::uint64_t>{5});
    same(all[6].cause, Cause::redo);
    same(all[6].reverts, std::optional<std::uint64_t>{4});
    same(all[7].cause, Cause::undo);
    same(all[7].reverts, std::optional<std::uint64_t>{3});

    one.modals()->close();
}

// Returning does not ask when the later entries are only changes from outside twa, and No changes
// nothing. An entry that already went back by itself (here a film moved back by hand) is skipped
// instead of writing an empty entry.
TRIAL("History: returning without asking, a refusal, and an entry that is already back") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-bez-pytania");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).get()).get();

    std::error_code why;

    stdfs::rename(where / "Heat (1995)" / "Heat (1995).mkv", where / "Heat (1995).mkv", why);
    stdfs::remove(where / "Heat (1995)", why);

    ought(noticed(history).has_value());

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Back to the state after entry 3."));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "Entries to undo"));

    one.modals()->close();

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'N'));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 1."));
    same(history.entries().get().size(), std::size_t{4});

    one.modals()->close();
}

// Abort right after Yes stops the return before the first entry: nothing is undone, no empty entry
// is added to the history, and the message says how many entries were done.
TRIAL("History: aborting stops the return") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-przerwa");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).get()).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 2));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(pressed(one, U'A'));
    ought(said_in(loop, one, "Stopped after 0 of 1 entry."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    same(history.entries().get().size(), std::size_t{3});

    one.modals()->close();
}

// A clash stops the return before the entry it stands on is executed, and the message says where.
TRIAL("History: a clash stops the return, and the message says where") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-kolizja");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).get()).get();

    std::ofstream{where / "Heat (1995).mkv"} << "ktoś inny";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 2));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Stopped at entry 3: a clash at Heat (1995).mkv."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    same(history.entries().get().size(), std::size_t{3});

    one.modals()->close();
}

// A file changed since an entry stops the return before that entry, as a clash does, and the
// message names the file.
TRIAL("History: a file changed since the entry stops the return, and the message says which") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-zmiana");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).get()).get();

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "wideo, inna wersja";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 2));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Stopped at entry 3: file " + talcite::fs::to_string(stdfs::path{"Heat (1995)"} / "Heat (1995).mkv") +
                                 " changed since then."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    same(history.entries().get().size(), std::size_t{3});

    one.modals()->close();
}

// A question (F8 and others) is also a message without boxes: the title on the frame, and no
// Midnight Commander frames inside.
TRIAL("Question: the title on the frame, no boxes inside") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-f8");

    std::ofstream{where / "plik.txt"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f8));
    ought(opened(loop, one));

    const talcite::View asked = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < asked.size().high && title < 0; ++y)
        if (read(asked, y).find("═ Delete ═") != std::string::npos) title = y;

    ought(title > 0);

    for (int y = title; y < title + 5; ++y) ought(read(asked, y).find("║┌") == std::string::npos);

    // The first answer, where the focus starts, carries the mark of the default button as in a
    // form; the other answers do not.
    ought(anywhere(asked, "[< Yes >]"));
    ought(anywhere(asked, "[ No ]"));

    one.modals()->close();
    settled(loop);
}

// A Plex stall over parts gives its reason in the line under the view, after the recognition.
TRIAL("Plan: a stall over parts gives its reason in the window") {
    Plan made;

    made.library = Library{"/filmy", Layout::plex, Realm::film};

    Placement heat;
    heat.from = "Heat (1995)";
    heat.to = "Heat (1995)";
    heat.recognition = known("Heat", 1995, Certainty::high, {Evidence::folder});
    heat.standing = Standing::doubtful;
    heat.doubts = {Doubt::parts_many};

    made.placements = {heat};

    Stage stage{made};

    ought(anywhere(stage.seen(), "Plex plays at most 8 parts"));

    made.placements.front().doubts = {Doubt::parts_mixed};

    Stage mixed{made};

    ought(anywhere(mixed.seen(), "· Plex needs every part"));
}

namespace {

// A picture source for the plan window: it does not search, and it has a picture for every album
// card.
class Pictured : public twa::shelf::Source {
public:
    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Okładki"; }

    // The source's identifier.
    [[nodiscard]] std::string_view id() const override { return "okladki"; }

    // No kind suits it for searching.
    [[nodiscard]] bool suits(Kind) const override { return false; }

    // A search finds nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::ready(Card(one.card));
    }

    // The poster is empty.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    // It has a picture for every album card.
    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }
};

}

// An album in the plan window: the artist before the title, doubts from the tags, and with a
// candidate that has a picture, a box for covers instead of posters.
TRIAL("Plan: an album shows its artist and the doubts from the tags, and its pictures are covers") {
    // The window asks the source for the details of the candidate at the cursor, on the loop.
    talcite::Loop loop;

    Plan made;

    made.library = Library{"/muzyka", Layout::plex, Realm::music};

    Placement wall;
    wall.from = "pink floyd/the wall";
    wall.to = "Pink Floyd/The Wall (1979)";
    wall.steps = {Moved{wall.from, wall.to}};
    wall.recognition = known("The Wall", 1979, Certainty::low, {Evidence::tags});
    wall.recognition->identity.kind = Kind::album;
    wall.recognition->identity.by = "Pink Floyd";
    wall.standing = Standing::doubtful;
    wall.doubts = {Doubt::tags_mixed};
    wall.parts = {Part{"pink floyd/the wall/a.mp3", Identity{Kind::track, "A"}, {}},
                  Part{"pink floyd/the wall/b.mp3", Identity{Kind::track, "B"}, {}}};

    made.placements = {wall};

    // A wide window, because the sentence about an album with a doubt is longer than a hundred
    // columns.
    const auto seen_in = [](const Plan& plan, std::optional<Search> search) {
        talcite::ui::Root root;

        const auto modals = std::make_shared<talcite::ui::Modals>();
        const auto window = std::make_shared<twa::ui::PlanDialog>(plan, std::move(search));

        root.children().add(modals);
        (void)root.render({{0, 0}, {160, 30}});
        modals->open(window);

        return root.render({{0, 0}, {160, 30}});
    };

    ought(anywhere(seen_in(made, std::nullopt), "Pink Floyd — The Wall (1979)"));
    ought(anywhere(seen_in(made, std::nullopt), "· the tracks disagree on the album"));
    ought(anywhere(seen_in(made, std::nullopt), "· 2 tracks"));
    ought(!anywhere(seen_in(made, std::nullopt), "episodes"));

    // An album with clashing tracks says which place is taken, like a film, not like a series.
    {
        Plan clashing = made;

        clashing.placements.front().standing = Standing::clashing;

        ought(anywhere(seen_in(clashing, std::nullopt), "Target taken: " + native("Pink Floyd/The Wall (1979)")));
    }

    made.placements.front().doubts = {Doubt::tags_unlike};

    ought(anywhere(seen_in(made, std::nullopt), "· the tags disagree with the folder name"));

    Candidate lead;

    lead.source = "musicbrainz";
    lead.id = "f2026101";
    lead.card.identity.kind = Kind::album;
    lead.card.identity.title = "The Wall";
    lead.card.identity.by = "Pink Floyd";
    lead.card.identity.years.from = 1979;

    made.placements.front().doubts.clear();
    made.placements.front().steps.push_back(Wrote{"Pink Floyd/The Wall (1979)/album.nfo", true});
    made.placements.front().candidates = {Ranked{lead, 0.95}};
    made.placements.front().chosen = 0;
    made.placements.front().standing = Standing::certain;

    Search search;

    search.sources = {talcite::Seam<twa::shelf::Source>{std::make_shared<Pictured>()}};

    const talcite::View seen = seen_in(made, search);

    ought(anywhere(seen, "Pink Floyd — The Wall (1979) — from MusicBrainz"));
    ought(anywhere(seen, "Covers for the ticked"));
    ought(!anywhere(seen, "Posters for the ticked"));

    // An album has one NFO, so the pane gives its name, not a count as for episodes.
    ought(anywhere(seen, "· new NFO: album.nfo"));
    ought(!anywhere(seen, "NFO new:"));
}

// The plan report (for a trial run on a NAS): groups in the window's order with what they mean, each
// item from where and to where, how sure the plan is and the sentence about the recognition, and
// each step with its sign; no percentages; items in order only as a count.
TRIAL("Plan: the report says what the window says, all at once") {
    const std::string text = twa::ui::reported(drawn());

    ought(text.find("Tidy up: filmy") != std::string::npos);
    ought(text.find("To decide: 1 of 1") != std::string::npos);
    ought(text.find("Ready (2)") != std::string::npos);
    ought(text.find("They go to their places when carried out.") != std::string::npos);
    ought(text.find("Target taken (1)") != std::string::npos);
    ought(text.find("In order (1)") != std::string::npos);
    ought(text.find(talcite::fs::to_string(drawn().library.root) + "\n") != std::string::npos);
    ought(text.find("\n  Alien (1979).mkv → Alien (1979)\n") != std::string::npos);
    ought(text.find("high · Alien (1979) · recognized from the file name") != std::string::npos);
    ought(text.find("low · Zodiac (2007) · recognized from the file name") != std::string::npos);
    ought(text.find("+ Alien (1979)") != std::string::npos);
    ought(text.find(native("Alien (1979).srt → Alien (1979)/Alien (1979).srt")) != std::string::npos);
    ought(text.find("Not recognized — stays where it is") != std::string::npos);
    ought(text.find("%") == std::string::npos);

    // Groups in the window's order: to decide, ready, clashes, unknown.
    ought(text.find("To decide: 1 of 1") < text.find("Ready (2)"));
    ought(text.find("Ready (2)") < text.find("Target taken (1)"));
    ought(text.find("Target taken (1)") < text.find("Unknown (1)"));
}

// The button saves the report into .twa/reports in the library root and says where; when that is
// not possible, it says why.
TRIAL("Plan: the Report button saves the report in the library") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-raport");

    Plan made = drawn();

    made.library.root = root;

    Stage stage{made};

    talcite::ui::Button* report = button(*stage.window, "Report");

    ought(report != nullptr);

    if (report == nullptr) return;

    report->focus();

    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&] { return anywhere(stage.seen(), "Report saved:"); }));
    ought(!anywhere(stage.seen(), "Cannot save"));

    std::error_code why;

    std::vector<stdfs::path> found;

    for (const auto& one : stdfs::directory_iterator{root / ".twa" / "reports", why}) found.push_back(one.path());

    same(found.size(), std::size_t{1});

    if (found.size() == 1) {
        ought(talcite::fs::to_string(found.front().filename()).starts_with("plan-"));
        ought(talcite::fs::to_string(found.front().extension()) == ".txt");

        std::ifstream input{found.front(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        same(text, twa::ui::reported(made));
    }

    // A library that does not exist gets no report, and the window says why.
    Plan nowhere = drawn();

    nowhere.library.root = root / "plik.txt";

    std::ofstream{root / "plik.txt"} << "x";

    Stage failing{nowhere};

    talcite::ui::Button* other = button(*failing.window, "Report");

    ought(other != nullptr);

    if (other == nullptr) return;

    other->focus();

    ought(pressed(failing, talcite::ui::Code::enter));
    ought(awaited(loop, [&] { return anywhere(failing.seen(), "Cannot save the report:"); }));
}
