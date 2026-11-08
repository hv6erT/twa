#include "twa/reviewdialog.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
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
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "annals.hpp"
#include "approvals.hpp"
#include "assent.hpp"
#include "librarymenu.hpp"
#include "review.hpp"
#include "reviewrows.hpp"
#include "tal/testing.hpp"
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
    std::shared_ptr<twa::ui::ReviewDialog> window;

    // Opens the plan window for the plan on a 100x30 screen.
    explicit Stage(Plan plan) : window(std::make_shared<twa::ui::ReviewDialog>(defaults(), std::move(plan))) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // The screen as it looks now.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
};

// The first button whose text ends with `text`, or null: a recommended button carries a mark before
// its word.
talcite::ui::Button* ended(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text().ends_with(text)) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = ended(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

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

// A film library in a fresh folder, as the New library window founds it: Alt+T in a folder that is
// no library opens that window first, and the tidying up comes after.
stdfs::path library_at(std::string_view name) {
    const stdfs::path root = nooked(name);

    twa::shelf::founded(Library{root}, twa::codecs::json()).get();

    return root;
}

// Presses Create in the New library window on top. The window closes in the middle of the press,
// so it is held until the press ends, as the root holds it for a key.
bool created(twa::ui::Panels& one) {
    talcite::ui::Node* window = one.modals()->current();
    talcite::ui::Button* create = window != nullptr ? button(*window, "Create") : nullptr;

    if (create == nullptr) return false;

    const std::shared_ptr<talcite::ui::Node> kept = window->shared_from_this();

    create->pick();

    return true;
}

// Turns the loop until the panel stands in the folder and has read its entries (in a library also
// its shelf items).
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// Approves with Space the item under the cursor, or with plus the whole section, and waits until
// the window has computed it.
bool approved_by(talcite::Loop& loop, twa::ui::Panels& one, char32_t key) {
    if (!pressed(one, key)) return false;

    return awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "[x]") && !anywhere(seen, "computing");
    });
}

}

// Minus unticks the whole section of the cursor and plus ticks it again; with nothing ticked Carry
// out is disabled, and the button says what still waits for approval. Carry out returns a copy of
// the plan with only the ticked items, all as certain, because only certain items are executed.
TRIAL("Plan: minus and plus tick a section, nothing ticked disables Carry out, and the choice is the ticked") {
    Plan plan = drawn();

    for (Placement& one : plan.placements) {
        if (one.from == "Alien (1979).mkv" || one.from == "Heat.1995") one.approval = approval_of(handmade(one.recognition->identity));
        if (one.from == "Rocky (1976)") one.approval = Approval{Approval::Way::stays};
    }

    Stage stage{plan};

    OUGHT(anywhere(stage.seen(), "To approve (3) · ticked 0"));
    OUGHT(anywhere(stage.seen(), "To move (2) · ticked 2"));
    OUGHT(button(*stage.window, "Carry out 2 · 3 waiting") != nullptr);

    // To the next section, and off with it.
    OUGHT(pressed(stage, talcite::ui::Code::down, talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(stage, U'-'));

    talcite::ui::Button* carry = button(*stage.window, "Carry out 0 · 3 waiting");

    OUGHT(carry != nullptr && !carry->enabled());

    OUGHT(pressed(stage, U'+'));
    OUGHT(button(*stage.window, "Carry out 2 · 3 waiting") != nullptr);

    OUGHT(!stage.window->chosen().has_value());

    OUGHT(pressed(stage, U'o'));

    const std::optional<Plan> chosen = stage.window->chosen();

    OUGHT(chosen.has_value());

    if (!chosen) return;

    SAME(chosen->placements.size(), std::size_t{2});
    SAME(chosen->placements[0].from, stdfs::path{"Alien (1979).mkv"});
    SAME(chosen->placements[1].from, stdfs::path{"Heat.1995"});
    OUGHT(chosen->placements[1].standing == Standing::certain);
    OUGHT(chosen->clashes.empty());
    SAME(chosen->library.root, stdfs::path{"/filmy"});
    OUGHT(stage.modals->current() == nullptr);
}

// Tidy up on a folder that is not a library: Alt+T opens the New library window and writes nothing
// before Create; Create founds the library (.twa and an entry in the list) and the tidying up goes
// on. The plan shows a loose film with subtitles waiting for approval, Space approves what its name
// says, Carry out moves them in the pool with an NFO, and the window says how much succeeded. A
// second time on the same folder the film is approved and in its place, only a count, and there is
// nothing to execute.
TRIAL("Tidy up: Alt+T founds a library, the plan moves the film, and a message tells the result") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::FoundingDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "New library"));
    OUGHT(!stdfs::exists(where / ".twa"));
    OUGHT(created(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(stdfs::exists(where / ".twa" / "library.json"));
    SAME(one.libraries().size(), std::size_t{1});

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting >"));
    OUGHT(!listed(plan, "[ ]", native("Alien (1979).mkv")).empty());
    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting"));

    OUGHT(approved_by(loop, one, U' '));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Carry out 1"));
    OUGHT(pressed(one, U'o'));

    // The result stands in the plan window itself, which stays open through the run.
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).srt"));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).nfo"));
    OUGHT(!stdfs::exists(where / "Alien (1979).mkv"));
    OUGHT(stdfs::exists(where / ".twa" / "history" / "00000001.json"));

    one.modals()->close();

    OUGHT(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Alien (1979)") return true;

        return false;
    }));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot again = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(again, "Tidy and approved: 1 (hidden)"));
    OUGHT(!anywhere(again, "To approve ("));

    talcite::ui::Button* carry = button(*one.modals()->current(), "Carry out 0");

    OUGHT(carry != nullptr && !carry->enabled());
}

