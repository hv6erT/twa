#include "twa/panels.hpp"
#include "twa/preferences.hpp"
#include "twa/stocks.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/clock.hpp"
#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "twa/layout.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"
#include "twa/source.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "stocks.hpp"
#include "text.hpp"

// Local bases on screen: the part of the Metadata page that shows a base and offers to download,
// refresh or stop it, the screen that runs the build in the background with its progress in the
// hint line, and the tray that keeps that progress beside the one of file operations. The source is
// a fake whose build ends when the trial says so.

using namespace twa::shelf;

namespace {

// A day as a moment, at midnight.
std::chrono::sys_seconds day(int year, unsigned month, unsigned on) {
    return std::chrono::sys_days{std::chrono::year{year} / month / on};
}

// A source with a local base and nothing else: its state is whatever the last build gave, and a
// build reports one step and waits until the trial ends it, well or badly, or cancels it.
class Stocked : public Source {
public:
    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "IMDb"; }

    // The key of the source.
    [[nodiscard]] std::string_view id() const override { return "imdb"; }

    // Films only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Finds nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // Gives the card back.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
    }

    // Has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"none"}));
    }

    // Keeps a base.
    [[nodiscard]] bool stocks() const override { return true; }

    // The state of the base.
    [[nodiscard]] talcite::Promise<Stock> stock() override {
        const std::lock_guard<std::mutex> held{guard_};

        return talcite::ready(Stock(state_));
    }

    // A build: reports the download of the first of three parts, half done, and waits for the
    // trial.
    [[nodiscard]] talcite::Promise<Stock> restocked(Tongue, std::shared_ptr<Stocking> progress) override {
        progress->stepped(Stocking::Step::fetching, 1, 3);
        progress->shared(0.5);

        ++asked;

        auto [made, settle] = talcite::promised<Stock>();

        const std::lock_guard<std::mutex> held{guard_};

        settle_.emplace(std::move(settle));

        return std::move(made);
    }

    // Whether a build waits for the trial.
    [[nodiscard]] bool waiting() const {
        const std::lock_guard<std::mutex> held{guard_};

        return settle_.has_value();
    }

    // Ends the waiting build with a base.
    void finish(Stock made) {
        std::optional<talcite::Settle<Stock>> settle;

        {
            const std::lock_guard<std::mutex> held{guard_};

            state_ = made;
            settle.swap(settle_);
        }

        if (settle) (void)settle->value(made);
    }

    // Ends the waiting build with a failure.
    void fail(const std::string& why) {
        std::optional<talcite::Settle<Stock>> settle;

        {
            const std::lock_guard<std::mutex> held{guard_};

            settle.swap(settle_);
        }

        if (settle) (void)settle->fail(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, why}));
    }

    // Forgets a build the screen cancelled.
    void dropped() {
        std::optional<talcite::Settle<Stock>> settle;

        const std::lock_guard<std::mutex> held{guard_};

        settle.swap(settle_);
    }

    int asked = 0;

private:
    mutable std::mutex guard_;
    Stock state_{};
    std::optional<talcite::Settle<Stock>> settle_;
};

// A base whose state comes only when the trial gives it, as from a pool busy with other work.
class Late : public Stocked {
public:
    // Keeps the answer for `answer`.
    [[nodiscard]] talcite::Promise<Stock> stock() override {
        auto [made, settle] = talcite::promised<Stock>();

        const std::lock_guard<std::mutex> held{late_};

        told_.emplace(std::move(settle));

        return std::move(made);
    }

    // Whether the state was asked for and waits.
    [[nodiscard]] bool asking() const {
        const std::lock_guard<std::mutex> held{late_};

        return told_.has_value();
    }

    // Gives the state that was asked for.
    void answer(Stock made) {
        std::optional<talcite::Settle<Stock>> told;

        {
            const std::lock_guard<std::mutex> held{late_};

            told.swap(told_);
        }

        if (told) (void)told->value(std::move(made));
    }

private:
    mutable std::mutex late_;
    std::optional<talcite::Settle<Stock>> told_;
};

// A button by its text, anywhere under the node, the way a person sees it.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The first text under the node that begins with `start`, or empty.
std::string spoken(talcite::ui::Node& under, const std::string& start) {
    if (auto* mine = dynamic_cast<talcite::ui::Span*>(&under); mine != nullptr && mine->text().starts_with(start)) return mine->text();

    if (auto* mine = dynamic_cast<twa::ui::Heading*>(&under); mine != nullptr && mine->text().starts_with(start)) return mine->text();

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (std::string found = spoken(*under.children()[at], start); !found.empty()) return found;

    return {};
}

// A press through the root, the way a person makes it: focus on the button and Enter.
void pressed(talcite::ui::Root& top, talcite::ui::Button& one) {
    one.focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)top.dispatch(enter);
}

