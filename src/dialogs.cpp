#include "dialogs.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/float.hpp"
#include "talcite/row.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "hotkey.hpp"

// The small dialogs hand over their result like every window of twa: through `value()` and
// `changed()`, while the caller registers for the window's `CloseEvent`, as with `FindDialog`,
// `LibraryDialog` and `CardDialog`. The dialogs take no callback, so anyone can learn how a dialog
// ended. The window keeps the hooks of all its listeners (`Hooked::keep`), the caller's listener of
// its closing among them, so each of them goes together with the window.
//
// The close is announced on the window before it leaves the tree (`Layer::closing`), so the
// caller's handler already sees the answer set. Esc closes without an answer and leaves
// `changed()` false. Button handlers reach the window through `this`: a button is a child of the
// window, so its handler cannot outlive the window. While closing, the window holds itself
// (`shared_from_this`), because once taken off the modal stack it could otherwise be destroyed in
// the middle of its own handler.
//
// Here are the parts of windows shared by the screens: closing on Esc, F1 for the help, the modal
// stack a window stands in, room for the menu line and the key bar, a form with OK and Cancel, a
// switch. Everything takes the modal stack (`Modals&`), not the screen: a window only needs
// somewhere to be placed.
namespace twa::ui {

// The modal stack the window stands in, or null. A window opened from a window (candidates from the
// plan and from the card) goes on top of it.
talcite::ui::Modals* layered(talcite::ui::Node& one) {
    for (talcite::ui::Node* up = one.parent(); up != nullptr; up = up->parent())
        if (auto* found = dynamic_cast<talcite::ui::Modals*>(up)) return found;

    return nullptr;
}

// F1 in the window opens the help at the window's own chapter, above the window; closing the help
// returns to the window. The keys in it come from the settings of the panel screen the window
// stands on. The window keeps the hook.
talcite::ui::Hook helpful(talcite::ui::Modal& one, std::string section) {
    return one.on<talcite::ui::KeyEvent>([&one, section](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::f1) return false;

        const auto* panels = dynamic_cast<const Panels*>(one.root());

        if (talcite::ui::Modals* modals = layered(one))
            modals->open(panels != nullptr ? std::make_shared<Help>(section, panels->settings()) : std::make_shared<Help>(section));

        return true;
    });
}

// Esc closes every window of ours. This is a rule of twa, not of talcite: the library leaves Escape
// to the caller, together with the default button, so that a window with something to lose can ask
// first. None of ours has, so one handler serves them all. The handler hangs on the window itself
// and cannot outlive it, so a reference is enough; while closing, the window holds itself. The
// window keeps the hook.
talcite::ui::Hook escapable(talcite::ui::Modal& one) {
    return one.on<talcite::ui::KeyEvent>([&one](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto kept = one.shared_from_this();

        one.close();

        return true;
    });
}

// A large window leaves the menu line and the key bar visible: the card, the plan and the history,
// with content filling the screen, cover neither. The window asks for its size with a room two
// lines lower than the screen; the modal stack measures the room from the screen, so the answer is
// the same on every ask. On a very small screen the content wins over the margin: when fewer than
// ten lines would remain, the window takes the whole room.
void spare(talcite::ui::Modal& one) {
    if (one.children().empty()) return;

    const std::shared_ptr<talcite::ui::Node> inside = one.children()[0];
    const std::weak_ptr<talcite::ui::Node> weak = inside;

    one.children().clear();

    const auto box = std::make_shared<talcite::ui::Box>([weak](talcite::ui::Size room) {
        const talcite::ui::Size less{room.wide, room.high - 2 >= 10 ? room.high - 2 : room.high};
        const auto kept = weak.lock();

        return kept ? kept->wants(less) : less;
    });

    box->children().add(inside);
    one.children().add(box);
}

