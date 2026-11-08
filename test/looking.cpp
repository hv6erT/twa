#include "twa/skins.hpp"
#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include <cstdint>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/json.hpp"
#include "twa/codecs.hpp"

#include "talcite/skin.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using talcite::Color;
using talcite::Colors;
using talcite::Style;
namespace skins = twa::skins;

// Empties the skins directory. It lies under the same substituted settings directory as in
// `settling.cpp`: the same static object sets up the environment for both before the first trial
// runs. Skins have no instance and no settings, so only the disk needs cleaning.
void fresh() {
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{skins::where(), why})
        stdfs::remove(file.path(), why);
}

// The root of the twa source tree.
stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

// Writes a skin file with the given name and content into the skins directory.
void planted(std::string_view name, std::string_view what) {
    std::error_code why;

    stdfs::create_directories(skins::where(), why);

    std::ofstream output{skins::where() / (std::string{name} + ".json"), std::ios::binary};

    output << what;
}

// An opaque color from its three components.
Color solid(int red, int green, int blue) {
    Color made;

    made.transparent = false;
    made.red = static_cast<std::uint8_t>(red);
    made.green = static_cast<std::uint8_t>(green);
    made.blue = static_cast<std::uint8_t>(blue);

    return made;
}

}

// The list is computed on every call, not once into memory. A file dropped into the directory is
// visible without any extra call, so Options with the list open cannot show something untrue.
TRIAL("Appearance: the list sees a file at once, the built-in skin first, the rest alphabetically") {
    fresh();

    SAME(skins::all().get().size(), std::size_t{1});
    SAME(skins::all().get().front(), std::string{"mono"});

    planted("zmierzch", R"({"styles":{}})");
    planted("brzask", R"({"styles":{}})");

    const std::vector<std::string> all = skins::all().get();

    SAME(all.size(), std::size_t{3});
    SAME(all[0], std::string{"mono"});
    SAME(all[1], std::string{"brzask"});
    SAME(all[2], std::string{"zmierzch"});
}

// Reading throws, and the message names the file, because Options must tell the user that their
// file needs fixing, which a bool cannot do. "No such name" and "the file is unusable" must not look
// the same.
TRIAL("Appearance: read throws on a missing file and on a broken one") {
    fresh();

    THREW((void)skins::read("nie-ma-takiej").get());

    planted("zepsuta", "{to nie jest json");

    THREW((void)skins::read("zepsuta").get());

    planted("nieobiekt", "42");

    THREW((void)skins::read("nieobiekt").get());
}

// The built-in skin has no file and cannot fail: it is the only name for which a missing file is
// not a trouble but the rule.
TRIAL("Appearance: the built-in skin reads without a file, draws without colors and knows unicode too") {
    fresh();

    talcite::ui::Skin made = skins::read("mono").get();

    SAME(made.lines(talcite::ui::Border::thin).across, U'-');
    SAME(made.lines(talcite::ui::Border::twin).upright, U'#');
    SAME(made.glyph("talcite.scroll.track.upright"), U'|');

    made.unicode(true);

    SAME(made.lines(talcite::ui::Border::thin).across, U'─');
    SAME(made.glyph("talcite.scroll.track.upright"), U'│');

    made.colors(Colors::rgb);

    OUGHT(made.style("talcite.normal").background.transparent);
    OUGHT(made.style("talcite.keybar.tag").reverse);
}

