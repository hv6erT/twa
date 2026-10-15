#include "twa/setting.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/store.hpp"
#include "picker.hpp"
#include "text.hpp"

namespace twa::ui {

// A setting as a node, with `Settings` left unchanged. The node knows its address in the store and
// nothing more: it gets the type from `T`, the current value from its control and the built-in value
// from `plain<T>`. The store's bottom layer is the only place where a default value is written, so
// there is nothing to duplicate in a table. The node does not keep the store: it gets it for the
// length of one call, for reading at construction and in `revert`, for writing in `apply`, and that
// write is called by the screen, which holds `Settings&`. The options window builds its pages from
// these nodes and knows nothing about the settings beyond what a node tells it through an event.
//
// The control follows the type: `bool` is a `Tick`, `int` a field of digits (with a range when one
// is given), `std::string` a `Field`, or a `Select` when there is a list of words; a list of words
// (`std::vector<std::string>`) is a wider field with comma-separated words, as on the item card, and
// its list of values is then a dictionary rather than a choice. A list of words with labels for its
// dictionary is chosen in a window instead (`Chooser` in the row, `Picker` above the page), with the
// labels in place of the words. The row holds the label, the control and an asterisk that appears
// only when the value differs from the built-in one, so a single glance shows what the user changed;
// a value the window warns about has an exclamation mark in place of the asterisk (`flagged`). What
// they would get back (`fallback`) is shown in the window's hint line for the focused setting. The
// row itself has no room for it: a label, a 24-column field and the built-in value do not fit in an
// 80-column window. A text field may have a word beside it that says what its value stands for
// (`aside`), such as the key behind "auto".
//
// The value lives in the control as a draft: `value()` reads it from there, and only `apply(into)`
// writes it into `Settings`. `restore()` brings back the built-in value, and it is the only kind of
// reset, so nothing ever acts on settings that are out of view. Ctrl+D on the control calls
// `restore()`.
//
// Notification goes through the `Handler` mechanism: `SettingEvent` travels up the tree, and
// `target()` gives the sender and its path, so a window could catch the events on the form without
// knowing the nodes. Nothing in the program catches it today, only a test listens: the options window
// reads the values on OK and the skin is applied after it closes. The event stays for changes that
// are meant to take effect at once. A change from the control is noticed in two ways, because
// controls report differently: `Tick` and `Select` send `PickEvent`, while `Field` sends nothing, so
// its text is compared with the last known value after every key and paste. Setting the value from
// the program (`value(T)`) also notifies: it is called by `restore()` and by the window, and those are
// changes the page needs to know about. The initial filling takes another path and does not notify,
// as with `Tick::ticked`.

namespace {

constexpr int digits = 8;
constexpr int letters = 24;
constexpr int wordy = 40;

using Words = std::vector<std::string>;

// A value as text for the user: on or off from Lang for `bool`, digits for `int`, comma-separated
// words for a list, the text itself for a string.
template <typename T>
[[nodiscard]] std::string spelled(const T& one) {
    if constexpr (std::is_same_v<T, bool>) {
        return Lang::instance().get("settings", "value", one ? "on" : "off");
    } else if constexpr (std::is_same_v<T, int>) {
        return std::to_string(one);
    } else if constexpr (std::is_same_v<T, Words>) {
        return joined(one);
    } else {
        return one;
    }
}

}

template <typename T>
struct Setting<T>::Held {
    std::string label;
    std::vector<std::string> road;

    std::shared_ptr<talcite::ui::Row> row;
    std::shared_ptr<talcite::ui::Tick> tick;
    std::shared_ptr<talcite::ui::Field> field;
    std::shared_ptr<talcite::ui::Select> select;
    std::shared_ptr<Chooser> chooser;
    std::shared_ptr<talcite::ui::Span> mark;
    std::shared_ptr<talcite::ui::Span> told;
    std::shared_ptr<talcite::ui::Span> beside;
    bool flagged = false;
    bool stored = false;

    std::vector<std::string> options;
    std::vector<std::string> labels;
    std::optional<std::pair<int, int>> range;

    T last{};
    T plain{};

    // The words chosen in the window, for a list of words with labels; the control only shows them.
    Words picked;

    // The setting's path in the store, as the store takes it.
    [[nodiscard]] std::vector<std::string_view> roaded() const {
        return {road.begin(), road.end()};
    }

    void built(talcite::ui::Node& owner, const T& given);

