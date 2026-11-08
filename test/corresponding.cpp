#include "twa/boxesdialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "twa/box.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/offerdialog.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/sharingdialog.hpp"
#include "twa/syncdialog.hpp"

#include "giving.hpp"
#include "messages.hpp"
#include "tal/testing.hpp"
#include "scanner.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Mailboxes with friends on screen: two screens with real daemons on the loopback, a proposal from
// the window, the agreement here, entering the mailbox, the approval window for files from the
// friend, the download and the transfer from the waiting room into place; a second entry has
// nothing left to ask about.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

// Collects every node of type `T` in the tree under `under`, depth first.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at], into);
}

// The first button under the node whose text starts with `start`, or `nullptr`.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& start) {
    std::vector<talcite::ui::Button*> all;

    gathered(under, all);

    for (talcite::ui::Button* one : all)
        if (one->text().rfind(start, 0) == 0) return one;

    return nullptr;
}

// Presses the button whose text starts with `start` in the window, if both exist; the window is
// kept alive while its handler runs.
void picked(talcite::ui::Node* window, const std::string& start) {
    if (window == nullptr) return;

    const auto kept = window->shared_from_this();

    if (talcite::ui::Button* one = button(*window, start)) one->pick();
}

// The XML codec the screens read NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// One screen of twa with its own settings in a fresh directory.
struct Screen {
    stdfs::path root;
    twa::Settings settings;
    twa::ui::Panels panels;

    // A screen in a fresh directory whose approval windows answer at once; the pause of sudden
    // windows has its own trials.
    explicit Screen(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json"), panels(settings, coded()) {
        settings.set("panel", "guard", 0);
    }

    // Whether the screen, drawn at 120x34, shows the text anywhere.
    [[nodiscard]] bool says(const std::string& what) {
        const talcite::Snapshot made = panels.render({{0, 0}, {120, 34}});

        return anywhere(made, what);
    }

    // Picks an item of the Command menu by its letter: F9, then C, then the letter.
    void commanded(char32_t letter) {
        (void)panels.render({{0, 0}, {120, 34}});
        OUGHT(pressed(panels, talcite::ui::Code::f9));
        OUGHT(pressed(panels, U'C'));
        OUGHT(pressed(panels, letter));
    }

    // The window on top of the screen's overlays, or `nullptr`.
    [[nodiscard]] talcite::ui::Node* top() { return panels.modals()->current(); }

    // Waits on the loop until the top window is of type `T`.
    template <typename T>
    [[nodiscard]] bool showing(talcite::Loop& loop) {
        return awaited(loop, [this] { return dynamic_cast<T*>(top()) != nullptr; });
    }

    // Opens the mailboxes window: Command, Sharing..., the Friends tab, then Mailboxes....
    void boxes(talcite::Loop& loop) {
        commanded(U'h');

        OUGHT(showing<twa::ui::SharingDialog>(loop));

        (void)panels.render({{0, 0}, {120, 34}});
        OUGHT(pressed(panels, U'f'));

        picked(top(), "Mailboxes…");

        OUGHT(showing<twa::ui::BoxesDialog>(loop));
    }
};

// A daemon at the root on any free port, without a beacon or a porter, retrying after 300 ms,
// and taking files as well as sharing them.
Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

// The array `field` from the daemon's answer to `ask`, or empty when the answer has none.
std::vector<Value> listed(const Giving& one, const char* ask, const char* field) {
    const twa::share::Answer got = one.asked(ask);
    const Value* list = got.ok ? talcite::json::member(*got.ok, field) : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

}

