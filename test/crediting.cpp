#include "twa/about.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/capabilities.hpp"
#include "talcite/event.hpp"
#include "talcite/bytes.hpp"
#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/following.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/launcher.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/picture.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/paths.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "image.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The About window with the metadata sources, and the chapter on them in the F1 help: what the TMDB
// terms require, namely the logo, the sentence saying TMDB does not endorse the program, and the
// site address.

namespace {

// The text in one rectangle of the view as running text: the rows one after another, every run of
// spaces as one space, and without the frame and scroll bar characters (U+2500 to U+259F), so a
// sentence the help wrapped reads whole whatever the width.
std::string flowed(const talcite::Snapshot& one, talcite::ui::Area where) {
    std::string made;

    for (int y = where.at.y; y < where.at.y + where.size.high; ++y) {
        for (int x = where.at.x; x < where.at.x + where.size.wide; ++x) {
            const char32_t letter = one.at({x, y}).letter;

            if (letter == 0 || (letter >= U'\u2500' && letter <= U'\u259F')) continue;

            if (letter == U' ' && (made.empty() || made.back() == ' ')) continue;

            made += talcite::spelled(letter);
        }

        if (!made.empty() && made.back() != ' ') made += ' ';
    }

    return made;
}

// A real image provider, so the logo can be decoded.
talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Collects every node of type `T` in the tree under `under`, the node itself included.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// Every node of type `T` in the tree under `under`.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::About> window;

    // A 100×30 screen with the About window open on it.
    explicit Stage(talcite::Seam<talcite::ImageProvider> given) : window(std::make_shared<twa::ui::About>(given)) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // The screen as it is drawn now.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
};

// A test logo: a 20×8 PNG, the top half in the TMDB color, the bottom half transparent.
talcite::Bytes logo() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// A file for the duration of a test: by default the logo in the user directory, which the program
// looks at before the program directory; the license goes next to the program or into the documents
// folder.
struct Placed {
    // Writes the given bytes into the file.
    explicit Placed(const talcite::Bytes& given, std::filesystem::path where = logo_file()) : where_(std::move(where)) {
        std::error_code why;

        std::filesystem::create_directories(where_.parent_path(), why);

        std::ofstream{where_, std::ios::binary}.write(reinterpret_cast<const char*>(given.data()),
                                                      static_cast<std::streamsize>(given.size()));
    }

    // Removes the file again.
    ~Placed() {
        std::error_code why;

        std::filesystem::remove(where_, why);
    }

    Placed(const Placed&) = delete;
    Placed& operator=(const Placed&) = delete;

    // Where the user's own logo file goes.
    static std::filesystem::path logo_file() { return twa::paths::user() / "images" / "tmdb.png"; }

    std::filesystem::path where_;
};

// The row between the edges of the window's frame (║), without the spaces at its ends.
std::string trimmed(const talcite::Snapshot& seen, int y) {
    const std::string made = read(seen, y);
    const std::string_view edge = "║";

    const std::size_t from = made.find(edge);
    const std::size_t upto = made.rfind(edge);

    if (from == std::string::npos || upto <= from) return made;

    const std::string inside = made.substr(from + edge.size(), upto - from - edge.size());

    const std::size_t first = inside.find_first_not_of(' ');
    const std::size_t last = inside.find_last_not_of(' ');

    return first == std::string::npos ? std::string{} : inside.substr(first, last - first + 1);
}

// Whether the caption "TMDB" stands alone on a row, which is the logo's stand-in: the table names
// TMDB in a row with its data and address, and the sentence names it in a row of its own words.
bool alone(const talcite::Snapshot& seen) {
    for (int y = 0; y < seen.size().high; ++y)
        if (trimmed(seen, y) == "TMDB") return true;

    return false;
}

// The first row that holds the texts in this order, or -1: a row of the table of sources, with the
// name, what the source gives, its license and its address side by side.
int credited(const talcite::Snapshot& seen, const std::vector<std::string>& texts) {
    for (int y = 0; y < seen.size().high; ++y) {
        const std::string made = read(seen, y);

        std::size_t at = 0;
        bool all_there = true;

        for (const std::string& one : texts) {
            if (one.empty()) continue;

            at = made.find(one, at);

            if (at == std::string::npos) {
                all_there = false;

                break;
            }

            at += one.size();
        }

        if (all_there) return y;
    }

    return -1;
}