// A panel standing inside the library stays there after the plan: one in a folder the plan renamed
// follows it to its new name, and back to the old one when the entry is undone; one at the root
// stays at the root.
TRIAL("Tidy up: a panel inside the library stays where it stood, following a renamed folder") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-panel");

    stdfs::create_directories(where / "Heat.1995.1080p");
    std::ofstream{where / "Heat.1995.1080p" / "Heat.1995.1080p.mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);
    one.visit(one.right(), where / "Heat.1995.1080p");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, &where] { return one.right()->where() == where / "Heat.1995.1080p" && !one.right()->entries().empty(); }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(approved_by(loop, one, U' '));
    OUGHT(pressed(one, U'o'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(button(*one.modals()->current(), "Undo entry") != nullptr);

    // The window stays over the run; the panel has followed the folder meanwhile.
    OUGHT(awaited(loop, [&one, &where] { return one.right()->where() == where / "Heat (1995)"; }));
    settled(loop);
    SAME(one.right()->where(), where / "Heat (1995)");
    SAME(one.left()->where(), where);

    // Undone, the folder takes its old name back, and the panel goes with it.
    OUGHT(pressed(one, U'U'));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(pressed(one, U'U'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Undid 1 of 1 item."); }));
    OUGHT(stdfs::exists(where / "Heat.1995.1080p" / "Heat.1995.1080p.mkv"));
    OUGHT(awaited(loop, [&one, &where] { return one.right()->where() == where / "Heat.1995.1080p"; }));

    one.modals()->close();
}

// Tidy up in a folder of the library: the plan is of the whole library, but the window, titled with
// the folder, lists only what lies in it, and carries out only that; the film beside the folder
// stays as it lay.
TRIAL("Tidy up: in a folder of the library the window lists that folder, and carries out only it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-katalog");

    stdfs::create_directories(where / "Heat.1995.1080p");
    stdfs::create_directories(where / "Kolekcja");
    std::ofstream{where / "Heat.1995.1080p" / "Heat.1995.1080p.mkv"} << "wideo";
    std::ofstream{where / "Kolekcja" / "Alien.1979.1080p.mkv"} << "obcy";
    std::ofstream{where / "Kolekcja" / "Ran.1985.1080p.mkv"} << "ran";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where / "Kolekcja");
    one.visit(one.right(), where);

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "Kolekcja" && !one.left()->entries().empty(); }));
    OUGHT(turned(loop, *one.right(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(seen, "Tidy up: twa-porzadek-katalog" + std::string(1, static_cast<char>(stdfs::path::preferred_separator)) + "Kolekcja"));
    OUGHT(anywhere(seen, "Alien.1979.1080p.mkv"));
    OUGHT(anywhere(seen, "Ran.1985.1080p.mkv"));
    OUGHT(!anywhere(seen, "Heat.1995.1080p"));

    OUGHT(approved_by(loop, one, U' '));
    OUGHT(pressed(one, U'o'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
    OUGHT(stdfs::exists(where / "Heat.1995.1080p" / "Heat.1995.1080p.mkv"));
    OUGHT(stdfs::exists(where / "Kolekcja" / "Ran.1985.1080p.mkv"));

    one.modals()->close();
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

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    OUGHT(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    // A message without boxes: the title on the frame, the text right below it, and no Midnight
    // Commander frame inside.
    const talcite::Snapshot told = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < told.size().high && title < 0; ++y)
        if (read(told, y).find("═ Tidy up: twa-ksiazki ═") != std::string::npos) title = y;

    OUGHT(title > 0);
    OUGHT(read(told, title + 1).find("Tidying up works") != std::string::npos);

    for (int y = title; y < title + 5; ++y) OUGHT(read(told, y).find("║┌") == std::string::npos);

    OUGHT(!stdfs::exists(where / ".twa"));
    OUGHT(one.libraries().empty());
}

// A folder of music becomes a music library: the New library window guesses the realm from the
// files, and after Create the plan, approved, puts the tracks under names from the layout. The
// panel has no tag seam, so the album and the tracks come from the names.
TRIAL("Tidy up: a folder of music founds a music library, the plan names the tracks, and a message tells the result") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-muzyka");

    std::error_code why;

    stdfs::create_directories(where / "Band" / "Album (1999)", why);

    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.flac"} << "x";
    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.lrc"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::FoundingDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Music"));
    OUGHT(created(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const std::optional<twa::shelf::Library> known = twa::shelf::found(where, twa::codecs::json()).get();

    SAME(one.libraries().size(), std::size_t{1});

    if (known) SAME(static_cast<int>(known->realm), static_cast<int>(Realm::music));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    // An album whose folder stays shows the folder, and the pane how many tracks it carries.
    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting >"));
    OUGHT(!listed(plan, "[ ]", native("Band/Album (1999)/")).empty());
    OUGHT(anywhere(plan, "· 1 track"));

    OUGHT(approved_by(loop, one, U' '));
    OUGHT(pressed(one, U'o'));

    // The result stands in the plan window itself, which stays open through the run.
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 item."); }));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);
    OUGHT(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.flac"));
    OUGHT(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.lrc"));
    OUGHT(!stdfs::exists(where / "Band" / "Album (1999)" / "1 - Song.flac"));

    one.modals()->close();
}

// In Polish, Tidy up is under Alt+U and the Library submenu says the same; Undo and Redo stay under
// Ctrl+Z and Ctrl+Y, and the help lists them.
TRIAL("Tidy up: in Polish it is under Alt+U, and the menu and help say the same") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-pl");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    SAME(outcome(loop, twa::shelf::founded(Library{where}, twa::codecs::json())), std::string{});

    const Bundled tongue{"pl-PL"};

    SAME(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        OUGHT(turned(loop, *one.left(), where));

        talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::tidy);

        OUGHT(wanted != nullptr);
        SAME(wanted->text(), std::string{"Uporządkuj…"});
        SAME(wanted->hint(), std::string{"Alt+U"});

        talcite::ui::MenuItem* recognized = library_item(one, LibraryItem::recognize);

        OUGHT(recognized != nullptr);
        SAME(recognized->text(), std::string{"Rozpoznaj jako…"});

        talcite::ui::MenuItem* undo = library_item(one, LibraryItem::undo);
        talcite::ui::MenuItem* redo = library_item(one, LibraryItem::redo);
        talcite::ui::MenuItem* history = library_item(one, LibraryItem::history);

        OUGHT(undo != nullptr && redo != nullptr && history != nullptr);
        SAME(undo->text(), std::string{"Cofnij"});
        SAME(undo->hint(), std::string{"Ctrl+Z"});
        SAME(redo->text(), std::string{"Ponów"});
        SAME(redo->hint(), std::string{"Ctrl+Y"});
        SAME(history->text(), std::string{"Historia biblioteki…"});

        OUGHT(pressed(one, U'u', talcite::ui::Mods{.alt = true}));
        OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
        OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Wykonaj 0"));

        one.modals()->close();

        // The help's chapter of the panels, on a screen where every description stands whole on
        // the row of its key.
        OUGHT(pressed(one, talcite::ui::Code::f1));
        OUGHT(anywhere(one.render({{0, 0}, {132, 80}}), "Alt+U"));
        OUGHT(anywhere(one.render({{0, 0}, {132, 80}}), "Uporządkowanie biblioteki"));
        OUGHT(anywhere(one.render({{0, 0}, {132, 80}}), "Cofnięcie ostatniej zmiany: w bibliotece"));
        OUGHT(anywhere(one.render({{0, 0}, {132, 80}}), "Ponowienie tego, co cofnięto"));

        one.modals()->close();
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// An existing library of books gets a message too, since the plan handles films and music for
// now.
TRIAL("Tidy up: a book library gets a message, not a plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-ksiazki-biblioteka");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    SAME(outcome(loop, twa::shelf::founded(Library{where, Layout::jellyfin, Realm::book}, twa::codecs::json())),
         std::string{});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    OUGHT(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    OUGHT(stdfs::exists(where / "Alien (1979).mkv"));
}

TRIAL("Tidy up: aborting, and a panel outside the library") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-przerwa");
    const stdfs::path aside = nooked("twa-porzadek-obok");

    std::ofstream{aside / "plik.txt"} << "x";

    for (int one = 0; one < 12; ++one) std::ofstream{where / ("Film " + std::to_string(one) + " (" + std::to_string(1970 + one) + ").mkv")} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);
    one.visit(one.right(), aside);

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(turned(loop, *one.right(), aside));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    // Plus approves the whole section. Carry out closes the window, and the run starts in the queue
    // at once; Cancel from the keyboard stops it before its first item.
    OUGHT(approved_by(loop, one, U'+'));
    OUGHT(pressed(one, U'o'));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Stopped after"); }));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    // The panel reads through the pool: the loop turns so that any move of the panel has time to
    // arrive.
    settled(loop, 60);

    SAME(one.right()->where(), aside);
}

namespace {

// A film library of twelve loose films with the left panel in it. A looking through it ends only
// once the loop turns, since its end comes back to the loop's thread, so keys pressed right after
// Alt+T find it still running.
stdfs::path filmed(talcite::Loop& loop, twa::ui::Panels& one, std::string_view name) {
    const stdfs::path where = library_at(name);

    for (int at = 0; at < 12; ++at)
        std::ofstream{where / ("Film " + std::to_string(at) + " (" + std::to_string(1970 + at) + ").mkv")} << "x";

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    return where;
}

// The cell where the text starts on the screen: its row and its column, counted in characters, not
// in bytes, since the hint line holds an ellipsis before Cancel. A row of -1 when it is nowhere.
talcite::ui::Spot spot_of(const talcite::Snapshot& seen, std::string_view said) {
    for (int y = 0; y < seen.size().high; ++y) {
        const std::string line = read(seen, y);
        const std::size_t at = line.find(said);

        if (at == std::string::npos) continue;

        const int x = static_cast<int>(std::count_if(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(at), [](char each) {
            return (static_cast<unsigned char>(each) & 0xC0U) != 0x80U;
        }));

        return {x, y};
    }

    return {0, -1};
}

}

// Tidying up looks through the library in the background: no window covers the panels, the hint
// line shows the looking with Cancel beside its bar, the panel takes keys meanwhile, and the plan
// window comes by itself once the plan is ready. The hint line then says nothing more of it.
TRIAL("Tidy up: the library is looked through in the background, and the plan window comes by itself") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    (void)filmed(loop, one, "twa-porzadek-w-tle");

    one.left()->table()->which(0);

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(one.modals()->current() == nullptr);

    const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(seen, "Looking through twa-porzadek-w-tle…"));
    OUGHT(anywhere(seen, "[Cancel]"));

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(one.left()->table()->which() == std::optional<std::size_t>{1});

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Looking through"));

    one.modals()->close();
}