// The built-in skin without the disk: `plain` reads nothing, so a file with the built-in name does
// not change it; such a file covers it only through `read("mono")`. The program chooses the skin
// from the settings (a trial in `running.cpp`); the skins do not know the settings.
TRIAL("Appearance: plain is the built-in skin, without the disk, even when a mono file exists") {
    fresh();

    planted("mono", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    talcite::ui::Skin made = skins::plain();

    made.colors(Colors::rgb);

    OUGHT(made.style("talcite.normal").foreground.transparent);

    talcite::ui::Skin read = skins::read("mono").get();

    read.colors(Colors::rgb);

    SAME(read.style("talcite.normal").foreground, solid(255, 0, 0));

    fresh();
}

TRIAL("Appearance: a role under twa. is visible also under the name the library looks for") {
    fresh();

    planted("proba", R"({"styles":{"twa.list.focus":{"foreground":"brightred","background":"blue"}}})");

    const talcite::ui::Skin made = skins::read("proba").get();

    SAME(made.style("talcite.list.focus").foreground, solid(255, 0, 0));
    SAME(made.style("talcite.list.focus").background, solid(0, 0, 128));
    SAME(made.style("twa.list.focus").foreground, solid(255, 0, 0));
}

TRIAL("Appearance: a color in every spelling of Midnight Commander") {
    fresh();

    planted("barwy", R"({"styles":{
        "twa.a": {"foreground": "color196"},
        "twa.b": {"foreground": "rgb500"},
        "twa.c": {"foreground": "gray23"},
        "twa.d": {"foreground": "#f00"},
        "twa.e": {"foreground": "#ff0000"},
        "twa.f": {"foreground": "default", "background": "white"},
        "twa.g": {"foreground": "color7"},
        "twa.h": {"foreground": "color232"}}})");

    const talcite::ui::Skin made = skins::read("barwy").get();

    SAME(made.style("twa.a").foreground, solid(255, 0, 0));
    SAME(made.style("twa.b").foreground, solid(255, 0, 0));
    SAME(made.style("twa.c").foreground, solid(238, 238, 238));
    SAME(made.style("twa.d").foreground, solid(255, 0, 0));
    SAME(made.style("twa.e").foreground, solid(255, 0, 0));
    OUGHT(made.style("twa.f").foreground.transparent);
    SAME(made.style("twa.f").background, solid(255, 255, 255));
    SAME(made.style("twa.g").foreground, solid(192, 192, 192));
    SAME(made.style("twa.h").foreground, solid(8, 8, 8));
}

TRIAL("Appearance: attributes as the words of Style") {
    fresh();

    planted("cechy", R"({"styles":{"twa.x":{"bold":true,"under":true,"italic":true,"faint":true,
        "reverse":true,"crossed":true}}})");

    const Style got = skins::read("cechy").get().style("twa.x");

    OUGHT(got.bold && got.under && got.italic && got.faint && got.reverse && got.crossed);
    OUGHT(got.foreground.transparent && got.background.transparent);
}

TRIAL("Appearance: an unknown color skips the role, not the file") {
    fresh();

    planted("zla", R"({"styles":{"twa.list.focus":{"foreground":"purpura"},"twa.x":{"foreground":"white"}}})");

    const talcite::ui::Skin made = skins::read("zla").get();

    // A role with an unknown color stays as talcite's built-in one: reversed, without colors.
    OUGHT(made.style("talcite.list.focus").reverse);
    OUGHT(made.style("talcite.list.focus").foreground.transparent);
    SAME(made.style("twa.x").foreground, solid(255, 255, 255));
}

TRIAL("Appearance: variants by level, the highest one not above the terminal's") {
    fresh();

    planted("poziomy", R"({"styles":{"twa.x":{"16":{"foreground":"red"},"rgb":{"foreground":"#123456"}}}})");

    talcite::ui::Skin made = skins::read("poziomy").get();

    made.colors(Colors::ansi);
    SAME(made.style("twa.x").foreground, solid(128, 0, 0));

    made.colors(Colors::palette);
    SAME(made.style("twa.x").foreground, solid(128, 0, 0));

    made.colors(Colors::rgb);
    SAME(made.style("twa.x").foreground, solid(0x12, 0x34, 0x56));

    // There is no variant for mono, and a foreign role has no built-in style, so the style is empty.
    made.colors(Colors::mono);
    SAME(made.style("twa.x"), Style{});
}

// A role the layer below also has, written by the skin only for 16 colors: a terminal with more
// colors steps down to the skin's own level and does not take the colorless style of the layer.
// Most skins ported from Midnight Commander have no rgb level at all.
TRIAL("Appearance: a role written for fewer colors keeps them on a richer terminal") {
    fresh();

    planted("niski", R"({"styles":{"twa.menu":{"16":{"foreground":"red","background":"blue"}}}})");

    talcite::ui::Skin made = skins::read("niski").get();

    for (const Colors level : {Colors::ansi, Colors::palette, Colors::rgb}) {
        made.colors(level);

        SAME(made.style("talcite.menu").foreground, solid(128, 0, 0));
    }

    // Below the skin's lowest level the layer underneath still speaks.
    made.colors(Colors::mono);
    OUGHT(made.style("talcite.menu").foreground.transparent);
}

TRIAL("Appearance: a glyph with an ASCII and a unicode version") {
    fresh();

    planted("znaki", R"({"glyphs":{"twa.line.thin.across":{"ascii":"-","unicode":"═"},
        "twa.scroll.track.upright":"^"}})");

    talcite::ui::Skin made = skins::read("znaki").get();

    SAME(made.glyph("talcite.line.thin.across"), U'-');
    SAME(made.glyph("talcite.scroll.track.upright"), U'^');

    made.unicode(true);

    SAME(made.glyph("talcite.line.thin.across"), U'═');
    SAME(made.lines(talcite::ui::Border::thin).across, U'═');
    SAME(made.glyph("talcite.scroll.track.upright"), U'^');
}

