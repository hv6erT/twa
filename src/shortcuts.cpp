#include "twa/shortcuts.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"

// The keys of the panel screen, from the settings (`shortcuts.panels`). An action has a name, which
// is its key in the settings, and a list of chords: a chord is one key, or a prefix and a key
// ("Ctrl+X X"). The written form is the one of the shortcuts in the language files (`parsed`). The
// value "auto" takes the shortcut of the language, so the card stays under Alt+C in English and
// Alt+K in Polish until someone chooses otherwise.
//
// Everything that shows a key reads it from here: the key handling, the key bar, the hints of the
// menus, help and the hint line of a waiting prefix. So none of them can name a key that does not
// work.
namespace twa::ui {

namespace {

// One action: its name in the settings and, for "auto", where the language keeps its shortcut.
struct Row {
    Act act;
    std::string_view name;
    const char* section = nullptr;
    const char* item = nullptr;
};

// The actions in the order of the settings. The order also decides clashes: of two actions with the
// same key, the earlier one keeps it.
constexpr std::array<Row, Shortcuts::many> rows{{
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
    {Act::rescan, "rescan"},
    {Act::hidden, "hidden"},
    {Act::back, "back"},
    {Act::forward, "forward"},
    {Act::left, "left"},
    {Act::right, "right"},
    {Act::quick, "quick"},
    {Act::info, "info"},
    {Act::card, "card", "command", "card"},
    {Act::tidy, "tidy", "command", "tidy"},
    {Act::undo, "undo", "command", "undo"},
    {Act::redo, "redo", "command", "redo"},
    {Act::destination, "destination", "panel", "destination"},
}};

// The list of all actions, in the order of `rows`.
constexpr std::array<Act, Shortcuts::many> listing = [] {
    std::array<Act, Shortcuts::many> made{};

    for (std::size_t at = 0; at < Shortcuts::many; ++at) made[at] = rows[at].act;

    return made;
}();

// The row of an action.
const Row& row(Act act) { return rows[static_cast<std::size_t>(act)]; }

// Whether two chords cannot live side by side: the same key, or one is a prefix the other needs as
// a key of its own.
bool collide(const Chord& one, const Chord& two) {
    if (!talcite::ui::alike(one.first, two.first)) return false;

    if (!one.then.has_value() || !two.then.has_value()) return true;

    return talcite::ui::alike(*one.then, *two.then);
}

// The value of the action in the store, "auto" turned into the shortcut of the language, read into
// chords; nothing when the value cannot be read.
std::optional<std::vector<Chord>> valued(const Row& one, const std::string& written) {
    if (written == "auto") {
        if (one.section == nullptr) return std::nullopt;

        return Shortcuts::parsed(Lang::instance().get(one.section, one.item, "shortcut"));
    }

    return Shortcuts::parsed(written);
}

}

// The built-in keys, with "auto" from the current language.
Shortcuts Shortcuts::built() { return read(Settings{std::filesystem::path{}}); }

// The keys from the settings. A value that cannot be read gives way to the built-in one, so a typo in
// settings.json costs one changed key, not the action. The chords go in in the order of `rows`; a
// chord that collides with one taken before is left out and recorded (`clashes`).
Shortcuts Shortcuts::read(const Store& from) {
    Shortcuts made;

    for (const Row& one : rows) {
        std::optional<std::vector<Chord>> got = valued(one, from.get<std::string>("shortcuts", "panels", one.name));

        if (!got.has_value()) got = valued(one, from.plain<std::string>("shortcuts", "panels", one.name));

        made.put(one.act, got.value_or(std::vector<Chord>{}));
    }

    return made;
}

// Every action, in the order of the settings.
std::span<const Act> Shortcuts::acts() { return listing; }

// The name of an action in the settings.
std::string_view Shortcuts::name(Act act) { return row(act).name; }

// The action of a name in the settings, or nothing for a name we do not know.
std::optional<Act> Shortcuts::named(std::string_view name) {
    for (const Row& one : rows)
        if (one.name == name) return one.act;

    return std::nullopt;
}

// Whether the action can take "auto": only those whose shortcut the language files hold.
bool Shortcuts::automatic(Act act) { return row(act).section != nullptr; }

// Whether a value in the settings means something for the action: keys that read, or "auto" where
// the language has a shortcut. The options window refuses OK on anything else.
bool Shortcuts::readable(Act act, std::string_view written) {
    if (written == "auto") return automatic(act);

    return parsed(written).has_value();
}

// Reads the written form, also of the shortcuts in the language files: alternatives separated by a
// comma and a space, each one key or two separated by a space ("Ins, Ctrl+T", "Ctrl+X X"). Russian
// and Ukrainian need two alternatives for one action, "Alt+K, Alt+Л": with the ЙЦУКЕН layout the
// same physical key sends Cyrillic, not Latin. The separator is a comma with a space, not a bare
// comma, so that "Ctrl+," can be written. An empty text is an action without keys. A part that
// cannot be read, or a chord of more than two steps, spoils the whole, as in `Key::from_string`:
// half a shortcut would be a different shortcut.
std::optional<std::vector<Chord>> Shortcuts::parsed(std::string_view written) {
    std::vector<Chord> made;

    if (written.empty()) return made;

    while (true) {
        const std::size_t cut = written.find(", ");
        const std::string_view part = written.substr(0, cut);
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

        made.push_back(one);

        if (cut == std::string_view::npos) break;

        written.remove_prefix(cut + 2);

        if (written.empty()) return std::nullopt;
    }

    return made;
}

// A chord in the written form, the way `parsed` reads it back.
std::string Shortcuts::written(const Chord& chord) {
    std::string made = talcite::ui::to_string(chord.first);

    if (chord.then.has_value()) made += " " + talcite::ui::to_string(*chord.then);

    return made;
}

// The chords of an action, possibly none.
const std::vector<Chord>& Shortcuts::chords(Act act) const { return chords_[static_cast<std::size_t>(act)]; }

// The action of a single key, or nothing.
std::optional<Act> Shortcuts::struck(talcite::ui::Key pressed) const {
    for (const Act act : listing)
        for (const Chord& one : chords(act))
            if (!one.then.has_value() && talcite::ui::alike(one.first, pressed)) return act;

    return std::nullopt;
}

// Whether the key starts a chord of two steps, so the screen waits for the second.
bool Shortcuts::prefix(talcite::ui::Key pressed) const {
    for (const Act act : listing)
        for (const Chord& one : chords(act))
            if (one.then.has_value() && talcite::ui::alike(one.first, pressed)) return true;

    return false;
}

// The action of the key after a prefix. A second step with Ctrl still held counts as the plain key
// when no chord names it with Ctrl: Ctrl+X Ctrl+Q works like Ctrl+X Q, because fingers stay on Ctrl.
std::optional<Act> Shortcuts::after(talcite::ui::Key prefix, talcite::ui::Key pressed) const {
    const auto found = [this, prefix](talcite::ui::Key second) -> std::optional<Act> {
        for (const Act act : listing)
            for (const Chord& one : chords(act))
                if (one.then.has_value() && talcite::ui::alike(one.first, prefix) && talcite::ui::alike(*one.then, second))
                    return act;

        return std::nullopt;
    };

    if (const std::optional<Act> exact = found(pressed)) return exact;

    if (!pressed.mods().ctrl || pressed.letter() == 0) return std::nullopt;

    talcite::ui::Mods loose = pressed.mods();

    loose.ctrl = false;

    return found(talcite::ui::Key{pressed.letter(), loose});
}

// The action on the key bar's field `number` (1 to 10): the one whose chords hold the plain function
// key of that number.
std::optional<Act> Shortcuts::barred(int number) const {
    if (number < 1 || number > 10) return std::nullopt;

    const talcite::ui::Key wanted{static_cast<talcite::ui::Code>(static_cast<int>(talcite::ui::Code::f1) + number - 1)};

    for (const Act act : listing)
        for (const Chord& one : chords(act))
            if (!one.then.has_value() && one.first == wanted) return act;

    return std::nullopt;
}

// The single keys of an action, without its chords of two steps: what a keyed node can answer to
// by itself.
std::vector<talcite::ui::Key> Shortcuts::keys(Act act) const {
    std::vector<talcite::ui::Key> made;

    for (const Chord& one : chords(act))
        if (!one.then.has_value()) made.push_back(one.first);

    return made;
}

// The first chord of an action, for a menu's hint column; empty for an action without keys.
std::string Shortcuts::shown(Act act) const {
    const std::vector<Chord>& these = chords(act);

    return these.empty() ? std::string{} : written(these.front());
}

// Every chord of an action, separated as in the settings, for help.
std::string Shortcuts::listed(Act act) const {
    std::string made;

    for (const Chord& one : chords(act)) {
        if (!made.empty()) made += ", ";

        made += written(one);
    }

    return made;
}

// Gives the action its chords, leaving out each one that collides with a chord taken before.
void Shortcuts::put(Act act, std::vector<Chord> given) {
    std::vector<Chord>& into = chords_[static_cast<std::size_t>(act)];

    for (const Chord& one : given) {
        bool free = true;

        for (const Act other : listing) {
            for (const Chord& taken : chords(other))
                if (collide(one, taken)) {
                    clashes_.push_back({other, act, one});
                    free = false;

                    break;
                }

            if (!free) break;
        }

        if (free) into.push_back(one);
    }
}

}