// Cancel beside the bar of a looking stops it, and no plan window comes of it later; Ctrl+X C does
// the same from the keyboard. The looking is free again afterwards.
TRIAL("Tidy up: Cancel beside the bar of the looking stops it, and so does its key") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    (void)filmed(loop, one, "twa-porzadek-anuluj");

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    const talcite::ui::Spot at = spot_of(one.render({{0, 0}, {100, 30}}), "[Cancel]");

    OUGHT(at.y >= 0);

    talcite::ui::ClickEvent click{{at.x + 1, at.y}, talcite::ui::Mouse::left};

    OUGHT(one.dispatch(click));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Looking through"));

    settled(loop, 60);

    OUGHT(one.modals()->current() == nullptr);

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Looking through"));
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Looking through"));

    settled(loop, 60);

    OUGHT(one.modals()->current() == nullptr);

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    one.modals()->close();
}

// A second looking through the library while one runs breaks nothing off: Ctrl+Z is refused, the
// hint line says what runs, beside its bar and Cancel, and only the plan window of the tidying up
// comes.
TRIAL("Tidy up: a second looking while one runs is refused, and the hint line says so") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    (void)filmed(loop, one, "twa-porzadek-zajety");

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Still looking through twa-porzadek-zajety."));

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    one.modals()->close();

    settled(loop, 60);

    OUGHT(one.modals()->current() == nullptr);
}