// The first row of the screen with the text, or -1.
int line_of(const talcite::Snapshot& seen, std::string_view text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// The cell where the text starts on the screen, the first such; nothing when it is not there.
std::optional<talcite::ui::Spot> spotted(const talcite::Snapshot& seen, std::string_view text) {
    std::vector<char32_t> wanted;

    for (std::size_t at = 0; at < text.size();) wanted.push_back(talcite::utf8::decode(text, at));

    for (int y = 0; y < seen.size().high; ++y)
        for (int x = 0; x + static_cast<int>(wanted.size()) <= seen.size().wide; ++x) {
            bool same_letters = true;

            for (std::size_t at = 0; at < wanted.size() && same_letters; ++at)
                same_letters = seen.at({x + static_cast<int>(at), y}).letter == wanted[at];

            if (same_letters) return talcite::ui::Spot{x, y};
        }

    return std::nullopt;
}

// A click as it comes from the terminal: a press and a release in one cell.
void clicked(talcite::ui::Root& top, talcite::ui::Spot at) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{at, press, talcite::ui::Mouse::left};

        (void)top.dispatch(what);
    }
}

// The button of the window with the given text.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return one;

    return nullptr;
}

// A source in the table: its identifier, its license and its address, the same in every language.
struct Source {
    std::string id;
    std::string license;
    std::string address;
};

// The sources of films and series as the window lists them.
const std::vector<Source> filmed{{"tmdb", "", "themoviedb.org"},   {"tvmaze", "CC BY-SA", "tvmaze.com"},
                                 {"anilist", "", "anilist.co"},     {"imdb", "", "imdb.com"},
                                 {"wikidata", "CC0", "wikidata.org"}, {"wikipedia", "CC BY-SA", "wikipedia.org"}};

// The sources of music as the window lists them, without the second row of MusicBrainz.
const std::vector<Source> played{{"musicbrainz", "CC0", "musicbrainz.org"}, {"coverart", "", "coverartarchive.org"},
                                 {"listenbrainz", "CC BY-NC-SA", "listenbrainz.org"},   {"wikidata", "CC0", "wikidata.org"},
                                 {"wikipedia", "CC BY-SA", "wikipedia.org"}};

// A short stand-in for the license text.
talcite::Bytes license() { return talcite::bytes("GNU GENERAL PUBLIC LICENSE\nVersion 3, 29 June 2007\n"); }

// Waits until the pool has read the file and the window has put up the image.
bool pictured(talcite::Loop& loop, Stage& stage) {
    return awaited(loop, [&stage] {
        (void)stage.seen();

        return !all<talcite::ui::Image>(*stage.window).empty();
    });
}

// Opens About from the menu bar: F9, Options, About.
twa::ui::About* about(twa::ui::Panels& one) {
    (void)one.render({{0, 0}, {100, 30}});

    (void)pressed(one, talcite::ui::Code::f9);
    (void)pressed(one, U'O');
    (void)pressed(one, U'A');

    return dynamic_cast<twa::ui::About*>(one.modals()->current());
}

}

