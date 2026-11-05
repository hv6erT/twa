#include "twa/setting.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/skin.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/digits.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/store.hpp"
#include "picker.hpp"
#include "text.hpp"

namespace twa::ui {

// A setting as a node, with `Settings` left unchanged. The node knows its address in the store and
// nothing more: it gets the type from `T`, the current value from its control and the built-in
// value from `plain<T>`. The store's bottom layer is the only place where a default value is
// written, so there is nothing to duplicate in a table. The node does not keep the store: it gets
// it for the length of one call, for reading at construction and in `revert`, for writing in
// `apply`, and that write is called by the screen, which holds `Settings&`. The options window
// builds its pages from these nodes and knows nothing about the settings beyond what a node tells
// it through an event.
//
// Every row stands in the same grid on every page of the window, whatever its label and its
// control: a mark in the margin, the label in a column `labels_wide` cells wide, a gap, and the
// control in a column `controls_wide` cells wide. A label longer than its column wraps inside it,
// and the control stands by its first line; so a long label in one language does not narrow the
// controls of the whole page. The mark says that the value differs from the built-in one (a dot, an
// asterisk without Unicode), so a single glance down the margin shows what the user changed; a
// value the window warns about has an exclamation mark in its place (`flagged`). What they would
// get back (`fallback`) and the range of a number (`scope`) are shown in the window's hint line for
// the focused setting, whose label is lit (`lit`).
//
// The control follows the type: `bool` is a `Tick`, `int` a field of digits `numbers_wide` cells
// wide, its digits at the right edge as numbers stand, with its unit after it ("750 ms", `unit`)
// and a word for what zero means where zero is no number but "no limit" (`zero`); `std::string` a
// `Field`, or a `Select` when there is a list of words; a list of words
// (`std::vector<std::string>`) is a `Chooser` that shows as many words as fit and a count of the
// rest, and opens a window to choose them (`Picker` above the page). With a dictionary the window
// offers its words under their labels; without one (the files sharing never takes) it is open, and
// a word is typed into it. A text field may have a word beside it that says what its value stands
// for (`aside`), such as the key behind "auto".
//
// The value lives in the control as a draft: `value()` reads it from there, and only `apply(into)`
// writes it into `Settings`. `restore()` brings back the built-in value, and it is the only kind of
// reset, so nothing ever acts on settings that are out of view. Ctrl+D on the control calls
// `restore()`.
//
// Notification goes through the `Handler` mechanism: `SettingEvent` travels up the tree, and
// `target()` gives the sender and its path, so a window could catch the events on the form without
// knowing the nodes. The options window catches them to check the keys and to update its hint line;
// it reads the values on OK, and the skin is applied after it closes. A change from the control is
// noticed in two ways, because controls report differently: `Tick` and `Select` send `PickEvent`,
// while `Field` sends nothing, so its text is compared with the last known value after every key
// and paste. Setting the value from the program (`value(T)`) also notifies: it is called by
// `restore()`, by the window of a list and by the options window, and those are changes the page
// needs to know about. The initial filling takes another path and does not notify, as with
// `Tick::ticked`.

namespace {

using Words = std::vector<std::string>;

// What the margin of a row says.
enum class Marked : std::uint8_t { none, changed, warned };

// The margin of a row: a dot for a value that differs from the built-in one, an exclamation mark
// for one the window warns about, or nothing. The dot is a glyph of the skin
// (`twa.setting.changed`), so a terminal without Unicode gets its asterisk; the node asks for it
// when painting, since only then is the skin known.
class Margin final : public talcite::ui::Node {
public:
    // What the margin says from now on.
    void marked(Marked given) {
        if (marked_ == given) return;

        marked_ = given;

        changed();
    }

    // Nothing to hold.
    [[nodiscard]] int capacity() const override { return 0; }