// The history window reads the history on its own, so opening it while the library is looked
// through breaks the looking off no more: both windows come.
TRIAL("Tidy up: the history window breaks off no looking") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    (void)filmed(loop, one, "twa-porzadek-historia");

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    talcite::ui::MenuItem* history = library_item(one, LibraryItem::history);

    OUGHT(history != nullptr && history->enabled());

    if (history == nullptr) return;

    history->pick();

    bool planned = false;
    bool told = false;

    for (int round = 0; round < 2; ++round) {
        OUGHT(opened(loop, one));

        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        planned = planned || dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr;
        told = told || anywhere(seen, "No history yet.");

        one.modals()->close();
    }

    OUGHT(planned);
    OUGHT(told);
}

// The plan window comes by itself, so it does not take a key meant for something else: for a
// moment after the first frame that shows it, keys go nowhere. A window that came while nothing was
// drawn (the person in the editor) still waits once it is seen.
TRIAL("Tidy up: the plan window holds its answers for a moment after it is first shown") {
    twa::Settings settings;

    settings.set("panel", "guard", 300);

    talcite::Loop loop;

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    (void)filmed(loop, one, "twa-porzadek-oslona");

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    std::this_thread::sleep_for(std::chrono::milliseconds{400});

    OUGHT(one.withholding());

    (void)one.render({{0, 0}, {100, 30}});

    (void)pressed(one, talcite::ui::Code::escape);

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);

    OUGHT(awaited(loop, [&one] { return !one.withholding(); }));

    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.modals()->current() == nullptr);
}

// A place taken after the plan was approved and computed skips the item, the rest goes on, and the
// message says so.
TRIAL("Tidy up: a taken place skips the item, and the message says so") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-zajete");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(approved_by(loop, one, U'+'));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    OUGHT(pressed(one, U'o'));

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Skipped 1"); }));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();
}

// --- Undo, redo, history --------------------------------------------------------------------------

namespace {

// The XML codec backed by pugixml.
twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A Jellyfin film library at the path.
Library film(const stdfs::path& where) { return Library{where, Layout::jellyfin, Realm::film}; }

// The library at the path tidied up without the screen, everything approved as recognized, without
// NFO files, so the moves alone change the disk.
Plan approved_plan(const stdfs::path& where) {
    Library quiet = film(where);

    quiet.described = false;

    return approving(planned(quiet, xml()).get());
}

// A film library with one tidying up done without the screen.
History tidied_by_hand(const stdfs::path& where) {
    (void)founded(film(where), twa::codecs::json()).get();

    History history{where, twa::codecs::json()};

    (void)carried(history, approved_plan(where)).get();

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

// Opens the history window from the menu, with the cursor on row `row` (counted from the newest).
bool chronicle_at(talcite::Loop& loop, twa::ui::Panels& one, int row) {
    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::history);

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
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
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

    const talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "To undo (1)"));
    OUGHT(anywhere(seen, "Gone (1)"));
    OUGHT(anywhere(seen, "Already back (1)"));
    OUGHT(anywhere(seen, "After undo"));
    OUGHT(!anywhere(seen, "Confidence"));
    OUGHT(anywhere(seen, "Goes back to: Alien (1979).mkv"));
    OUGHT(button(*stage.window, "Undo 1") != nullptr);

    // Down, past the heading, the item that is gone says so.
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "It is no longer on disk"));
}

