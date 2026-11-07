#include "twa/viewscreen.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/feed.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/pixels.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "bars.hpp"
#include "loading.hpp"
#include "messages.hpp"
#include "sights.hpp"
#include "tips.hpp"

namespace twa::ui {

// The viewer as a screen of its own, like mcview in MC: its own root with overlays, the key bar and
// the preview slate. The panels live in another root and the viewer does not know them: F3 and F10
// say `DoneEvent` (the same event the editor sends), and only `Term` knows which screen is visible;
// `Program` ties it together.
//
// The image seam comes in as a constructor argument because only the viewer uses it: the viewer
// decides whether to show a file as an image (only when something can decode it), and it builds the
// `Figure` whose `fetch` the widget calls later with the size it learns when painting.

// The viewer's actions in the order of the settings (shortcuts.viewer), with the keys of their
// key-bar labels in the preview section of the language file. The keys that scroll, with Shift or
// without, are the viewer's own.
Board<Sight> board(Sight) {
    static constexpr std::array<std::string_view, 12> own{
        {"Up", "Down", "PgUp", "PgDn", "Home", "End", "Shift+Up", "Shift+Down", "Shift+PgUp", "Shift+PgDn", "Shift+Home", "Shift+End"}};

    static constexpr std::array<Bound<Sight>, 6> made{{
        {Sight::help, "help"},
        {Sight::quit, "quit"},
        {Sight::pause, "pause"},
        {Sight::previous, "previous", nullptr, nullptr, "prev"},
        {Sight::next, "next"},
        {Sight::first, "first"},
    }};

    return {"viewer", made, own, "fixed_viewer"};
}

namespace {

using talcite::ui::Code;

// The state of the slate decides which actions mean something: while the frame shows there is
// something to look at but nothing to act on, an image can be paused and stepped through, and text
// has only help and leaving so far.
enum class Shown : std::uint8_t { frame, image, text };

// A field of MC's text bar for an action that does not exist yet: the label stands dead in its
// place (UnWrap, Hex, Goto, Search, Raw, Format), unless the settings put a working action on that
// key.
struct Dead {
    Code key;
    const char* text;
};

constexpr std::array<Dead, 6> unfinished{{{Code::f2, "unwrap"},
                                          {Code::f4, "hex"},
                                          {Code::f5, "goto"},
                                          {Code::f7, "search"},
                                          {Code::f8, "raw"},
                                          {Code::f9, "format"}}};

// The viewer's keys from the settings the program gave, or the built-in ones.
Keys<Sight> sights(const ViewScreen& one) {
    return one.settings() != nullptr ? Keys<Sight>::read(*one.settings()) : Keys<Sight>::built();
}

// How deep the viewer is in sending the slate a key of its own (`did`). A key that an action sends
// and the settings also bind to an action must not start that action again.
int forwarding = 0;

// The state of the slate now.
Shown shown(const ViewScreen& one) {
    if (one.preview()->awaiting() || one.preview()->where().empty()) return Shown::frame;

    return one.preview()->format() != talcite::Format::none ? Shown::image : Shown::text;
}

// Whether the action means something in the state: Help and Quit always, the frames only with an
// image.
bool fits(Sight act, Shown state) { return act == Sight::help || act == Sight::quit || state == Shown::image; }

// Carries out an action. Pause and the frames send the slate the very key it already listens to
// (Space, the arrows, Home) instead of stepping through frames again here; the slate's keys go
// through the root's `dispatch` like any other, so the F2 label is then corrected by `handle`. With
// a single frame the slate lets these keys pass and the actions do nothing.
void acted(ViewScreen& one, Sight act) {
    const auto sent = [&one](talcite::ui::Key key) {
        talcite::ui::KeyEvent what{key};

        ++forwarding;

        try {
            (void)one.dispatch(what);
        } catch (...) {
            --forwarding;

            throw;
        }

        --forwarding;
    };

    switch (act) {
        case Sight::help: one.open_help(); return;
        case Sight::quit: one.leave(); return;
        case Sight::pause: sent(talcite::ui::Key{U' '}); return;
        case Sight::previous: sent(talcite::ui::Key{Code::left}); return;
        case Sight::next: sent(talcite::ui::Key{Code::right}); return;
        case Sight::first: sent(talcite::ui::Key{Code::home}); return;
    }
}

// The one place where an action happens, from a key, a chord or a field of the key bar. The action
// is carried out (`acted`), and the status line then says for a while what was done and under which
// key (`tip_of`), every time, as on the panels. Pause says whether the animation now stands.
void did(ViewScreen& one, Sight act) {
    acted(one, act);

    if (!tipping(one.settings())) return;

    const std::shared_ptr<talcite::ui::Image>& image = one.preview()->image();
    const std::optional<bool> on = act == Sight::pause && image ? std::optional<bool>{!image->play()} : std::nullopt;

    one.preview()->tip(tip_of(sights(one), act, on));
}

// The F2 label with an image follows the animation: Pause while it runs, Play while it stands, like
// UnWrap/Wrap in MC. The field is the one that holds Pause, wherever the settings put it. Called
// after every key on the screen (`handle`) and when the bar is built.
void relabeled(ViewScreen& one) {
    if (shown(one) != Shown::image) return;

    const Lang& said = Lang::instance();
    const Keys<Sight> keys = sights(one);
    const std::vector<std::shared_ptr<talcite::ui::KeyBarItem>>& items = one.keybar()->items();

    for (int number = 1; number <= 10 && static_cast<std::size_t>(number) <= items.size(); ++number)
        if (keys.barred(number) == std::optional<Sight>{Sight::pause})
            items[static_cast<std::size_t>(number) - 1]->text(said.get("preview", one.preview()->image()->play() ? "pause" : "play"));
}

// Lays out the key bar for the state of the slate, chosen when the content arrives. Field N holds
// the action whose keys in the settings include FN, when it means something in this state;
// otherwise the text bar keeps MC's label of an action that does not exist yet, dead; otherwise the
// field stays empty in its place, as F6 in MC. The hooks of the fields come back for the screen to
// keep until the bar is laid out again.
Hooks laid(ViewScreen& one) {
    const Keys<Sight> keys = sights(one);
    const Shown state = shown(one);
    talcite::ui::KeyBar& bar = *one.keybar();

    bar.clear();

    Hooks heard;

    for (int number = 1; number <= 10; ++number) {
        const auto code = static_cast<Code>(static_cast<int>(Code::f1) + number - 1);

        if (const std::optional<Sight> act = keys.barred(number); act.has_value() && fits(*act, state)) {
            const std::string label{Keys<Sight>::label(*act)};

            heard.push_back(lively(bar, "preview", code, label.c_str())->on<talcite::ui::PickEvent>([&one, done = *act](talcite::ui::PickEvent&) {
                did(one, done);

                return true;
            }));

            continue;
        }

        const auto dead = std::find_if(unfinished.begin(), unfinished.end(), [code](const Dead& one) { return one.key == code; });

        if (state == Shown::text && dead != unfinished.end()) (void)tagged(bar, "preview", code, dead->text);
        else blank(bar, code);
    }

    relabeled(one);

    return heard;
}

}

// The layout is fixed from the start: overlays, then the key bar, then the slate. Only the key bar
// is swapped.
ViewScreen::ViewScreen(talcite::Seam<talcite::ImageProvider> images)
    : images_(std::move(images)), modals_(std::make_shared<talcite::ui::Modals>()),
      keybar_(std::make_shared<talcite::ui::KeyBar>()), preview_(std::make_shared<Preview>()) {
    keybar_->content(preview_);

    // The overlays are above everything: a message covers the key bar too, as in MC.
    modals_->content(keybar_);

    children().add(modals_);

    keybar_hooks_ = laid(*this);
}

// The skin from the program, the same one the panels wear, at the start and whenever the panels
// report confirmed options (`PreferencesEvent`); also the key bar from the current `Lang` and the
// keys in the settings, since both may have changed, laid out for the content (`laid`). The
// viewer's own settings (in MC: wrapping, hex) will come here.
void ViewScreen::tune(const talcite::ui::Skin& worn) {
    skin(worn);

    keybar_hooks_ = laid(*this);
}

// F3 on a file, as in MC: the whole screen under the key bar. Only one thing happens synchronously:
// the foretelling. The rest runs on the pool, because `talcite::fs` is asynchronous throughout and
// a network file must not stall the main thread: `fs::open`, the size, the header window. The
// header comes back to the loop as a second foretelling, the same one but better informed: the
// frame gets the length, and for an image the dimensions, before the content arrives.
//
// Whether it is an image is decided here, once, from the header (`guessed`) and not from the name,
// because the seam is here: an image, with the seam bound and no larger than `pictured` (a limit on
// the file's bytes; talcite's `ceiling` limits the pixels), is read whole on the pool and goes to
// the preview as a source (`figured`: the bytes and the seam in a closure, decoding on the widget's
// order). Everything else is text: a `Feed` over `File::read`, so text windows also go through the
// pool, and the header goes with the source as the first window, so the first text frame has lines
// right away.
//
// The same file as the one shown: nothing, F3 on it only has to return to this screen. Another file
// replaces it without asking; the viewer has nothing to lose. A file that cannot be opened: the
// slate stays empty, a message shows, and once it is closed the screen leaves (`DoneEvent`), unless
// another file has come in the meantime.
//
// The promise in `viewing_` is the only guard against late answers. Whoever replaces it (the next
// `view`, `show`) or lets it go (`leave`) cancels it: the old file's continuations do not run, the
// rejection included, and the reading on the pool stops. That is why fulfillment and rejection do
// not ask whether the slate still waits for this file; there is no other way for it not to, and no
// leave during reading ends with a "Cannot open" window. We cancel before the slate foretells the
// new file. The test: a file that cannot be opened, right after it a good one; no message appears.
// A file shown in place of another (a member of an archive, taken out into a scratch folder) is
// named by that other path (`seen`) in the list of screens and in the message.
void ViewScreen::view(std::filesystem::path where, std::filesystem::path seen) {
    if (preview_->where() == where) return;

    viewing_.reset();

    seen_ = seen.empty() ? where : std::move(seen);

    preview_->await(where);
    keybar_hooks_ = laid(*this);
    preview_->focus();

    const talcite::Seam<talcite::ImageProvider> images = images_;

    // The hops: the pool (opening, size, a 64 KB header window), the loop (foretelling with the
    // header and the decision whether it is an image), the pool again (reading the whole image; a
    // promise returned from `then` runs where it settles), the loop (fulfillment).
    viewing_.emplace(
        headed(where)
            .here()
            .then([this, where, images](Headed got) {
                preview_->await(where, got.head);

                return loaded(got, images);
            })
            .here()
            .then([this, where](Loaded made) {
                if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                else preview_->show(where, std::move(made.feed), std::move(made.head));

                keybar_hooks_ = laid(*this);
            })
            .recover([this](const std::exception&) {
                preview_->clear();
                keybar_hooks_ = laid(*this);

                const auto told = failed(*modals_, filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(seen_)}));

                told->keep(told->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
                    if (!preview_->where().empty()) return false;

                    DoneEvent what;

                    (void)trigger(what);

                    return false;
                }));
            }));
}