    // One cell.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        return {std::min(1, room.wide), std::min(1, room.high)};
    }

protected:
    // The mark in its role, or an empty cell.
    void paint(talcite::Canvas& onto) const override {
        const talcite::ui::Size given = onto.size();

        if (marked_ == Marked::none || given.wide <= 0 || given.high <= 0) return;

        const talcite::ui::Skin& how = skin();
        const bool warned = marked_ == Marked::warned;

        onto.put({0, 0}, warned ? U'!' : how.glyph("twa.setting.changed"),
                 how.style(warned ? "twa.setting.flag" : "twa.setting.changed"));
    }

private:
    Marked marked_ = Marked::none;
};

// The button after a field of keys that records a shortcut (`Setting::recordable`): "[+]", which
// answers the mouse only. It takes no focus, so Tab goes from field to field as before; the
// keyboard has Ctrl+K in the field instead. The setting listens for its click.
class Plus final : public talcite::ui::Node {
public:
    // Nothing to hold.
    [[nodiscard]] int capacity() const override { return 0; }

    // Three cells.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        return {std::min(3, room.wide), std::min(1, room.high)};
    }

protected:
    // The button in the role of a plain word beside a field.
    void paint(talcite::Canvas& onto) const override {
        const talcite::ui::Size given = onto.size();

        if (given.wide <= 0 || given.high <= 0) return;

        onto.put({0, 0}, "[+]", skin().style("twa.setting.plain"));
    }
};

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

// The unit of a number in the form its count takes ("day" for 1, "days" for 30), by its key under
// settings.unit; nothing without a unit.
[[nodiscard]] std::string unit_of(int many, const std::string& unit) {
    if (unit.empty()) return {};

    const auto count = static_cast<std::uint64_t>(many < 0 ? -static_cast<long long>(many) : many);

    return Lang::instance().counted(count, "settings", "unit", unit);
}

// A number with its unit after it ("30 dni"); a number without a unit alone.
[[nodiscard]] std::string amounted(int many, const std::string& unit) {
    const std::string digits = std::to_string(many);

    return unit.empty() ? digits : digits + " " + unit_of(many, unit);
}

}

template <typename T>
struct Setting<T>::Held {
    std::string label;
    std::vector<std::string> road;

    std::shared_ptr<talcite::ui::Row> row;
    std::shared_ptr<Margin> margin;
    std::shared_ptr<talcite::ui::Box> titled;
    std::shared_ptr<talcite::ui::Row> control;
    std::shared_ptr<talcite::ui::Span> title;
    std::shared_ptr<talcite::ui::Tick> tick;
    std::shared_ptr<talcite::ui::Field> field;
    std::shared_ptr<Digits> digits;
    std::shared_ptr<talcite::ui::Select> select;
    std::shared_ptr<Chooser> chooser;
    std::shared_ptr<talcite::ui::Span> measure;
    std::shared_ptr<talcite::ui::Span> naught;
    std::shared_ptr<talcite::ui::Span> told;
    std::shared_ptr<talcite::ui::Span> beside;
    std::shared_ptr<Plus> plus;
    bool flagged = false;
    bool stored = false;
    bool shining = false;

    std::vector<std::string> options;
    std::vector<std::string> labels;
    std::optional<std::pair<int, int>> range;
    std::string unit;
    std::string zero;

    T last{};
    T plain{};

    // The words chosen in the window, for a list of words; the control only shows them.
    Words picked;

    // The setting's path in the store, as the store takes it.
    [[nodiscard]] std::vector<std::string_view> roaded() const {
        return {road.begin(), road.end()};
    }

    void built(talcite::ui::Node& owner, const T& given);

    void picking(Setting<T>& owner);

    // The words by their labels; a word without a label stands for itself.
    [[nodiscard]] Words named(const Words& these) const {
        Words made;

        for (const std::string& one : these) {
            const auto found = std::find(options.begin(), options.end(), one);

            made.push_back(found != options.end() && labels.size() == options.size()
                               ? labels[static_cast<std::size_t>(found - options.begin())]
                               : one);
        }

        return made;
    }

