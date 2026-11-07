#include "twa/strokedialog.hpp"

#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"
#include "sights.hpp"
#include "strokes.hpp"

// The window that records a shortcut for one action (the button after a field on the Shortcuts
// page, or Ctrl+K in it). One presses what one wants to work with, and the frame shows it: a key,
// or a key and a second one (a chord, "Ctrl+X X"), or in the panels a gesture of the mouse clicked
// in the frame. After the first key the frame waits a moment for a second (`stroke_pause`), with
// no sign of the waiting; without it the key alone is the shortcut. A second key or a gesture ends
// the recording at once. Only then Set or Replace come to life and the focus goes to the one that
// can be pressed, so Enter, Tab and Esc work as usual again; Record again starts anew.
//
// While the frame listens it takes every key, Esc, Tab and Enter included, since each can be part
// of a shortcut: the mouse can always leave the window. What one shortcut may not share with
// another action (`Keys::holders`, the rule of the settings, which also forbids a key that begins
// another one's chord) dims Set and lights Replace instead, which takes the shortcut from the
// others: one shortcut never belongs to two actions. A shortcut the action has already dims both.
// The window only hands over the answer (`answer`); the page changes its fields.
namespace twa::ui {

namespace {

// The frame has caught something: a key, a second key, a gesture, or the end of the waiting.
class CaughtEvent : public talcite::ui::Event {};

// The frame that listens. It takes the focus at once and every key while listening; a gesture
// counts only where the action is one of the panels (`mousy`). A plain click with the left button
// only gives it the focus: it is no gesture, it always moves the cursor.
//
// A key travels up two ways in talcite, to the widgets (`handle`) and to the listeners (`on`),
// and a widget that takes it stops only the first: the window's Esc (`escapable`) is a listener.
// So the frame takes a recorded key both ways, its listener answering as `handle` did.
class Catcher final : public Hooked<talcite::ui::Frame> {
public:
    // A frame for keys and, with `mousy`, for gestures, waiting.
    explicit Catcher(bool mousy) : mousy_(mousy), words_(std::make_shared<talcite::ui::Span>(std::string{})) {
        words_->justify(talcite::ui::Justify::center);
        children().add(words_);
        shown();

        keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) { return taken_; }));
    }

    // A frame takes the focus.
    [[nodiscard]] bool focusable() const override { return true; }

    // Fifty cells, or the room when it is narrower, and a row between the edges. The frame sets
    // the width of the window, and the sentences under it wrap to it.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        return {std::min(50, room.wide), std::min(3, room.high)};
    }

    // Whether the recording is over.
    [[nodiscard]] bool done() const { return !listening_; }

    // The first key, when one is pressed.
    [[nodiscard]] const std::optional<talcite::ui::Key>& first() const { return first_; }

    // The second key of a chord, when one is pressed.
    [[nodiscard]] const std::optional<talcite::ui::Key>& then() const { return then_; }

    // The gesture, when one is clicked.
    [[nodiscard]] const std::optional<Gesture>& gesture() const { return gesture_; }

    // Forgets what was recorded and listens again.
    void reset() {
        waiting_.stop();
        first_.reset();
        then_.reset();
        gesture_.reset();
        listening_ = true;
        shown();
    }

    // Ends the recording now, without waiting for a second key: the window has seen that the first
    // one can begin no shortcut.
    void stop() {
        if (listening_) ended();
    }

    // What the frame shows from now on.
    void shown() {
        const Lang& said = Lang::instance();

        if (gesture_.has_value()) {
            words_->text(Keys<Act>::written(*gesture_));
        } else if (first_.has_value()) {
            words_->text(Keys<Act>::written(Chord{*first_, then_}));
        } else {
            words_->text(said.get("stroke", "waiting"));
        }

        words_->role(first_.has_value() || gesture_.has_value() ? "talcite.normal" : "twa.hint");
    }

