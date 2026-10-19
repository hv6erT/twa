#include "twa/help.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::View;

// Every row of a frame as text.
std::vector<std::string> whole(const View& one) {
    std::vector<std::string> made;

    for (int y = 0; y < one.size().high; ++y) made.push_back(read(one, y));

    return made;
}

// The list is longer than the window, so a trial looking at a single frame sees two of the three
// sections. This collects the whole of it, scrolling the way a user would.
std::vector<std::string> gathered(twa::ui::Panels& one) {
    std::vector<std::string> made;

    for (int page = 0; page < 4; ++page) {
        for (const std::string& row : whole(one.render({{0, 0}, {80, 24}}))) made.push_back(row);

        talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

        (void)one.dispatch(down);
    }

    return made;
}

// Whether any of the rows contains `said`.
bool anywhere(const std::vector<std::string>& these, const std::string& said) {
    for (const std::string& one : these)
        if (one.find(said) != std::string::npos) return true;

    return false;
}

// The help window open over the panels, or null when there is none.
twa::ui::Help* opened(twa::ui::Panels& one) {
    return dynamic_cast<twa::ui::Help*>(one.modals()->current());
}

}

// A window, not a mode. The panels stay underneath and can be seen around it; that is the whole
// difference from the preview, which replaces them. The user glances at the help and goes back,
// rather than switching to another way of working.
TRIAL("Help: F1 opens a window and the panels stay underneath") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    ought(opened(one) == nullptr);

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));
    ought(opened(one) != nullptr);
    ought(opened(one)->viewer()->focused());

    const std::vector<std::string> said = whole(one.render({{0, 0}, {80, 24}}));

    // The menu bar at the top and the panels' key bar at the bottom stay where they were. The second
    // one decides it: RenMov belongs to the panels, and the preview would swap it for its own set.
    ought(anywhere(said, "Options"));
    ought(anywhere(said, "RenMov"));
}

// Esc closes it, like every window in the program. The modal layer does not do that by itself:
// `Modal::handle` swallows the key, and closing is up to the caller.
TRIAL("Help: Esc closes the window and gives the focus back to the panel") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));
    ought(opened(one) != nullptr);

    talcite::ui::KeyEvent shut{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(shut));
    ought(opened(one) == nullptr);
    ought(one.left()->table()->focused());
}

// The list says what the program really does. The trial asks for keys from three different parts of
// the program (the bar, the panel, the menus), because a list built from a single source would grow
// stale along with it.
TRIAL("Help: the list names the keys of the bar, the panel and the menus") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const std::vector<std::string> said = gathered(one);

    const twa::Lang& told = twa::Lang::instance();

    ought(anywhere(said, told.get("help", "board")));
    ought(anywhere(said, told.get("help", "panel")));
    ought(anywhere(said, told.get("help", "menus")));

    ought(anywhere(said, "F5"));
    ought(anywhere(said, told.get("help", "copy")));

    // F2 is in the list, since it has a job to do.
    ought(anywhere(said, "F2"));
    ought(anywhere(said, told.get("help", "menu")));

    ought(anywhere(said, "Ctrl+R"));
    ought(anywhere(said, told.get("help", "rescan")));

    ought(anywhere(said, "Alt+."));
    ought(anywhere(said, told.get("help", "hidden")));

    // This computer under the side keys, and Go to... under its shortcut from `Lang`.
    ought(anywhere(said, "Alt+F1  Alt+F2"));
    ought(anywhere(said, told.get("help", "computer")));
    ought(anywhere(said, "Ctrl+G"));
    ought(anywhere(said, told.get("help", "destination")));
}

// The indentation of the descriptions. The key column is computed from the widest key text with
// `measured`, not `size()`: "← →" is seven bytes in three cells, and "↓" three bytes in one. The
// trial therefore checks rows with non-ASCII keys too, since ASCII rows alone cannot tell the two
// apart.
TRIAL("Help: descriptions stand in one column, also next to non-ASCII keys") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const std::vector<std::string> said = gathered(one);

    const twa::Lang& told = twa::Lang::instance();

    const auto column = [&said](const std::string& what) {
        for (const std::string& row : said) {
            const std::size_t at = row.find(what);

            if (at != std::string::npos) return talcite::measured(row.substr(0, at)).wide;
        }

        return -1;
    };

    const int first = column(told.get("help", "view"));

    ought(first > 0);
    same(column(told.get("help", "rescan")), first);
    same(column(told.get("help", "trail")), first);
    same(column(told.get("help", "sides")), first);
    same(column(told.get("help", "drop")), first);
}