// Adds OK and Cancel to a form. The talcite `Form` gives the title, the content slot and the row of
// buttons; this adds what is ours: button labels from `Lang`, OK as the primary button, Cancel and
// Esc closing the form, and Enter in a field pressing OK. The caller adds the content to `body()`
// and hangs the action on `ok`; closing after OK is also the caller's job, because only the caller
// knows whether the action succeeded. `okayed` adds the buttons to a form that already exists, also
// to a window that is itself a form (`Prompt`, `Pattern`). The handlers hang on the form or on its
// button, so they cannot outlive the form and a reference is enough. Their hooks come back in
// `heard`, for the form to keep.
//
// talcite announces Enter in a field as a `SubmitEvent`, and the event bubbles up, so one handler
// on the form covers every field the window has. A field does not know the button, but the form
// does. Enter on a focused button is taken by the button itself, so no `SubmitEvent` arises then.
Okayed okayed(talcite::ui::Form& form, const Lang& said) {
    Okayed made;

    made.ok = form.buttons().add(said.get("dialog", "ok", "text"));
    made.cancel = form.buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, key] : {std::pair{made.ok, "ok"}, std::pair{made.cancel, "cancel"}}) {
        hotkeyed(button->keys(), said.get("dialog", key, "key"));
    }

    made.ok->primary(true);

    made.heard.push_back(form.on<talcite::ui::SubmitEvent>([&ok = *made.ok](talcite::ui::SubmitEvent&) {
        ok.pick();

        return true;
    }));

    made.heard.push_back(made.cancel->on<talcite::ui::PickEvent>([&form](talcite::ui::PickEvent&) {
        const auto kept = form.shared_from_this();

        form.close();

        return true;
    }));

    made.heard.push_back(escapable(form));

    return made;
}

// The last row of a window that does one thing, in the form's footer, so its content cannot push
// the row out of the window: on the left the window's `status` (what the deed will be, or what is
// wrong), on the right the button named after the deed (`act`: Share, Accept, Add, Copy) and the
// one that leaves (`leave`: Cancel, Close). The deed's button is the primary one and Enter in a
// field presses it; `leave` and Esc close the window. The caller hangs the deed on `act`, and
// closes the window when the deed is done. The hooks come back in `heard`, for the form to keep.
Acted acted(talcite::ui::Form& form, std::shared_ptr<talcite::ui::Button> act, std::shared_ptr<talcite::ui::Button> leave,
            std::shared_ptr<talcite::ui::Node> status) {
    Acted made{std::move(act), std::move(leave), {}};

    made.act->primary(true);

    const auto buttons = std::make_shared<talcite::ui::Row>(1);

    buttons->children().add({made.act, made.leave});

    const auto right = std::make_shared<talcite::ui::Right>();

    right->children().add(buttons);

    const auto last = std::make_shared<talcite::ui::Row>(1);

    last->children().add({std::move(status), right});
    form.footer()->children().add(padded(last, 0));

    made.heard.push_back(form.on<talcite::ui::SubmitEvent>([&deed = *made.act](talcite::ui::SubmitEvent&) {
        deed.pick();

        return true;
    }));

    made.heard.push_back(made.leave->on<talcite::ui::PickEvent>([&form](talcite::ui::PickEvent&) {
        const auto kept = form.shared_from_this();

        form.close();

        return true;
    }));

    made.heard.push_back(escapable(form));

    return made;
}

// A button with its hot key from `Lang` (section.key.text and section.key.key), for a row a window
// builds itself rather than the centered row of the form.
std::shared_ptr<talcite::ui::Button> keyed(const Lang& said, const char* section, const char* key) {
    const auto made = std::make_shared<talcite::ui::Button>(said.get(section, key, "text"));

    hotkeyed(made->keys(), said.get(section, key, "key"));

    return made;
}

// Room around a form's content: two cells from the side frames and `top` empty rows above (one
// under the title for the content, none for the footer, which the form already sets an empty row
// under the content).
std::shared_ptr<talcite::ui::Inset> padded(std::shared_ptr<talcite::ui::Node> inside, int top) {
    const auto made = std::make_shared<talcite::ui::Inset>(2, top);

    made->children().add(std::move(inside));

    return made;
}

// A new, empty form with the given title and OK and Cancel already in place. The form keeps the
// hooks of its buttons, and the caller's too.
Boxed boxed(const Lang& said, const std::string& title) {
    Boxed made;

    made.form = std::make_shared<Hooked<talcite::ui::Form>>(title);

    Okayed buttons = okayed(*made.form, said);

    made.form->keep(std::move(buttons.heard));

    made.ok = buttons.ok;
    made.cancel = buttons.cancel;

    return made;
}

// A switch with its label and hot key from `Lang` (for example `sort.reverse.text` and
// `sort.reverse.key`).
std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key, bool on) {
    const auto made = std::make_shared<talcite::ui::Tick>(said.get(section, key, "text"), on);

    hotkeyed(made->keys(), said.get(section, key, "key"));

    return made;
}

}
