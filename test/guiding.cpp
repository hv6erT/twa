#include "twa/help.hpp"

#include <algorithm>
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
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

using talcite::Snapshot;

// Every row of a frame as text.
std::vector<std::string> whole(const Snapshot& one) {
    std::vector<std::string> made;

    for (int y = 0; y < one.size().high; ++y) made.push_back(read(one, y));

    return made;
}

// The help window open over the panels, or null when there is none.
twa::ui::Help* opened(twa::ui::Panels& one) {
    return dynamic_cast<twa::ui::Help*>(one.modals()->current());
}

// The help opened with F1 over panels painted on a screen of `screen`.
twa::ui::Help& helped(twa::ui::Panels& one, talcite::ui::Size screen) {
    (void)one.render({{0, 0}, screen});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    (void)one.dispatch(open);

    return *opened(one);
}

// A chapter is often longer than the window, so a trial looking at a single frame sees only its
// start. This shows the chapter and collects all of it, turning the pages the way a user would,
// until the frame stops changing.
std::vector<std::string> gathered(twa::ui::Panels& one, twa::ui::Help& help, const std::string& chapter,
                                  talcite::ui::Size screen = {80, 24}) {
    help.show(chapter);

    std::vector<std::string> made;
    std::vector<std::string> last;

    for (int page = 0; page < 40; ++page) {
        const std::vector<std::string> rows = whole(one.render({{0, 0}, screen}));

        if (rows == last) break;

        made.insert(made.end(), rows.begin(), rows.end());
        last = rows;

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

// The column of the thin line between the table of contents and the chapter in a row of the
// window, counted from the screen's left edge; -1 in a row without the window.
int parted(const Snapshot& shown, int y) {
    int edge = 0;

    while (edge < shown.size().wide && shown.at({edge, y}).letter != U'\u2551') ++edge;

    for (int x = edge + 1; x < shown.size().wide; ++x)
        if (shown.at({x, y}).letter == U'\u2502') return x;

    return -1;
}

}

// A window, not a mode. The panels stay underneath and can be seen around it; that is the whole
// difference from the preview, which replaces them. The user glances at the help and goes back,
// rather than switching to another way of working. F1 on the panels opens the chapter of the
// panels, and the focus waits in Find: a letter searches at once.
TRIAL("Help: F1 opens a window and the panels stay underneath") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(opened(one) == nullptr);

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    OUGHT(one.dispatch(open));
    OUGHT(opened(one) != nullptr);
    SAME(opened(one)->shown(), std::string{"panels"});
    OUGHT(!opened(one)->viewer()->focused());

    const std::vector<std::string> said = whole(one.render({{0, 0}, {80, 24}}));

    // The menu bar at the top and the panels' key bar at the bottom stay where they were. The second
    // one decides it: RenMov belongs to the panels, and the preview would swap it for its own set.
    OUGHT(anywhere(said, "Options"));
    OUGHT(anywhere(said, "RenMov"));

    // The table of contents stands beside the chapter, with Find above it.
    const twa::Lang& told = twa::Lang::instance();

    OUGHT(anywhere(said, told.get("contents", "find")));
    OUGHT(anywhere(said, told.get("help", "titles", "editor")));
    OUGHT(anywhere(said, told.get("help", "titles", "windows")));

    typed(one, "x");

    SAME(opened(one)->found(), std::string{"x"});
}

// Esc closes it, like every window in the program. The modal layer does not do that by itself:
// `Modal::handle` swallows the key, and closing is up to the caller.
TRIAL("Help: Esc closes the window and gives the focus back to the panel") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    OUGHT(one.dispatch(open));
    OUGHT(opened(one) != nullptr);

    talcite::ui::KeyEvent shut{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(shut));
    OUGHT(opened(one) == nullptr);
    OUGHT(one.left()->table()->focused());
}