// After tidying up the message offers undo: Undo entry opens the plan window with a title saying
// which entry it undoes, the items are to undo and ticked, and the pane says where a thing goes
// back to. After undo the disk is as before, the message (under the History title) offers
// nothing more, and Undo from the menu says there is nothing to undo, since an entry undone in full
// gives a plan with nothing to do.
TRIAL("Undo: the button after tidying up undoes the entry through the plan window, and then there is nothing to undo") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-cofnij-przycisk");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(approved_by(loop, one, U' '));
    OUGHT(pressed(one, U'o'));
    OUGHT(said_in(loop, one, "Tidied up 1 of 1 item."));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Skipped"));
    OUGHT(button(*one.modals()->current(), "Undo entry") != nullptr);

    OUGHT(pressed(one, U'U'));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Undo entry 1: Tidy up, items: 1"));
    OUGHT(!anywhere(plan, "To undo ("));
    OUGHT(anywhere(plan, "After undo"));
    OUGHT(!listed(plan, "[x]", native("Alien (1979)/Alien (1979).mkv")).empty());
    OUGHT(anywhere(plan, "Goes back to: Alien (1979).mkv"));
    OUGHT(button(*one.modals()->current(), "Undo 1") != nullptr);

    OUGHT(pressed(one, U'U'));
    OUGHT(said_in(loop, one, "Undid 1 of 1 item."));

    // The result stands in the undo window itself, and an undo offers no undo of its own.
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);
    OUGHT(button(*one.modals()->current(), "Undo entry") == nullptr);
    OUGHT(stdfs::exists(where / "Alien (1979).mkv"));
    OUGHT(stdfs::exists(where / "Alien (1979).srt"));
    OUGHT(!stdfs::exists(where / "Alien (1979)"));

    one.modals()->close();

    OUGHT(library_item(one, LibraryItem::undo) != nullptr);

    library_item(one, LibraryItem::undo)->pick();

    OUGHT(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();
}

// A copy of a film already in the library waits for a decision, unticked, the pane says where the
// other copy lies, and Enter opens the window of the clash about the copy, which recommends the
// trash for the same bytes: "To the trash" ticks it and sends it there.
TRIAL("Tidy up: a byte-for-byte copy of a film goes to the trash only when ticked") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-kopia");
    const std::string heat(1u << 20, 'h');

    stdfs::create_directories(where / "Heat (1995)");
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv", std::ios::binary} << heat;
    std::ofstream{where / "heat.1995.mkv", std::ios::binary} << heat;

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    // Past the film in its folder to the copy.
    (void)one.render({{0, 0}, {100, 30}});
    OUGHT(pressed(one, talcite::ui::Code::down));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Carry out 0 · 2 waiting >"));
    OUGHT(!listed(plan, "[ ]", "heat.1995.mkv").empty());
    OUGHT(anywhere(plan, "copy of " + native("Heat (1995)/Heat (1995).mkv")));
    OUGHT(anywhere(plan, "Identical copy of: " + native("Heat (1995)/Heat (1995).mkv")));
    OUGHT(!anywhere(plan, "Goes to:"));
    OUGHT(!anywhere(plan, "target taken"));

    // Enter asks; to the trash ticks it.
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(said_in(loop, one, "This film lies in the library a second time"));
    OUGHT(said_in(loop, one, "The same file: the bytes match."));

    // The window is held while its button closes it, as the key path holds it in the program. The
    // recommended button carries a mark before its word.
    const auto asked = one.modals()->current()->shared_from_this();
    talcite::ui::Button* trash = ended(*asked, "To the trash");

    OUGHT(trash != nullptr);

    if (trash != nullptr) trash->pick();

    const talcite::Snapshot chosen = one.render({{0, 0}, {100, 30}});

    OUGHT(!listed(chosen, "[x]", "heat.1995.mkv").empty());
    OUGHT(anywhere(chosen, "Carry out 1 · 1 waiting >"));
    OUGHT(pressed(one, U'o'));
    OUGHT(said_in(loop, one, "Tidied up 1 of 1 item."));
    OUGHT(!stdfs::exists(where / "heat.1995.mkv"));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(stdfs::exists(where / ".twa" / "trash"));

    one.modals()->close();
}