protected:
    // While listening every key is recorded: the first waits for a second, the second ends it. Once
    // over, keys go their usual way.
    bool handle(talcite::ui::KeyEvent& what) override {
        taken_ = listening_;

        if (!listening_) return false;

        if (!first_.has_value()) {
            first_ = what.key();
            shown();
            waited();
            told();

            return true;
        }

        then_ = what.key();
        ended();

        return true;
    }

    // A paste while listening is nobody's: it is no key.
    bool handle(talcite::ui::PasteEvent&) override { return listening_; }

    // A click: the focus, and in the panels a gesture, which ends the recording and stands in
    // place of any key pressed before it.
    bool handle(talcite::ui::ClickEvent& what) override {
        focus();

        const bool plain = what.button() == talcite::ui::Mouse::left && what.mods() == talcite::ui::Mods{};
        const bool button =
            what.button() == talcite::ui::Mouse::left || what.button() == talcite::ui::Mouse::right || what.button() == talcite::ui::Mouse::middle;

        if (!mousy_ || !listening_ || plain || !button) return true;

        first_.reset();
        then_.reset();
        gesture_ = Gesture{what.button(), false, what.mods()};
        ended();

        return true;
    }

    // A double click of the left button, which follows its own click: it replaces the click it
    // began with (Ctrl+Click becomes Ctrl+DoubleClick), or after a plain click, which recorded
    // nothing, it is the gesture. The right button's double click is no gesture.
    bool handle(talcite::ui::DoubleClickEvent& what) override {
        if (!mousy_ || what.button() != talcite::ui::Mouse::left) return true;

        const Gesture single{talcite::ui::Mouse::left, false, what.mods()};
        const bool began = listening_ ? !first_.has_value() && !gesture_.has_value() : gesture_ == single;

        if (!began) return true;

        gesture_ = Gesture{talcite::ui::Mouse::left, true, what.mods()};
        ended();

        return true;
    }

private:
    // Waits for the second key; when none comes, the first is the shortcut.
    void waited() {
        talcite::ui::Root* top = root();

        if (top == nullptr) return;

        waiting_ = top->schedule().after(stroke_pause, [weak = weak_from_this()] {
            const auto kept = std::static_pointer_cast<Catcher>(weak.lock());

            if (kept && kept->listening_) kept->ended();
        });
    }

    // The recording is over.
    void ended() {
        waiting_.stop();
        listening_ = false;
        shown();
        told();
    }

    // Lets the window know.
    void told() {
        CaughtEvent one;

        (void)trigger(one);
    }

    bool mousy_;
    bool listening_ = true;
    bool taken_ = false;
    std::optional<talcite::ui::Key> first_;
    std::optional<talcite::ui::Key> then_;
    std::optional<Gesture> gesture_;
    talcite::ui::Timer waiting_;
    std::shared_ptr<talcite::ui::Span> words_;
};

}

template <typename Action>
struct StrokeDialog<Action>::Held {
    Action act;
    Keys<Action> keys;
    std::shared_ptr<Catcher> catcher;
    std::shared_ptr<talcite::ui::Span> warning;
    std::shared_ptr<talcite::ui::Button> set;
    std::shared_ptr<talcite::ui::Button> replace;
    std::shared_ptr<talcite::ui::Button> again;
    std::optional<Answer> answer;

    // The label of an action, as the Shortcuts page shows it.
    [[nodiscard]] static std::string named(Action one) {
        return Lang::instance().get("settings", "shortcuts", Keys<Action>::branch(), Keys<Action>::name(one));
    }

    // What the frame recorded, once it is over: a chord or a gesture.
    [[nodiscard]] Answer recorded() const {
        Answer made;

        if (catcher->gesture().has_value()) made.gesture = catcher->gesture();
        else if (catcher->first().has_value()) made.chord = Chord{*catcher->first(), catcher->then()};

        return made;
    }

    // Who has the shortcut already, or a part of it.
    [[nodiscard]] std::vector<typename Keys<Action>::Taken> holding(const Answer& made) const {
        if (made.gesture.has_value()) return keys.holders(*made.gesture);

        if (made.chord.has_value()) return keys.holders(*made.chord);

        return {};
    }
};