TRIAL("Mailboxes with friends on screen: proposal, agreement, approval window and files in place") {
    talcite::Loop loop;

    const Giving giver = both(nooked("twa-skrzynki-ekran-daje"));
    const Giving taker = both(nooked("twa-skrzynki-ekran-bierze"));

    {
        twa::share::Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, key] = giver.invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"key", Value{twa::share::spelled(key)}},
                                                         {"reaches", Value{giver.address().spelled()}},
                                                         {"name", Value{"Komputer Ani"}}}));

        OUGHT(awaited(loop, [&giver] { return listed(giver, "friends", "friends").size() == 1; }));
    }

    const stdfs::path given = nooked("twa-skrzynki-ekran-tu") / "Dla Basi";
    const stdfs::path taken = nooked("twa-skrzynki-ekran-tam") / "Od Ani";

    written(given / "Heat (1995)" / "Heat.mkv", ladder(200'000));
    written(given / "Heat (1995)" / "Heat.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");

    std::error_code why;

    stdfs::create_directories(taken, why);

    // The sharing side: a new mailbox from the window, its end in the directory of the active
    // panel.
    Screen giving{"twa-skrzynki-ekran-daje-biurko"};

    giving.panels.sharing_at(giver.runtime(), std::nullopt);
    giving.panels.visit(giving.panels.left(), given);

    OUGHT(awaited(loop, [&giving, &given] { return giving.panels.left()->where() == given; }));

    giving.boxes(loop);

    OUGHT(giving.says("No mailboxes with friends yet"));

    picked(giving.top(), "New…");

    OUGHT(giving.showing<twa::ui::OfferDialog>(loop));
    OUGHT(giving.says("Here: " + talcite::fs::to_string(given)));

    picked(giving.top(), "OK");

    OUGHT(giving.showing<twa::ui::BoxesDialog>(loop));
    OUGHT(awaited(loop, [&giving] { return giving.says("waiting for friend"); }));
    OUGHT(giving.says("Dla Basi"));
    OUGHT(giving.settings.get<bool>("share", "boxes"));

    giving.panels.modals()->close();

    // The taking side: the proposal is accepted here. The scan is off until the part about it,
    // which brings a scanner the trial controls: the system's own antivirus (on Windows the
    // attachment service and Defender) answers at its own pace and by its own judgement.
    Screen taking{"twa-skrzynki-ekran-bierze-biurko"};

    taking.settings.set("share", "scan", std::string{"off"});

    taking.panels.sharing_at(taker.runtime(), std::nullopt);
    taking.panels.visit(taking.panels.left(), taken);

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken; }));

    taking.boxes(loop);

    OUGHT(awaited(loop, [&taking] { return taking.says("proposed to you"); }));
    OUGHT(taking.says("Komputer Ani"));

    picked(taking.top(), "Accept here");

    OUGHT(awaited(loop, [&taking] { return dynamic_cast<twa::ui::BoxesDialog*>(taking.top()) != nullptr && taking.says("ready"); }));

    taking.panels.modals()->close();

    // Entering the mailbox: the approval window for what the friend has, then the download and the
    // transfer into place.
    taking.panels.visit(taking.panels.left(), taken.parent_path());

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    OUGHT(taking.showing<twa::ui::SyncDialog>(loop));
    OUGHT(taking.says("Komputer Ani"));

    picked(taking.top(), "Sync");

    OUGHT(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.mkv") && stdfs::exists(taken / "Heat (1995)" / "Heat.srt"); }));
    OUGHT(awaited(loop, [&taking] { return taking.says("Brought in 2 files"); }));

    SAME(talcite::fs::modified(taken / "Heat (1995)" / "Heat.mkv").get(), talcite::fs::modified(given / "Heat (1995)" / "Heat.mkv").get());

    // The waiting room is empty and the download order forgotten.
    OUGHT(awaited(loop, [&taker] {
        for (const Value& each : listed(taker, "fetches", "fetches"))
            if (!text_of(talcite::json::member(each, "box")).empty()) return false;

        return true;
    }));

    taking.panels.modals()->close();

    // The second entry: nothing new, nothing asked, not even about a file that arrived only here:
    // the mailbox flows to us, so our changes are for the friend to take, not for this window.
    written(taken / "Heat (1995)" / "Moje notatki.srt", "1\n00:00:01,000 --> 00:00:02,000\nNotatka\n");

    taking.panels.visit(taking.panels.left(), taken.parent_path());

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken; }));
    for (int turn = 0; turn < 75; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(20ms);
    }

    OUGHT(dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr);

