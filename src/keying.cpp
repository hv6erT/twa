#include "keying.hpp"

#include <optional>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/span.hpp"
#include "twa/fetch.hpp"
#include "twa/layout.hpp"
#include "dialogs.hpp"

// The key and the address in the two windows that take a key, Accept invitation and Add a friend.
// The key field is covered like a password until Show the key is ticked. The whole message from
// the key window's Copy may be pasted into it: the key is picked out of the message and stays alone
// in the field, the addresses go into the address field when that is empty (`share::handed`), and
// the window's last row says so before anything is pressed.
namespace twa::ui {

namespace {

// The field's width: a key of digits, the longest, with room for the caret; a pasted message
// scrolls.
constexpr int key_wide = 40;

}

// The key field, covered, with its Show the key switch, and the address field. The switch's hook
// comes back in `heard`, for the window to keep.
Keying keying(const Lang& said) {
    Keying made;

    made.key = std::make_shared<talcite::ui::Field>(key_wide);
    made.key->concealed(true);
    made.show = ticked(said, "accept", "show", false);
    made.reaches = std::make_shared<talcite::ui::Field>(key_wide);

    made.heard.push_back(made.show->on<talcite::ui::PickEvent>([&key = *made.key, &show = *made.show](talcite::ui::PickEvent&) {
        key.concealed(!show.ticked());

        return false;
    }));

    return made;
}

// The rows of the key and the address in the window's grid: each label with its field, and under
// the key the switch and a hint from `hint_section` (`accept` or `befriend`: what to paste), under
// the address what empty means.
void rowed(talcite::ui::Grid& rows, const Keying& one, const Lang& said, const char* hint_section) {
    const auto label = [&said](const char* key) { return std::make_shared<talcite::ui::Span>(said.get("accept", key)); };
    const auto blank = [] { return std::make_shared<talcite::ui::Blank>(); };

    rows.children().add({ranked({label("key"), one.key}),
                         ranked({blank(), one.show}),
                         ranked({blank(), std::make_shared<Hint>(said.get(hint_section, "key_hint"))}),
                         ranked({label("address"), one.reaches}),
                         ranked({blank(), std::make_shared<Hint>(said.get("accept", "address_hint"))})});
}

// What the key field holds now, for the window's last row: a key alone is recognized; a message
// with a key leaves the key alone in the field and, when the address field is empty, puts its
// addresses there. Nothing to say when there is no key in it.
std::string recognized(Keying& one) {
    const Lang& said = Lang::instance();

    if (share::heard(one.key->text())) return said.get("accept", "recognized");

    const share::Handed found = share::handed(one.key->text());

    if (!found.key) return {};

    one.key->text(share::spelled(*found.key));

    if (found.reaches.empty() || !one.reaches->text().empty()) return said.get("accept", "recognized");

    std::string reaches;

    for (const std::string& each : found.reaches) reaches += (reaches.empty() ? "" : ", ") + each;

    one.reaches->text(std::move(reaches));

    return said.get("accept", "recognized_both");
}

}