// The keys say what the program really does. The trial asks for keys from three different parts
// of the program (the bar, the panel, the menus), because a list built from a single source would
// grow stale along with it.
TRIAL("Help: the chapters name the keys of the bar, the panel and the menus") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    // A screen wide enough that every description stands whole on the row of its key.
    twa::ui::Help& help = helped(one, {132, 50});

    const std::vector<std::string> said = gathered(one, help, "panels", {132, 50});
    const std::vector<std::string> menu = gathered(one, help, "menu", {132, 50});

    const twa::Lang& told = twa::Lang::instance();

    OUGHT(anywhere(said, told.get("help", "board")));
    OUGHT(anywhere(said, told.get("help", "panel")));
    OUGHT(anywhere(menu, told.get("help", "menus")));

    OUGHT(anywhere(said, "F5"));
    OUGHT(anywhere(said, told.get("help", "copy")));

    // F2 is in the list, since it has a job to do.
    OUGHT(anywhere(said, "F2"));
    OUGHT(anywhere(said, told.get("help", "menu")));

    OUGHT(anywhere(said, "Ctrl+R"));
    OUGHT(anywhere(said, told.get("help", "rescan")));

    OUGHT(anywhere(said, "Alt+."));
    OUGHT(anywhere(said, told.get("help", "hidden")));

    // This computer under the side keys, and Go to... under its shortcut from `Lang`.
    OUGHT(anywhere(said, "Alt+F1  Alt+F2"));
    OUGHT(anywhere(said, told.get("help", "computer")));
    OUGHT(anywhere(said, "Ctrl+G"));
    OUGHT(anywhere(said, told.get("help", "destination")));

    OUGHT(anywhere(menu, "F9"));
    OUGHT(anywhere(menu, told.get("help", "sides")));
}

// A key wider than a third of the chapter, the four keys and gestures of Mark, stands on a line of
// its own with what it does under it, in the column of the others, which keep their width: Copy
// says all it does on the row of F5. Open and Open with... name their keys from the settings.
TRIAL("Help: a long list of keys stands alone and does not squeeze the other rows") {
    const twa::Lang& told = twa::Lang::instance();

    const std::string text = twa::ui::chapter_text("panels", 76);

    std::vector<std::string> rows;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = text.find('\n', at);

        rows.push_back(text.substr(at, end - at));
        at = end == std::string::npos ? text.size() : end + 1;
    }

    const auto row = [&rows](const std::string& said) {
        for (std::size_t at = 0; at < rows.size(); ++at)
            if (rows[at].find(said) != std::string::npos) return at;

        return rows.size();
    };

    const std::size_t mark = row("Ins, Ctrl+T, RightClick, Ctrl+Click");

    OUGHT(mark + 1 < rows.size());

    if (mark + 1 < rows.size()) {
        SAME(rows[mark], std::string{"  Ins, Ctrl+T, RightClick, Ctrl+Click"});
        OUGHT(rows[mark + 1].find_first_not_of(' ') == rows[row("F5")].find(told.get("help", "copy")));
    }

    OUGHT(row(told.get("help", "copy")) == row("F5"));
    OUGHT(row(told.get("help", "enter")) == row("Enter, DoubleClick"));
    OUGHT(row(told.get("help", "with")) == row("Shift+Enter, Ctrl+X Enter"));
    OUGHT(row("Enter, DoubleClick") < rows.size());
}