// Another version of a film whose folder already stands waits, unticked, for an answer: skipped
// until then; Enter opens the clash window, Keep both ticks it, and carried out it stands next to
// the old video under a label.
TRIAL("Tidy up: another version of a film in its folder asks, and joins beside the old one") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-porzadek-wersja");

    stdfs::create_directories(where / "Heat (1995)");
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv", std::ios::binary} << std::string(1u << 20, 'h');
    std::ofstream{where / "Heat (1995).mkv", std::ios::binary} << std::string(1u << 20, 'k');

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    // Past the folder to the loose version.
    (void)one.render({{0, 0}, {100, 30}});
    OUGHT(pressed(one, talcite::ui::Code::down));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Carry out 0 · 2 waiting >"));
    OUGHT(!listed(plan, "[ ]", "Heat (1995).mkv").empty());
    OUGHT(anywhere(plan, "Another version is there: Enter says what to do with it."));
    OUGHT(!anywhere(plan, "target taken"));

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(said_in(loop, one, "already holds another version of this film"));

    // The window is held while its button closes it, as the key path holds it in the program. Keep
    // both… opens the names, and Keep both keeps the proposal.
    const auto asked = one.modals()->current()->shared_from_this();

    for (const char* each : {"Keep both…", "Keep both"}) {
        talcite::ui::Button* beside = button(*asked, each);

        OUGHT(beside != nullptr);

        if (beside != nullptr) beside->pick();
    }

    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return !listed(seen, "[x]", "Heat (1995).mkv").empty() && !anywhere(seen, "computing");
    }));

    const talcite::Snapshot chosen = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(chosen, "beside the old one"));
    OUGHT(anywhere(chosen, native("Beside Heat (1995)/Heat (1995).mkv as Heat (1995) - 2.mkv")));
    OUGHT(pressed(one, U'o'));
    OUGHT(said_in(loop, one, "Tidied up 1 of 1 item."));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995) - 2.mkv"));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(!stdfs::exists(where / "Heat (1995).mkv"));

    one.modals()->close();
}

// A tidying up in which nothing succeeded does not offer undo, as there is nothing to undo.
TRIAL("Undo: tidying up with no effect does not offer undo") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-cofnij-bez-skutku");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(approved_by(loop, one, U' '));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    OUGHT(pressed(one, U'o'));
    OUGHT(said_in(loop, one, "Skipped 1"));
    OUGHT(button(*one.modals()->current(), "Undo entry") == nullptr);

    one.modals()->close();
}

// Ctrl+Z and Ctrl+Y: undo takes the latest operation, redo the undo made after the latest
// operation. A redone undo has nothing left to redo, and undoing a redo is Ctrl+Z again, and that
// undo can be redone. Taking out of the bin and putting into it is neither the place of an item nor
// a row showing the bin. A new tidying up cuts off the branch of redos, like a new change in the
// editor.
TRIAL("Undo and redo: Ctrl+Z and Ctrl+Y go through the plan window, and a new tidying up cuts off the redos") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-ponow");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    OUGHT(pressed(one, U'U'));
    OUGHT(said_in(loop, one, "Undid 1 of 1 item."));
    OUGHT(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();

    OUGHT(redo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot redo = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(redo, "Redo entry 2: Undid entry 1"));
    OUGHT(!anywhere(redo, "To redo ("));
    OUGHT(anywhere(redo, "After redo"));
    OUGHT(anywhere(redo, native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    OUGHT(button(*one.modals()->current(), "Redo 1") != nullptr);

    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Redid 1 of 1 item."));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    one.modals()->close();

    OUGHT(redo_pressed(one));
    OUGHT(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot back = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(back, "Undo entry 3: Redid what entry 2 undid"));
    OUGHT(!listed(back, "[x]", native("Alien (1979)/Alien (1979).mkv")).empty());
    OUGHT(anywhere(back, "Goes back to: Alien (1979).mkv"));

    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    OUGHT(pressed(one, U'U'));
    OUGHT(said_in(loop, one, "Undid 1 of 1 item."));

    one.modals()->close();

    OUGHT(redo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Redo entry 4: Undid entry 3"));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    OUGHT(pressed(one, talcite::ui::Code::escape));

    (void)carried(history, approved_plan(where)).get();

    OUGHT(library_item(one, LibraryItem::redo) != nullptr);

    library_item(one, LibraryItem::redo)->pick();

    OUGHT(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    SAME(history.entries().get().size(), std::size_t{5});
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

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(redo_pressed(one));
    OUGHT(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Drop in, items: 1"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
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

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(undo_pressed(one));
    OUGHT(said_in(loop, one, "Entry 2 is being carried out right now"));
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

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "target taken: "));
    OUGHT(pressed(one, talcite::ui::Code::escape));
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

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

    OUGHT(!anywhere(shown, "To undo ("));
    OUGHT(!listed(shown, "[ ]", native("Alien (1979)/Alien (1979).mkv")).empty());
    OUGHT(anywhere(shown, "file changed since then"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
}

// Outside a library Ctrl+Z and Ctrl+Y do nothing, as there is no history to show.
TRIAL("Undo and redo: nothing happens outside a library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-poza");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(undo_pressed(one));
    settled(loop, 40);
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(redo_pressed(one));
    settled(loop, 40);
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(!stdfs::exists(where / ".twa"));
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

        const talcite::Snapshot seen = stage.seen();

        OUGHT(anywhere(seen, "History: filmy"));
        OUGHT(anywhere(seen, "Tidy up, items: 2 (unfinished)"));
        OUGHT(anywhere(seen, "Redid what entry 2 undid (unfinished)"));
        OUGHT(anywhere(seen, "Tidy up, moves: 2 (unfinished)"));
        OUGHT(anywhere(seen, "Changes outside twa: 2"));
        OUGHT(anywhere(seen, "Undid entry 1"));
        OUGHT(anywhere(seen, "Tidy up, items: 2"));
        OUGHT(anywhere(seen, "Before"));
        OUGHT(anywhere(seen, "C.mkv"));
        OUGHT(anywhere(seen, native("Dom/")));
        OUGHT(anywhere(seen, "[< Undo entry >]"));

        OUGHT(button(*stage.window, "Undo entry") != nullptr && button(*stage.window, "Undo entry")->enabled());
        OUGHT(button(*stage.window, "Return to this state") != nullptr &&
              !button(*stage.window, "Return to this state")->enabled());

        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(row(stage.seen(), "Alien (1979).mkv").find(native("Alien (1979)/")) != std::string::npos);
        OUGHT(!anywhere(stage.seen(), ".twa"));
        OUGHT(button(*stage.window, "Return to this state")->enabled());

        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(row(stage.seen(), "a.mkv").find("A.mkv") != std::string::npos);
        OUGHT(row(stage.seen(), "b.mkv").find("B.mkv") != std::string::npos);

        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(row(stage.seen(), "x.mkv").find("appeared") != std::string::npos);
        OUGHT(row(stage.seen(), "y.mkv").find("vanished") != std::string::npos);
        OUGHT(!button(*stage.window, "Undo entry")->enabled());

        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(row(stage.seen(), native("Heat (1995)/")).find(native("heat/")) != std::string::npos);
        OUGHT(button(*stage.window, "Undo entry")->enabled());

        // The first tidying: a film into its folder with its subtitles, and a folder renamed. The
        // arrow right in the list of items unfolds the film's files, with the paths in full.
        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(row(stage.seen(), "Alien (1979).mkv").find(native("Alien (1979)/  + subtitles")) != std::string::npos);
        OUGHT(row(stage.seen(), "heat").find(native("Heat (1995)/")) != std::string::npos);
        OUGHT(!anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        OUGHT(pressed(stage, talcite::ui::Code::tab));
        OUGHT(pressed(stage, talcite::ui::Code::right));
        OUGHT(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).mkv")));
        OUGHT(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        OUGHT(pressed(stage, talcite::ui::Code::left));
        OUGHT(!anywhere(stage.seen(), native("Alien (1979)/Alien (1979).srt")));

        OUGHT(pressed(stage, talcite::ui::Code::tab));

        OUGHT(pressed(stage, U'U'));
        SAME(stage.window->reverting(), std::optional<std::uint64_t>{1});
        OUGHT(!stage.window->returning().has_value());
        OUGHT(stage.modals->current() == nullptr);
    }

    {
        Chronicle stage{chronicled()};

        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(pressed(stage, talcite::ui::Code::down));
        OUGHT(pressed(stage, U'R'));
        SAME(stage.window->returning(), std::optional<std::uint64_t>{3});
        OUGHT(!stage.window->reverting().has_value());
    }

    {
        Chronicle stage{chronicled()};

        OUGHT(pressed(stage, talcite::ui::Code::escape));
        OUGHT(!stage.window->returning().has_value());
        OUGHT(!stage.window->reverting().has_value());
        OUGHT(stage.modals->current() == nullptr);
    }
}

// A library without entries says there is no history yet; outside a library there is no window at
// all.
TRIAL("History: without entries a message, outside a library nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-pusta");
    const stdfs::path aside = nooked("twa-historia-obok");

    SAME(outcome(loop, founded(film(where), twa::codecs::json())), std::string{});

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one.left()->where() == aside; }));
    OUGHT(library_item(one, LibraryItem::history) != nullptr);

    library_item(one, LibraryItem::history)->pick();
    settled(loop, 40);
    OUGHT(one.modals()->current() == nullptr);

    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where; }));

    library_item(one, LibraryItem::history)->pick();

    OUGHT(said_in(loop, one, "No history yet."));
}