    void picking(Setting<T>& owner);

    // The words by their labels, joined with commas; a word without a label stands for itself.
    [[nodiscard]] std::string named(const Words& these) const {
        Words made;

        for (const std::string& one : these) {
            const auto found = std::find(options.begin(), options.end(), one);

            made.push_back(found != options.end() && labels.size() == options.size()
                               ? labels[static_cast<std::size_t>(found - options.begin())]
                               : one);
        }

        return joined(made);
    }

    // The value now in the control. A number field that is empty, holds only "-" or does not parse
    // gives the last known value, and a valid number is clamped to the range. A selection gives the
    // value behind the chosen label.
    [[nodiscard]] T read() const {
        if constexpr (std::is_same_v<T, bool>) {
            return tick->ticked();
        } else if constexpr (std::is_same_v<T, int>) {
            const std::string& text = field->text();

            if (text.empty() || text == "-") return last;

            try {
                int made = std::stoi(text);

                if (range.has_value()) made = std::clamp(made, range->first, range->second);

                return made;
            } catch (const std::exception&) {
                return last;
            }
        } else if constexpr (std::is_same_v<T, Words>) {
            Words made = chooser ? picked : split(field->text(), ',');

            // A dictionary: known words stay and the rest are dropped, as a range clamps a number.
            if (!options.empty())
                std::erase_if(made, [this](const std::string& one) {
                    return std::find(options.begin(), options.end(), one) == options.end();
                });

            return made;
        } else {
            if (select) {
                const std::string which = select->value().value_or(std::string{});

                for (std::size_t at = 0; at < labels.size(); ++at)
                    if (labels[at] == which) return options[at];

                return which;
            }

            return field->text();
        }
    }

