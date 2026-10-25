#include "twa/skins.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "mono.hpp"
#include "twa/paths.hpp"

namespace twa::skins {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;
using talcite::Color;
using talcite::Colors;
using talcite::ui::Glyphs;
using talcite::ui::Shades;
using talcite::ui::Signs;
using talcite::ui::Skin;
using talcite::Style;
using talcite::ui::Styles;

// The name of the built-in skin in the list. It has no file, hence no file name, while the list
// speaks in file names.
constexpr const char* plain_name = "mono";

constexpr const char* ending = ".json";

// The sixteen basic colors under their Midnight Commander names, in palette order. The values come
// from talcite's `Color::indexed`, the same table talcite measures distance against when writing
// out, so "blue" from a file returns to the terminal as blue and not as its nearest neighbor.
constexpr std::array<std::string_view, 16> basics{
    "black", "red", "green", "brown", "blue", "magenta", "cyan", "lightgray",
    "gray", "brightred", "brightgreen", "yellow", "brightblue", "brightmagenta", "brightcyan", "white"};

// An opaque true color.
Color solid(std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
    Color made;

    made.transparent = false;
    made.red = red;
    made.green = green;
    made.blue = blue;

    return made;
}

// A decimal number of one to three digits; anything else gives nothing.
std::optional<int> numbered(std::string_view said) {
    if (said.empty() || said.size() > 3) return std::nullopt;

    int made = 0;

    for (const char one : said) {
        if (one < '0' || one > '9') return std::nullopt;

        made = made * 10 + (one - '0');
    }

    return made;
}

// The value of one hexadecimal digit, in either case.
std::optional<int> hexed(char one) {
    if (one >= '0' && one <= '9') return one - '0';
    if (one >= 'a' && one <= 'f') return one - 'a' + 10;
    if (one >= 'A' && one <= 'F') return one - 'A' + 10;

    return std::nullopt;
}

// A color from a string, in every spelling that Midnight Commander skins know: a name, colorN,
// rgbXYZ (each digit 0 to 5), grayN (0 to 23), #rrggbb, #rgb, and "default" for transparent.
// Nothing means "cannot read it", and then the role it stands in is not taken at all, rather than
// taken with a black the author did not want.
std::optional<Color> colored(std::string_view said) {
    if (said == "default") return Color{};

    for (std::size_t at = 0; at < basics.size(); ++at)
        if (said == basics[at]) return Color::indexed(static_cast<int>(at));

    if (said.starts_with("color")) {
        const std::optional<int> which = numbered(said.substr(5));

        return which ? Color::indexed(*which) : std::nullopt;
    }

    if (said.starts_with("gray")) {
        const std::optional<int> which = numbered(said.substr(4));

        return which && *which <= 23 ? Color::indexed(232 + *which) : std::nullopt;
    }

    if (said.starts_with("rgb") && said.size() == 6) {
        int which = 16;

        for (std::size_t at = 0; at < 3; ++at) {
            const char one = said[3 + at];

            if (one < '0' || one > '5') return std::nullopt;

            which += (one - '0') * (at == 0 ? 36 : at == 1 ? 6 : 1);
        }

        return Color::indexed(which);
    }

    if (said.starts_with("#") && (said.size() == 7 || said.size() == 4)) {
        std::array<int, 6> digits{};

        for (std::size_t at = 1; at < said.size(); ++at) {
            const std::optional<int> one = hexed(said[at]);

            if (!one) return std::nullopt;

            digits[at - 1] = *one;
        }

        if (said.size() == 4)
            return solid(static_cast<std::uint8_t>(digits[0] * 17),
                         static_cast<std::uint8_t>(digits[1] * 17),
                         static_cast<std::uint8_t>(digits[2] * 17));

        return solid(static_cast<std::uint8_t>(digits[0] * 16 + digits[1]),
                     static_cast<std::uint8_t>(digits[2] * 16 + digits[3]),
                     static_cast<std::uint8_t>(digits[4] * 16 + digits[5]));
    }

    return std::nullopt;
}

// Whether the member `named` is the boolean true; a missing or non-boolean member is false.
bool flagged(const Value& one, const char* named) {
    const Value* at = talcite::json::member(one, named);

    return at != nullptr && at->boolean() != nullptr && *at->boolean();
}

// A style from an object {"foreground", "background", "bold", ...}. An unknown key does no harm, as
// it may be a field of a newer version; an unknown color does, because without it the style would
// differ from what the author wanted.
std::optional<Style> styled(const Value& one) {
    if (one.object() == nullptr) return std::nullopt;

    Style made;

    for (const char* which : {"foreground", "background"}) {
        const Value* at = talcite::json::member(one, which);

        if (at == nullptr) continue;

        if (at->string() == nullptr) return std::nullopt;

        const std::optional<Color> got = colored(*at->string());

        if (!got) return std::nullopt;

        (which[0] == 'f' ? made.foreground : made.background) = *got;
    }

    made.bold = flagged(one, "bold");
    made.faint = flagged(one, "faint");
    made.italic = flagged(one, "italic");
    made.under = flagged(one, "under");
    made.reverse = flagged(one, "reverse");
    made.crossed = flagged(one, "crossed");

    return made;
}

constexpr std::array<const char*, 4> levels{"mono", "16", "256", "rgb"};

// Whether a role is written per color level (an object with a "mono", "16", "256" or "rgb" member)
// rather than as one flat style.
bool leveled(const Value& one) {
    if (one.object() == nullptr) return false;

    for (const char* level : levels)
        if (talcite::json::member(one, level) != nullptr) return true;

    return false;
}

// A role: one value for every level, or a map by level. A level that cannot be read invalidates the
// whole role, since half a role would be worse than none.
std::optional<Shades> shaded(const Value& one) {
    if (!leveled(one)) {
        const std::optional<Style> same = styled(one);

        return same ? std::optional<Shades>{Shades{*same}} : std::nullopt;
    }

    Shades made;

    const std::array<std::optional<Style>*, 4> into{&made.mono, &made.ansi, &made.palette,
                                                    &made.rgb};

    for (std::size_t at = 0; at < levels.size(); ++at) {
        const Value* found = talcite::json::member(one, levels[at]);

        if (found == nullptr) continue;

        const std::optional<Style> got = styled(*found);

        if (!got) return std::nullopt;

        *into[at] = *got;
    }

    return made;
}

// A single character from a UTF-8 string: the whole string, not its start, so "─x" is a mistake,
// not a character.
std::optional<char32_t> lettered(const Value& one) {
    if (one.string() == nullptr) return std::nullopt;

    const std::string& said = *one.string();

    if (said.empty()) return std::nullopt;

    std::size_t at = 0;

    const char32_t made = talcite::utf8::decode(said, at);

    return at == said.size() && made != 0 ? std::optional<char32_t>{made} : std::nullopt;
}

// A glyph: one character for both levels, or an object with "ascii" and "unicode" members. A member
// that is not a single character invalidates the whole glyph.
std::optional<Signs> glyphed(const Value& one) {
    if (one.string() != nullptr) {
        const std::optional<char32_t> same = lettered(one);

        return same ? std::optional<Signs>{Signs{*same}} : std::nullopt;
    }

    if (one.object() == nullptr) return std::nullopt;

    Signs made;

    for (const char* level : {"ascii", "unicode"}) {
        const Value* found = talcite::json::member(one, level);

        if (found == nullptr) continue;

        const std::optional<char32_t> got = lettered(*found);

        if (!got) return std::nullopt;

        (level[0] == 'a' ? made.ascii : made.unicode) = *got;
    }

    return made;
}

// No "talcite" in the file. A library role is written in the file under "twa."; every key twa.X
// also goes into the map as talcite.X, where the widgets look for it. A role of the program's own
// thereby lands under talcite.panel... as well, where nobody looks for it, and that harms nobody.
//
// The aliases are added in a separate pass, after all the literal keys, and through `insert`, which
// does not overwrite. That way a key written in the file directly beats a derived one, whatever the
// order of the entries in the file, so the rule must not depend on any order. The aliases are
// collected into a vector rather than inserted while walking the map: a new key talcite.X would
// land before the current one and the loop would not see it, but relying on that would make the
// result depend on order again.
template <typename Value>
void twinned(std::map<std::string, Value, std::less<>>& into) {
    std::vector<std::pair<std::string, Value>> more;

    for (const auto& [key, one] : into)
        if (key.starts_with("twa.")) more.emplace_back("talcite." + key.substr(4), one);

    for (auto& [key, one] : more) into.insert({std::move(key), std::move(one)});
}

// The roles under the names of older twa read as the new ones: the key bar's (`twa.legend…`,
// `talcite.legend…`, now `keybar`) and the About window's strip (twa.about.tab…,
// twa.about.left and twa.about.right, now the tabs of every window, `twa.tab…`). A skin written
// for an older twa keeps them. A key written in the new name beats the old one whatever the order
// in the file (`insert` does not overwrite); the old keys go, since nothing asks for them.
template <typename Value>
void renamed(std::map<std::string, Value, std::less<>>& into) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 5> names{{
        {"twa.legend", "twa.keybar"},           {"talcite.legend", "talcite.keybar"},
        {"twa.about.tab", "twa.tab"},           {"twa.about.left", "twa.tab.left"},
        {"twa.about.right", "twa.tab.right"},
    }};