TRIAL("Appearance: a glyph longer than one character is rejected and mono is the fallback") {
    fresh();

    planted("dlugi", R"({"glyphs":{"twa.scroll.track.upright":"^^"}})");

    talcite::ui::Skin made = skins::read("dlugi").get();

    // A rejected glyph falls back to the layer below, which is `mono`, not talcite's built-in table,
    // which at this level would give U+2502, a unicode character on a terminal without unicode.
    SAME(made.glyph("talcite.scroll.track.upright"), U'|');

    made.unicode(true);

    SAME(made.glyph("talcite.scroll.track.upright"), U'│');
}

// The same name is the same skin, only from the user's file instead of the program, so the list has
// it once and reading takes the file.
TRIAL("Appearance: a user file with the built-in name covers it and the list has it once") {
    fresh();

    planted("mono", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    SAME(skins::all().get().size(), std::size_t{1});

    SAME(skins::read("mono").get().style("talcite.normal").foreground, solid(255, 0, 0));

    std::error_code why;

    stdfs::remove(skins::where() / "mono.json", why);

    OUGHT(skins::read("mono").get().style("talcite.normal").foreground.transparent);
}

// The default twilight-dark is a file like any other: only the chosen skin is held in memory, and
// without the file the program stays with the built-in black-and-white one.
TRIAL("Appearance: the shipped twilight-dark has ASCII for every glyph and three color levels for the background") {
    fresh();

    THREW((void)skins::read("twilight-dark").get());

    shipped("twilight-dark");

    talcite::ui::Skin made = skins::read("twilight-dark").get();

    SAME(made.lines(talcite::ui::Border::thin).across, U'-');
    SAME(made.lines(talcite::ui::Border::twin).upright, U'#');
    SAME(made.glyph("talcite.scroll.track.upright"), U'|');

    made.unicode(true);

    SAME(made.lines(talcite::ui::Border::thin).across, U'─');

    made.colors(Colors::ansi);
    SAME(made.style("talcite.normal").background, solid(0, 0, 0));

    made.colors(Colors::palette);
    SAME(made.style("talcite.normal").background, solid(28, 28, 28));

    made.colors(Colors::rgb);
    SAME(made.style("talcite.normal").background, solid(0x1e, 0x20, 0x30));
}

// One tone in twilight-dark: messages and the list of sections stand on the window background,
// buttons and selects on a field one shade lighter, not on light gray, whose color is the text color.
// The selection stays violet and errors red.
TRIAL("Appearance: twilight-dark has dark messages and controls and a violet selection") {
    fresh();

    shipped("twilight-dark");

    talcite::ui::Skin made = skins::read("twilight-dark").get();

    made.colors(Colors::rgb);

    const Color window = made.style("twa.normal").background;
    const Color raised = solid(0x2a, 0x2d, 0x45);

    SAME(made.style("twa.message").background, window);
    SAME(made.style("twa.message.text").background, window);
    SAME(made.style("twa.list").background, window);
    SAME(made.style("twa.tick").background, window);
    SAME(made.style("twa.button").background, raised);
    SAME(made.style("twa.select").background, raised);
    SAME(made.style("twa.menu").background, raised);
    SAME(made.style("twa.button.key").foreground, solid(0xf0, 0xb4, 0x5e));
    SAME(made.style("twa.button.focus").background, solid(0x6d, 0x3f, 0xa0));
    SAME(made.style("twa.error").background, solid(0x7a, 0x2e, 0x3d));

    made.colors(Colors::palette);

    SAME(made.style("twa.message").background, made.style("twa.normal").background);
}

// The layer below is `mono`, just as the built-in values lie under the settings file. The deciding
// role is one where `mono` and talcite's built-in table say opposite things: for the key bar talcite
// reverses the label and `mono` reverses the number, and `mono` is right, because that is what
// Midnight Commander does. If talcite were the fallback, this trial would show the opposite.
TRIAL("Appearance: mono lies under every skin, not talcite's built-in one") {
    fresh();

    planted("niepelna", R"({"styles":{"twa.normal":{"foreground":"white"}}})");

    talcite::ui::Skin made = skins::read("niepelna").get();

    made.colors(Colors::rgb);

    OUGHT(made.style("talcite.keybar.tag").reverse);
    OUGHT(!made.style("talcite.keybar.text").reverse);

    // Also on a terminal without colors, and this is no repetition: `Shades::fitted` steps down from
    // the requested level, so reading at `rgb` never touches the `mono` level. Without these lines
    // no trial would notice if the lowest level stopped being filled in, and that level serves
    // exactly the terminal this whole layer exists for.
    made.colors(Colors::mono);

    OUGHT(made.style("talcite.keybar.tag").reverse);
    OUGHT(made.style("talcite.table.focus").reverse);
    OUGHT(made.style("talcite.hint").faint);

    // A glyph the file says nothing about also comes from `mono`, in both versions.
    SAME(made.glyph("talcite.plan.folded"), U'+');

    made.unicode(true);

    SAME(made.glyph("talcite.plan.folded"), U'▸');
}

// The file gives only `unicode`, which says "I have no ASCII version". The layer below supplies it
// and leaves the unicode version alone: empty levels are filled in, full ones are not overwritten.
TRIAL("Appearance: a glyph with only unicode takes its ASCII version from mono") {
    fresh();

    planted("sam-unicode", R"({"glyphs":{"twa.scroll.track.upright":{"unicode":"◆"}}})");

    talcite::ui::Skin made = skins::read("sam-unicode").get();

    SAME(made.glyph("talcite.scroll.track.upright"), U'|');

    made.unicode(true);

    SAME(made.glyph("talcite.scroll.track.upright"), U'◆');
}

// The aliases from twa.X to talcite.X are given in a separate pass and through `insert`, so a key
// written in the file directly wins. The object is read in file order, and this trial makes sure
// the result does not depend on any order of the keys.
TRIAL("Appearance: a talcite. key written directly beats the one derived from twa.") {
    fresh();

    planted("jawny", R"({"styles":{"talcite.frame":{"foreground":"red"},"twa.frame":{"foreground":"blue"}}})");

    talcite::ui::Skin made = skins::read("jawny").get();

    made.colors(Colors::rgb);

    SAME(made.style("talcite.frame").foreground, solid(128, 0, 0));
    SAME(made.style("twa.frame").foreground, solid(0, 0, 128));
}

// A skin written for an older twa names the key bar's roles `legend`: they are read as `keybar`,
// under twa. and talcite. alike, while a role written in the new name beats the old one, in either
// order in the file.
TRIAL("Appearance: the key bar's roles under their old name are read as the new one") {
    fresh();

    planted("dawny", R"({"styles":{"twa.legend.text":{"foreground":"red"},"talcite.legend.tag":{"foreground":"green"},)"
                     R"("twa.legend.disabled":{"foreground":"blue"},"twa.keybar.disabled":{"foreground":"brown"},)"
                     R"("twa.keybar.tag":{"foreground":"cyan"},"twa.legend.tag":{"foreground":"magenta"}}})");

    talcite::ui::Skin made = skins::read("dawny").get();

    made.colors(Colors::rgb);

    SAME(made.style("twa.keybar.text").foreground, solid(128, 0, 0));
    SAME(made.style("talcite.keybar.text").foreground, solid(128, 0, 0));
    SAME(made.style("talcite.keybar.tag").foreground, solid(0, 128, 0));
    SAME(made.style("twa.keybar.disabled").foreground, solid(128, 128, 0));
    SAME(made.style("twa.keybar.tag").foreground, solid(0, 128, 128));
}

// The About window's strip was the first tabs, and its roles were its own: twa.about.tab… and the
// arrows twa.about.left and twa.about.right. A skin of that time still colors the tabs of every
// window, under twa. and talcite. alike, and the new name wins over the old.
TRIAL("Appearance: the tabs' roles under the About window's old names are read as the new ones") {
    fresh();

    planted("dawne", R"({"styles":{"twa.about.tab":{"foreground":"red"},"twa.about.tab.current":{"foreground":"green"},)"
                     R"("twa.tab.current":{"foreground":"blue"}},)"
                     R"("glyphs":{"twa.about.left":{"ascii":"{","unicode":"«"},"twa.about.right":"}"}})");

    talcite::ui::Skin made = skins::read("dawne").get();

    made.colors(Colors::rgb);
    made.unicode(true);

    SAME(made.style("twa.tab").foreground, solid(128, 0, 0));
    SAME(made.style("talcite.tab").foreground, solid(128, 0, 0));
    SAME(made.style("talcite.tab.current").foreground, solid(0, 0, 128));
    SAME(made.glyph("talcite.tab.left"), U'«');
    SAME(made.glyph("twa.tab.right"), U'}');

    made.unicode(false);

    SAME(made.glyph("talcite.tab.left"), U'{');
}

// The promise to a terminal without unicode: no glyph of any shipped skin goes beyond ASCII. The
// promise is checked, not the way to it: a glyph may have its ASCII version in the file or take it
// from the layer below. talcite's built-in table is no such fallback, because it fills both of its
// levels with the same unicode character.
TRIAL("Appearance: shipped skins stay within ASCII on a terminal without unicode") {
    fresh();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "skins", why}) {
        if (file.path().extension() != ".json") continue;

        const std::string name = talcite::fs::to_string(file.path().stem());

        shipped(name);

        const talcite::ui::Skin made = skins::read(name).get();

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value doc = twa::codecs::json().decoded(talcite::bytes(text));

        const talcite::json::Value* found = talcite::json::member(doc, "glyphs");

        if (found == nullptr || found->object() == nullptr) continue;

        for (const auto& [key, one] : *found->object()) {
            const char32_t got = made.glyph(key);

            // `SAME` would print "<not printable>", while a failure should tell which glyph in
            // which skin went beyond ASCII.
            if (got >= 128)
                ::tal::testing::fell(__FILE__, __LINE__,
                                     name + ": " + key + " gives U+" + std::to_string(got) +
                                         " on a terminal without unicode");
        }

        ++seen;
    }

    OUGHT(seen > 20);
}