// The editor and the viewer have chapters of their own: the actions of the screen under their
// labels from the Shortcuts page with the keys from the settings, the keys of the text, and how the
// screen works. A key changed in the settings is the key the chapter names.
TRIAL("Help: the editor and the viewer have chapters with their keys") {
    const twa::Lang& told = twa::Lang::instance();

    const std::string editor = twa::ui::chapter_text("editor", 70);

    OUGHT(editor.find(told.get("help", "editor")) == 0);
    OUGHT(editor.find(told.get("settings", "shortcuts", "editor", "mark")) != std::string::npos);
    OUGHT(editor.find("F3") != std::string::npos);
    OUGHT(editor.find(told.get("help", "words")) != std::string::npos);
    OUGHT(editor.find("Options → Editor") != std::string::npos);

    const std::string viewer = twa::ui::chapter_text("viewer", 70);

    OUGHT(viewer.find(told.get("help", "viewer")) == 0);
    OUGHT(viewer.find(told.get("settings", "shortcuts", "viewer", "pause")) != std::string::npos);
    OUGHT(viewer.find(told.get("help", "frames")) != std::string::npos);

    // The keys from the settings: Mark block on Ctrl+B.
    twa::Settings settings;

    settings.set("shortcuts", "editor", "mark", "ctrl+b");

    twa::ui::Panels one{settings};

    one.modals()->open(std::make_shared<twa::ui::Help>("editor", settings));

    (void)one.render({{0, 0}, {100, 40}});

    SAME(opened(one)->shown(), std::string{"editor"});

    const std::vector<std::string> said = gathered(one, *opened(one), "editor", {100, 40});

    bool marked = false;

    for (const std::string& row : said)
        if (row.find("Ctrl+B") != std::string::npos && row.find(told.get("settings", "shortcuts", "editor", "mark")) != std::string::npos)
            marked = true;

    OUGHT(marked);
}

// The indentation of the descriptions. The key column is computed from the widest key text of the
// chapter with `measured`, not `size()`: "← →" is seven bytes in three cells, and "↓" three bytes
// in one. The trial therefore checks rows with non-ASCII keys too, since ASCII rows alone cannot
// tell the two apart.
TRIAL("Help: descriptions stand in one column, also next to non-ASCII keys") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    twa::ui::Help& help = helped(one, {132, 50});

    const twa::Lang& told = twa::Lang::instance();

    const auto column = [](const std::vector<std::string>& said, const std::string& what) {
        for (const std::string& row : said) {
            const std::size_t at = row.find(what);

            if (at != std::string::npos) return talcite::measured(row.substr(0, at)).wide;
        }

        return -1;
    };

    const std::vector<std::string> panels = gathered(one, help, "panels", {132, 50});
    const int first = column(panels, told.get("help", "view"));

    OUGHT(first > 0);
    SAME(column(panels, told.get("help", "rescan")), first);
    SAME(column(panels, told.get("help", "trail")), first);
    SAME(column(panels, told.get("help", "range")), first);

    const std::vector<std::string> menu = gathered(one, help, "menu", {132, 50});
    const int second = column(menu, told.get("help", "bar"));

    OUGHT(second > 0);
    SAME(column(menu, told.get("help", "sides")), second);
    SAME(column(menu, told.get("help", "drop")), second);

    const std::vector<std::string> editor = gathered(one, help, "editor", {132, 50});
    const int third = column(editor, told.get("settings", "shortcuts", "editor", "save"));

    OUGHT(third > 0);
    SAME(column(editor, told.get("help", "cursor")), third);
    SAME(column(editor, told.get("help", "words")), third);
}

// Without the `Box` the window would swell to the whole screen, because the modal layer sizes its
// box from what the child wants, and the chapter asks for all the room. The trial checks the size
// of the frame and that a margin remains on every edge, which is exactly what the `Box` in this tree
// is for. The size does not change with the chapter, and at most a hundred columns are taken.
TRIAL("Help: the window keeps a margin from the edges and does not fill the screen") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    twa::ui::Help& help = helped(one, {80, 24});

    // The area is computed while painting, so it is read after a frame rather than right after the
    // key.
    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Area where = help.children().front()->area();

    OUGHT(where.at.x > 0 && where.at.y > 0);
    OUGHT(where.at.x + where.size.wide < 80);

    // The room is not the screen: the modal layer subtracts the shadow before asking what the child
    // wants, so the margin counts from 78 columns, not 80.
    SAME(where.size.wide, 70);

    for (const std::string& chapter : twa::ui::chapters()) {
        help.show(chapter);

        (void)one.render({{0, 0}, {80, 24}});

        SAME(help.children().front()->area(), where);
    }

    (void)one.render({{0, 0}, {200, 50}});

    SAME(help.children().front()->area().size.wide, 100);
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