    std::vector<std::pair<std::string, Value>> more;

    for (auto at = into.begin(); at != into.end();) {
        const std::string_view key = at->first;
        const auto* found = std::find_if(names.begin(), names.end(), [key](const auto& one) {
            return key.starts_with(one.first) && (key.size() == one.first.size() || key[one.first.size()] == '.');
        });

        if (found == names.end()) {
            ++at;

            continue;
        }

        more.emplace_back(std::string{found->second} + std::string{key.substr(found->first.size())}, std::move(at->second));
        at = into.erase(at);
    }

    for (auto& [key, one] : more) into.insert({std::move(key), std::move(one)});
}

// The assembled maps before they are packed into a `Skin`, because `Skin` does not expose its maps
// and the layers have to be joined while they are still at hand.
struct Made {
    Styles styles;
    Glyphs glyphs;
};

// The styles and glyphs of a skin document, with the roles of older names under their new ones and
// the talcite aliases added. Roles that cannot be read are left out.
Made gathered(const Value& doc) {
    Made made;

    if (const Value* found = talcite::json::member(doc, "styles");
        found != nullptr && found->object() != nullptr)
        for (const auto& [key, one] : *found->object())
            if (const std::optional<Shades> got = shaded(one))
                made.styles.insert_or_assign(key, *got);

    if (const Value* found = talcite::json::member(doc, "glyphs");
        found != nullptr && found->object() != nullptr)
        for (const auto& [key, one] : *found->object())
            if (const std::optional<Signs> got = glyphed(one))
                made.glyphs.insert_or_assign(key, *got);

    renamed(made.styles);
    renamed(made.glyphs);
    twinned(made.styles);
    twinned(made.glyphs);

    return made;
}