// The options window alone in curtains over a root, as in the program, remembering the source a
// button asked for.
struct Window : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::Preferences> window;
    std::optional<std::string> stocked;
    twa::ui::Hooks hooks;

    // Opens the window on the settings with the offered bases, on the Metadata page.
    Window(const twa::Settings& settings, std::vector<twa::ui::Stocked> bases, std::shared_ptr<const twa::ui::Restocks> restocks)
        : window(std::make_shared<twa::ui::Preferences>(
              settings, twa::ui::Offers{.stocked = std::move(bases), .restocks = std::move(restocks)})) {
        children().add(modals);
        modals->open(window);
        window->show("metadata");

        (void)render({{0, 0}, {80, 40}});

        hooks.push_back(window->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
            if (window->changed()) stocked = window->stocked();

            return false;
        }));
    }
};

// A node that asks for a fixed width and draws its letter there.
class Fixed : public talcite::ui::Node {
public:
    // A node `wide` cells wide drawn with `letter`.
    Fixed(int wide, char letter) : wide_(wide), letter_(letter) {}

    // The fixed width on one row, or nothing.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size) const override { return {wide_, wide_ > 0 ? 1 : 0}; }

protected:
    // Fills the whole given place with the letter.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        for (int x = 0; x < given.wide; ++x) made.put({x - seen.at.x, -seen.at.y}, static_cast<char32_t>(letter_), {});

        return made;
    }

private:
    int wide_;
    char letter_;
};

}

// The Metadata page shows each local base with one button: Download while there is none, Refresh
// once there is one (with its date, its size and its region, and under it the advice to refresh an
// old one), and Stop with the progress while it is being built. The button closes the window as
// after OK and names the source. Without a source that keeps a base, the part is not there at all.
TRIAL("Options: the Metadata page shows the local bases and their buttons") {
    twa::Settings settings;

    const auto restocks = std::make_shared<twa::ui::Restocks>();

    {
        Window shown{settings, {twa::ui::Stocked{"imdb", "IMDb"}}, restocks};

        same(spoken(*shown.window, "IMDb:"), std::string{"IMDb: no local base"});
        ought(!spoken(*shown.window, "IMDb data sets").empty());
        ought(!spoken(*shown.window, "Local bases").empty());

        talcite::ui::Button* download = button(*shown.window, "Download");

        ought(download != nullptr);

        pressed(shown, *download);

        ought(shown.modals->current() == nullptr);
        same(shown.stocked, std::optional<std::string>{"imdb"});
    }

    {
        Window shown{settings, {twa::ui::Stocked{"imdb", "IMDb", Stock{day(2026, 1, 2), 123, "PL"}}}, restocks};

        same(spoken(*shown.window, "IMDb:"), std::string{"IMDb: base of 2026-01-02 · 123 films and series · local titles: PL"});
        same(spoken(*shown.window, "The base"), std::string{"The base is over 30 days old; a refresh is advised."});
        ought(button(*shown.window, "Refresh") != nullptr);
    }

    {
        const auto now = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());

        Window shown{settings, {twa::ui::Stocked{"imdb", "IMDb", Stock{now, 5, ""}}}, restocks};

        same(spoken(*shown.window, "IMDb:"), "IMDb: base of " + twa::dated(std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(now)}) +
                                                 " · 5 films and series");
    }

    const auto progress = std::make_shared<Stocking>();

    progress->stepped(Stocking::Step::reading, 2, 3);
    progress->shared(0.256);

    auto [running, unfinished] = talcite::promised<void>();

    restocks->now.emplace(twa::ui::Restock{"imdb", "IMDb", progress, std::move(running)});

    {
        Window shown{settings, {twa::ui::Stocked{"imdb", "IMDb"}}, restocks};

        same(spoken(*shown.window, "IMDb:"), std::string{"IMDb: reading 2/3 · 25%"});
        ought(button(*shown.window, "Stop") != nullptr);

        progress->stepped(Stocking::Step::writing, 0, 0);
        progress->shared(1.0);

        (void)shown.render({{0, 0}, {80, 40}});

        same(spoken(*shown.window, "IMDb:"), std::string{"IMDb: writing the base · 100%"});
    }

    Window none{settings, {}, restocks};

    ought(spoken(*none.window, "Local bases").empty());
}

// The build's row in the hint line moves without keys. Drawn while a base is built, it makes an
// appointment with the screen's schedule every 100 ms; once no build runs, the next beat ends the
// appointments, since the row then takes no room and is not drawn.
TRIAL("Hint line: the build's row beats every 100 ms while a base is built, and the beat ends with it") {
    talcite::ManualClock time;
    talcite::ui::Root top{time};

    const auto restocks = std::make_shared<twa::ui::Restocks>();

    auto [running, unfinished] = talcite::promised<void>();

    restocks->now.emplace(twa::ui::Restock{"imdb", "IMDb", std::make_shared<Stocking>(), std::move(running)});

    top.children().add(std::make_shared<twa::ui::Restocking>(restocks));

    (void)top.render({{0, 0}, {80, 1}});

    ought(top.schedule().next() == std::optional{time.now() + std::chrono::milliseconds{100}});

    restocks->now.reset();
    time.advance(std::chrono::milliseconds{100});

    ought(top.elapse());
    ought(!top.schedule().next().has_value());
}