    // The value now in the control. A number field that is empty, holds only "-" or a minus out of
    // place gives the last known value, and a number is clamped to the range. A selection gives the
    // value behind the chosen label.
    [[nodiscard]] T read() const {
        if constexpr (std::is_same_v<T, bool>) {
            return tick->ticked();
        } else if constexpr (std::is_same_v<T, int>) {
            const std::optional<int> typed = digits->number();

            if (!typed) return last;

            return range.has_value() ? std::clamp(*typed, range->first, range->second) : *typed;
        } else if constexpr (std::is_same_v<T, Words>) {
            Words made = picked;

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

    // The unit after a number and the word for its zero, for the value `given`.
    void worded(const T& given) {
        if constexpr (std::is_same_v<T, int>) {
            if (measure) measure->text(unit_of(given, unit));

            if (naught) naught->text(given == 0 ? zero : std::string{});
        } else {
            (void)given;
        }
    }

    // Puts `given` into the control without notifying anyone and remembers it as the last known
    // value.
    void shown(const T& given) {
        if constexpr (std::is_same_v<T, bool>) {
            tick->ticked(given);
        } else if constexpr (std::is_same_v<T, int>) {
            field->text(std::to_string(given));
        } else if constexpr (std::is_same_v<T, Words>) {
            picked = given;
            chooser->names(named(read()));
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

        worded(given);

        last = given;
    }
};

// The row is rebuilt from scratch at every change of shape (`options`, `range`, `concealed`),
// because the control changes its class or its drawing, not just its state. The value survives the
// rebuild: what was in the old control goes into the new one. The words after the control that
// outlive a rebuild (`told`, `beside`, the unit and the word for zero) give way to nothing: the
// control column holds them and the control together, and a text field gives way to its words
// instead.
template <typename T>
void Setting<T>::Held::built(talcite::ui::Node& owner, const T& given) {
    // The nodes that outlive a rebuild leave their old parents first, each its own: a node has one
    // parent, and during an event the root keeps a removed parent alive, so a node one level deeper
    // would still belong to it.
    if (titled) titled->children().clear();
    if (control) control->children().clear();
    if (row) row->children().clear();

    row = std::make_shared<talcite::ui::Row>();
    tick.reset();
    field.reset();
    digits.reset();
    select.reset();
    chooser.reset();

    if (!margin) margin = std::make_shared<Margin>();

    if (!title) {
        title = std::make_shared<talcite::ui::Span>(label);
        title->wrapped(true);
    }

    title->role(shining ? "twa.setting.label.focus" : "talcite.normal");

    // The label column wraps a long label rather than giving it more room, so it is as high as the
    // lines the label takes.
    titled = std::make_shared<talcite::ui::Box>([words = title](talcite::ui::Size room) {
        return talcite::ui::Size{labels_wide, words->wants({labels_wide, room.high}).high};
    });

    titled->children().add(title);

    control = std::make_shared<talcite::ui::Row>(1);

    if constexpr (std::is_same_v<T, bool>) {
        tick = std::make_shared<talcite::ui::Tick>(std::string{});
        control->children().add(tick);
    } else if constexpr (std::is_same_v<T, int>) {
        digits = std::make_shared<Digits>(numbers_wide, std::nullopt, range.has_value() && range->first < 0);
        field = digits;

        if (!measure) measure = std::make_shared<talcite::ui::Span>(std::string{});

        if (!naught) {
            naught = std::make_shared<talcite::ui::Span>(std::string{});
            naught->role("twa.setting.plain");
        }

        control->children().add(field);
        control->children().add(measure);
        control->children().add(naught);
    } else if constexpr (std::is_same_v<T, Words>) {
        chooser = std::make_shared<Chooser>();

        const auto sized = std::make_shared<talcite::ui::Box>(talcite::ui::Size{controls_wide, 1});

        sized->children().add(chooser);
        control->children().add(sized);
    } else {
        if (options.empty()) {
            field = std::make_shared<talcite::ui::Field>(controls_wide);
            field->concealed(told != nullptr);

            if (!beside) {
                beside = std::make_shared<talcite::ui::Span>(std::string{});
                beside->role("twa.setting.plain");
            }

            // The field gives way to the words after it (the stored state of a key, the key behind
            // "auto"), keeping a cell between them; without words (an empty span opens no gap) it
            // fills the column. The words change without a rebuild, so typing keeps the focus.
            // The button of recording stands last, three cells after a cell's gap.
            const auto sized = std::make_shared<talcite::ui::Box>([words = beside, state = told, button = plus](talcite::ui::Size) {
                int taken = talcite::measured(words->text()).wide;

                if (state) taken += talcite::measured(state->text()).wide + (taken > 0 ? 1 : 0);

                if (button) taken += 3 + (taken > 0 ? 1 : 0);

                return talcite::ui::Size{std::max(controls_wide - taken - (taken > 0 ? 1 : 0), 1), 1};
            });

            sized->children().add(field);
            control->children().add(sized);

            if (told) control->children().add(told);

            control->children().add(beside);

            if (plus) control->children().add(plus);
        } else {
            // The selection is as wide as the column rather than its longest entry, so the controls
            // of every page stand in one even column with the drop-down mark in one place.
            select = std::make_shared<talcite::ui::Select>(labels.empty() ? options : labels);

            const auto sized = std::make_shared<talcite::ui::Box>(talcite::ui::Size{controls_wide, 1});

            sized->children().add(select);
            control->children().add(sized);
        }
    }

    const auto controlled = std::make_shared<talcite::ui::Box>(talcite::ui::Size{controls_wide, 1});

    controlled->children().add(control);

    row->children().add(margin);
    row->children().add(titled);
    row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{controls_gap, 1}));
    row->children().add(controlled);

    owner.children().clear();
    owner.children().add(row);

    shown(given);
}

// The window of a list, above the page: the chosen words first in their order, then the rest of the
// dictionary in its order; a list without a dictionary opens the window open, so a word can be
// typed into it. OK puts the window's answer into the setting, which notifies as any change from
// the program does; Cancel leaves it alone. The window holds the setting weakly, since the page may
// be rebuilt while it is open.
template <typename T>
void Setting<T>::Held::picking(Setting<T>& owner) {
    if constexpr (std::is_same_v<T, Words>) {
        const Words now = read();

        std::vector<Pick> picks;

        for (const std::string& one : now) picks.push_back(Pick{one, named({one}).front(), true});

        for (std::size_t at = 0; at < options.size(); ++at)
            if (std::find(now.begin(), now.end(), options[at]) == now.end())
                picks.push_back(Pick{options[at], at < labels.size() ? labels[at] : options[at], false});

        const std::shared_ptr<Picker> window = picked_over(owner, label, std::move(picks), options.empty());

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

    // Ctrl+D restores the built-in value, and Ctrl+K on a field of keys asks for the window that
    // records a shortcut (`RecordEvent`, as the button after the field does); anything else that
    // comes up from the control may be a change (see above for why the field has to be checked
    // after every key).
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl && !what.mods().alt && what.key().letter() == U'd') {
            restore();

            return true;
        }

        if (kept_->plus && what.mods().ctrl && !what.mods().alt && what.key().letter() == U'k') {
            RecordEvent asked;

            (void)trigger(asked);

            return true;
        }

        noted();

        return false;
    }));

    keep(on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        noted();

        return false;
    }));

    // The chooser of a list asks for its window; any other pick may be a change.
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
// For a list of words the values form a dictionary, not a choice: `value()` drops words outside it,
// so a typo in a column name does not reach the file, and the window offers the words under their
// labels. The current value is not added to the dictionary: the dictionary says what the panel
// knows.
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