// The window has three tabs and opens on the program: its name, version, sentence, copyright and
// license. The sources of films and series stand on the second tab, those of music on the third,
// each as a row of the table with what it gives, its free license and its address; the arrows
// change the tab, past the last back to the first and the other way round.
TRIAL("About: the program first, the sources of films and of music on their own tabs") {
    talcite::Loop loop;

    Stage stage{{}};

    const talcite::Snapshot program = stage.seen();

    OUGHT(anywhere(program, "About"));
    OUGHT(anywhere(program, "Program"));
    OUGHT(anywhere(program, "Films and series"));
    OUGHT(anywhere(program, "Music"));
    OUGHT(anywhere(program, "Twilight Archivist"));
    OUGHT(anywhere(program, std::string{"Version "} + TWA_VERSION));
    OUGHT(anywhere(program, "A file manager for film and music libraries"));
    OUGHT(anywhere(program, "Copyright © 2026 hv6erT"));
    OUGHT(anywhere(program, "Free software under the GNU GPL 3.0 or later, with no warranty"));
    OUGHT(anywhere(program, "← → change tabs"));
    OUGHT(!anywhere(program, "TVmaze"));
    OUGHT(!anywhere(program, "MusicBrainz"));

    OUGHT(pressed(stage, talcite::ui::Code::right));

    const talcite::Snapshot films = stage.seen();

    OUGHT(credited(films, {"Source", "Data", "License", "Address"}) >= 0);
    OUGHT(credited(films, {"TMDB", "plots and posters", "themoviedb.org"}) >= 0);
    OUGHT(credited(films, {"TVmaze", "series and episodes", "CC BY-SA", "tvmaze.com"}) >= 0);
    OUGHT(credited(films, {"AniList", "anime", "anilist.co"}) >= 0);
    OUGHT(credited(films, {"IMDb", "titles and episodes", "imdb.com"}) >= 0);
    OUGHT(credited(films, {"Wikidata", "titles, years, genres", "CC0", "wikidata.org"}) >= 0);
    OUGHT(credited(films, {"Wikipedia", "outlines", "CC BY-SA", "wikipedia.org"}) >= 0);
    OUGHT(anywhere(films, "This product uses the TMDB API but is not endorsed or certified by TMDB."));
    OUGHT(anywhere(films, "Information courtesy of IMDb (https://www.imdb.com). Used with permission."));
    OUGHT(!anywhere(films, "Twilight Archivist"));
    OUGHT(!anywhere(films, "MusicBrainz"));

    OUGHT(pressed(stage, talcite::ui::Code::right));

    const talcite::Snapshot music = stage.seen();

    OUGHT(credited(music, {"MusicBrainz", "albums and artists", "CC0", "musicbrainz.org"}) >= 0);
    OUGHT(credited(music, {"genres", "CC BY-NC-SA"}) == credited(music, {"MusicBrainz"}) + 1);
    OUGHT(credited(music, {"Cover Art Archive", "album covers", "coverartarchive.org"}) >= 0);
    OUGHT(credited(music, {"ListenBrainz", "MusicBrainz genres", "CC BY-NC-SA", "listenbrainz.org"}) >= 0);
    OUGHT(credited(music, {"Wikidata", "album data", "CC0", "wikidata.org"}) >= 0);
    OUGHT(credited(music, {"Wikipedia", "album outlines", "CC BY-SA", "wikipedia.org"}) >= 0);
    OUGHT(anywhere(music, "The archive states no license for the covers"));
    OUGHT(!anywhere(music, "TVmaze"));

    // The columns stand in the same place on both tabs: each address starts in one column.
    OUGHT(spotted(films, "tvmaze.com").has_value() && spotted(music, "musicbrainz.org").has_value());
    SAME(spotted(films, "tvmaze.com")->x, spotted(music, "musicbrainz.org")->x);
    SAME(spotted(films, "CC BY-SA")->x, spotted(music, "CC0")->x);

    OUGHT(pressed(stage, talcite::ui::Code::right));
    OUGHT(anywhere(stage.seen(), "Twilight Archivist"));

    OUGHT(pressed(stage, talcite::ui::Code::left));
    OUGHT(anywhere(stage.seen(), "MusicBrainz"));
}

// The logo is read from its file only when the window opens; until then the caption "TMDB" stands
// in. The image takes three rows on the tab of films, below the table, with an empty row between
// them, and above the TMDB sentence.
TRIAL("About: the logo from the file stands between the table of films and the TMDB sentence") {
    talcite::Loop loop;

    const Placed file{logo()};

    Stage stage{images()};

    OUGHT(pressed(stage, talcite::ui::Code::right));
    OUGHT(pictured(loop, stage));

    const talcite::Snapshot seen = stage.seen();

    OUGHT(!alone(seen));

    const std::vector<talcite::ui::Image*> pictures = all<talcite::ui::Image>(*stage.window);

    SAME(pictures.size(), std::size_t{1});

    const talcite::ui::Image& shown = *pictures.front();

    OUGHT(shown.format() == talcite::Format::png);
    SAME(shown.size().wide, 20);
    SAME(shown.size().high, 8);

    // The box gives the logo three rows, and the image takes fifteen columns in them: that is the
    // 20×8 proportion with 1:2 cells.
    SAME(shown.area().size.high, 3);
    SAME(shown.wants(shown.area().size).wide, 15);

    const int table = credited(seen, {"Wikipedia", "outlines"});
    const int notice = line_of(seen, "This product uses");

    OUGHT(table >= 0 && notice > table);

    const std::optional<talcite::ui::Area> placed = shown.screen_area();

    OUGHT(placed.has_value());
    OUGHT(placed->at.y == table + 2 && placed->at.y + placed->size.high == notice);
    OUGHT(trimmed(seen, table + 1).empty());
}