// A second Ctrl+Z reaches an earlier entry: the latest one is already undone in full, so the search
// goes on. The history window undoes the entry pointed at, even when it is not the newest, and an
// entry undone in full says there is nothing to undo.
TRIAL("Undo: a second Ctrl+Z reaches an earlier entry, and the history window undoes the one pointed at") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-dalej");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, approved_plan(where)).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Tidy up, items: 1"));
    OUGHT(pressed(one, U'U'));
    OUGHT(said_in(loop, one, "Undid 1 of 1 item."));

    one.modals()->close();

    OUGHT(chronicle_at(loop, one, 1));
    OUGHT(pressed(one, U'U'));
    OUGHT(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();

    OUGHT(chronicle_at(loop, one, 3));
    OUGHT(pressed(one, U'U'));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(undo_pressed(one));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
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

    const Entry second = carried(history, approved_plan(where)).get().value();

    (void)carried(history, reversed(history, second).get()).get();

    OUGHT(stdfs::exists(where / "Heat (1995).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(chronicle_at(loop, one, 1));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 3? Entries to undo: 1."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(said_in(loop, one, "Back to the state after entry 3."));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();

    OUGHT(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Heat (1995)") return true;

        return false;
    }));

    OUGHT(chronicle_at(loop, one, 4));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 3."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(said_in(loop, one, "Back to the state after entry 1."));
    OUGHT(stdfs::exists(where / "Heat (1995).mkv"));
    OUGHT(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    const std::vector<Entry> all = history.entries().get();

    SAME(all.size(), std::size_t{8});
    SAME(all[1].cause, Cause::outside);
    SAME(all[4].cause, Cause::redo);
    SAME(all[4].reverts, std::optional<std::uint64_t>{4});
    SAME(all[5].cause, Cause::undo);
    SAME(all[5].reverts, std::optional<std::uint64_t>{5});
    SAME(all[6].cause, Cause::redo);
    SAME(all[6].reverts, std::optional<std::uint64_t>{4});
    SAME(all[7].cause, Cause::undo);
    SAME(all[7].reverts, std::optional<std::uint64_t>{3});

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

    (void)carried(history, approved_plan(where)).get();

    std::error_code why;

    stdfs::rename(where / "Heat (1995)" / "Heat (1995).mkv", where / "Heat (1995).mkv", why);
    stdfs::remove(where / "Heat (1995)", why);

    OUGHT(noticed(history).has_value());

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(chronicle_at(loop, one, 1));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Back to the state after entry 3."));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Entries to undo"));

    one.modals()->close();

    OUGHT(chronicle_at(loop, one, 3));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    OUGHT(pressed(one, U'N'));
    settled(loop, 40);
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(chronicle_at(loop, one, 3));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(said_in(loop, one, "Back to the state after entry 1."));
    SAME(history.entries().get().size(), std::size_t{4});

    one.modals()->close();
}