// Builds the window for the action, with the keys of its screen as the page has them now.
template <typename Action>
StrokeDialog<Action>::StrokeDialog(Action act, Keys<Action> keys)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("stroke", "title"), {Held::named(act)})),
      kept_(std::make_unique<Held>(Held{act, std::move(keys), {}, {}, {}, {}, {}, {}})) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;
    constexpr bool mousy = std::is_same_v<Action, Act>;

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("stroke", mousy ? "ask" : "ask_keys")));

    kept.catcher = std::make_shared<Catcher>(mousy);

    body()->children().add(kept.catcher);

    if (mousy) {
        const auto mouse = std::make_shared<talcite::ui::Span>(said.get("stroke", "mouse"));

        mouse->role("twa.hint");
        mouse->wrapped(true);

        body()->children().add(mouse);
    }

    kept.warning = std::make_shared<talcite::ui::Span>(std::string{});
    kept.warning->wrapped(true);

    body()->children().add(kept.warning);

    const auto unseen = std::make_shared<talcite::ui::Span>(said.get("stroke", "unseen"));

    unseen->role("twa.hint");
    unseen->wrapped(true);

    body()->children().add(unseen);

    kept.set = buttoned_as(*this, "stroke", "set");
    kept.replace = buttoned_as(*this, "stroke", "replace");
    kept.again = buttoned_as(*this, "stroke", "again");

    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    kept.set->primary(true);
    kept.set->enabled(false);
    kept.replace->enabled(false);
    kept.again->enabled(false);

    keep(on<CaughtEvent>([this](CaughtEvent&) {
        caught();

        return true;
    }));

    // Set and Replace give the answer and close; each is lit only when it can be pressed.
    for (const auto& [button, replacing] : {std::pair{kept.set, false}, std::pair{kept.replace, true}})
        keep(button->template on<talcite::ui::PickEvent>([this, replacing](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();

            Answer made = kept_->recorded();

            made.replacing = replacing;
            kept_->answer = std::move(made);
            close();

            return true;
        }));

    keep(kept.again->template on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->catcher->reset();
        caught();
        kept_->catcher->focus();

        return true;
    }));

    closes(*cancel);

    keep(escapable(*this));
}

template <typename Action>
StrokeDialog<Action>::~StrokeDialog() = default;

// What the user chose, or nothing when the window was closed without a choice.
template <typename Action>
std::optional<typename StrokeDialog<Action>::Answer> StrokeDialog<Action>::answer() const {
    return kept_->answer;
}

// What the frame shows: the recorded shortcut, or the word of waiting.
template <typename Action>
std::string StrokeDialog<Action>::recorded() const {
    const Answer made = kept_->recorded();

    if (made.gesture.has_value()) return Keys<Action>::written(*made.gesture);

    if (made.chord.has_value()) return Keys<Action>::written(*made.chord);

    return {};
}

// Puts the focus on the frame, once the window stands on the stack.
template <typename Action>
void StrokeDialog<Action>::begin() {
    kept_->catcher->focus();
}

// The buttons and the warning after the frame caught something. While it listens only Cancel
// works; once it is over, Set when the shortcut is free, Replace when others have it (they are
// named with what they have), neither when the action has it already or the key is one of the
// screen's own (`Keys::fixed`), which also ends the recording at once, since no chord may begin
// with it; Record again always. The button that can be pressed is the primary one and takes the
// focus.
template <typename Action>
void StrokeDialog<Action>::caught() {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    if (!kept.catcher->done() && kept.catcher->first().has_value() && !kept.catcher->then().has_value() &&
        Keys<Action>::fixed(*kept.catcher->first())) {
        kept.catcher->stop();

        return;
    }

    if (!kept.catcher->done()) {
        kept.set->enabled(false);
        kept.replace->enabled(false);
        kept.again->enabled(false);
        kept.warning->text({});

        return;
    }

    const Answer made = kept.recorded();
    const std::vector<typename Keys<Action>::Taken> holding = kept.holding(made);
    const std::string written = recorded();

    bool own = false;
    std::string others;

    for (const typename Keys<Action>::Taken& one : holding) {
        if (one.act == kept.act && one.written == written) own = true;

        if (!others.empty()) others += ", ";

        others += filled(said.get("stroke", "holder"), {Held::named(one.act), one.written});
    }

    kept.again->enabled(true);
    kept.warning->role("twa.setting.flag");

    if (made.chord.has_value() && Keys<Action>::fixed(made.chord->first)) {
        kept.set->enabled(false);
        kept.replace->enabled(false);
        kept.warning->text(Keys<Action>::fixed_told({written}));
        kept.again->focus();

        return;
    }

    if (own) {
        kept.set->enabled(false);
        kept.replace->enabled(false);
        kept.warning->text(filled(said.get("stroke", "own"), {Held::named(kept.act), written}));
        kept.again->focus();

        return;
    }

    kept.set->primary(holding.empty());
    kept.replace->primary(!holding.empty());

    if (!holding.empty()) {
        kept.set->enabled(false);
        kept.replace->enabled(true);
        kept.warning->text(filled(said.get("stroke", "taken"), {others}));
        kept.replace->focus();

        return;
    }

    kept.set->enabled(true);
    kept.replace->enabled(false);
    kept.warning->text({});
    kept.set->focus();
}

template class StrokeDialog<Act>;
template class StrokeDialog<Deed>;
template class StrokeDialog<Sight>;
template class StrokeDialog<Twig>;

}