// The attribution is always there, the logo whenever possible: without a file, with a file that is
// not an image, with a truncated file (a good header, a bad image) and without an image decoder,
// the caption "TMDB" stands in.
TRIAL("About: without a file, with a broken file and without a decoder the caption TMDB stands") {
    talcite::Loop loop;

    const auto placeholder = [&loop](talcite::Seam<talcite::ImageProvider> given) {
        Stage stage{std::move(given)};

        (void)pressed(stage, talcite::ui::Code::right);

        settled(loop, 40);

        const talcite::Snapshot seen = stage.seen();

        return all<talcite::ui::Image>(*stage.window).empty() && alone(seen) &&
               anywhere(seen, "This product uses the TMDB API but is not endorsed or certified by TMDB.");
    };

    OUGHT(placeholder(images()));

    {
        const Placed file{talcite::bytes("to nie jest obraz")};

        OUGHT(placeholder(images()));
    }

    {
        talcite::Bytes cut = logo();

        cut.resize(45);

        const Placed file{cut};

        OUGHT(placeholder(images()));
    }

    const Placed file{logo()};

    OUGHT(placeholder({}));
}

// OK, Enter on it, its letter and Esc close the window; the arrows only change the tab, and only
// without Shift, Ctrl or Alt.
TRIAL("About: OK and Esc close") {
    talcite::Loop loop;

    {
        Stage stage{{}};

        OUGHT(pressed(stage, talcite::ui::Code::escape));
        OUGHT(stage.modals->current() == nullptr);
    }

    Stage stage{{}};

    OUGHT(pressed(stage, talcite::ui::Code::right));
    OUGHT(pressed(stage, talcite::ui::Code::left));
    OUGHT(stage.modals->current() != nullptr);

    // With Shift, Ctrl or Alt an arrow is not the window's: the tab stays.
    for (const talcite::ui::Mods mods : {talcite::ui::Mods{.shift = true}, talcite::ui::Mods{.ctrl = true}, talcite::ui::Mods{.alt = true}}) {
        (void)pressed(stage, talcite::ui::Code::right, mods);

        OUGHT(anywhere(stage.seen(), "Twilight Archivist"));
    }

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(stage.modals->current() == nullptr);

    Stage letter{{}};

    OUGHT(pressed(letter, U'O'));
    OUGHT(letter.modals->current() == nullptr);
}

// The arrows change the tab whatever has the focus, here the License button; a click on a tab's
// name shows its page.
TRIAL("About: the arrows change the tab from the buttons too, and a click on a name shows its page") {
    talcite::Loop loop;

    const Placed text{license(), twa::paths::shipped() / "LICENSE"};

    Stage stage{{}};

    talcite::ui::Button* reading = button(*stage.window, "License");

    OUGHT(reading != nullptr);
    OUGHT(awaited(loop, [reading] { return reading->enabled(); }));

    reading->focus();

    OUGHT(reading->focused());
    OUGHT(pressed(stage, talcite::ui::Code::right));
    OUGHT(anywhere(stage.seen(), "TVmaze"));
    OUGHT(reading->focused());

    const std::optional<talcite::ui::Spot> music = spotted(stage.seen(), "Music");

    OUGHT(music.has_value());

    clicked(stage, *music);

    OUGHT(anywhere(stage.seen(), "MusicBrainz"));

    clicked(stage, *spotted(stage.seen(), "Program"));

    OUGHT(anywhere(stage.seen(), "Twilight Archivist"));
}