// The words of the help's texts in a language file: those of the chapter on the old Windows console
// (`console`), which only Windows shows, or all the others; without words with a placeholder, which
// is filled with a key from the settings.
std::set<std::string> wanted_of(const std::filesystem::path& file, bool console) {
    std::ifstream input{file, std::ios::binary};

    const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    const talcite::json::Value whole = twa::codecs::json().decoded(talcite::bytes(text));

    std::set<std::string> made;

    // The console's title in the table of contents belongs to neither: no system shows it beside
    // the text of its chapter alone.
    const std::function<void(const talcite::json::Value&, const std::string&)> walked = [&](const talcite::json::Value& one,
                                                                                         const std::string& road) {
        if (road == "help.titles.console") return;

        const bool consoled = road == "help.console" || road == "help.consoled";

        if (const std::string* said = one.string(); said != nullptr && consoled == console) worded(*said, made);

        if (const talcite::json::Object* members = one.object(); members != nullptr)
            for (const talcite::json::Member& member : *members) walked(member.value, road + "." + member.name);
    };

    if (whole.object() != nullptr)
        for (const talcite::json::Member& member : *whole.object())
            if (member.name == "help") walked(member.value, member.name);

    std::erase_if(made, [](const std::string& one) { return one.find("{}") != std::string::npos; });

    return made;
}

}

// The help wraps descriptions at words. The viewer cuts at columns, so without that a description
// longer than the window would break in the middle of a word. Every word of every help text, in each
// bundled language and at several screen widths, must appear whole on the screen, in its chapter or
// in the table of contents. The chapter of the old Windows console, which only Windows shows, is
// laid out by itself.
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

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const std::set<std::string> wanted = wanted_of(file.path(), false);
        const std::set<std::string> consoled = wanted_of(file.path(), true);

        OUGHT(!wanted.empty());
        OUGHT(!consoled.empty());

        for (const talcite::ui::Size screen : {talcite::ui::Size{80, 24}, talcite::ui::Size{100, 40}, talcite::ui::Size{132, 50}}) {
            twa::Settings settings;

            twa::ui::Panels one{settings};

            twa::ui::Help& help = helped(one, screen);

            std::set<std::string> seen;

            for (const std::string& chapter : twa::ui::chapters())
                for (const std::string& row : gathered(one, help, chapter, screen)) worded(row, seen);

            // The console's chapter at the width the chapters of this window have: the viewer's,
            // without its scroll bar.
            std::set<std::string> laid;
            std::istringstream lines{twa::ui::chapter_text("console", help.viewer()->area().size.wide - 1)};

            for (std::string line; std::getline(lines, line);) worded(line, laid);

            for (const std::string& word : wanted)
                if (seen.count(word) == 0)
                    ::tal::testing::fell(__FILE__, __LINE__,
                                         code + " " + std::to_string(screen.wide) + ": a word is not shown whole: " + word);

            for (const std::string& word : consoled)
                if (laid.count(word) == 0 && seen.count(word) == 0)
                    ::tal::testing::fell(__FILE__, __LINE__, code + " " + std::to_string(screen.wide) + ": a console word is not whole: " + word);
        }
    }

    OUGHT(files >= 14);

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// A description that does not fit continues on the next line under the start of the description,
// not under the key: a hanging indent. In English at 100 columns the description of F6 is too long
// for one line of the chapter. In a narrow window the column of the keys would leave too little
// room beside it, so each key stands on its own line and its description under it.
TRIAL("Help: the rest of a description stands under its start") {
    constexpr int wide = 100;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)helped(one, {wide, 40});

    const Snapshot shown = one.render({{0, 0}, {wide, 40}});

    const std::string& move = twa::Lang::instance().get("help", "move");
    const std::string first = move.substr(0, move.find(' '));

    int found = -1;

    for (int y = 0; y < 39 && found < 0; ++y)
        if (read(shown, y).find("F6 ") != std::string::npos) found = y;

    OUGHT(found >= 0);

    if (found < 0) return;

    const auto column = [&shown](int y, const std::string& word) {
        for (int x = 0; x + 1 < wide; ++x) {
            std::string here;

            for (int at = x; at < wide && static_cast<int>(here.size()) < static_cast<int>(word.size()); ++at)
                talcite::utf8::encode(shown.at({at, y}).letter, here);

            if (here == word) return x;
        }

        return -1;
    };

    const int start = column(found, first);

    OUGHT(start > 0);

    // The line below F6 has no key, and its first character is in the column where the description
    // starts. Counting starts at the thin line before the chapter, since the table of contents
    // stands to the left of it.
    const int edge = parted(shown, found + 1);

    OUGHT(edge > 0);

    int next = -1;

    for (int x = edge + 1; x < wide - 1 && next < 0; ++x) {
        const char32_t letter = shown.at({x, found + 1}).letter;

        if (letter != U' ' && letter != 0 && letter < 0x2500) next = x;
    }

    OUGHT(read(shown, found + 1).find("F7") == std::string::npos);
    SAME(next, start);

    // At 64 columns: F6 alone, its description on the next line.
    twa::ui::Panels narrow{settings};

    (void)helped(narrow, {64, 40});

    const Snapshot small = narrow.render({{0, 0}, {64, 40}});

    int key = -1;

    for (int y = 0; y < 39 && key < 0; ++y)
        if (read(small, y).find("F6") != std::string::npos) key = y;

    OUGHT(key >= 0);
    OUGHT(read(small, key).find(first) == std::string::npos);
    OUGHT(read(small, key + 1).find(first) != std::string::npos);
}