    // Puts `given` into the control without notifying anyone and remembers it as the last known value.
    void shown(const T& given) {
        if constexpr (std::is_same_v<T, bool>) {
            tick->ticked(given);
        } else if constexpr (std::is_same_v<T, int>) {
            field->text(std::to_string(given));
        } else if constexpr (std::is_same_v<T, Words>) {
            if (chooser) {
                picked = given;
                chooser->text(named(read()));
            } else {
                // The cursor goes to the start, so a field shorter than the list shows its beginning
                // rather than its tail; next to a long label the field can be short.
                field->text(joined(given));
                field->cursor(0);
            }
        } else {
            if (select) {
                std::string which = given;

                for (std::size_t at = 0; at < options.size() && at < labels.size(); ++at)
                    if (options[at] == given) which = labels[at];

                select->value(which);
            } else {
                field->text(given);
            }
        }

        last = given;
    }
};

// The row is rebuilt from scratch at every change of shape (`options`, `range`, `concealed`), because
// the control changes its class or its drawing, not just its state. The value survives the rebuild:
// what was in the old control goes into the new one. A concealed setting is the one with the word
// about the stored value (`told`), so its field draws dots and the word stands after the mark.
template <typename T>
void Setting<T>::Held::built(talcite::ui::Node& owner, const T& given) {
    // The words that outlive a rebuild (`told`, `beside`) leave the old row first: a node has one
    // parent.
    if (row) row->children().clear();

    row = std::make_shared<talcite::ui::Row>(2);
    tick.reset();
    field.reset();
    select.reset();
    chooser.reset();

    row->children().add(std::make_shared<talcite::ui::Span>(label));

    if constexpr (std::is_same_v<T, bool>) {
        tick = std::make_shared<talcite::ui::Tick>(std::string{});
        row->children().add(tick);
    } else if constexpr (std::is_same_v<T, int>) {
        field = std::make_shared<talcite::ui::Field>(digits);

        const bool negative = range.has_value() && range->first < 0;

        field->allows([negative](char32_t one) {
            return (one >= U'0' && one <= U'9') || (negative && one == U'-');
        });

        row->children().add(field);
    } else if constexpr (std::is_same_v<T, Words>) {
        // A word list is wide, and next to a long label it would take the place of the mark after
        // it: the row hands its children what is left in turn. The field gives way instead, keeping
        // the gap and the mark their three cells, and shows the start of the list (`shown`). The
        // chooser of a list with labels gives way the same, but is as wide as a selection at most,
        // so its mark stands in the column of theirs.
        const int most = labels.empty() ? wordy : letters;
        const auto sized = std::make_shared<talcite::ui::Box>(
            [most](talcite::ui::Size room) { return talcite::ui::Size{std::clamp(room.wide - 3, 1, most), 1}; });

        if (!labels.empty()) {
            chooser = std::make_shared<Chooser>();
            sized->children().add(chooser);
        } else {
            field = std::make_shared<talcite::ui::Field>(wordy);
            sized->children().add(field);
        }

        row->children().add(sized);
    } else {
        if (options.empty()) {
            field = std::make_shared<talcite::ui::Field>(letters);
            field->concealed(told != nullptr);

            // The field gives way to the word beside it (`aside`), keeping the gap and the mark their
            // three cells; without the word (an empty span opens no gap) it is as wide as a field
            // always was. The word changes without a rebuild, so typing keeps the focus.
            if (!beside) {
                beside = std::make_shared<talcite::ui::Span>(std::string{});
                beside->role("twa.setting.plain");
            }

            const auto sized = std::make_shared<talcite::ui::Box>([word = beside](talcite::ui::Size room) {
                const int taken = talcite::measured(word->text()).wide;

                return talcite::ui::Size{std::clamp(room.wide - 3 - taken - (taken > 0 ? 2 : 0), 1, letters), 1};
            });

            sized->children().add(field);
            row->children().add(sized);
        } else {
            // The selection is as wide as a text field rather than its longest entry, so the
            // controls of a page stand in one even column with the drop-down mark in one place.
            select = std::make_shared<talcite::ui::Select>(labels.empty() ? options : labels);

            const auto sized = std::make_shared<talcite::ui::Box>(talcite::ui::Size{letters, 1});

            sized->children().add(select);
            row->children().add(sized);
        }
    }

    mark = std::make_shared<talcite::ui::Span>(std::string{});
    mark->role("twa.setting.plain");
    row->children().add(mark);

    if (told) row->children().add(told);

    if (beside) row->children().add(beside);

    owner.children().clear();
    owner.children().add(row);

    shown(given);
}

// The window of a list with labels, above the page: every word of the dictionary, the chosen ones
// first in their order, then the rest in the dictionary's order. OK puts the window's answer into
// the setting, which notifies as any change from the program does; Cancel leaves it alone. The
// window holds the setting weakly, since the page may be rebuilt while it is open.
template <typename T>
void Setting<T>::Held::picking(Setting<T>& owner) {
    if constexpr (std::is_same_v<T, Words>) {
        const Words now = read();

        std::vector<Pick> picks;

        for (const std::string& one : now) picks.push_back(Pick{one, named({one}), true});

        for (std::size_t at = 0; at < options.size(); ++at)
            if (std::find(now.begin(), now.end(), options[at]) == now.end())
                picks.push_back(Pick{options[at], at < labels.size() ? labels[at] : options[at], false});

        // The label comes padded to the column of the page; the title of the window does not need
        // the spaces.
        const std::shared_ptr<Picker> window = picked_over(owner, trimmed(label), std::move(picks));

        if (!window) return;

        const std::weak_ptr<talcite::ui::Node> weak = owner.shared_from_this();
        const Picker* self = window.get();

        window->keep(window->on<talcite::ui::CloseEvent>([weak, self](talcite::ui::CloseEvent&) {
            const auto kept = std::static_pointer_cast<Setting<T>>(weak.lock());

            if (kept && self->chosen().has_value()) kept->value(*self->chosen());

            return false;
        }));
    } else {
        (void)owner;
    }
}

// Creates the setting at `road` (a section and a key at least), showing the stored value and
// remembering the built-in one.
template <typename T>
Setting<T>::Setting(const Settings& from, std::string label, std::vector<std::string> road)
    : kept_(std::make_unique<Held>()) {
    if (road.size() < 2) throw std::invalid_argument{"A setting lives in a section."};

    kept_->label = std::move(label);
    kept_->road = std::move(road);

    role("twa.setting");

    const T now = from.get<T>(Store::Road{kept_->roaded()});

    kept_->plain = from.plain<T>(Store::Road{kept_->roaded()});
    kept_->stored = now != kept_->plain;

    kept_->built(*this, now);
    hinted();

    // Ctrl+D restores the built-in value; anything else that comes up from the control may be a
    // change (see above for why the field has to be checked after every key).
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl && !what.mods().alt && what.key().letter() == U'd') {
            restore();

            return true;
        }

        noted();