// GPL 3 wants the interface to say how to view the license. The License button shows LICENSE in the
// viewer, the way the output of a command goes there (`OutputEvent`), and the window stays. The
// file lies next to the program in a build and in share/doc/twa after installation; a file in the
// user's folder does not count, since the license is what was shipped. Without the file the button
// stays off and the line above it gives the address of the license instead.
TRIAL("About: the License button shows LICENSE, and without it the line gives the address") {
    talcite::Loop loop;

    {
        const Placed own{license(), twa::paths::user() / "LICENSE"};

        Stage stage{{}};

        settled(loop, 40);

        OUGHT(!button(*stage.window, "License")->enabled());
        OUGHT(anywhere(stage.seen(), "The full text of the license: https://www.gnu.org/licenses/gpl-3.0.html"));
    }

    for (const std::filesystem::path& where : {twa::paths::shipped(), twa::paths::documents()}) {
        const Placed text{license(), where / "LICENSE"};

        Stage stage{{}};

        std::string title;
        talcite::Bytes shown;

        const talcite::ui::Hook hook = stage.window->on<twa::ui::OutputEvent>([&](twa::ui::OutputEvent& what) {
            title = what.title();
            shown = what.what();

            return true;
        });

        talcite::ui::Button* reading = button(*stage.window, "License");

        OUGHT(awaited(loop, [reading] { return reading->enabled(); }));
        OUGHT(anywhere(stage.seen(), "The License button shows the full text of the license."));

        OUGHT(pressed(stage, U'L'));

        SAME(title, std::string{"LICENSE"});
        OUGHT(shown == license());
        OUGHT(stage.modals->current() == stage.window.get());
    }
}

// The license leaves the window and the panels' overlays and reaches the panels, where the program
// listens for output to show in the viewer.
TRIAL("About: the license reaches the panels, which hand it to the viewer") {
    twa::Settings settings;

    talcite::Loop loop;

    const Placed text{license(), twa::paths::shipped() / "LICENSE"};

    twa::ui::Panels one{settings};

    twa::ui::About* shown = about(one);

    OUGHT(shown != nullptr);

    talcite::ui::Button* reading = button(*shown, "License");

    OUGHT(awaited(loop, [reading] { return reading->enabled(); }));

    bool heard = false;

    const talcite::ui::Hook hook = one.on<twa::ui::OutputEvent>([&heard](twa::ui::OutputEvent& what) {
        heard = what.what() == license();

        return true;
    });

    OUGHT(pressed(one, U'L'));
    OUGHT(heard);
}

// The window from the menu bar, under Options, with the screen's image seam: the logo stands in
// every color depth and without Unicode too, because talcite decides how to draw it.
TRIAL("About: from the Options menu, the logo in every color depth and without Unicode") {
    twa::Settings settings;

    talcite::Loop loop;

    const Placed file{logo()};

    for (const talcite::Colors colors :
         {talcite::Colors::rgb, talcite::Colors::palette, talcite::Colors::ansi, talcite::Colors::mono})
        for (const bool unicode : {true, false}) {
            twa::ui::Panels one{settings, {}, {}, images()};

            one.colors(colors);
            one.unicode(unicode);

            twa::ui::About* shown = about(one);

            OUGHT(shown != nullptr);
            OUGHT(pressed(one, talcite::ui::Code::right));
            OUGHT(awaited(loop, [shown] { return all<talcite::ui::Image>(*shown).size() == 1; }));
        }
}

