#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/skin.hpp"
#include "twa/codecs.hpp"
#include "twa/skins.hpp"

#include "tal/style.hpp"
#include "tal/testing.hpp"
#include "tal/text.hpp"
#include "stage.hpp"

// The skins converted by scripts/skins.py into style sheets of tal (skins/next) against the old
// skins twa wears today: for every skin, every old key at every color level and every glyph at
// both levels, the new sheet gives what the old skin gives; the built-in sheet of tal gives what
// talcite's built-in roles give; a node the mouse is over looks as it looks in focus wherever the
// converter twins them.

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;

// The folder of the converted skins in the sources.
stdfs::path converted() { return stdfs::path{TWA_SOURCE_DIR} / "skins" / "next"; }

// The whole file at `path`; a file that cannot be read ends the trial.
std::string read(const stdfs::path& path) {
    std::ifstream in{path, std::ios::binary};

    if (!in) tal::testing::fell(__FILE__, __LINE__, "cannot read " + path.generic_string());

    std::ostringstream made;

    made << in.rdbuf();

    return made.str();
}

// The members of an object in keys.json as pairs of strings.
std::vector<std::pair<std::string, std::string>> paired(const Value& keys, std::string_view named) {
    std::vector<std::pair<std::string, std::string>> made;
    const Value* found = talcite::json::member(keys, named);

    OUGHT(found != nullptr && found->object() != nullptr);

    for (const auto& one : *found->object()) {
        OUGHT(one.value.string() != nullptr);

        made.emplace_back(one.name, *one.value.string());
    }

    return made;
}

// The strings of an array under `outer`.`inner` in keys.json.
std::set<std::string, std::less<>> listed(const Value& keys, std::string_view outer, std::string_view inner) {
    std::set<std::string, std::less<>> made;
    const Value* found = talcite::json::member(keys, outer);

    OUGHT(found != nullptr);

    found = talcite::json::member(*found, inner);

    OUGHT(found != nullptr && found->array() != nullptr);

    for (const Value& one : *found->array()) {
        OUGHT(one.string() != nullptr);

        made.insert(*one.string());
    }

    return made;
}

// A selection taken from the selector `said`, `[ancestor ]class(.class)*(:state)*(::part)?`, with
// the strings it points at kept in `classes` and `part`.
tal::Selection selection(std::string_view said, std::vector<std::vector<std::string>>& classes, std::string& part) {
    static constexpr std::array<std::string_view, 7> names{"focus", "disabled", "select", "current", "mark", "drag", "hover"};

    classes.assign(1, {});

    if (const std::size_t space = said.find(' '); space != std::string_view::npos) {
        classes.push_back({std::string{said.substr(0, space)}});
        said.remove_prefix(space + 1);
    }

    part.clear();

    if (const std::size_t parted = said.find("::"); parted != std::string_view::npos) {
        part = said.substr(parted + 2);
        said = said.substr(0, parted);
    }

    tal::States states;
    const std::size_t stated = said.find(':');

    for (std::string_view rest = stated == std::string_view::npos ? std::string_view{} : said.substr(stated + 1); !rest.empty();) {
        const std::size_t next = rest.find(':');
        const std::string_view one = rest.substr(0, next);

        for (std::size_t at = 0; at < names.size(); ++at)
            if (names[at] == one) states.set(static_cast<tal::State>(at), true);

        rest = next == std::string_view::npos ? std::string_view{} : rest.substr(next + 1);
    }

    for (std::string_view rest = said.substr(0, stated); !rest.empty();) {
        const std::size_t next = rest.find('.');

        classes.front().emplace_back(rest.substr(0, next));
        rest = next == std::string_view::npos ? std::string_view{} : rest.substr(next + 1);
    }

    return tal::Selection{classes, states, part};
}

// An old color as a new one: transparent is no color.
std::optional<tal::Color> colored(const talcite::Color& one) {
    if (one.transparent) return std::nullopt;

    return tal::Color{one.red, one.green, one.blue};
}

// An old style as the look of a new one.
tal::Style restyled(const talcite::Style& one) {
    tal::Style made;

    made.look.ink = colored(one.foreground);
    made.look.paper = colored(one.background);
    made.look.bold = one.bold;
    made.look.faint = one.faint;
    made.look.italic = one.italic;
    made.look.under = one.under;
    made.look.reverse = one.reverse;
    made.look.crossed = one.crossed;

    return made;
}

// An old glyph in UTF-8.
std::string spelt(char32_t one) {
    std::string made;

    tal::text::encoded(made, one);

    return made;
}

constexpr std::array<talcite::Colors, 4> old_levels{talcite::Colors::mono, talcite::Colors::ansi, talcite::Colors::palette,
                                                    talcite::Colors::rgb};

constexpr std::array<tal::Colors, 4> new_levels{tal::Colors::mono, tal::Colors::ansi, tal::Colors::palette, tal::Colors::rgb};