// Fills the levels of a style below the lowest one the skin gives, from the layer underneath. The
// levels above it stay empty: `fitted` steps down from the wanted level and finds the skin's own,
// so a skin written for 256 colors keeps its colors on a terminal with 24-bit color instead of
// taking the colorless style of the layer there.
void under(Shades& made, const Shades& plain) {
    if (made.mono) return;

    made.mono = plain.mono;

    if (made.ansi) return;

    made.ansi = plain.ansi;

    if (made.palette) return;

    made.palette = plain.palette;

    if (made.rgb) return;

    made.rgb = plain.rgb;
}

// Fills the empty levels of a glyph from the layer underneath.
void under(Signs& made, const Signs& plain) {
    if (!made.ascii) made.ascii = plain.ascii;
    if (!made.unicode) made.unicode = plain.unicode;
}

// Text to a value, through the program's codec seam. The bytes come from a string, not a file,
// because the built-in skin is a string; for a file, `read` does the reading and passes the same.
Value parsed(std::string_view text) {
    return codecs::json().decoded(talcite::bytes(text));
}

// The built-in skin, assembled once. Not through `built`, because `built` lays it underneath, and
// there is nothing to lay under itself. It goes through the same seam as files: a malformed
// compiled-in string would throw `Refused` at first use instead of quietly becoming an empty skin.
//
// It is never destroyed at exit. `built` reads it, and `built` runs on the pool; a static object
// constructed later than the pool would be destroyed before it, so a program closed while a skin
// is being read would read a freed map, crashing or hanging on a freed tree while the threads are
// joined. Allocated on the heap, it stays until the process ends.
const Made& plain_made() {
    static const Made* const one = new Made{gathered(parsed(mono))};

    return *one;
}