        return false;
    }));

    keep(on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        noted();

        return false;
    }));

    // The chooser of a list with labels asks for its window; any other pick may be a change.
    keep(on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent& what) {
        if (kept_->chooser && what.target() == kept_->chooser.get()) {
            kept_->picking(*this);

            return true;
        }

        noted();

        return false;
    }));
}

template <typename T>
Setting<T>::~Setting() = default;

// Gives the setting a list of values without labels: a text field becomes a choice. On a type other
// than a string or a list of words it is a programming error.
template <typename T>
void Setting<T>::options(std::vector<std::string> given) {
    options(std::move(given), {});
}

// Labels next to values: the list shows the label from Lang ("16 colors") and the store keeps the
// value ("16"). Without labels the list shows the values. A current value missing from the list is
// added to it, so the user sees what is set, for example a skin whose file is gone.
//
// For a list of words the values form a dictionary, not a choice: `value()` drops words outside
// it, so a typo in a column name does not reach the file. Without labels the field stays a field;
// with them the list is chosen in a window, under the labels. The current value is not added to the
// dictionary: the dictionary says what the panel knows.
template <typename T>
void Setting<T>::options(std::vector<std::string> given, std::vector<std::string> labels) {
    if constexpr (std::is_same_v<T, Words>) {
        if (labels.size() != given.size()) labels.clear();

        const T now = value();

        kept_->options = std::move(given);
        kept_->labels = std::move(labels);

        kept_->built(*this, now);
        hinted();
    } else if constexpr (!std::is_same_v<T, std::string>) {
        (void)given;
        (void)labels;

        throw std::logic_error{"Only a text setting takes options."};
    } else {
        const T now = value();

        if (labels.size() != given.size()) labels.clear();

        if (std::find(given.begin(), given.end(), now) == given.end()) {
            given.push_back(now);

            if (!labels.empty()) labels.push_back(now);
        }

        kept_->options = std::move(given);
        kept_->labels = std::move(labels);

        kept_->built(*this, now);
        hinted();
    }
}

// Limits a number setting to `least`..`most` (swapped when given the other way round) and clamps the
// current value into it. On any other type it is a programming error.
template <typename T>
void Setting<T>::range(int least, int most) {
    if constexpr (!std::is_same_v<T, int>) {
        (void)least;
        (void)most;

        throw std::logic_error{"Only a number setting takes a range."};
    } else {
        if (least > most) std::swap(least, most);

        const T now = std::clamp(value(), least, most);

        kept_->range = std::pair{least, most};

        kept_->built(*this, now);
        hinted();
    }
}

// A concealed setting, such as a service key: the field draws dots instead of characters. Only for a
// text setting without a list of values, since a choice has nothing to hide: all its values are
// visible in the list.
template <typename T>
void Setting<T>::concealed(bool on) {
    if constexpr (!std::is_same_v<T, std::string>) {
        (void)on;

        throw std::logic_error{"Only a text setting can be concealed."};
    } else {
        if (!kept_->options.empty()) throw std::logic_error{"A setting with options cannot be concealed."};

        if (on) {
            kept_->told = std::make_shared<talcite::ui::Span>(std::string{});
            kept_->told->role("twa.setting.plain");
        } else {
            kept_->told.reset();
        }

        kept_->built(*this, value());
        hinted();
        stated();
    }
}

// The dots say nothing when the field is empty, and the eye cannot tell a key from a typo, so a
// concealed setting says next to the field whether the settings hold a value. It speaks of what is
// stored, not of the draft: until OK the stored key is what the program uses.
template <typename T>
void Setting<T>::stated() {
    if (!kept_->told) return;

    kept_->told->text(Lang::instance().get("settings", "secret", kept_->stored ? "stored" : "missing"));
}

// Marks the row with an exclamation mark, for a value the window warns about (keys that cannot be
// read or that another action takes); the window says why in its hint line. The mark takes the place
// of the asterisk, since a warning matters more than a changed value, and survives a rebuild of the
// row.
template <typename T>
void Setting<T>::flagged(bool on) {
    kept_->flagged = on;

    hinted();
}

// A word after the mark that tells what the value stands for, such as the key behind "auto" on the
// keys page; an empty word takes it away. Only a text field has the place for it.
template <typename T>
void Setting<T>::aside(std::string text) {
    if (kept_->beside) kept_->beside->text(std::move(text));
}

// The label shown in front of the control.
template <typename T>
const std::string& Setting<T>::label() const {
    return kept_->label;
}

// The setting's path in the store: the section, then the keys.
template <typename T>
const std::vector<std::string>& Setting<T>::road() const {
    return kept_->road;
}