// Nothing may fall off the edge on an ordinary 80×24 terminal, in any language, with the logo in:
// on each tab every source stands on one row with what it gives, its license and its address, the
// required sentences stand whole, and the buttons are there. Before the tabs the last sources of a
// single page went under the frame as soon as the logo came in.
TRIAL("About: every tab fits in 80×24 in every language, a row for each source") {
    twa::Settings settings;

    talcite::Loop loop;

    const Placed file{logo()};

    const std::filesystem::path root = std::filesystem::path{__FILE__}.parent_path().parent_path();

    std::error_code why;

    int tongues = 0;

    for (const auto& entry : std::filesystem::directory_iterator{root / "lang", why}) {
        if (entry.path().extension() != ".json") continue;

        ++tongues;

        const std::string code = talcite::fs::to_string(entry.path().stem());

        // English already lies in place as the base; planted and cleaned up, it would take the base
        // away with it.
        std::optional<Bundled> language;

        if (code != "en-US") language.emplace(code);

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const twa::Lang& said = twa::Lang::instance();

        twa::ui::Panels one{settings, {}, {}, images()};

        (void)one.render({{0, 0}, {80, 24}});

        // F9, then the letters of the Options menu and of About in this language.
        const auto letter = [&said](const char* section, const char* entry) {
            std::size_t at = 0;

            return talcite::utf8::decode(said.get(section, entry, "key"), at);
        };

        OUGHT(pressed(one, talcite::ui::Code::f9));
        OUGHT(pressed(one, letter("menu", "options")));
        OUGHT(pressed(one, letter("options", "about")));
        OUGHT(dynamic_cast<twa::ui::About*>(one.modals()->current()) != nullptr);

        const auto failed = [&code](const std::string& what) { ::tal::testing::fell(__FILE__, __LINE__, code + ": " + what); };

        const talcite::Snapshot program = one.render({{0, 0}, {80, 24}});

        for (const std::string& text : {said.get("about", "name"), said.get("about", "copyright"), said.get("about", "license"),
                                        said.get("about", "keys"), said.get("dialog", "ok", "text"),
                                        said.get("about", "button", "text")})
            if (!anywhere(program, text)) failed("not whole on the first tab: " + text);

        OUGHT(pressed(one, talcite::ui::Code::right));
        OUGHT(awaited(loop, [&one] { return all<talcite::ui::Image>(*one.modals()->current()).size() == 1; }));

        const talcite::Snapshot films = one.render({{0, 0}, {80, 24}});

        for (const auto& [id, license, address] : filmed)
            if (credited(films, {said.get("sources", id), said.get("about", "films", id), license, address}) < 0)
                failed("the row of " + std::string{id} + " is not whole");

        for (const std::string& text : {said.get("about", "notice"), said.get("about", "imdb"), said.get("about", "keys"),
                                        said.get("about", "button", "text")})
            if (!anywhere(films, text)) failed("not whole on the tab of films: " + text);

        OUGHT(pressed(one, talcite::ui::Code::right));

        const talcite::Snapshot music = one.render({{0, 0}, {80, 24}});

        for (const auto& [id, license, address] : played)
            if (credited(music, {said.get("sources", id), said.get("about", "music", id), license, address}) < 0)
                failed("the row of " + std::string{id} + " is not whole");

        if (credited(music, {said.get("about", "music", "genres"), "CC BY-NC-SA"}) < 0) failed("the row of genres is not whole");

        for (const std::string& text : {said.get("about", "keys"), said.get("about", "button", "text")})
            if (!anywhere(music, text)) failed("not whole on the tab of music: " + text);
    }

    OUGHT(tongues >= 14);

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// In a window too narrow for the columns no text of a source is cut: the name stands on its own
// line, under it what the source gives, then its license and its address; the required sentences
// wrap rather than fall off the edge. Too narrow for the names of the tabs side by side, the strip
// shows the shown one between arrows, and a click on an arrow turns that way.
TRIAL("About: a narrow window keeps every text whole, in lines instead of columns") {
    talcite::Loop loop;

    Stage stage{{}};

    const auto at = [&stage](int wide) { return stage.render({{0, 0}, {wide, 60}}); };

    OUGHT(pressed(stage, talcite::ui::Code::right));

    for (const int wide : {50, 30}) {
        const talcite::Snapshot films = at(wide);

        for (const auto& [id, license, address] : filmed) {
            const int name = line_of(films, twa::Lang::instance().get("sources", id));

            OUGHT(name >= 0);
            OUGHT(credited(films, {twa::Lang::instance().get("about", "films", id)}) > name);

            if (!license.empty()) OUGHT(anywhere(films, license));

            OUGHT(anywhere(films, address));
        }

        OUGHT(anywhere(films, "This product uses"));
        OUGHT(anywhere(films, "certified by TMDB."));
        OUGHT(anywhere(films, "Used with permission."));
    }

    // A little narrower than the columns want, they hold: only the data column gives way, and its
    // text wraps under itself.
    const talcite::Snapshot tight = at(72);
    const int wikidata = credited(tight, {"Wikidata", "titles,", "CC0", "wikidata.org"});

    for (const auto& [id, license, address] : filmed)
        OUGHT(credited(tight, {twa::Lang::instance().get("sources", id), license, address}) >= 0);

    OUGHT(wikidata >= 0);
    OUGHT(trimmed(tight, wikidata + 1).ends_with("genres"));

    // At thirty cells the names of the tabs do not fit side by side: the shown one stands between
    // the arrows, and the arrows turn. The hint of the keys wraps rather than lose its end. The
    // arrows are the skin's glyphs twa.tab.left and twa.tab.right, so from here the screen wears
    // the skin underneath every skin of the program.
    stage.skin(twa::skins::read("mono").get());
    stage.unicode(true);

    const talcite::Snapshot narrow = at(30);

    OUGHT(anywhere(narrow, "change tabs") && anywhere(narrow, "closes"));

    OUGHT(anywhere(narrow, "Films and series"));
    OUGHT(!anywhere(narrow, "Program"));

    const std::optional<talcite::ui::Spot> right = spotted(narrow, "▶");

    OUGHT(right.has_value());

    clicked(stage, *right);

    OUGHT(anywhere(at(30), "Music"));

    clicked(stage, *spotted(at(30), "◀"));
    clicked(stage, *spotted(at(30), "◀"));

    OUGHT(anywhere(at(30), "Program"));

    // At fifty they do, a cell or more apart.
    const talcite::Snapshot wider = at(50);

    OUGHT(anywhere(wider, "Program") && anywhere(wider, "Films and series") && anywhere(wider, "Music"));
}

// The F1 help ends with the chapter "Metadata sources": where the titles come from, how to get a
// key, where to enter it, and the sentence TMDB requires. The chapter comes after the list of keys.
TRIAL("Help: the chapter on metadata sources says how to get a key") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    // A screen wide enough for the widest window, whose chapter holds the lines of the credits
    // whole.
    (void)one.render({{0, 0}, {132, 50}});

    OUGHT(pressed(one, talcite::ui::Code::f1));

    auto* help = dynamic_cast<twa::ui::Help*>(one.modals()->current());

    OUGHT(help != nullptr);

    if (help == nullptr) return;

    help->show("sources");

    // The help wraps paragraphs at the width it has, so a sentence may break anywhere; read as
    // running text, a screen tall enough for the whole chapter holds every sentence whole. The
    // viewer knows its rectangle within the window; on the screen it begins where the chapter's
    // heading stands, and the window keeps that place on a lower screen too.
    const talcite::Snapshot tall = one.render({{0, 0}, {132, 300}});
    const std::optional<talcite::ui::Spot> heading = spotted(tall, "Metadata sources");

    OUGHT(heading.has_value());

    if (!heading) return;

    const talcite::ui::Spot shift{heading->x - help->viewer()->area().at.x, heading->y - help->viewer()->area().at.y};
    const auto guide = [&help, shift] {
        talcite::ui::Area made = help->viewer()->area();

        made.at = {made.at.x + shift.x, made.at.y + shift.y};

        return made;
    };

    const std::string whole = flowed(tall, guide());

    const auto at = [&whole](const std::string& text) { return whole.find(text) != std::string::npos; };

    OUGHT(at("Metadata sources"));
    OUGHT(at("themoviedb.org/settings/api"));
    OUGHT(at("Options → Keys"));
    OUGHT(at("An album card asks MusicBrainz"));
    OUGHT(at("Tidying a music library asks the same sources as an album card."));
    OUGHT(at("folder.jpg, the description into album.nfo."));
    OUGHT(at("https://musicbrainz.org"));
    OUGHT(at("Covers from the Cover Art Archive. https://coverartarchive.org"));
    OUGHT(at("MusicBrainz genres through ListenBrainz (CC BY-NC-SA). https://listenbrainz.org"));
    OUGHT(at("Outlines from Wikipedia (CC BY-SA). https://www.wikipedia.org"));

    // On an ordinary screen, page by page to the end of the chapter, where a page down changes
    // nothing any more: the last page shows the sentence TMDB requires whole.
    std::string last;

    for (int page = 0; page < 100; ++page) {
        const talcite::Snapshot seen = one.render({{0, 0}, {132, 50}});
        std::string text = flowed(seen, guide());

        if (text == last) break;

        last = std::move(text);

        OUGHT(pressed(one, talcite::ui::Code::pagedown));
    }

    OUGHT(last.find("This product uses the TMDB API but is not endorsed or certified by TMDB. https://www.themoviedb.org") != std::string::npos);

    const std::vector<std::string> all = twa::ui::chapters();

    OUGHT(std::find(all.begin(), all.end(), "menu") < std::find(all.begin(), all.end(), "sources"));
}

