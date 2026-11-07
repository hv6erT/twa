#include "twa/shortcuts.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "talcite/ascii.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "sights.hpp"
#include "strokes.hpp"

// The keys of a screen, from the settings: shortcuts.panels for the panels, shortcuts.editor for
// the editor, shortcuts.viewer for the viewer. A screen names its actions with an enum of its own
// and describes them in a `Board`: the branch of the settings and one row per action, with its name
// (its key in the settings), where the language keeps its shortcut when the value is "auto", and
// the label of its key-bar field. An action has a list of chords: a chord is one key, or a prefix
// and a key ("Ctrl+X X"). The written form is the one of the shortcuts in the language files
// (`parsed`). "auto" takes the shortcut of the language, so the card stays under Alt+C in English
// and Alt+K in Polish until someone chooses otherwise.
//
// Everything that shows a key reads it from here: the key handling, the key bar, the hints of the
// menus, help and the hint line of a waiting prefix. So none of them can name a key that does not
// work.
namespace twa::ui {

namespace {

// The rows of the screen whose actions are `Action`, found by the tag overload `board`.
template <typename Action>
std::span<const Bound<Action>> rows() {
    return board(Action{}).rows;
}

// What a value of the settings holds: the chords of keys and the gestures of the mouse.
struct Strokes {
    std::vector<Chord> chords;
    std::vector<Gesture> gestures;
};

// The gestures of the mouse as they are written: a click of a button (Click, RightClick,
// MiddleClick) or a double click of the left one (DoubleClick), after the modifiers as keys have
// them (Ctrl+, Alt+, Shift+), letter case aside. A plain Click is no gesture: the left button
// always moves the cursor, as the arrows do, and nothing can take that from it.
std::optional<Gesture> gesture_of(std::string_view written) {
    Gesture made;

    const auto stripped = [&written](std::string_view prefix) {
        if (written.size() <= prefix.size()) return false;

        for (std::size_t at = 0; at < prefix.size(); ++at)
            if (talcite::ascii::lowered(written[at]) != talcite::ascii::lowered(prefix[at])) return false;

        written.remove_prefix(prefix.size());

        return true;
    };

    for (bool more = true; more;) {
        if (stripped("Ctrl+")) made.mods.ctrl = true;
        else if (stripped("Alt+")) made.mods.alt = true;
        else if (stripped("Shift+")) made.mods.shift = true;
        else more = false;
    }

    const std::string base = talcite::ascii::lowered(written);

    if (base == "click") made.button = talcite::ui::Mouse::left;
    else if (base == "doubleclick") made.twice = true;
    else if (base == "rightclick") made.button = talcite::ui::Mouse::right;
    else if (base == "middleclick") made.button = talcite::ui::Mouse::middle;
    else return std::nullopt;

    if (base == "click" && made.mods == talcite::ui::Mods{}) return std::nullopt;

    return made;
}

// Whether the written part names a gesture rather than keys: its last word ends with "Click".
bool clicked(std::string_view part) {
    constexpr std::string_view click = "click";

    if (part.size() < click.size()) return false;

    const std::string_view end = part.substr(part.size() - click.size());

    return std::equal(end.begin(), end.end(), click.begin(), [](char one, char two) {
        return talcite::ascii::lowered(one) == two;
    });
}

// Reads the written form into chords and gestures: alternatives separated by a comma and a space,
// each a gesture of the mouse (only in the panels, whose rows have the mouse) or one key or two
// separated by a space. Anything that cannot be read spoils the whole (`Keys::parsed`).
template <typename Action>
std::optional<Strokes> split(std::string_view written) {
    Strokes made;

    if (written.empty()) return made;

    while (true) {
        const std::size_t cut = written.find(", ");
        const std::string_view part = written.substr(0, cut);

        if (clicked(part)) {
            if (!std::is_same_v<Action, Act>) return std::nullopt;

            const std::optional<Gesture> one = gesture_of(part);

            if (!one.has_value()) return std::nullopt;

            made.gestures.push_back(*one);
        } else {
            const std::size_t space = part.find(' ');

            const std::optional<talcite::ui::Key> first = talcite::ui::Key::from_string(part.substr(0, space));

            if (!first.has_value()) return std::nullopt;

            Chord one{*first, std::nullopt};

            if (space != std::string_view::npos) {
                const std::string_view rest = part.substr(space + 1);

                if (rest.find(' ') != std::string_view::npos) return std::nullopt;

                one.then = talcite::ui::Key::from_string(rest);

                if (!one.then.has_value()) return std::nullopt;
            }

            made.chords.push_back(one);
        }

        if (cut == std::string_view::npos) break;

        written.remove_prefix(cut + 2);

        if (written.empty()) return std::nullopt;
    }

    return made;
}

// Whether the key is one of the screen's own: the keys its list or its text walks with, taken
// before any shortcut is looked up or taken from the screen by one. They are written out one by one
// (`Board::fixed`); where the screen types, a letter without Ctrl and Alt is its own too
// (`Board::letters`), and a key it takes with any modifiers is given by its code (`Board::loose`).
template <typename Action>
bool pinned(talcite::ui::Key pressed) {
    const Board<Action> made = board(Action{});
    const talcite::ui::Mods mods = pressed.mods();

    if (made.letters && pressed.letter() != 0 && !mods.ctrl && !mods.alt) return true;

    if (std::find(made.loose.begin(), made.loose.end(), pressed.code()) != made.loose.end() && pressed.code() != talcite::ui::Code::none)
        return true;

    for (const std::string_view one : made.fixed)
        if (const std::optional<talcite::ui::Key> key = talcite::ui::Key::from_string(one); key && talcite::ui::alike(*key, pressed))
            return true;

    return false;
}

// The value of the action in the store, "auto" turned into the shortcut of the language, read into
// chords and gestures; nothing when the value cannot be read or begins a chord with a key of the
// screen's own, which would do nothing or take the key from the screen.
template <typename Action>
std::optional<Strokes> valued(const Bound<Action>& one, const std::string& written) {
    std::optional<Strokes> made;

    if (written != "auto") made = split<Action>(written);
    else if (one.section != nullptr) made = split<Action>(Lang::instance().get(one.section, one.item, "shortcut"));

    if (!made.has_value()) return std::nullopt;

    for (const Chord& chord : made->chords)
        if (pinned<Action>(chord.first)) return std::nullopt;

    return made;
}

}

// The panel screen's actions in the order of the settings. The order also decides clashes: of two
// actions with the same key, the earlier one keeps it. The labels of the key bar are the names.
// Opening comes last: Enter and Shift+Enter were no action before it, so a key someone already
// gave to another action stays with that action. The keys that walk the list, with Shift those that
// mark a range, and Tab, which goes to the other panel, are the panel's own.
Board<Act> board(Act) {
    static constexpr std::array<std::string_view, 13> own{
        {"Up", "Down", "PgUp", "PgDn", "Home", "End", "Shift+Up", "Shift+Down", "Shift+PgUp", "Shift+PgDn", "Shift+Home", "Shift+End", "Tab"}};

    static constexpr std::array<Bound<Act>, 43> made{{
        {Act::help, "help"},
        {Act::menu, "menu"},
        {Act::view, "view"},
        {Act::edit, "edit"},
        {Act::copy, "copy"},
        {Act::move, "move"},
        {Act::mkdir, "mkdir"},
        {Act::erase, "delete"},
        {Act::pull, "pull"},
        {Act::quit, "quit"},
        {Act::mark, "mark"},
        {Act::all, "all"},
        {Act::select, "select"},
        {Act::unselect, "unselect"},
        {Act::invert, "invert"},
        {Act::clip, "clip"},
        {Act::cut, "cut"},
        {Act::paste, "paste"},
        {Act::halt, "halt"},
        {Act::cancel, "cancel"},
        {Act::rescan, "rescan"},
        {Act::hidden, "hidden"},
        {Act::back, "back"},
        {Act::forward, "forward"},
        {Act::left, "left"},
        {Act::right, "right"},
        {Act::quick, "quick"},
        {Act::info, "info"},
        {Act::card, "card", "librarymenu", "card"},
        {Act::tidy, "tidy", "librarymenu", "tidy"},
        {Act::undo, "undo", "librarymenu", "undo"},
        {Act::redo, "redo", "librarymenu", "redo"},
        {Act::destination, "destination", "panel", "destination"},
        {Act::search, "search", "line", "search"},
        {Act::narrow, "narrow"},
        {Act::name, "name"},
        {Act::path, "path"},
        {Act::older, "older", "line", "older"},
        {Act::newer, "newer", "line", "newer"},
        {Act::terminal, "terminal"},
        {Act::lend, "lend"},
        {Act::open, "open"},
        {Act::open_with, "open_with"},
    }};

    return {"panels", made, own, "fixed_panels"};
}

// The directory tree's actions in the order of the settings (shortcuts.tree), as in Midnight
// Commander's tree: Rescan, Forget, the static or dynamic navigation, the operations on the folder
// under the cursor, and the search. The labels of the key bar are the names under `keybar`, but for
// the navigation, whose label says the mode the key switches to. The keys that walk the tree, with
// Shift or without, Enter, which chooses, and Tab, which leaves, are the tree's own.
Board<Twig> board(Twig) {
    static constexpr std::array<std::string_view, 19> own{{"Up", "Down", "PgUp", "PgDn", "Home", "End", "Left", "Right", "Enter",
                                                          "Shift+Up", "Shift+Down", "Shift+PgUp", "Shift+PgDn", "Shift+Home",
                                                          "Shift+End", "Shift+Left", "Shift+Right", "Shift+Enter", "Tab"}};

    static constexpr std::array<Bound<Twig>, 8> made{{
        {Twig::rescan, "rescan"},
        {Twig::forget, "forget"},
        {Twig::navigate, "navigate"},
        {Twig::copy, "copy"},
        {Twig::move, "move"},
        {Twig::mkdir, "mkdir"},
        {Twig::erase, "delete"},
        {Twig::search, "search"},
    }};

    return {"tree", made, own, "fixed_tree"};
}

// The built-in keys, with "auto" from the current language.
template <typename Action>
Keys<Action> Keys<Action>::built() {
    return read(Settings{std::filesystem::path{}});
}

// The keys from the settings. A value that cannot be read gives way to the built-in one, so a typo in
// settings.json costs one changed key, not the action. The chords and the gestures go in in the
// order of the rows; one that collides with one taken before is left out and recorded (`clashes`).
template <typename Action>
Keys<Action> Keys<Action>::read(const Store& from) {
    Keys made;

    made.chords_.resize(rows<Action>().size());
    made.gestures_.resize(rows<Action>().size());

    for (std::size_t slot = 0; slot < rows<Action>().size(); ++slot) {
        const Bound<Action>& one = rows<Action>()[slot];

        std::optional<Strokes> got = valued(one, from.get<std::string>("shortcuts", branch(), one.name));

        if (!got.has_value()) got = valued(one, from.plain<std::string>("shortcuts", branch(), one.name));

        Strokes taken = got.value_or(Strokes{});

        made.put(slot, std::move(taken.chords));
        made.put(slot, std::move(taken.gestures));
    }

    return made;
}

// The branch of the settings under shortcuts that holds this screen's keys.
template <typename Action>
std::string_view Keys<Action>::branch() {
    return board(Action{}).branch;
}

// Every action, in the order of the settings.
template <typename Action>
std::vector<Action> Keys<Action>::acts() {
    std::vector<Action> made;

    for (const Bound<Action>& one : rows<Action>()) made.push_back(one.act);

    return made;
}

// The position of an action among the rows; every action of the screen has one.
template <typename Action>
std::size_t Keys<Action>::at(Action act) {
    const std::span<const Bound<Action>> all = rows<Action>();

    for (std::size_t slot = 0; slot < all.size(); ++slot)
        if (all[slot].act == act) return slot;

    return 0;
}

// The name of an action in the settings.
template <typename Action>
std::string_view Keys<Action>::name(Action act) {
    return rows<Action>()[at(act)].name;
}

// The key of the action's label on the key bar in the screen's section of the language file: its own
// when the row gives one, otherwise its name.
template <typename Action>
std::string_view Keys<Action>::label(Action act) {
    const Bound<Action>& one = rows<Action>()[at(act)];

    return one.label != nullptr ? std::string_view{one.label} : one.name;
}

// The action of a name in the settings, or nothing for a name we do not know.
template <typename Action>
std::optional<Action> Keys<Action>::named(std::string_view name) {
    for (const Bound<Action>& one : rows<Action>())
        if (one.name == name) return one.act;

    return std::nullopt;
}

// Whether the action can take "auto": only those whose shortcut the language files hold.
template <typename Action>
bool Keys<Action>::automatic(Action act) {
    return rows<Action>()[at(act)].section != nullptr;
}

// Whether a value in the settings means something for the action: keys that read, or "auto" where
// the language has a shortcut. The options window refuses OK on anything else.
template <typename Action>
bool Keys<Action>::readable(Action act, std::string_view written) {
    if (written == "auto") return automatic(act);

    return parsed(written).has_value() && fixed_in(written).empty();
}

// Whether the key belongs to the screen itself and cannot begin a shortcut: in the panels the keys
// that walk the list, with Shift the ones that mark a range, and Tab; in the viewer the keys that
// scroll; in the tree its walking keys, Enter and Tab; in the editor what the text takes. A chord's
// second key may be one of them.
template <typename Action>
bool Keys<Action>::fixed(talcite::ui::Key pressed) {
    return pinned<Action>(pressed);
}

// The screen's own keys that begin chords in the written form, as written, for the sentence that
// says why the value is refused; nothing when the form does not read or holds none of them.
template <typename Action>
std::vector<std::string> Keys<Action>::fixed_in(std::string_view written) {
    std::vector<std::string> made;

    if (const std::optional<std::vector<Chord>> chords = parsed(written))
        for (const Chord& one : *chords)
            if (pinned<Action>(one.first)) made.push_back(talcite::ui::to_string(one.first));

    return made;
}

// The sentence of the screen about its own keys, naming the ones given.
template <typename Action>
std::string Keys<Action>::fixed_told(const std::vector<std::string>& keys) {
    const char* said = board(Action{}).fixed_said;

    if (said == nullptr) return {};

    std::string listed;

    for (const std::string& one : keys) {
        if (!listed.empty()) listed += ", ";

        listed += one;
    }

    return filled(Lang::instance().get("settings", said), {listed});
}

// Reads the chords of the written form, also of the shortcuts in the language files: alternatives
// separated by a comma and a space, each one key or two separated by a space ("Ins, Ctrl+T",
// "Ctrl+X X"), and in the panels gestures of the mouse too ("DoubleClick", "Ctrl+Click"), which
// `gestured` gives. Russian and Ukrainian need two alternatives for one action, "Alt+K, Alt+Л":
// with the ЙЦУКЕН layout the same physical key sends Cyrillic, not Latin. The separator is a comma
// with a space, not a bare comma, so that "Ctrl+," can be written. An empty text is an action
// without keys. A part that cannot be read, a chord of more than two steps, or a gesture outside
// the panels spoils the whole, as in `Key::from_string`: half a shortcut would be a different
// shortcut.
template <typename Action>
std::optional<std::vector<Chord>> Keys<Action>::parsed(std::string_view written) {
    std::optional<Strokes> made = split<Action>(written);

    if (!made.has_value()) return std::nullopt;

    return std::move(made->chords);
}

// The gestures of the written form (`parsed` reads the whole).
template <typename Action>
std::optional<std::vector<Gesture>> Keys<Action>::gestured(std::string_view written) {
    std::optional<Strokes> made = split<Action>(written);

    if (!made.has_value()) return std::nullopt;

    return std::move(made->gestures);
}

// A chord in the written form, the way `parsed` reads it back.
template <typename Action>
std::string Keys<Action>::written(const Chord& chord) {
    std::string made = talcite::ui::to_string(chord.first);

    if (chord.then.has_value()) made += " " + talcite::ui::to_string(*chord.then);

    return made;
}

// A gesture in the written form, the way `gestured` reads it back: the modifiers in the order keys
// write them, then the button.
template <typename Action>
std::string Keys<Action>::written(const Gesture& one) {
    std::string made;

    if (one.mods.ctrl) made += "Ctrl+";
    if (one.mods.alt) made += "Alt+";
    if (one.mods.shift) made += "Shift+";

    if (one.twice) return made + "DoubleClick";

    if (one.button == talcite::ui::Mouse::right) return made + "RightClick";
    if (one.button == talcite::ui::Mouse::middle) return made + "MiddleClick";

    return made + "Click";
}

// The gestures of an action, possibly none.
template <typename Action>
const std::vector<Gesture>& Keys<Action>::gestures(Action act) const {
    return gestures_[at(act)];
}

// The action of a gesture, or nothing.
template <typename Action>
std::optional<Action> Keys<Action>::struck(const Gesture& made) const {
    for (std::size_t slot = 0; slot < gestures_.size(); ++slot)
        for (const Gesture& one : gestures_[slot])
            if (one == made) return rows<Action>()[slot].act;

    return std::nullopt;
}

// The chords of an action, possibly none.
template <typename Action>
const std::vector<Chord>& Keys<Action>::chords(Action act) const {
    return chords_[at(act)];
}

// The action of a single key, or nothing.
template <typename Action>
std::optional<Action> Keys<Action>::struck(talcite::ui::Key pressed) const {
    for (std::size_t slot = 0; slot < chords_.size(); ++slot)
        for (const Chord& one : chords_[slot])
            if (!one.then.has_value() && talcite::ui::alike(one.first, pressed)) return rows<Action>()[slot].act;

    return std::nullopt;
}

// Whether the key starts a chord of two steps, so the screen waits for the second.
template <typename Action>
bool Keys<Action>::prefix(talcite::ui::Key pressed) const {
    for (const std::vector<Chord>& some : chords_)
        for (const Chord& one : some)
            if (one.then.has_value() && talcite::ui::alike(one.first, pressed)) return true;

    return false;
}

// The action of the key after a prefix. A second step with Ctrl still held counts as the plain key
// when no chord names it with Ctrl: Ctrl+X Ctrl+Q works like Ctrl+X Q, because fingers stay on Ctrl.
template <typename Action>
std::optional<Action> Keys<Action>::after(talcite::ui::Key prefix, talcite::ui::Key pressed) const {
    const auto found = [this, prefix](talcite::ui::Key second) -> std::optional<Action> {
        for (std::size_t slot = 0; slot < chords_.size(); ++slot)
            for (const Chord& one : chords_[slot])
                if (one.then.has_value() && talcite::ui::alike(one.first, prefix) && talcite::ui::alike(*one.then, second))
                    return rows<Action>()[slot].act;

        return std::nullopt;
    };

    if (const std::optional<Action> exact = found(pressed)) return exact;

    if (!pressed.mods().ctrl || pressed.letter() == 0) return std::nullopt;

    talcite::ui::Mods loose = pressed.mods();

    loose.ctrl = false;

    return found(talcite::ui::Key{pressed.letter(), loose});
}

// The action on the key bar's field `number` (1 to 10): the one whose chords hold the plain function
// key of that number.
template <typename Action>
std::optional<Action> Keys<Action>::barred(int number) const {
    if (number < 1 || number > 10) return std::nullopt;

    const talcite::ui::Key wanted{static_cast<talcite::ui::Code>(static_cast<int>(talcite::ui::Code::f1) + number - 1)};

    for (std::size_t slot = 0; slot < chords_.size(); ++slot)
        for (const Chord& one : chords_[slot])
            if (!one.then.has_value() && one.first == wanted) return rows<Action>()[slot].act;

    return std::nullopt;
}

// The single keys of an action, without its chords of two steps: what a keyed node can answer to
// by itself.
template <typename Action>
std::vector<talcite::ui::Key> Keys<Action>::keys(Action act) const {
    std::vector<talcite::ui::Key> made;

    for (const Chord& one : chords(act))
        if (!one.then.has_value()) made.push_back(one.first);

    return made;
}

// The first chord of an action, for a menu's hint column; empty for an action without keys.
template <typename Action>
std::string Keys<Action>::shown(Action act) const {
    const std::vector<Chord>& these = chords(act);

    return these.empty() ? std::string{} : written(these.front());
}

// Every chord and gesture of an action, separated as in the settings, for help.
template <typename Action>
std::string Keys<Action>::listed(Action act) const {
    std::string made;

    for (const Chord& one : chords(act)) {
        if (!made.empty()) made += ", ";

        made += written(one);
    }

    for (const Gesture& one : gestures(act)) {
        if (!made.empty()) made += ", ";

        made += written(one);
    }

    return made;
}

// Gives the action at position `slot` its chords, leaving out each one that collides with a chord
// taken before.
template <typename Action>
void Keys<Action>::put(std::size_t slot, std::vector<Chord> given) {
    for (const Chord& one : given) {
        bool free = true;

        for (std::size_t other = 0; other < chords_.size() && free; ++other)
            for (const Chord& taken : chords_[other])
                if (Keys<Action>::collide(one, taken)) {
                    clashes_.push_back({rows<Action>()[other].act, rows<Action>()[slot].act, one, std::nullopt});
                    free = false;

                    break;
                }

        if (free) chords_[slot].push_back(one);
    }
}

// Gives the action at position `slot` its gestures, leaving out each one an action before it took.
template <typename Action>
void Keys<Action>::put(std::size_t slot, std::vector<Gesture> given) {
    for (const Gesture& one : given) {
        bool free = true;

        for (std::size_t other = 0; other < gestures_.size() && free; ++other)
            if (std::find(gestures_[other].begin(), gestures_[other].end(), one) != gestures_[other].end()) {
                clashes_.push_back({rows<Action>()[other].act, rows<Action>()[slot].act, Chord{}, one});
                free = false;
            }

        if (free) gestures_[slot].push_back(one);
    }
}

// Whether two chords cannot live side by side: the same key, or one is a prefix the other needs as
// a key of its own.
template <typename Action>
bool Keys<Action>::collide(const Chord& one, const Chord& two) {
    if (!talcite::ui::alike(one.first, two.first)) return false;

    if (!one.then.has_value() || !two.then.has_value()) return true;

    return talcite::ui::alike(*one.then, *two.then);
}

// The actions whose chords collide with the chord (`collide`), each with the chord it has, in the
// order of the rows. The action that has the chord itself is among them too.
template <typename Action>
std::vector<typename Keys<Action>::Taken> Keys<Action>::holders(const Chord& one) const {
    std::vector<Taken> made;

    for (std::size_t slot = 0; slot < chords_.size(); ++slot)
        for (const Chord& taken : chords_[slot])
            if (collide(one, taken)) made.push_back({rows<Action>()[slot].act, written(taken)});

    return made;
}

// The action that has the gesture, when one has it.
template <typename Action>
std::vector<typename Keys<Action>::Taken> Keys<Action>::holders(const Gesture& one) const {
    std::vector<Taken> made;

    for (std::size_t slot = 0; slot < gestures_.size(); ++slot)
        if (std::find(gestures_[slot].begin(), gestures_[slot].end(), one) != gestures_[slot].end())
            made.push_back({rows<Action>()[slot].act, written(one)});

    return made;
}

template class Keys<Act>;
template class Keys<Deed>;
template class Keys<Sight>;
template class Keys<Twig>;

}