// Scripts without spaces: in Chinese and Japanese the help breaks between characters, and a closing
// character (comma, full stop, closing bracket) never starts a line. Every line in the window fits in
// the frame, so the viewer cuts nothing at columns.
TRIAL("Help: Chinese and Japanese break between characters, with no closing character first") {
    talcite::Loop loop;

    OUGHT(twa::ui::ideographic(U'文'));
    OUGHT(twa::ui::ideographic(U'カ'));
    OUGHT(twa::ui::ideographic(U'。'));
    OUGHT(!twa::ui::ideographic(U'한'));
    OUGHT(!twa::ui::ideographic(U'ㅊ'));

    // Wrapping directly: between characters of the script, where it meets Latin text, and with no
    // closing character at the start of a line.
    std::string made;

    twa::ui::wrapped(made, "按F1键打开帮助窗口，再按一次关闭。然后继续工作吧", 0, 14);

    SAME(made, std::string{"按F1键打开帮助\n窗口，再按一次\n关闭。然后继续\n工作吧\n"});

    // A comma that would not fit on the line takes the character before it along.
    made.clear();

    twa::ui::wrapped(made, "一二三四五六，七八九", 0, 12);

    SAME(made, std::string{"一二三四五\n六，七八九\n"});

    made.clear();

    twa::ui::wrapped(made, "一二三四五六七八九十F12345678", 0, 20);

    SAME(made, std::string{"一二三四五六七八九十\nF12345678\n"});
    OUGHT(!twa::ui::ideographic(U'a'));
    OUGHT(!twa::ui::ideographic(U'ł'));

    for (const char* code : {"zh-CN", "ja-JP"}) {
        Bundled tongue{code};

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::Settings settings;

        twa::ui::Panels one{settings};

        twa::ui::Help& help = helped(one, {100, 40});

        std::size_t lines = 0;

        for (const std::string& chapter : twa::ui::chapters()) {
            help.show(chapter);

            for (int page = 0; page < 30; ++page) {
                const Snapshot shown = one.render({{0, 0}, {100, 40}});

                for (int y = 1; y < 39; ++y) {
                    const int edge = parted(shown, y);

                    if (edge < 0) continue;

                    int first = edge + 1;

                    while (first < 99 && (shown.at({first, y}).letter == U' ' || shown.at({first, y}).letter == 0)) ++first;

                    const char32_t start = shown.at({first, y}).letter;

                    if (first >= 99 || (start >= 0x2500 && start < 0x2600)) continue;

                    ++lines;

                    const char32_t letter = shown.at({first, y}).letter;

                    if (std::u32string_view{U"、。，．：；？！）」』】"}.find(letter) != std::u32string_view::npos)
                        ::tal::testing::fell(__FILE__, __LINE__, std::string{code} + ": a line starts with a closing character");
                }

                talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

                (void)one.dispatch(down);
            }
        }

        OUGHT(lines > 20);
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// The chapter on the old Windows console: the raster font, switching to TrueType, and what to do
// when that fails. Only Windows has that console, so only there does the table of contents list the
// chapter; the text is laid out the same everywhere.
TRIAL("Help: the chapter on the old Windows console says what to do about the raster font") {
    const std::vector<std::string> all = twa::ui::chapters();
    const bool listed = std::find(all.begin(), all.end(), "console") != all.end();

#ifdef _WIN32
    OUGHT(listed);
#else
    OUGHT(!listed);
#endif

    // Wide enough that no sentence is broken across lines.
    const std::string said = twa::ui::chapter_text("console", 200);

    const twa::Lang& told = twa::Lang::instance();

    OUGHT(said.find(told.get("help", "console")) == 0);
    OUGHT(said.find("window to Consolas or Lucida Console") != std::string::npos);
    OUGHT(said.find("question marks") != std::string::npos);
    OUGHT(said.find("TrueType font") != std::string::npos);

    SAME(all.front(), std::string{"panels"});
    OUGHT(std::find(all.begin(), all.end(), "sources") != all.end());
}

// Opening files has a chapter of its own, right after the panels: what Open does with a file, Open
// with... and its tree, the tick that keeps a program, the Programs page and the buttons of Info.
// It names the keys of Open and Open with as the settings have them, and Find finds it by its
// terms.
TRIAL("Help: the chapter on opening files names its keys from the settings") {
    const std::vector<std::string> all = twa::ui::chapters();

    OUGHT(all.size() > 1);

    if (all.size() > 1) SAME(all[1], std::string{"opening"});

    twa::Settings settings;

    settings.set("shortcuts", "panels", "open", std::string{"F12"});
    settings.set("shortcuts", "panels", "open_with", std::string{"Alt+O"});

    twa::ui::Panels one{settings};

    one.rekeyed();

    twa::ui::Help& help = helped(one, {132, 50});

    const std::vector<std::string> said = gathered(one, help, "opening", {132, 50});

    OUGHT(anywhere(said, twa::Lang::instance().get("help", "opening")));
    OUGHT(anywhere(said, "F12 opens the file under the cursor"));
    OUGHT(anywhere(said, "Alt+O (also File → Open with…)"));
    // The third key stands inside a sentence, which wraps by the width of the table of contents
    // (on Windows the chapter on the old console widens it); its colon keeps it whole.
    OUGHT(anywhere(said, "F12:"));
    OUGHT(anywhere(said, "Options → Programs"));
    OUGHT(!anywhere(said, "Enter opens the file"));

    help.find("always open");

    const std::vector<std::string> found = help.listed();

    OUGHT(std::find(found.begin(), found.end(), "opening") != found.end());
}

// The table of contents chooses the chapter: the arrows up and down in Find go to the next and the
// previous one, past the last back to the first, and the chapter shows at once, from its start.
TRIAL("Help: the arrows choose the chapter, the page keys move in it") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    twa::ui::Help& help = helped(one, {80, 24});

    const std::vector<std::string> all = twa::ui::chapters();

    SAME(help.shown(), all[0]);

    OUGHT(pressed(one, talcite::ui::Code::down));
    SAME(help.shown(), all[1]);

    OUGHT(pressed(one, talcite::ui::Code::up));
    OUGHT(pressed(one, talcite::ui::Code::up));
    SAME(help.shown(), all.back());

    OUGHT(pressed(one, talcite::ui::Code::down));
    SAME(help.shown(), all[0]);

    // The page keys and Ctrl+End move in the chapter without leaving it.
    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, talcite::ui::Code::pagedown));
    SAME(help.shown(), all[0]);
    OUGHT(help.viewer()->first().value_or(0) > 0);

    OUGHT(pressed(one, talcite::ui::Code::home, talcite::ui::Mods{.ctrl = true}));
    SAME(help.viewer()->first().value_or(1), std::size_t{0});

    OUGHT(pressed(one, talcite::ui::Code::end, talcite::ui::Mods{.ctrl = true}));
    OUGHT(help.viewer()->first().value_or(0) > 0);
}