// --- Links ---------------------------------------------------------------------------------------

namespace {

// A launcher that opens nothing: it keeps the addresses it was asked about and answers `answer`.
class Opening : public talcite::Launcher {
public:
    std::vector<std::string> asked;
    talcite::Launched answer = talcite::Launched::opened;

    // The launcher's name.
    [[nodiscard]] std::string_view name() const override { return "fake launcher"; }

    // Keeps the address and answers at once.
    [[nodiscard]] talcite::Promise<talcite::Launched> open(std::string address) override {
        asked.push_back(std::move(address));

        return talcite::ready(answer);
    }
};

// The address of the hyperlink the cell carries in the view, or nothing.
std::string linked_at(const talcite::Snapshot& seen, talcite::ui::Spot where) {
    const std::uint32_t mark = seen.at(where).link;

    for (const talcite::Hyperlink& one : seen.links())
        if (one.mark == mark && mark != 0) return one.address;

    return {};
}

// The cell where the text first stands on screen, or {-1, -1}.
talcite::ui::Spot spot_of(const talcite::Snapshot& seen, const std::string& text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (const std::size_t at = read(seen, y).find(text); at != std::string::npos)
            return {talcite::measured(read(seen, y).substr(0, at)).wide, y};

    return {-1, -1};
}

}