// Limits a number setting to `least`..`most` (swapped when given the other way round) and clamps
// the current value into it. On any other type it is a programming error.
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

// The unit of a number setting, by its key under settings.unit in `Lang` ("ms", "days"): it stands
// after the field in the form the value takes, and in the hint line after the range and the
// built-in value. On any other type it is a programming error.
template <typename T>
void Setting<T>::unit(std::string key) {
    if constexpr (!std::is_same_v<T, int>) {
        (void)key;

        throw std::logic_error{"Only a number setting takes a unit."};
    } else {
        kept_->unit = std::move(key);
        kept_->worded(value());
    }
}

// What zero means for a number setting where it is no amount, such as "no limit": the word stands
// after the unit while the value is zero. On any other type it is a programming error.
template <typename T>
void Setting<T>::zero(std::string meaning) {
    if constexpr (!std::is_same_v<T, int>) {
        (void)meaning;

        throw std::logic_error{"Only a number setting has a zero."};
    } else {
        kept_->zero = std::move(meaning);
        kept_->worded(value());
    }
}

// A concealed setting, such as a service key: the field draws dots instead of characters. Only for
// a text setting without a list of values, since a choice has nothing to hide: all its values are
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

// Gives a field of keys the button that records a shortcut, "[+]" after it, and Ctrl+K: both ask
// the window above for the recording (`RecordEvent`, sent from the setting). Only a text field
// without options has the place for it.
template <typename T>
void Setting<T>::recordable(bool on) {
    if constexpr (!std::is_same_v<T, std::string>) {
        (void)on;

        throw std::logic_error{"Only a text setting records keys."};
    } else {
        if (!kept_->options.empty()) throw std::logic_error{"A setting with options records no keys."};

        if (on == (kept_->plus != nullptr)) return;

        kept_->plus.reset();

        if (on) {
            kept_->plus = std::make_shared<Plus>();

            keep(kept_->plus->template on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
                if (what.button() != talcite::ui::Mouse::left) return false;

                RecordEvent asked;

                (void)trigger(asked);

                return true;
            }));
        }

        kept_->built(*this, value());
        hinted();
    }
}

