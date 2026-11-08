#include "twa/hooked.hpp"

#include <memory>

#include "talcite/button.hpp"
#include "talcite/form.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"

#include "tal/testing.hpp"

// A button that only leaves closes its window when picked, and the window stays alive through its
// own closing; a button that was not handed over does nothing.
TRIAL("Hooked: closes makes a button close its window") {
    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    auto window = std::make_shared<twa::ui::Hooked<talcite::ui::Form>>("Window");

    const std::shared_ptr<talcite::ui::Button> leave = window->buttons().add("Close");
    const std::shared_ptr<talcite::ui::Button> other = window->buttons().add("Other");

    window->closes(*leave);
    modals->open(window);

    const std::weak_ptr<talcite::ui::Node> seen = window;

    window.reset();

    other->pick();
    OUGHT(modals->current() == seen.lock().get());

    leave->pick();
    OUGHT(modals->current() == nullptr);
    OUGHT(seen.expired());
}