// The address of each source stands without its scheme and leads to the source's page, and the
// addresses in the sentences under the table are links too.
TRIAL("About: the address of each source is a link to its page, so is the address in a sentence") {
    talcite::Loop loop;

    Stage stage{{}};

    OUGHT(pressed(stage, talcite::ui::Code::right));

    const talcite::Snapshot films = stage.seen();

    SAME(linked_at(films, spot_of(films, "themoviedb.org")), std::string{"https://themoviedb.org"});
    SAME(linked_at(films, spot_of(films, "tvmaze.com")), std::string{"https://tvmaze.com"});

    const talcite::ui::Spot imdb = spot_of(films, "https://www.imdb.com");

    SAME(linked_at(films, imdb), std::string{"https://www.imdb.com"});
    SAME(linked_at(films, {imdb.x - 1, imdb.y}), std::string{});
}

// In the help the addresses are links: in the chapter on the sources, Tab steps to the first one
// and Enter follows it, while the focus stays in Find. An address that went to the clipboard says
// so in the hint line of the panels.
TRIAL("Help: Tab steps to the links of the help, Enter follows one, and a copy is said") {
    talcite::Loop loop;
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, talcite::ui::Code::f1));

    auto* help = dynamic_cast<twa::ui::Help*>(one.modals()->current());

    OUGHT(help != nullptr);

    if (help == nullptr) return;

    const auto opening = std::make_shared<Opening>();

    opening->answer = talcite::Launched::copied;

    help->viewer()->launcher(talcite::Seam<talcite::Launcher>{opening});

    // The answer of the launcher reaches the panels a moment after it is given.
    bool answered = false;

    const talcite::ui::Hook heard = one.on<talcite::ui::FollowedEvent>([&answered](talcite::ui::FollowedEvent&) {
        answered = true;

        return false;
    });

    help->show("sources");

    OUGHT(!help->viewer()->marks().empty());

    const std::string first = help->viewer()->marks()[0].address;

    OUGHT(first.starts_with("https://"));

    OUGHT(pressed(one, talcite::ui::Code::tab));

    SAME(help->viewer()->which(), std::optional<std::size_t>{0});

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&answered] { return answered; }));

    SAME(opening->asked.front(), first);


    // Shift+Tab from the first link goes round to the last.
    OUGHT(pressed(one, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

    SAME(help->viewer()->which(), std::optional<std::size_t>{help->viewer()->marks().many() - 1});

    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(awaited(loop, [&one, &first] { return anywhere(one.render({{0, 0}, {80, 24}}), "Address copied to the clipboard: " + first); }));
}