// Without the `Box` the window would swell to the whole screen, because the modal layer sizes its
// box from what the child wants, and `Page::wants` asks for all the room. The trial checks the size
// of the frame and that a margin remains on every edge, which is exactly what the `Box` in this tree
// is for.
TRIAL("Help: the window keeps a margin from the edges and does not fill the screen") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    // The area is computed while painting, so it is read after a frame rather than right after the
    // key.
    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Area where = opened(one)->children().front()->area();

    ought(where.at.x > 0 && where.at.y > 0);
    ought(where.at.x + where.size.wide < 80);

    // The room is not the screen: the modal layer subtracts the shadow before asking what the child
    // wants, so the margin counts from 78 columns, not 80.
    same(where.size.wide, 70);
}

namespace {

// Adds the words of a screen row to `into`. Words are split at white space, and frames and bars
// (characters from U+2500) split them too, since text may run right up to a bar and the panel under
// the window up to its frame. A character of a script without spaces is a word on its own, because
// the help may break between such characters.
void worded(const std::string& row, std::set<std::string>& into) {
    std::string plain;

    for (std::size_t at = 0; at < row.size();) {
        const char32_t one = talcite::utf8::decode(row, at);

        if (twa::ui::ideographic(one)) {
            plain += ' ';
            talcite::utf8::encode(one, plain);
            plain += ' ';

            continue;
        }

        talcite::utf8::encode(one >= 0x2500 && one < 0x2E80 ? U' ' : one, plain);
    }

    std::istringstream words{plain};

    for (std::string one; words >> one;) into.insert(one);
}
}

// The help wraps descriptions at words. The viewer cuts at columns, so without that a description
// longer than the window would break in the middle of a word. Every word of every help text, in each
// bundled language and at several screen widths, must appear whole on the screen.
TRIAL("Help: descriptions wrap at words in every language and at every width") {
    talcite::Loop loop;

    const std::filesystem::path lang = std::filesystem::path{__FILE__}.parent_path().parent_path() / "lang";

    std::error_code why;

    std::size_t files = 0;

    for (const auto& file : std::filesystem::directory_iterator{lang, why}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const std::string code = talcite::fs::to_string(file.path().stem());

        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value whole = twa::codecs::json().decoded(talcite::bytes(text));

        std::set<std::string> wanted;

        const std::function<void(const talcite::json::Value&)> walked = [&](const talcite::json::Value& one) {
            if (const std::string* said = one.string(); said != nullptr) worded(*said, wanted);

            if (const talcite::json::Object* members = one.object(); members != nullptr)
                for (const talcite::json::Member& member : *members) walked(member.value);
        };

        if (whole.object() != nullptr)
            for (const talcite::json::Member& member : *whole.object())
                if (member.name == "help") walked(member.value);

        // A placeholder is filled with a key from the settings, so a word with one in it is not
        // looked for as it is written.
        std::erase_if(wanted, [](const std::string& one) { return one.find("{}") != std::string::npos; });

        ought(!wanted.empty());

        for (const talcite::ui::Size screen : {talcite::ui::Size{80, 24}, talcite::ui::Size{64, 40}, talcite::ui::Size{132, 50}}) {
            twa::Settings settings;

            twa::ui::Panels one{settings};

            (void)one.render({{0, 0}, screen});

            talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

            ought(one.dispatch(open));

            std::set<std::string> seen;
            std::string last;

            for (int page = 0; page < 40; ++page) {
                const View shown = one.render({{0, 0}, screen});

                std::string all;

                for (int y = 0; y < screen.high; ++y) {
                    const std::string line = read(shown, y);

                    worded(line, seen);
                    all += line;
                }

                if (all == last) break;

                last = all;

                talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

                (void)one.dispatch(down);
            }

            for (const std::string& word : wanted)
                if (seen.count(word) == 0)
                    ::proving::fell(__FILE__, __LINE__,
                                    code + " " + std::to_string(screen.wide) + ": a word is not shown whole: " + word);
        }
    }

    ought(files >= 14);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// A description that does not fit continues on the next line under the start of the description,
// not under the key: a hanging indent. In English at 64 columns the description of F6 is too long for
// one line.
TRIAL("Help: the rest of a description stands under its start") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {64, 40}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const View shown = one.render({{0, 0}, {64, 40}});

    const std::string& move = twa::Lang::instance().get("help", "move");
    const std::string first = move.substr(0, move.find(' '));

    int found = -1;

    for (int y = 0; y < 39 && found < 0; ++y)
        if (read(shown, y).find("F6 ") != std::string::npos) found = y;

    ought(found >= 0);

    if (found < 0) return;

    const auto column = [&shown](int y, const std::string& word) {
        for (int x = 0; x + 1 < 64; ++x) {
            std::string here;

            for (int at = x; at < 64 && static_cast<int>(here.size()) < static_cast<int>(word.size()); ++at)
                talcite::utf8::encode(shown.at({at, y}).letter, here);

            if (here == word) return x;
        }

        return -1;
    };

    const int start = column(found, first);

    ought(start > 0);

    // The line below F6 has no key, and its first character is in the column where the description
    // starts. Counting starts at the window's left frame, since the panel shows to the left of it.
    int edge = 0;

    while (edge < 63 && shown.at({edge, found + 1}).letter != U'║') ++edge;

    int next = -1;

    for (int x = edge + 1; x < 63 && next < 0; ++x) {
        const char32_t letter = shown.at({x, found + 1}).letter;

        if (letter != U' ' && letter != 0 && letter < 0x2500) next = x;
    }

    ought(read(shown, found + 1).find("F7") == std::string::npos);
    same(next, start);
}