// A dimmed menu item and key-bar field have a style of their own in every shipped skin, like a
// disabled button: the item keeps the menu's background and changes the text color, and the
// dimmed color stays visible on the menu and on both parts of a key-bar field. The built-in black
// and white skin dims with faint text.
TRIAL("Appearance: shipped skins dim menu items and key-bar fields with a visible color") {
    fresh();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "skins", why}) {
        if (file.path().extension() != ".json") continue;

        const std::string name = talcite::fs::to_string(file.path().stem());

        shipped(name);

        talcite::ui::Skin made = skins::read(name).get();

        for (const Colors level : {Colors::ansi, Colors::palette, Colors::rgb}) {
            made.colors(level);

            const Style menu = made.style("talcite.menu");
            const Style dimmed = made.style("talcite.menu.disabled");
            const Style gone = made.style("talcite.keybar.disabled");
            const Style tag = Style::merge(made.style("talcite.keybar.tag"), gone);
            const Style text = Style::merge(made.style("talcite.keybar.text"), gone);

            const std::string where = name + " at level " + std::to_string(static_cast<int>(level));

            if (dimmed.background != menu.background || dimmed.foreground == menu.foreground ||
                dimmed.foreground == dimmed.background)
                ::tal::testing::fell(__FILE__, __LINE__, where + ": the dimmed menu item");

            if (gone.foreground.transparent || tag.foreground == tag.background ||
                text.foreground == text.background)
                ::tal::testing::fell(__FILE__, __LINE__, where + ": the dimmed key-bar field");
        }

        ++seen;
    }

    OUGHT(seen > 20);

    talcite::ui::Skin plain = skins::read("mono").get();

    OUGHT(plain.style("talcite.menu.disabled").faint);
    OUGHT(plain.style("talcite.keybar.disabled").faint);
}

// A text field must not look like the text around it. In every shipped skin it stands out from the
// window it lies in, by its own background or, where the skin gives it the window's background,
// by an underline as in talcite's built-in skin.
TRIAL("Appearance: shipped skins set a text field off from its window") {
    fresh();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "skins", why}) {
        if (file.path().extension() != ".json") continue;

        const std::string name = talcite::fs::to_string(file.path().stem());

        shipped(name);

        talcite::ui::Skin made = skins::read(name).get();

        for (const Colors level : {Colors::ansi, Colors::palette, Colors::rgb}) {
            made.colors(level);

            const Style field = made.style("talcite.input");

            if (field.background == made.style("talcite.frame").background && !field.under)
                ::tal::testing::fell(__FILE__, __LINE__,
                                     name + " at level " + std::to_string(static_cast<int>(level)) +
                                         ": the field looks like the window");
        }

        ++seen;
    }

    OUGHT(seen > 20);
}