// The screen builds a base in the background when the page asks: the progress stands at the right
// of the hint line while the panels stay free, and a sentence there says how the build ended. Stop
// on the page cancels a build under way; a failure gives its reason.
TRIAL("Screen: a local base is built in the background, with its progress in the hint line") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    const auto source = std::make_shared<Stocked>();

    twa::ui::Panels one{settings, {}, {talcite::Seam<Source>{source}}};

    (void)one.render({{0, 0}, {100, 24}});

    auto* options = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(options != nullptr);

    // Presses the button with the text on the Metadata page of a freshly opened options window.
    const auto asked = [&](const std::string& text) {
        options->pick();

        if (!awaited(loop, [&one] { return one.modals()->current() != nullptr; })) return false;

        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        if (window == nullptr) return false;

        window->show("metadata");

        // The state of the base comes from the pool after the window opened; until then the button
        // waits.
        if (!awaited(loop, [&window, &text] {
                const talcite::ui::Button* shown = button(*window, text);

                return shown != nullptr && shown->enabled();
            }))
            return false;

        talcite::ui::Button* found = button(*window, text);

        if (found == nullptr) return false;

        pressed(one, *found);

        return one.modals()->current() == nullptr;
    };

    ought(asked("Download"));
    ought(awaited(loop, [&source] { return source->waiting(); }));
    same(source->asked, 1);

    ought(anywhere(one.render({{0, 0}, {100, 24}}), "IMDb: downloading 1/3"));

    source->finish(Stock{day(2026, 10, 1), 42, "PL"});

    ought(awaited(loop, [&one] { return one.hint()->text() == "IMDb base ready: 42 films and series"; }));
    ought(!anywhere(one.render({{0, 0}, {100, 24}}), "IMDb: downloading"));

    // The page now shows the base and offers a refresh; the refresh is stopped from the page.
    ought(asked("Refresh"));
    ought(awaited(loop, [&source] { return source->waiting(); }));
    ought(asked("Stop"));
    ought(awaited(loop, [&one] { return one.hint()->text() == "IMDb base: build stopped"; }));

    source->dropped();

    ought(!anywhere(one.render({{0, 0}, {100, 24}}), "IMDb: downloading"));

    // A build that fails says why.
    ought(asked("Refresh"));
    ought(awaited(loop, [&source] { return source->waiting(); }));

    source->fail("The disk is full.");

    ought(awaited(loop, [&one] { return one.hint()->text() == "IMDb base not built: The disk is full."; }));
    same(source->asked, 3);
}

// The tray at the right end of the hint line: its parts stand side by side from the right, two
// cells apart; a part with nothing to say takes no room, and on a narrow row the leftmost part
// gives way. The options window opens at once, without waiting for the pool: the state of a base
// still being read says so, and its button waits; once the state comes, the page shows it and the
// button works.
TRIAL("Options: the window opens before the state of the base is read") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto source = std::make_shared<Late>();

    twa::ui::Panels one{settings, {}, {talcite::Seam<Source>{source}}};

    (void)one.render({{0, 0}, {100, 24}});

    auto* options = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(options != nullptr);

    options->pick();

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    window->show("metadata");

    same(spoken(*window, "IMDb:"), std::string{"IMDb: reading the state of the base…"});
    ought(button(*window, "Download") != nullptr && !button(*window, "Download")->enabled());

    ought(awaited(loop, [&source] { return source->asking(); }));

    source->answer(Stock{day(2026, 1, 2), 123456, "PL"});

    ought(awaited(loop, [&window] { return spoken(*window, "IMDb:").starts_with("IMDb: base of 2026-01-02"); }));
    ought(spoken(*window, "IMDb:").find("123\xc2\xa0" "456 films and series") != std::string::npos);
    ought(button(*window, "Refresh") != nullptr && button(*window, "Refresh")->enabled());

    one.modals()->close();
    settled(loop);
}

TRIAL("Hint line: the tray lays its parts out from the right") {
    const auto tray = std::make_shared<twa::ui::Tray>();

    tray->children().add(std::make_shared<Fixed>(3, 'a'));
    tray->children().add(std::make_shared<Fixed>(0, 'x'));
    tray->children().add(std::make_shared<Fixed>(2, 'b'));

    same(tray->wants({40, 1}).wide, 7);

    const talcite::View wide = tray->render({{0, 0}, {10, 1}});

    same(read(wide, 0), std::string{"   aaa  bb"});

    const talcite::View narrow = tray->render({{0, 0}, {4, 1}});

    same(read(narrow, 0), std::string{"  bb"});

    const auto empty = std::make_shared<twa::ui::Tray>();

    empty->children().add(std::make_shared<Fixed>(0, 'x'));

    same(empty->wants({40, 1}).wide, 0);
    same(empty->wants({40, 1}).high, 0);
}
