#include "twa/roster.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// The screen list window, like Screen list in Midnight Commander (Alt+`). It gets only the titles
// and the number of the screen shown, and gives back the number of the one chosen. It knows nothing
// of screens or terminals: the window does not switch, just as the search window does not search.
// Whoever knows what the numbers mean does the switching.
//
// A form without buttons, like the handbook window: the list itself is the answer. Enter chooses,
// Esc closes. The cursor starts on the screen shown, so that Enter without moving changes nothing.

struct Roster::Held {
    std::optional<std::size_t> chosen;
};

Roster::Roster(std::vector<std::string> titles, std::size_t shown)
    : Roster(Lang::instance().get("screens", "title"), std::move(titles), shown) {}

// The same window with another title, used for the list of shares on a server.
Roster::Roster(std::string title, std::vector<std::string> titles, std::size_t shown)
    : Hooked<talcite::ui::Form>(std::move(title)), kept_(std::make_unique<Held>()) {
    const auto list = std::make_shared<talcite::ui::List>(
        talcite::ui::plenty, static_cast<int>(std::clamp(titles.size(), std::size_t{1}, std::size_t{16})));

    for (std::size_t at = 0; at < titles.size(); ++at) {
        const auto item = std::make_shared<talcite::ui::ListItem>(std::move(titles[at]));

        keep(item->on<talcite::ui::PickEvent>([this, at](talcite::ui::PickEvent&) {
            kept_->chosen = at;

            close();

            return true;
        }));

        list->children().add(item);

        if (at == shown) list->current(*item);
    }

    body()->children().add(list);

    // Esc closes, as in every window of ours. The handler is set on the window itself rather than
    // through `escapable`, because this runs in the constructor, where there is no pointer to the
    // window yet to hand over.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        close();

        return true;
    }));
}

Roster::~Roster() = default;

// The number of the chosen title, or nothing when the window was closed without a choice.
std::optional<std::size_t> Roster::which() const { return kept_->chosen; }

}