#ifndef _WIN32
    // The third entry: subtitles the sieve does not let in are not shown in the window at all; a
    // file the antivirus program flagged as dangerous stays in the waiting room, and the rest goes
    // into place. The scan comes after a question.
    taking.settings.set("share", "blocked", std::vector<std::string>{"*.EN.srt"});
    taking.settings.set("share", "scan", std::string{"ask"});

    written(given / "Heat (1995)" / "Heat.en.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");
    written(given / "Heat (1995)" / "Heat.pl.srt", "ZARAZA");
    written(given / "Heat (1995)" / "Heat.de.srt", "1\n00:00:01,000 --> 00:00:02,000\nHitze\n");

    const Scanner scanner{nooked("twa-skrzynki-ekran-skaner")};

    taking.panels.visit(taking.panels.left(), taken.parent_path());

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    OUGHT(taking.showing<twa::ui::SyncDialog>(loop));
    OUGHT(taking.says("Heat.pl.srt"));
    OUGHT(taking.says("Heat.de.srt"));
    OUGHT(!taking.says("Heat.en.srt"));

    picked(taking.top(), "Sync");

    OUGHT(awaited(loop, [&taking] { return taking.says("Scan 2 incoming files"); }));

    picked(taking.top(), "Yes");

    OUGHT(awaited(loop, [&taking] { return taking.says("flagged: Heat.pl.srt"); }));
    OUGHT(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.de.srt"); }));
    OUGHT(!stdfs::exists(taken / "Heat (1995)" / "Heat.pl.srt"));
    OUGHT(!stdfs::exists(taken / "Heat (1995)" / "Heat.en.srt"));

    // Esc on the question decides nothing, as with a drop-in from a share: what waits stays in the
    // waiting room, and the next entry asks again.
    {
        const auto again = [&taking, &taken, &loop] {
            if (const auto* message = taking.top(); message != nullptr) taking.panels.modals()->close();

            for (int attempt = 0; attempt < 10 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++attempt) {
                taking.panels.visit(taking.panels.left(), taken.parent_path());

                OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

                taking.panels.visit(taking.panels.left(), taken);

                for (int turn = 0; turn < 100 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++turn) {
                    static_cast<void>(loop.turn());
                    std::this_thread::sleep_for(20ms);
                }
            }

            OUGHT(dynamic_cast<twa::ui::SyncDialog*>(taking.top()) != nullptr);
        };

        again();

        picked(taking.top(), "Sync");

        OUGHT(awaited(loop, [&taking] { return taking.says("Scan 1 incoming file"); }));
        OUGHT(pressed(taking.panels, talcite::ui::Code::escape));

        for (int turn = 0; turn < 50; ++turn) {
            static_cast<void>(loop.turn());
            std::this_thread::sleep_for(20ms);
        }

        OUGHT(!stdfs::exists(taken / "Heat (1995)" / "Heat.pl.srt"));
    }

    // The fourth: a scan after a question, but "no", so what waited in the waiting room goes
    // without a scan. The entry asks. The previous transfer may still be finishing the ledger (a
    // mailbox does one thing at a time, and then entering opens nothing), so we enter again until
    // the window appears.
    const auto entered = [&taking, &taken, &loop] {
        if (const auto* message = taking.top(); message != nullptr) taking.panels.modals()->close();

        for (int attempt = 0; attempt < 10 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++attempt) {
            taking.panels.visit(taking.panels.left(), taken.parent_path());

            OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

            taking.panels.visit(taking.panels.left(), taken);

            for (int turn = 0; turn < 100 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++turn) {
                static_cast<void>(loop.turn());
                std::this_thread::sleep_for(20ms);
            }
        }

        OUGHT(dynamic_cast<twa::ui::SyncDialog*>(taking.top()) != nullptr);
    };

    entered();

    OUGHT(taking.says("Heat.pl.srt"));

    picked(taking.top(), "Sync");

    OUGHT(awaited(loop, [&taking] { return taking.says("Scan 1 incoming file"); }));

    picked(taking.top(), "No");

    OUGHT(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.pl.srt"); }));

    // The fifth: the scan is off, so a new file goes without asking; a file with the execute bit is
    // shown separately in the window and not checked.
    taking.settings.set("share", "scan", std::string{"off"});

    written(given / "Heat (1995)" / "Heat.it.srt", "1\n00:00:01,000 --> 00:00:02,000\nCaldo\n");
    written(given / "Heat (1995)" / "Heat.fr.srt", "1\n00:00:01,000 --> 00:00:02,000\nChaleur\n");
    stdfs::permissions(given / "Heat (1995)" / "Heat.fr.srt", stdfs::perms::owner_exec, stdfs::perm_options::add);

    entered();

    OUGHT(taking.says("Runnable files (1)"));

    picked(taking.top(), "Sync");

    OUGHT(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.it.srt"); }));
    OUGHT(!taking.says("incoming files"));
    OUGHT(!stdfs::exists(taken / "Heat (1995)" / "Heat.fr.srt"));
#endif

    // Closing the mailbox asks first, with Cancel as the primary answer: Enter leaves it open, and
    // only the deed's own button closes it.
    OUGHT(awaited(loop, [&taking] { return !taking.panels.hauling(); }));

    for (int turn = 0; turn < 25; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(20ms);
    }

    while (taking.top() != nullptr) taking.panels.modals()->close();

    // Sync now from the list surveys the box at once, by the queue of turns: the window comes for
    // what still waits (the runnable file left unticked above), and with nothing new a sentence
    // says so.
    taking.boxes(loop);

    OUGHT(awaited(loop, [&taking] { return taking.says("ready"); }));

    picked(taking.top(), "Sync now");

    OUGHT(awaited(loop, [&taking] {
        return dynamic_cast<twa::ui::SyncDialog*>(taking.top()) != nullptr || taking.says("nothing new from the friend");
    }));

#ifndef _WIN32
    // While that window stands the box's turn runs; an entry into the box meanwhile waits in the
    // queue instead of being lost, and its turn comes when this one ends.
    taking.panels.visit(taking.panels.left(), taken.parent_path());

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    OUGHT(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken; }));

    picked(taking.top(), "Not now");

    OUGHT(awaited(loop, [&taking] { return dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; }));
    OUGHT(taking.showing<twa::ui::SyncDialog>(loop));

    picked(taking.top(), "Not now");
#endif

    while (taking.top() != nullptr) taking.panels.modals()->close();

    taking.boxes(loop);

    OUGHT(awaited(loop, [&taking] { return taking.says("ready"); }));

    picked(taking.top(), "Close mailbox");

    OUGHT(taking.showing<twa::ui::Confirm>(loop));
    OUGHT(pressed(taking.panels, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::Confirm*>(taking.top()) == nullptr);

    for (int turn = 0; turn < 25; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(20ms);
    }

    SAME(listed(taker, "boxes", "boxes").size(), std::size_t{1});

    // The mailboxes window opened over the Sharing window, which still stands.
    while (taking.top() != nullptr) taking.panels.modals()->close();

    taking.boxes(loop);

    OUGHT(awaited(loop, [&taking] { return taking.says("ready"); }));

    picked(taking.top(), "Close mailbox");

    OUGHT(taking.showing<twa::ui::Confirm>(loop));

    picked(taking.top(), "Close mailbox");

    OUGHT(awaited(loop, [&taker] { return listed(taker, "boxes", "boxes").empty(); }));
}