// Shows content from memory, the output of a command, under the given title. The same path as
// `view`: foretelling and fulfillment one after the other, since the content is in hand; the frame
// never paints. Bytes are a value, not a source: the viewer counts lines when they are handed over
// and nothing goes through the pool. Every output is shown, even under the same title, since it is
// a new run of the command.
void ViewScreen::show(std::string title, talcite::Bytes what) {
    viewing_.reset();

    seen_.clear();

    preview_->announce(title);
    preview_->show(talcite::fs::from_string(title), std::move(what));

    keybar_hooks_ = laid(*this);
    preview_->focus();
}

// What the screen shows, by the path a person knows it by: the one `view` was given to name it, or
// the path of the content, or the title of an output.
std::filesystem::path ViewScreen::seen() const { return seen_.empty() ? preview_->where() : seen_; }

// F3 and F10: lets go of the content (the preview holds an open file) and sends `DoneEvent`. The
// screen does not take itself off a list, since it does not know it is on one. The viewer has
// nothing to ask about, so it always leaves: it never sends `StayEvent`.
void ViewScreen::leave() {
    viewing_.reset();
    seen_.clear();
    preview_->clear();
    keybar_hooks_ = laid(*this);

    DoneEvent what;

    (void)trigger(what);
}

// Help under F1: a window in this screen's overlays, a new one on every opening, as with the
// panels, at the viewer's chapter, naming the keys from the settings the program gave.
void ViewScreen::open_help() {
    modals_->open(settings_ != nullptr ? std::make_shared<Help>("viewer", *settings_) : std::make_shared<Help>("viewer"));
}

