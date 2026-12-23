#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "intakeform.hpp"
#include "library.hpp"
#include "options.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"

// The usual way through a library throws nothing: a missing file, folder or description is an
// answer, not a trouble, so a debugger that stops at every exception thrown stops at none on it.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::trial::Desk;

// Files in memory that keep every trouble their questions throw, with the question.
class Watching final : public tal::fs::Memory {
public:
    // Lists as memory does.
    tal::Task<std::vector<tal::fs::Entry>> list(const Path& folder) override { return watch(Memory::list(folder), "list " + folder.text()); }

    // Walks as memory does.
    tal::Task<std::vector<tal::fs::Entry>> walk(const Path& folder) override { return watch(Memory::walk(folder), "walk " + folder.text()); }

    // Looks as memory does.
    tal::Task<std::optional<tal::fs::Entry>> look(const Path& one) override { return watch(Memory::look(one), "look " + one.text()); }

    // Reads as memory does.
    tal::Task<std::optional<tal::Bytes>> read(const Path& file, tal::fs::Range part) override { return watch(Memory::read(file, part), "read " + file.text()); }

    // Opens as memory does.
    tal::Task<tal::fs::File> open(const Path& file, tal::fs::Mode how) override { return watch(Memory::open(file, how), "open " + file.text()); }

    // Finds the real path as memory does.
    tal::Task<Path> canonical(const Path& one) override { return watch(Memory::canonical(one), "canonical " + one.text()); }

    // Makes a folder as memory does.
    tal::Task<void> make(const Path& folder) override { return watch_done(Memory::make(folder), "make " + folder.text()); }

    // Removes as memory does.
    tal::Task<void> remove(const Path& what, tal::fs::Removing how) override { return watch_done(Memory::remove(what, how), "remove " + what.text()); }

    std::vector<std::string> thrown;

private:
    // What `work` gives, the trouble it throws kept with `asked`.
    template <typename T>
    tal::Task<T> watch(tal::Task<T> work, std::string asked) {
        try {
            co_return co_await std::move(work);
        } catch (const tal::Trouble& why) {
            thrown.push_back(asked + ": " + why.what());
            throw;
        }
    }

    // `work` done, the trouble it throws kept with `asked`.
    tal::Task<void> watch_done(tal::Task<void> work, std::string asked) {
        try {
            co_await std::move(work);
        } catch (const tal::Trouble& why) {
            thrown.push_back(asked + ": " + why.what());
            throw;
        }
    }
};

// The troubles of `files`, one a line.
std::string listed(const Watching& files) {
    std::string made;

    for (const std::string& one : files.thrown) made += one + "\n";

    return made;
}

}

// A library of films with a film in place, one to be moved and one without its description; twa
// opened on it with TMDB's key, its review (Alt+U) recognizing every item, the card of the
// properties of a film: no question of the files throws on the way.
TRIAL("Quiet: the usual way through a library throws no trouble of the files") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};
    auto watching = std::make_shared<Watching>();

    desk.memory = watching;
    tal::defaults().set<tal::fs::Files>(watching);
    desk.make_folder("/Filmy/Heat (1995)");
    desk.write_file("/Filmy/Heat (1995)/Heat (1995).mkv", twa::trial::film_mkv());
    desk.write_file("/Filmy/Heat (1995)/Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tmdbid>949</tmdbid></movie>");
    desk.write_file("/Filmy/Obsesja.mkv", "o");
    desk.make_folder("/Filmy/Diuna (2021)");
    desk.write_file("/Filmy/Diuna (2021)/Diuna (2021).mkv", "d");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{watching}, Path{"/Filmy"}, twa::Library{}));
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/", 200, R"({"results": []})"}, {"/movie/949?", 200, R"({"id": 949, "title": "Heat", "release_date": "1995-12-15", "runtime": 170})"}};
    watching->thrown.clear();

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{watching}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));
    const auto settled = [&] {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    };

    (void)layers->open(screen);
    scene.show(document);
    screen->begin();
    settled();
    scene.press(*tal::Key::from_string("Alt+U"));
    settled();

    auto* review = dynamic_cast<twa::IntakeForm*>(layers->top());

    OUGHT(review != nullptr);

    if (review != nullptr) {
        UNTIL(desk.loop, !review->intake()->recognizing());
        SAME(review->intake()->items().size(), std::size_t{3});
    }

    settled();
    scene.press(tal::Key{tal::Code::escape});
    settled();
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Heat (1995)");
    screen->commands().find("properties")->run();
    settled();

    OUGHT(dynamic_cast<twa::PropertiesCard*>(screen->workspace().panes()[1]->card()) != nullptr);
    SAME(listed(*watching), std::string{});

    try {
        (void)tal::wait(desk.loop, watching->list(Path{"/Filmy/nowhere"}));
    } catch (const tal::Trouble&) {
    }

    SAME(watching->thrown.size(), std::size_t{1});
}

namespace {

// Files in memory of which those under /share answer only once woken, as on a server whose disks
// sleep.
struct Sleeping final : tal::fs::Memory {
    // Lists as memory does, once awake.
    tal::Task<std::vector<tal::fs::Entry>> list(const Path& folder) override {
        const Path at = folder;

        co_await wake(at);

        tal::Task<std::vector<tal::fs::Entry>> work = Memory::list(at);

        co_return co_await std::move(work);
    }