// Scripts without spaces: in Chinese and Japanese the help breaks between characters, and a closing
// character (comma, full stop, closing bracket) never starts a line. Every line in the window fits in
// the frame, so the viewer cuts nothing at columns.
TRIAL("Help: Chinese and Japanese break between characters, with no closing character first") {
    talcite::Loop loop;

    ought(twa::ui::ideographic(U'文'));
    ought(twa::ui::ideographic(U'カ'));
    ought(twa::ui::ideographic(U'。'));
    ought(!twa::ui::ideographic(U'한'));
    ought(!twa::ui::ideographic(U'\u314A'));

    // Wrapping directly: between characters of the script, where it meets Latin text, and with no
    // closing character at the start of a line.
    std::string made;

    twa::ui::wrapped(made, "按F1键打开帮助窗口，再按一次关闭。然后继续工作吧", 0, 14);

    same(made, std::string{"按F1键打开帮助\n窗口，再按一次\n关闭。然后继续\n工作吧\n"});

    // A comma that would not fit on the line takes the character before it along.
    made.clear();

    twa::ui::wrapped(made, "一二三四五六，七八九", 0, 12);

    same(made, std::string{"一二三四五\n六，七八九\n"});

    made.clear();

    twa::ui::wrapped(made, "一二三四五六七八九十F12345678", 0, 20);

    same(made, std::string{"一二三四五六七八九十\nF12345678\n"});
    ought(!twa::ui::ideographic(U'a'));
    ought(!twa::ui::ideographic(U'ł'));

    for (const char* code : {"zh-CN", "ja-JP"}) {
        Bundled tongue{code};

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::Settings settings;

        twa::ui::Panels one{settings};

        (void)one.render({{0, 0}, {64, 40}});

        talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

        ought(one.dispatch(open));

        std::size_t lines = 0;

        for (int page = 0; page < 30; ++page) {
            const View shown = one.render({{0, 0}, {64, 40}});

            for (int y = 1; y < 39; ++y) {
                int edge = 0;

                while (edge < 63 && shown.at({edge, y}).letter != U'║') ++edge;

                if (edge >= 63) continue;

                int first = edge + 1;

                while (first < 63 && (shown.at({first, y}).letter == U' ' || shown.at({first, y}).letter == 0)) ++first;

                if (first >= 63 || shown.at({first, y}).letter == U'║') continue;

                ++lines;

                const char32_t letter = shown.at({first, y}).letter;

                if (std::u32string_view{U"、。，．：；？！）」』】"}.find(letter) != std::u32string_view::npos)
                    ::proving::fell(__FILE__, __LINE__, std::string{code} + ": a line starts with a closing character");
            }

            talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

            (void)one.dispatch(down);
        }

        ought(lines > 20);
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// The section on the old Windows console: the raster font, switching to TrueType, and what to do when
// that fails. It comes before the metadata sources, which end the help with the sentence TMDB
// requires.
TRIAL("Help: the section on the old Windows console says what to do about the raster font") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    std::vector<std::string> said;

    for (int page = 0; page < 30; ++page) {
        const std::vector<std::string> rows = whole(one.render({{0, 0}, {80, 24}}));

        said.insert(said.end(), rows.begin(), rows.end());

        talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

        (void)one.dispatch(down);
    }

    const auto at = [&said](const std::string& text) {
        for (std::size_t line = 0; line < said.size(); ++line)
            if (said[line].find(text) != std::string::npos) return static_cast<int>(line);

        return -1;
    };

    const twa::Lang& told = twa::Lang::instance();

    ought(at(told.get("help", "console")) >= 0);
    ought(at("window to Consolas or Lucida Console") >= 0);
    ought(at("question marks") >= 0);
    ought(at("TrueType font") >= 0);
    ought(at(told.get("help", "console")) < at(told.get("help", "sources")));
}
