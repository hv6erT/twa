#include "picker.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/listitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "talcite/view.hpp"
#include "dialogs.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// A list setting with names, such as the columns of a panel or the sources of films, is chosen in a
// window of its own rather than typed: the row shows the chosen names in the language of the program
// (`Chooser`), and Enter on it opens the window (`Picker`) with every name the setting knows, each
// with a check box, the chosen ones first in their order. Space or a click turns a name on or off,
// Ctrl+Up and Ctrl+Down move it, and OK gives the names that are on, in the order of the window.
// The window works on its own copy; Cancel and Esc leave the setting as it was.

namespace {

// The cells the mark of the row takes at its right edge, with the gap before it, as in a selection.
constexpr int aside = 2;

// The text cut to `room` cells with the ellipsis of the skin at the end, when it does not fit.
std::string cut(const std::string& text, int room, char32_t mark) {
    if (room <= 0) return {};

    if (talcite::measured(text).wide <= room) return text;

    std::string made;
    int wide = 0;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        at = talcite::cluster_after(text, at);

        const int cells = talcite::width(std::string_view{text}.substr(from, at - from));

        if (wide + cells > room - 1) break;

        made.append(text, from, at - from);
        wide += cells;
    }

    return made + talcite::utf8::encode(mark);
}

// A name in the window: the check box and the label. The row does not take Enter, which confirms
// the window, nor Space, which the window turns into a switch of the current row; a click or a
// double click switches the row it lands on.
class PickRow final : public talcite::ui::ListItem {
public:
    // The row at `at` of the owner's names.
    PickRow(Picker& owner, std::size_t at) : talcite::ui::ListItem(std::string{}), owner_(owner), at_(at) {}

protected:
    using talcite::ui::ListItem::handle;

    // Keys go to the window.
    bool handle(talcite::ui::KeyEvent&) override { return false; }

    // A click makes the row current and switches it.
    bool handle(talcite::ui::ClickEvent&) override { return clicked(); }

    // The second click of a double click switches the row again, as every click does.
    bool handle(talcite::ui::DoubleClickEvent&) override { return clicked(); }

private:
    // The focus on the row, then the switch.
    bool clicked() {
        if (!enabled()) return false;

        if (root() != nullptr) focus();

        owner_.toggled(at_);

        return true;
    }

    Picker& owner_;
    std::size_t at_;
};

}

// The control has the role of a selection, so a skin shows it like one, with the same mark.
Chooser::Chooser() { role("talcite.select"); }

// The names shown in the row.
void Chooser::text(std::string given) { text_ = std::move(given); }

// One row, as wide as the room it is given: the setting puts it in a box of its own width.
talcite::ui::Size Chooser::wants(talcite::ui::Size room) const { return {room.wide, std::min(1, room.high)}; }

// No children.
int Chooser::capacity() const { return 0; }

// The names cut to the room, with the mark of a selection at the right edge, in the role of the
// state (focused, disabled or plain), as a selection paints itself.
talcite::View Chooser::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    const talcite::ui::Skin& how = skin();
    const talcite::Style look = how.style(!enabled() ? role() + ".disabled" : focused() ? role() + ".focus" : role());

    made.fill({{-seen.at.x, -seen.at.y}, {given.wide, 1}}, look);

    if (given.wide <= 0) return made;

    made.put({given.wide - 1 - seen.at.x, -seen.at.y}, how.glyph(role() + ".mark"), look);
    made.put({-seen.at.x, -seen.at.y}, cut(text_, given.wide - aside, how.glyph("talcite.elide")), look);

    return made;
}

// Enter or Space opens the window: the control says so with `PickEvent`, and the setting opens it.
bool Chooser::handle(talcite::ui::KeyEvent& what) {
    if (!enabled() || what.mods().ctrl || what.mods().alt) return false;

    if (what.key().code() != talcite::ui::Code::enter && what.key().letter() != U' ') return false;

    (void)trigger(talcite::ui::PickEvent{});

    return true;
}