// Compares `old` with `sheet` for the style keys and glyph keys given, adding a line to `wrong` for
// every difference.
void compared(talcite::ui::Skin old, const tal::StyleSheet& sheet, const std::vector<std::pair<std::string, std::string>>& styles,
              const std::vector<std::pair<std::string, std::string>>& glyphs, std::string_view skin, std::vector<std::string>& wrong) {
    std::vector<std::vector<std::string>> classes;
    std::string part;

    for (std::size_t level = 0; level < old_levels.size(); ++level) {
        old.colors(old_levels[level]);

        for (const auto& [key, selector] : styles)
            if (sheet.style(selection(selector, classes, part), new_levels[level]) != restyled(old.style(key)))
                wrong.push_back(std::string{skin} + ": " + key + " (" + selector + ") at level " + std::to_string(level));
    }

    for (const bool unicode : {false, true}) {
        old.unicode(unicode);

        for (const auto& [key, name] : glyphs)
            if (sheet.glyph(name, unicode) != spelt(old.glyph(key)))
                wrong.push_back(std::string{skin} + ": glyph " + key + " (" + name + ")" + (unicode ? " in Unicode" : " in ASCII"));
    }
}

// Checks that every hovered twin in `twins` (hover selector, focus selector) gives in `sheet` what
// its focus rule gives, at every level, adding a line to `wrong` for every difference.
void hovered(const tal::StyleSheet& sheet, const std::vector<std::pair<std::string, std::string>>& twins, std::string_view skin,
             std::vector<std::string>& wrong) {
    std::vector<std::vector<std::string>> classes;
    std::vector<std::vector<std::string>> others;
    std::string part;
    std::string other;

    for (const tal::Colors level : new_levels)
        for (const auto& [hover, focus] : twins)
            if (sheet.style(selection(hover, classes, part), level) != sheet.style(selection(focus, others, other), level))
                wrong.push_back(std::string{skin} + ": " + hover + " is not " + focus);
}

// Ends the trial with the first differences, when there are any.
void reported(const std::vector<std::string>& wrong) {
    if (wrong.empty()) return;

    std::string said = std::to_string(wrong.size()) + " differences, the first ones:";

    for (std::size_t at = 0; at < wrong.size() && at < 10; ++at) said += "\n        " + wrong[at];

    tal::testing::fell(__FILE__, __LINE__, said);
}

TRIAL("Skins: every converted skin gives what the old one gives, key by key, level by level, hover as focus") {
    const Value keys = twa::codecs::json().decoded(talcite::bytes(read(converted() / "keys.json")));
    const auto styles = paired(keys, "styles");
    const auto glyphs = paired(keys, "glyphs");
    std::set<std::string, std::less<>> names{"mono"};
    std::set<std::string, std::less<>> written;

    for (const auto& one : stdfs::directory_iterator{converted().parent_path()})
        if (one.path().extension() == ".json") names.insert(one.path().stem().generic_string());

    for (const auto& one : stdfs::directory_iterator{converted()})
        if (one.path().extension() == ".json" && one.path().stem() != "keys") written.insert(one.path().stem().generic_string());

    OUGHT(written == names);
    OUGHT(names.size() == 30);

    for (const std::string& name : names)
        if (name != "mono") shipped(name);

    const auto twins = paired(keys, "hovered");
    std::vector<std::string> wrong;

    OUGHT(twins.size() == 9);

    for (const std::string& name : names) {
        const tal::StyleSheet sheet = tal::StyleSheet::parsed(read(converted() / (name + ".json")));

        compared(twa::skins::read(name).get(), sheet, styles, glyphs, name, wrong);
        hovered(sheet, twins, name, wrong);
    }

    hovered(tal::StyleSheet{}, twins, "built-in", wrong);

    reported(wrong);
}

TRIAL("Skins: the built-in sheet of tal gives what the built-in roles of talcite give") {
    const Value keys = twa::codecs::json().decoded(talcite::bytes(read(converted() / "keys.json")));
    const auto built_styles = listed(keys, "built", "styles");
    const auto built_glyphs = listed(keys, "built", "glyphs");
    std::vector<std::pair<std::string, std::string>> styles;
    std::vector<std::pair<std::string, std::string>> glyphs;

    for (const auto& one : paired(keys, "styles"))
        if (built_styles.contains(one.first)) styles.push_back(one);

    for (const auto& one : paired(keys, "glyphs"))
        if (built_glyphs.contains(one.first)) glyphs.push_back(one);

    SAME(styles.size(), built_styles.size());
    SAME(glyphs.size(), built_glyphs.size());
    OUGHT(styles.size() == 87);

    std::vector<std::string> wrong;

    compared(talcite::ui::Skin{}, tal::StyleSheet{}, styles, glyphs, "built-in", wrong);

    reported(wrong);
}

}