// Whether the field has the button that records a shortcut.
template <typename T>
bool Setting<T>::recordable() const {
    return kept_->plus != nullptr;
}

// The dots say nothing when the field is empty, and the eye cannot tell a key from a typo, so a
// concealed setting says after the field whether the settings hold a value. It speaks of what is
// stored, not of the draft: until OK the stored key is what the program uses.
template <typename T>
void Setting<T>::stated() {
    if (!kept_->told) return;

    kept_->told->text(Lang::instance().get("settings", "secret", kept_->stored ? "stored" : "missing"));
}

// Marks the row with an exclamation mark, for a value the window warns about (keys that cannot be
// read or that another action takes); the window says why in its hint line. The mark takes the
// place of the dot, since a warning matters more than a changed value, and survives a rebuild of
// the row.
template <typename T>
void Setting<T>::flagged(bool on) {
    kept_->flagged = on;

    hinted();
}

// A word after the field that tells what the value stands for, such as the key behind "auto" on the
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

// Sets the value from the program (clamped to the range for a number), updates the margin and sends
// `SettingEvent`.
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
// entry instead of writing it. Otherwise every opening of the options window would freeze the
// default values into the file, which is exactly what the store's two layers guard against.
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

// The built-in value to show, or empty when the value matches it. For a choice or a list it is
// given by its labels, as in the list ("16 colors", not "16"); a value without a label stands for
// itself. A number comes with its unit ("750 ms").
template <typename T>
std::string Setting<T>::fallback() const {
    if (!differs()) return {};

    if constexpr (std::is_same_v<T, int>) {
        return amounted(plain(), kept_->unit);
    } else if constexpr (std::is_same_v<T, Words>) {
        return joined(kept_->named(plain()));
    } else {
        std::string said = spelled(plain());

        if constexpr (std::is_same_v<T, std::string>) {
            const auto found = std::find(kept_->options.begin(), kept_->options.end(), plain());

            if (found != kept_->options.end() && kept_->labels.size() == kept_->options.size())
                said = kept_->labels[static_cast<std::size_t>(found - kept_->options.begin())];
        }

        return said;
    }
}

// The range of a number, with its unit, for the hint line: "from 0 to 5000 ms". Nothing for a
// number without a range or a setting of another type.
template <typename T>
std::string Setting<T>::scope() const {
    if constexpr (std::is_same_v<T, int>) {
        if (!kept_->range.has_value()) return {};

        return filled(Lang::instance().get("settings", "range"),
                      {std::to_string(kept_->range->first), amounted(kept_->range->second, kept_->unit)});
    } else {
        return {};
    }
}

