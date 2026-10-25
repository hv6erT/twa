#include "messages.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

// The messages of twa: a text with buttons in the window's frame, in the `unboxed` shape, so that
// messages and forms look alike. A message with OK (`note`, `noted`), an error (`failure`,
// `failed`), a question with buttons of the dialog section of `Lang` (`Question`).
namespace twa::ui {

// A message window: the title, the text and an OK button, in the given role (an error message, as
// in Midnight Commander, uses `twa.error`). Like every message of twa it uses the `unboxed` shape:
// text and buttons stand directly in the window's frame, centered, as in forms, so that messages
// and forms look alike. The button, Enter on the button and Esc close it; the closing is done by
// the handler, because a message does not leave the screen by itself. The handler holds a weak
// pointer, since a strong one would make a cycle: the window holds the button and the button holds
// the handler. The part of an error that says what happened does not go through `Lang`: it is the
// exception's `what()`, in English, so that whoever the user shows it to can read it. Whoever made
// it opens it: at once (`noted`), or as a window that comes by itself (`Panels::unbidden`).
std::shared_ptr<Hooked<talcite::ui::Message>> note(const std::string& title, const std::string& said, const char* role) {
    const Lang& told = Lang::instance();

    const auto one = std::make_shared<Hooked<talcite::ui::Message>>(title, said, unboxed);

    if (role != nullptr) one->role(role);

    const std::weak_ptr<talcite::ui::Message> weak = one;

    one->keep(one->buttons().add(told.get("error", "ok"))->on<talcite::ui::PickEvent>([weak](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    one->keep(escapable(*one));

    return one;
}

// A message window (`note`) opened on the modal stack at once.
std::shared_ptr<Hooked<talcite::ui::Message>> noted(talcite::ui::Modals& modals, const std::string& title,
                                                    const std::string& said, const char* role) {
    const auto one = note(title, said, role);

    modals.open(one);

    return one;
}

// An error message with the Error title and the error colors, not yet opened.
std::shared_ptr<Hooked<talcite::ui::Message>> failure(const std::string& said) {
    return note(Lang::instance().get("error", "title"), said, "twa.error");
}

// An error message (`failure`) opened on the modal stack at once.
std::shared_ptr<Hooked<talcite::ui::Message>> failed(talcite::ui::Modals& modals, const std::string& said) {
    const auto one = failure(said);

    modals.open(one);

    return one;
}

// A message button with its label and hot key from the dialog section of `Lang`, by key. It gets no
// action: whoever placed it registers for its `PickEvent`. For a button from any other section of
// `Lang`, of a message or of a form, the header offers `buttoned_as`.
std::shared_ptr<talcite::ui::Button> buttoned(talcite::ui::Message& one, const char* key) {
    const Lang& told = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(told.get("dialog", key, "text"));

    std::size_t at = 0;

    const std::string& letter = told.get("dialog", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

// A question with buttons, each with its label and hot key from `Lang` (the dialog section, by
// key), drawn in the error colors when the question warns (overwrite, removal, unsaved changes).
// `value()` is the key of the button picked.
//
// The first button is the answer Enter gives, since the focus starts on it, and it carries the
// same mark as OK in a form ([< Yes >]), so a question shows what Enter does just like a form.
Question::Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys)
    : Hooked<talcite::ui::Message>(std::move(title), std::move(said), unboxed) {
    if (alarming) role("twa.error");

    for (const char* key : keys) {
        const std::shared_ptr<talcite::ui::Button> made = buttoned(*this, key);

        made->primary(buttons().many() == 1);

        keep(made->on<talcite::ui::PickEvent>([this, key](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            value_ = key;
            changed_ = true;

            close();

            return true;
        }));
    }

    keep(escapable(*this));
}

}