// A key with an image may have paused or resumed the animation, so the F2 label follows the state.
// This is done here and not in an `on<>` handler: the slate takes Space with a handler, and a
// handler that takes a key closes the way for the handlers above; the root's `handle` still gets
// the key, because no widget took it.
//
// A key nobody below took may be one the settings bind to an action that means something now; a key
// the viewer sends the slate itself (`did`) is not looked up again.
bool ViewScreen::handle(talcite::ui::KeyEvent& what) {
    relabeled(*this);

    if (forwarding == 0 && modals_->current() == nullptr)
        if (const std::optional<Sight> act = sights(*this).struck(what.key()); act.has_value() && fits(*act, shown(*this))) {
            did(*this, *act);

            return true;
        }

    return Root::handle(what);
}

// The keys the screen takes before the focus: a chord of two steps from the settings. Its first key
// waits, and the next one belongs to the chord, not to the slate; the chord lasts one key, and any
// other key just abandons it. With a window open there is no chord.
bool ViewScreen::foresee(talcite::ui::KeyEvent& what) {
    const Keys<Sight> keys = sights(*this);

    if (waiting_.has_value()) {
        const talcite::ui::Key prefix = *waiting_;

        waiting_.reset();

        if (const std::optional<Sight> act = keys.after(prefix, what.key()); act.has_value() && fits(*act, shown(*this)))
            did(*this, *act);

        return true;
    }

    if (forwarding > 0 || modals_->current() != nullptr || !keys.prefix(what.key())) return false;

    waiting_ = what.key();

    return true;
}

}