// Lights the label while the control has the focus, so the eye finds the row the hint line speaks
// of.
template <typename T>
void Setting<T>::lit(bool on) {
    kept_->shining = on;
    kept_->title->role(on ? "twa.setting.label.focus" : "talcite.normal");
}

// Puts the right mark in the margin: the exclamation mark of a warning (`flagged`), the dot of a
// value other than the built-in one, or nothing. The built-in value itself is shown in the window's
// hint line for the focused setting, since the setting's row has no room for it.
template <typename T>
void Setting<T>::hinted() {
    kept_->margin->marked(kept_->flagged ? Marked::warned : differs() ? Marked::changed : Marked::none);
}

// A change from the control: a value other than the last known one is announced with
// `SettingEvent`; the same value does nothing.
template <typename T>
void Setting<T>::noted() {
    const T now = value();

    if (now == kept_->last) return;

    kept_->last = now;
    kept_->worded(now);

    hinted();

    SettingEvent one;

    (void)trigger(one);
}

// A heading between groups of settings on a page: its text in the label column, in a color of its
// own, and a thin line from it to the end of the control column.
Heading::Heading(std::string text) : text_(std::move(text)) { role("twa.setting.heading"); }

// A heading is no setting: nothing to write.
void Heading::apply(Settings&) const {}

// Nor anything to bring back.
void Heading::revert(const Settings&) {}

// One row as wide as the room.
talcite::ui::Size Heading::wants(talcite::ui::Size room) const { return {room.wide, std::min(1, room.high)}; }

// No children: the heading paints itself.
int Heading::capacity() const { return 0; }

// The text after the margin, then the line in the role of a rule, up to the end of the grid of the
// settings or of the room, whichever is nearer.
void Heading::paint(talcite::Canvas& onto) const {
    const talcite::ui::Size given = onto.size();

    if (given.wide <= 0 || given.high <= 0) return;

    const talcite::ui::Skin& how = skin();
    const int end = std::min(given.wide, settings_wide);
    const int after = 1 + talcite::measured(text_).wide + 1;

    onto.put({1, 0}, text_, how.style(role()));

    const talcite::Style rule = how.style("twa.setting.rule");
    const char32_t across = how.lines(talcite::ui::Border::thin).across;

    for (int x = after; x < end; ++x) onto.put({x, 0}, across, rule);
}

// A remark on a page, under the settings it speaks of: one or more rows of wrapped text after the
// margin, in the role of a hint, shown only while the page has something to say (`shown`); hidden,
// it takes no room.
Remark::Remark(std::string text) {
    const auto said = std::make_shared<talcite::ui::Span>(std::move(text));

    said->role("twa.hint");
    said->wrapped(true);

    children().add(said);
}

// Shows or hides the remark; the page lays out anew.
void Remark::shown(bool on) {
    if (shown_ == on) return;

    shown_ = on;

    changed();
}

// A remark is no setting: nothing to write.
void Remark::apply(Settings&) const {}

// Nor anything to bring back.
void Remark::revert(const Settings&) {}

// Nothing while hidden; shown, the rows its text wraps to within the grid of the settings, after
// the margin.
talcite::ui::Size Remark::wants(talcite::ui::Size room) const {
    if (!shown_ || children().empty()) return {};

    const int wide = std::max(std::min(room.wide, settings_wide) - 1, 0);

    return {room.wide, children().front()->wants({wide, room.high}).high};
}

// The text after the margin, as wide as the grid of the settings.
void Remark::layout(talcite::ui::Size given) {
    if (children().empty()) return;

    children().front()->arrange({{1, 0}, {std::max(std::min(given.wide, settings_wide) - 1, 0), shown_ ? given.high : 0}});
}

// One child: the text.
int Remark::capacity() const { return 1; }

template class Setting<bool>;
template class Setting<int>;
template class Setting<std::string>;
template class Setting<std::vector<std::string>>;

}