// The value now in the control, which may not yet be in `Settings`.
template <typename T>
T Setting<T>::value() const {
    return kept_->read();
}

// Sets the value from the program (clamped to the range for a number), updates the asterisk and
// sends `SettingEvent`.
template <typename T>
void Setting<T>::value(T given) {
    if constexpr (std::is_same_v<T, int>) {
        if (kept_->range.has_value()) given = std::clamp(given, kept_->range->first, kept_->range->second);
    }

    kept_->shown(given);
    hinted();

    SettingEvent one;

    (void)trigger(one);
}

// The built-in value from the store's bottom layer.
template <typename T>
T Setting<T>::plain() const {
    return kept_->plain;
}

// Whether the value in the control differs from the built-in one.
template <typename T>
bool Setting<T>::differs() const {
    return value() != plain();
}

// Brings back the built-in value, with notification.
template <typename T>
void Setting<T>::restore() {
    value(plain());
}

// The file holds only departures from the defaults: a value equal to the built-in one removes the
// entry instead of writing it. Otherwise every opening of the options window would freeze the default
// values into the file, which is exactly what the store's two layers guard against.
template <typename T>
void Setting<T>::apply(Settings& into) const {
    if (differs()) into.set(Store::Road{kept_->roaded()}, value());
    else into.reset(Store::Road{kept_->roaded()});
}

// Goes back to what is in the store, for Cancel in the options window. A value equal to the stored
// one changes nothing and so does not notify.
template <typename T>
void Setting<T>::revert(const Settings& from) {
    const T stored = from.get<T>(Store::Road{kept_->roaded()});

    kept_->stored = stored != kept_->plain;

    stated();

    // A stored value missing from a choice joins its list, as when the setting is built: the list
    // may come later than the value (skins and languages are read on the pool), and the window has
    // to show what is set.
    if constexpr (std::is_same_v<T, std::string>) {
        if (kept_->select && std::find(kept_->options.begin(), kept_->options.end(), stored) == kept_->options.end()) {
            kept_->options.push_back(stored);

            if (!kept_->labels.empty()) kept_->labels.push_back(stored);

            kept_->built(*this, value());
        }
    }

    if (value() != stored) value(stored);
}

// Focusing a setting focuses its control: the node itself does not take the focus, since it has no
// way to answer keys; the `Tick`, the field, the selection or the chooser does.
template <typename T>
void Setting<T>::focus() {
    if (kept_->tick) kept_->tick->focus();
    else if (kept_->select) kept_->select->focus();
    else if (kept_->chooser) kept_->chooser->focus();
    else if (kept_->field) kept_->field->focus();
}

// The built-in value to show, or empty when the value matches it. For a choice or a list with
// labels it is given by its labels, as in the list ("16 colors", not "16"); a value without a label
// stands for itself.
template <typename T>
std::string Setting<T>::fallback() const {
    if (!differs()) return {};

    std::string said = spelled(plain());

    if constexpr (std::is_same_v<T, Words>) {
        if (!kept_->labels.empty()) said = kept_->named(plain());
    }

    if constexpr (std::is_same_v<T, std::string>) {
        const auto found = std::find(kept_->options.begin(), kept_->options.end(), plain());

        if (found != kept_->options.end() && kept_->labels.size() == kept_->options.size())
            said = kept_->labels[static_cast<std::size_t>(found - kept_->options.begin())];
    }

    return said;
}

// Shows the asterisk after the control when the value differs from the built-in one, or the
// exclamation mark of a warning in its place (`flagged`). The built-in value itself is shown in the
// window's hint line for the focused setting, since the setting's row has no room for it.
template <typename T>
void Setting<T>::hinted() {
    if (kept_->flagged) {
        kept_->mark->text("!");
        kept_->mark->role("twa.state.clashing");

        return;
    }

    kept_->mark->text(differs() ? std::string{"*"} : std::string{});
    kept_->mark->role("twa.setting.plain");
}

// A change from the control: a value other than the last known one is announced with
// `SettingEvent`; the same value does nothing.
template <typename T>
void Setting<T>::noted() {
    const T now = value();

    if (now == kept_->last) return;

    kept_->last = now;

    hinted();

    SettingEvent one;

    (void)trigger(one);
}

template class Setting<bool>;
template class Setting<int>;
template class Setting<std::string>;
template class Setting<std::vector<std::string>>;

}