// A skin built from a document. `mono` is the layer underneath every skin, just as the built-in
// values lie under the settings file: the file holds the departures, and whatever it does not say
// is taken from here.
//
// The layers are joined level by level, not as JSON text, and that matters: `mono` writes most of
// its styles flat (only the colored badges go by level), while the bundled skins write most of
// theirs by level, so merging two documents would give entries of mixed shape, in which
// `leveled()` would see a level and quietly lose a flat "foreground". Once assembled, both sides speak one language: `Shades` with
// four levels and `Signs` with two, and a flat style fills all four (`Shades(Style)`), so there is
// something to fill from.
//
// The fallback is `mono` and not talcite's built-in table, which is not merely poorer but wrong for
// us: for the key bar the two say the opposite. talcite reverses the text (`twa.keybar.text`),
// `mono` reverses the number (`twa.keybar.tag`), and `mono` is right, because that is what Midnight
// Commander does. Likewise `twa.menu.key`: talcite underlines, `mono` makes it bold. `mono` is our
// own fallback, tuned to our roles; the other is the library's general guess.
Skin built(const Value& doc) {
    Made made = gathered(doc);

    for (const auto& [key, one] : plain_made().styles) under(made.styles[key], one);

    for (const auto& [key, one] : plain_made().glyphs) under(made.glyphs[key], one);

    return Skin{std::move(made.styles), std::move(made.glyphs)};
}

}

// Skins are a namespace, not a class (`twa::skins`, like `paths` and `codecs`). There is nothing to
// keep between calls. The skin the program wears is held by the root (`Root::skin` takes it by value
// and applies its own facts about the terminal), and the name the user chose is held by the
// settings; the caller passes it, because skins do not know the settings.
//
// Inheriting from `talcite::ui::Skin` would be a trap here, not a shortcut. `Skin` carries `colors_`,
// `unicode_` and the `lines_` computed from them: the color level is not a property of the source
// skin but of whoever wears it, and talcite says so plainly by overriding it in `Root::skin`. Our
// instance would stay at `mono` forever, and the public `style()` would answer at that level while
// the screen draws in rgb. The tests know this: they take a copy of the skin, set its level, and only
// then ask.
namespace {

// The built-in skin, without touching the disk and without assembling it again. It cannot fail: the
// text is ours and compiled in, and a test checks that it draws without colors and without Unicode.
// It is the program's last resort when the skin from the settings cannot be loaded, and also the
// layer underneath every other skin.
Skin plain_skin() { return Skin{plain_made().styles, plain_made().glyphs}; }

}

// The folder of the user's skin files.
stdfs::path where() { return paths::user() / "skins"; }

// The names of all skins: the built-in one first, the rest alphabetically (`paths::listed`: the
// user's folder and the one next to the program; the same name in both is one skin). A file named
// like the built-in skin does not duplicate the entry: the same name is the same skin, only taken
// from the user's file instead of the program.
//
// Computed on every call, on the pool, as in `Lang::all()`, and not cached once in memory. So there
// is nothing to refresh: someone who drops a file into the folder while Options is open sees it the
// next time it opens, without any extra call.
talcite::Promise<std::vector<std::string>> all() {
    return paths::listed("skins", ending).then([](std::vector<std::string> found) {
        std::vector<std::string> made{plain_name};

        for (std::string& one : found)
            if (one != plain_name) made.push_back(std::move(one));

        return made;
    });
}

// One skin by name, as a promise: the pool finds and reads the file (`paths::fetched`: first in the
// user's folder, then next to the program), and assembles the skin there too. A missing or broken
// file rejects the promise, and the caller decides what to do: the program start swallows it and
// falls back to the built-in skin, because there is nobody to interrupt a start for, while Options
// tells the user that the file needs fixing. The message names the file in the user's folder, since
// that is where people put their own.
//
// The list is not checked here, and there is no need: the list is built from files, so a name
// outside it is just a name without a file and ends with the same message. The only exception is
// the built-in skin, which need not have a file.
talcite::Promise<Skin> read(std::string_view name) {
    const std::string wanted{name};
    const std::string file = talcite::fs::to_string(where() / (wanted + ending));

    return paths::fetched(stdfs::path{"skins"} / (wanted + ending))
        .then([wanted, file](std::optional<talcite::Bytes> got) {
            if (!got) {
                if (wanted == plain_name) return plain_skin();

                throw std::runtime_error{"Cannot read the skin file: " + file + "."};
            }

            const Value doc = codecs::json().decoded(*got);

            if (doc.object() == nullptr) throw std::runtime_error{"The skin file is not a JSON object: " + file + "."};

            return built(doc);
        });
}

// The built-in skin: without the disk and without the settings. It cannot fail, so it stands in
// wherever a skin from a file cannot be loaded; that is decided by the caller who knows the name
// (`Program` at start, the panel screen after the options).
Skin plain() { return plain_skin(); }

}
