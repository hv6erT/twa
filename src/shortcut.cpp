#include "shortcut.hpp"

#include <string>
#include <utility>

#include "tal/key.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"

namespace twa {

// A command at the foot of the screen, in the class "shortcut": its key (or its icon, when it has
// no key) in the look of the part "key", then its text, which it follows when it changes; in a bar
// narrower than `roomy` columns its key alone. A click runs it (the document gives it the state
// `hover` under the mouse).
Shortcut::Shortcut(std::shared_ptr<tal::Action> one, int roomy) : action_(std::move(one)), roomy_(roomy) {
    set_classes({"shortcut"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        what.take();
        action_->run();
    }));
    hooks_.add(action_->on<tal::Altered>([this](tal::Altered&) { relayout(); }));
}

// The key, a space, the text between spaces; in a bar narrower than its room, the key and a space,
// when the command has one.
tal::Size Shortcut::measure(tal::Limits room) const {
    const std::string key = key_of();
    const int keyed = tal::text::width(key, rendering());

    if (!key.empty() && room.most.wide < roomy_) return tal::Size{keyed + 1, 1};

    return tal::Size{keyed + tal::text::width(action_->text(), rendering()) + 2, 1};
}

// The key in the look of "key", then " text " in the look of the command, or a space alone where
// it is given only room for the key.
void Shortcut::paint(tal::Canvas& onto) const {
    const std::string key = key_of();
    const int x = onto.put({0, 0}, key, look("key"));
    const bool bare = !key.empty() && onto.size().wide <= x + 1;

    (void)onto.put({x, 0}, bare ? std::string{" "} : " " + action_->text() + " ", look());
}

// The key of the command as the foot of the screen writes it ("Ctrl+P"), or its icon (the glyph of
// the skin) when it has no key; nothing when it has neither.
std::string Shortcut::key_of() const {
    if (action_->key()) return tal::to_string(*action_->key());

    return action_->icon() ? std::string{glyph(*action_->icon())} : std::string{};
}

}