// Find searches all chapters: the list holds those found, the best first, the words found are
// marked in the chapter shown, and Enter goes from one to the next, on into the next chapter. A
// chapter is found also by its terms, words the text does not use: "shell" finds the terminal.
// When no chapter holds every word, the chapters with some of them stay and the row under Find says
// so; Esc clears Find first and closes the window then.
TRIAL("Help: Find narrows the chapters, marks the words and Enter walks them") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    twa::ui::Help& help = helped(one, {80, 24});

    const twa::Lang& told = twa::Lang::instance();

    typed(one, "shell");

    SAME(help.found(), std::string{"shell"});
    OUGHT(!help.listed().empty());
    SAME(help.listed().front(), std::string{"terminal"});
    SAME(help.shown(), std::string{"terminal"});

    // The words found are marks of their own, and the first one is stepped on.
    const auto hits = [&help] {
        std::size_t made = 0;

        for (const talcite::ui::Mark& mark : help.viewer()->marks())
            if (mark.role == "twa.found") ++made;

        return made;
    };

    OUGHT(hits() > 0);
    OUGHT(help.viewer()->which().has_value());

    // Enter walks the words found, and after the last one in the chapter goes to the next chapter:
    // "library" stands in many of them.
    help.find("library");

    std::set<std::string> visited;

    for (int step = 0; step < 60; ++step) {
        OUGHT(pressed(one, talcite::ui::Code::enter));

        visited.insert(help.shown());
    }

    OUGHT(visited.size() > 1);

    // A typing error is forgiven in a longer word, and the start of a word is enough.
    help.find("termnal");

    SAME(help.listed().front(), std::string{"terminal"});

    help.find("clipb");

    OUGHT(!help.listed().empty());

    // Words of which only some are found leave the chapters with some of them.
    help.find("shell zzzqqq");

    OUGHT(!help.listed().empty());
    OUGHT(anywhere(whole(one.render({{0, 0}, {80, 24}})), told.get("contents", "partly")));

    help.find("zzzqqq");

    OUGHT(help.listed().empty());
    OUGHT(anywhere(whole(one.render({{0, 0}, {80, 24}})), told.get("contents", "none")));

    // Esc clears Find and gives the whole list back; the second Esc closes.
    OUGHT(pressed(one, talcite::ui::Code::escape));
    SAME(help.found(), std::string{});
    SAME(help.listed(), twa::ui::chapters());
    SAME(hits(), std::size_t{0});
    OUGHT(opened(one) != nullptr);

    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(opened(one) == nullptr);
}

// A key is found as it is written in the settings: Ctrl+O, which shows the terminal, finds the
// chapter of the panels and the one of the terminal, which name it.
TRIAL("Help: Find finds a key as the settings write it") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    twa::ui::Help& help = helped(one, {80, 24});

    help.find("ctrl+o");

    const std::vector<std::string> found = help.listed();

    OUGHT(std::find(found.begin(), found.end(), "panels") != found.end());
    OUGHT(std::find(found.begin(), found.end(), "terminal") != found.end());
    OUGHT(std::find(found.begin(), found.end(), "sharing") == found.end());
}