// Cancel right after Yes stops the return before the first entry: nothing is undone, no empty entry
// is added to the history, and the message says how many entries were done. The return runs in the
// queue, with the entry it undoes in the hint line.
TRIAL("History: Cancel stops the return") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-przerwa");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, approved_plan(where)).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(chronicle_at(loop, one, 2));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Returning: entry 1 of 1"));
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));
    OUGHT(said_in(loop, one, "Stopped after 0 of 1 entry."));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    SAME(history.entries().get().size(), std::size_t{3});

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

    (void)carried(history, approved_plan(where)).get();

    std::ofstream{where / "Heat (1995).mkv"} << "ktoś inny";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(chronicle_at(loop, one, 2));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(said_in(loop, one, "Stopped at entry 3: a clash at Heat (1995).mkv."));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    SAME(history.entries().get().size(), std::size_t{3});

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

    (void)carried(history, approved_plan(where)).get();

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "wideo, inna wersja";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(chronicle_at(loop, one, 2));
    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    OUGHT(pressed(one, U'Y'));
    OUGHT(said_in(loop, one, "Stopped at entry 3: file " + talcite::fs::to_string(stdfs::path{"Heat (1995)"} / "Heat (1995).mkv") +
                                 " changed since then."));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    SAME(history.entries().get().size(), std::size_t{3});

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

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f8));
    OUGHT(opened(loop, one));

    const talcite::Snapshot asked = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < asked.size().high && title < 0; ++y)
        if (read(asked, y).find("═ Delete ═") != std::string::npos) title = y;

    OUGHT(title > 0);

    for (int y = title; y < title + 5; ++y) OUGHT(read(asked, y).find("║┌") == std::string::npos);

    // The first answer, where the focus starts, carries the mark of the default button as in a
    // form; the other answers do not.
    OUGHT(anywhere(asked, "[< Yes >]"));
    OUGHT(anywhere(asked, "[ No ]"));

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

    OUGHT(anywhere(stage.seen(), "Plex plays at most 8 parts"));

    made.placements.front().doubts = {Doubt::parts_mixed};

    Stage mixed{made};

    OUGHT(anywhere(mixed.seen(), "· Plex needs every part"));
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
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // The poster is empty.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    // It has a picture for every album card.
    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }
};

}

// An album in the plan window: the artist before the title, doubts from the tags, its tracks
// counted, and once approved its one NFO by name.
TRIAL("Plan: an album shows its artist, the doubts from the tags and its one NFO") {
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
        const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), plan, std::move(search));

        root.children().add(modals);
        (void)root.render({{0, 0}, {160, 30}});
        modals->open(window);

        return root.render({{0, 0}, {160, 30}});
    };

    OUGHT(anywhere(seen_in(made, std::nullopt), "Pink Floyd — The Wall (1979)"));
    OUGHT(anywhere(seen_in(made, std::nullopt), "· the tracks disagree on the album"));
    OUGHT(anywhere(seen_in(made, std::nullopt), "· 2 tracks"));
    OUGHT(!anywhere(seen_in(made, std::nullopt), "episodes"));

    // An album with clashing tracks says which place is taken, like a film, not like a series.
    {
        Plan clashing = made;

        clashing.placements.front().standing = Standing::clashing;

        OUGHT(anywhere(seen_in(clashing, std::nullopt), "target taken: " + native("Pink Floyd/The Wall (1979)")));
    }

    made.placements.front().doubts = {Doubt::tags_unlike};

    OUGHT(anywhere(seen_in(made, std::nullopt), "· the tags disagree with the folder name"));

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
    made.placements.front().approval = approval_of(lead);
    made.placements.front().standing = Standing::certain;

    Search search;

    search.sources = {talcite::Seam<twa::shelf::Source>{std::make_shared<Pictured>()}};

    const talcite::Snapshot seen = seen_in(made, search);

    OUGHT(anywhere(seen, "Pink Floyd — The Wall (1979) — approved"));

    // A new NFO goes unsaid, also the album's one.
    OUGHT(!anywhere(seen, "new NFO"));
    OUGHT(!anywhere(seen, "NFO new:"));
}