// A click takes the focus and opens the window, as Enter does.
bool Chooser::handle(talcite::ui::ClickEvent&) {
    if (!enabled()) return true;

    if (root() != nullptr) focus();

    (void)trigger(talcite::ui::PickEvent{});

    return true;
}

// The window with the names in the given order, a hint under them, and OK and Cancel. OK keeps the
// names that are on, in the order of the list.
Picker::Picker(std::string title, std::vector<Pick> picks) : Hooked<talcite::ui::Form>(std::move(title)), picks_(std::move(picks)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    int wide = 0;

    for (const Pick& one : picks_) wide = std::max(wide, talcite::measured(one.label).wide);

    list_ = std::make_shared<talcite::ui::List>(wide + 4, std::max(static_cast<int>(picks_.size()), 1));

    for (std::size_t at = 0; at < picks_.size(); ++at) {
        list_->children().add(std::make_shared<PickRow>(*this, at));
        shown(at);
    }

    const auto hint = std::make_shared<talcite::ui::Span>(said.get("picker", "hint"));

    hint->role("twa.hint");
    hint->wrapped(true);

    body()->children().add(list_);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(hint);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        std::vector<std::string> made;

        for (const Pick& one : picks_)
            if (one.on) made.push_back(one.value);

        chosen_ = std::move(made);

        close();

        return true;
    }));
}

// Turns the name at `at` on or off.
void Picker::toggled(std::size_t at) {
    if (at >= picks_.size()) return;

    picks_[at].on = !picks_[at].on;

    shown(at);
}

// Moves the current name by `by` places, with the cursor; at either end it stays.
void Picker::moved(int by) {
    const std::optional<std::size_t> now = list_->which();

    if (!now.has_value()) return;

    const auto to = static_cast<std::ptrdiff_t>(*now) + by;

    if (to < 0 || to >= static_cast<std::ptrdiff_t>(picks_.size())) return;

    const auto there = static_cast<std::size_t>(to);

    std::swap(picks_[*now], picks_[there]);

    shown(*now);
    shown(there);

    list_->which(there);
}

// Whether the focus stands on the list, not on a button.
bool Picker::listing() const {
    const talcite::ui::ListItem* one = list_->current();

    return one != nullptr && one->focused();
}

// Writes the check box and the label of the name at `at` into its row.
void Picker::shown(std::size_t at) {
    auto* row = dynamic_cast<talcite::ui::ListItem*>(list_->children()[at].get());

    if (row != nullptr) row->text((picks_[at].on ? "[x] " : "[ ] ") + picks_[at].label);
}

// On the list: Space switches the current name, Ctrl+Up and Ctrl+Down move it, and Enter confirms
// the window, as everywhere in the window's forms. Everything else, and every key on the buttons,
// goes to the dialog: the arrows move between the controls, letters press buttons.
bool Picker::handle(talcite::ui::KeyEvent& what) {
    if (listing() && !what.mods().alt) {
        const talcite::ui::Code code = what.key().code();

        if (what.mods().ctrl && (code == talcite::ui::Code::up || code == talcite::ui::Code::down)) {
            moved(code == talcite::ui::Code::up ? -1 : 1);

            return true;
        }

        if (!what.mods().ctrl && what.key().letter() == U' ') {
            if (const std::optional<std::size_t> at = list_->which(); at.has_value()) toggled(*at);

            return true;
        }

        if (!what.mods().ctrl && code == talcite::ui::Code::enter) {
            (void)trigger(talcite::ui::SubmitEvent{});

            return true;
        }
    }

    return talcite::ui::Form::handle(what);
}

// Opens the window on the modal stack that holds `near`, above everything on it; nothing when
// `near` stands on no stack, as outside a window.
std::shared_ptr<Picker> picked_over(talcite::ui::Node& near, std::string title, std::vector<Pick> picks) {
    talcite::ui::Modals* modals = layered(near);

    if (modals == nullptr) return nullptr;

    const auto made = std::make_shared<Picker>(std::move(title), std::move(picks));

    modals->open(made);

    return made;
}

}