    // Looks as memory does, once awake.
    tal::Task<std::optional<tal::fs::Entry>> look(const Path& one) override {
        const Path at = one;

        co_await wake(at);

        tal::Task<std::optional<tal::fs::Entry>> work = Memory::look(at);

        co_return co_await std::move(work);
    }

    // Reads as memory does, once awake.
    tal::Task<std::optional<tal::Bytes>> read(const Path& file, tal::fs::Range part) override {
        const Path at = file;

        co_await wake(at);

        tal::Task<std::optional<tal::Bytes>> work = Memory::read(at, part);

        co_return co_await std::move(work);
    }

    // Puts the disks of /share to sleep: what asks of them waits, in silence, until `rouse`.
    void doze() { asleep_ = true; }

    // Wakes the disks: all that waited for them goes on.
    void rouse() {
        asleep_ = false;

        std::vector<tal::Pending<void>> waiting = std::move(gates_);

        gates_.clear();

        for (tal::Pending<void>& one : waiting) one.settle();
    }

private:
    // Waits until `one` answers.
    tal::Task<void> wake(Path one) {
        if (!asleep_ || !one.within(Path{"/share"})) co_return;

        tal::Pending<void> gate;

        gates_.push_back(gate);

        tal::Task<void> waited = gate.task();

        co_await std::move(waited);
    }

    bool asleep_ = false;
    std::vector<tal::Pending<void>> gates_;
};

// A library of films on a sleeping share and a text to be put into it, twa over them, its folder
// card showing /home.
struct Asleep {
    // The library founded, the screen shown.
    Asleep() : document(scene.time()) {
        desk.memory = sleeping;
        tal::defaults().set<tal::fs::Files>(sleeping);
        desk.make_folder("/share/Filmy/Heat (1995)");
        desk.write_file("/share/Filmy/Heat (1995)/Heat (1995).mkv", twa::trial::film_mkv());
        desk.make_folder("/home");
        desk.write_file("/home/a.txt", "text");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{sleeping}, Path{"/share/Filmy"}, twa::Library{}));
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{sleeping}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop},
                                               Path{"/home"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
        card().point("a.txt");
        settle();
    }

    // The folder card shown.
    [[nodiscard]] twa::FolderCard& card() const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The window of a coming in on top, or none.
    [[nodiscard]] twa::IntakeForm* window() const { return dynamic_cast<twa::IntakeForm*>(layers->top()); }

    // Lets everything that can go on end.
    void settle() {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    }

    // Presses the key named `key`.
    void press(const char* key) {
        scene.press(*tal::Key::from_string(key));
        settle();
    }

    Desk desk;
    std::shared_ptr<Sleeping> sleeping = std::make_shared<Sleeping>();
    Scene scene{{.screen = {140, 40}}};
    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

}

// A file pasted into a library the card shows: the window of its coming in opens while the disks of
// the share still sleep, and stays once they wake. When the library was changed meanwhile (one of
// music now), its window opens anew, as the disk says.
TRIAL("Quiet: what comes into a library shown waits for no sleeping disk") {
    for (const bool changed : {false, true}) {
        Asleep twa;

        twa.press("Ctrl+C");
        twa.card().go(Path{"/share/Filmy"});
        twa.settle();

        OUGHT(twa.card().library_seen() != nullptr);

        if (changed) tal::wait(twa.desk.loop, twa::rewrite_library(tal::Port<tal::fs::Files>{twa.sleeping}, Path{"/share/Filmy"}, twa::Library{twa::Holding::music}));

        twa.sleeping->doze();
        twa.press("Ctrl+V");

        twa::IntakeForm* const window = twa.window();

        OUGHT(window != nullptr);
        SAME(window->intake()->items().size(), std::size_t{1});
        OUGHT(window->intake()->library().holding == twa::Holding::films);

        twa.sleeping->rouse();

        const twa::Holding holding = changed ? twa::Holding::music : twa::Holding::films;

        UNTIL(twa.desk.loop, twa.window() != nullptr && twa.window()->intake()->library().holding == holding);
        twa.settle();

        OUGHT(twa.window() != nullptr && (changed || twa.window() == window));
        OUGHT(twa.window()->intake()->library().holding == holding);
        SAME(twa.window()->intake()->items().size(), std::size_t{1});

        twa.press("Esc");

        OUGHT(twa.window() == nullptr);
    }
}

// A file sent to a library no card shows, its disks asleep: the foot says the folder is being
// checked, and the window opens once they answer.
TRIAL("Quiet: a folder no card shows is said to be checked while its disk sleeps") {
    Asleep twa;
    const std::string said = twa::said::operations::checking_folder("Filmy");

    twa.screen->commands().find("copy-to")->run();
    twa.settle();
    twa.card().send_to("/share/Filmy");
    UNTIL(twa.desk.loop, twa.card().sending()->there == twa::Sending::There::folder);
    twa.settle();
    twa.sleeping->doze();
    twa.press("Enter");

    OUGHT(twa.window() == nullptr && !twa.card().sending().has_value());

    UNTIL(twa.desk.loop, (twa.scene.wait(0ms), twa.scene.where(said).has_value()));

    twa.sleeping->rouse();
    UNTIL(twa.desk.loop, twa.window() != nullptr);
    twa.settle();

    SAME(twa.window()->intake()->items().size(), std::size_t{1});

    twa.press("Esc");

    OUGHT(!twa.scene.where(said).has_value());
}
