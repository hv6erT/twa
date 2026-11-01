#include "twa/help.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/box.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/following.hpp"
#include "talcite/frame.hpp"
#include "talcite/mark.hpp"
#include "talcite/row.hpp"
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"
#include "twa/shortcuts.hpp"
#include "contents.hpp"
#include "query.hpp"
#include "sights.hpp"
#include "strokes.hpp"

namespace twa::ui {

namespace {

// A line of a fixed list: the key is written in the code, its description in the translation. Esc
// and Tab are names of keys, not sentences; there is nothing in them to translate, and in the
// language file they would only be one more place where they could drift apart from what the
// program really reads. These keys belong to the widgets and the dialogs and do not change.
struct Said {
    const char* press;
    const char* key;
};

// A line of the screen's actions: the description in the translation, the keys from the settings
// (`Shortcuts`), so help names exactly the keys that work. Several actions on one line (+, - and *)
// show their keys side by side.
struct Acted {
    std::array<std::optional<Act>, 3> acts;
    const char* key;
};

// The key bar's actions, in the bar's order.
constexpr std::array<Acted, 10> board{{{{Act::help}, "self"},
                                       {{Act::menu}, "menu"},
                                       {{Act::view}, "view"},
                                       {{Act::edit}, "edit"},
                                       {{Act::copy}, "copy"},
                                       {{Act::move}, "move"},
                                       {{Act::mkdir}, "mkdir"},
                                       {{Act::erase}, "delete"},
                                       {{Act::pull}, "pull"},
                                       {{Act::quit}, "quit"}}};

// The panel's keys in the order of the list on screen: the table's own keys, written here (`press`),
// and the screen's actions among them, whose keys come from the settings (`press` is null).
struct Mixed {
    const char* press;
    Acted acted;
};

constexpr std::array<Mixed, 34> panel{{{"Tab", {{}, "other"}},
                                       {nullptr, {{Act::open}, "enter"}},
                                       {nullptr, {{Act::open_with}, "with"}},
                                       {nullptr, {{Act::mark}, "mark"}},
                                       {"Shift+↑ ↓ PgUp PgDn", {{}, "range"}},
                                       {nullptr, {{Act::all}, "all"}},
                                       {nullptr, {{Act::clip, Act::cut}, "clip"}},
                                       {nullptr, {{Act::paste}, "paste"}},
                                       {nullptr, {{Act::halt}, "halt"}},
                                       {nullptr, {{Act::cancel}, "cancel"}},
                                       {nullptr, {{Act::select, Act::unselect, Act::invert}, "group"}},
                                       {"a-z 0-9", {{}, "typing"}},
                                       {nullptr, {{Act::older}, "older"}},
                                       {nullptr, {{Act::newer}, "newer"}},
                                       {nullptr, {{Act::name}, "named"}},
                                       {nullptr, {{Act::path}, "pathed"}},
                                       {nullptr, {{Act::search}, "searching"}},
                                       {nullptr, {{Act::narrow}, "narrowing"}},
                                       {"Backspace", {{}, "back"}},
                                       {"Esc", {{}, "stop"}},
                                       {nullptr, {{Act::rescan}, "rescan"}},
                                       {nullptr, {{Act::hidden}, "hidden"}},
                                       {nullptr, {{Act::back, Act::forward}, "trail"}},
                                       {nullptr, {{Act::left, Act::right}, "computer"}},
                                       {nullptr, {{Act::quick}, "quick"}},
                                       {nullptr, {{Act::info}, "info"}},
                                       {nullptr, {{Act::card}, "card"}},
                                       {nullptr, {{Act::tidy}, "tidy"}},
                                       {nullptr, {{Act::undo}, "undo"}},
                                       {nullptr, {{Act::redo}, "redo"}},
                                       {nullptr, {{Act::destination}, "destination"}},
                                       {nullptr, {{Act::terminal}, "terminal"}},
                                       {nullptr, {{Act::lend}, "lend"}},
                                       {"Shift+PgUp PgDn", {{}, "scrollback"}}}};

constexpr std::array<Said, 4> menus{{{"← →", "sides"}, {"↓", "drop"}, {"a-z", "letter"}, {"Esc", "close"}}};

// Chapters for dialogs: F1 in the plan, candidates, card, clash and options dialogs opens help
// right at that dialog's chapter. The keys are the ones the dialog really takes, as above.
constexpr std::array<Said, 7> planned{{{"↑ ↓", "walk"},
                                       {"PgUp PgDn", "leaf"},
                                       {"Ctrl+↑ ↓", "leap"},
                                       {"Space", "tick"},
                                       {"Enter", "choose"},
                                       {"+ -", "whole"},
                                       {"Esc", "shut"}}};

constexpr std::array<Said, 6> chosen{{{"↑ ↓", "walk"},
                                      {"Enter", "take"},
                                      {"PgUp PgDn", "browse"},
                                      {"Tab", "aside"},
                                      {"Shift+Tab", "back_aside"},
                                      {"Esc", "shut"}}};

constexpr std::array<Said, 3> carded{{{"Tab", "aside"}, {"Shift+Tab", "back_aside"}, {"Esc", "shut"}}};

constexpr std::array<Said, 4> clashed{{{"↑ ↓ Tab", "stops"}, {"Enter", "press"}, {"a-z Alt+a-z", "letter"}, {"Esc", "unclash"}}};

constexpr std::array<Said, 9> optioned{{{"a-z", "sift"},
                                        {"↑ ↓", "flip"},
                                        {"← →", "turn"},
                                        {"Tab", "aside"},
                                        {"Ctrl+D", "restore"},
                                        {"Ctrl+K", "record"},
                                        {"Enter", "picks"},
                                        {"Ctrl+↑ ↓", "moves"},
                                        {"Esc", "unsift"}}};

// The keys of the editor that belong to the text itself and do not change: the editor widget takes
// them before the screen's actions, so the settings have no field for them.
constexpr std::array<Said, 5> typed{{{"← → ↑ ↓", "cursor"},
                                     {"Ctrl+← →", "words"},
                                     {"Home End", "ends"},
                                     {"PgUp PgDn", "pages"},
                                     {"Backspace Del", "erase"}}};

// The keys of the viewer that scroll a text, and those an animation listens to by itself beside
// the actions of the settings (`Sight`), which send it the same keys.
constexpr std::array<Said, 4> looked{{{"↑ ↓", "scroll"},
                                      {"PgUp PgDn", "screens"},
                                      {"Home End", "edges"},
                                      {"Space ← → Home", "frames"}}};

// The keys of the directory tree that walk it and do not change: the tree takes them before its
// actions in the settings (`Twig`).
constexpr std::array<Said, 3> climbed{{{"↑ ↓ PgUp PgDn Home End", "tree_walk"}, {"← →", "tree_climb"}, {"Enter", "tree_go"}}};

// A line ready to be written out: the keys as shown and what they do, from the translation.
struct Line {
    std::string press;
    std::string text;
};

// The lines of a fixed table, ready to be written out.
template <std::size_t Many>
std::vector<Line> lined(const std::array<Said, Many>& from) {
    const Lang& said = Lang::instance();

    std::vector<Line> made;

    for (const Said one : from) made.push_back({one.press, said.get("help", one.key)});

    return made;
}

// Adds the line of the screen's actions with their keys from the settings, the keys of several
// actions two spaces apart. An action without keys is only in the menu, and a line whose actions
// all have none is left out: the list leads to actions and does not announce intentions.
void acted(std::vector<Line>& into, const Acted& one, const Shortcuts& keys) {
    std::string press;

    for (const std::optional<Act> act : one.acts) {
        if (!act.has_value()) continue;

        const std::string shown = keys.listed(*act);

        if (shown.empty()) continue;

        if (!press.empty()) press += "  ";

        press += shown;
    }

    if (!press.empty()) into.push_back({std::move(press), Lang::instance().get("help", one.key)});
}

// The key bar's lines.
std::vector<Line> barred(const Shortcuts& keys) {
    std::vector<Line> made;

    for (const Acted& one : board) acted(made, one, keys);

    return made;
}

// The panel's lines, the fixed ones and the screen's actions in their order.
std::vector<Line> paneled(const Shortcuts& keys) {
    std::vector<Line> made;

    for (const Mixed& one : panel) {
        if (one.press != nullptr) made.push_back({one.press, Lang::instance().get("help", one.acted.key)});
        else acted(made, one.acted, keys);
    }

    return made;
}

// The menu bar's lines: the key that opens it, then the fixed keys inside it.
std::vector<Line> menued(const Shortcuts& keys) {
    std::vector<Line> made;

    acted(made, {{Act::pull}, "bar"}, keys);

    for (const Line& one : lined(menus)) made.push_back(one);

    return made;
}

// The lines of the actions of the editor or the viewer, in the order of the settings, each under
// the label the Shortcuts page gives it, so the help and the page speak of an action in one word.
// An action without keys is left out, as on the panels.
template <typename Action>
std::vector<Line> screened(const Keys<Action>& keys) {
    const Lang& said = Lang::instance();

    std::vector<Line> made;

    for (const Action act : Keys<Action>::acts()) {
        const std::string shown = keys.listed(act);

        if (!shown.empty()) made.push_back({shown, said.get("settings", "shortcuts", Keys<Action>::branch(), Keys<Action>::name(act))});
    }

    return made;
}

// The width of the key column is computed, not fixed: the widest key in the chapter sets the indent
// of the descriptions. A fixed constant would break at the first longer key, and it has to be
// measured anyway, because Alt+↑ is six bytes and four cells on screen: `measured` knows the
// difference, size() does not. A key wider than a third of the chapter (`wide`) does not count: it
// stands on a line of its own (`listed`), so one long list of alternatives, keys and gestures,
// does not squeeze what every other key does.
int widest(const std::vector<std::vector<Line>>& all, int wide) {
    const int most = wide / 3;

    int column = 0;

    for (const std::vector<Line>& some : all)
        for (const Line& one : some)
            if (const int cells = talcite::measured(one.press).wide; cells <= most) column = std::max(column, cells);

    return column;
}

// Whether a character is a Chinese or Japanese closing mark (comma, period, bracket, quote). Such a
// mark never starts a line (kinsoku): it goes to the line of the character before it.
bool closing(char32_t one) {
    static constexpr std::u32string_view closers = U"、。，．：；？！）」』】〕〉》］｝";

    return closers.find(one) != std::u32string_view::npos;
}

// A piece of a line before which a break is allowed: a word between spaces, or a single character
// of a script written without spaces, with the closing marks after it. `spaced` tells whether a
// space stood before it.
struct Piece {
    std::string_view text;
    bool spaced = false;
    bool ideograph = false;
};

// The pieces of a line from byte `at` on, in order.
std::vector<Piece> pieces_of(std::string_view line, std::size_t at) {
    std::vector<Piece> made;
    bool spaced = false;

    while (at < line.size()) {
        if (line[at] == ' ') {
            spaced = true;
            ++at;

            continue;
        }

        const std::size_t start = at;
        std::size_t next = at;
        const char32_t first = talcite::utf8::decode(line, next);
        const bool ideograph = ideographic(first);

        at = next;

        while (at < line.size() && line[at] != ' ') {
            std::size_t ahead = at;
            const char32_t one = talcite::utf8::decode(line, ahead);

            // A closing mark sticks to what precedes it; any other ideograph starts a new piece, and
            // a Latin word ends at the first ideograph.
            if (!closing(one) && (ideograph || ideographic(one))) break;

            at = ahead;
        }

        made.push_back(Piece{line.substr(start, at - start), spaced, ideograph});
        spaced = false;
    }

    return made;
}

}

// Whether a character belongs to a script written without spaces between words: Chinese and
// Japanese characters, kana, CJK and full-width forms. A line may break between any two such
// characters, which is how these languages are typeset. Not Hangul: Korean is written with spaces
// and breaks between words. Its syllables and jamo lie outside the ranges, but the compatibility
// jamo (U+3130 to U+318F) lie inside, so they are excluded separately.
bool ideographic(char32_t one) {
    if (one >= 0x3130 && one <= 0x318F) return false;

    return (one >= 0x2E80 && one <= 0x9FFF) || (one >= 0xF900 && one <= 0xFAFF) || (one >= 0xFF00 && one <= 0xFFEF) ||
           (one >= 0x20000 && one <= 0x3FFFF);
}

// Word wrapping with a hanging indent. The viewer wraps by columns, as it should in the file view,
// like MC, so a description longer than the window would break in the middle of a word. The help
// text is therefore laid out for the window width here: words go on a line while they fit, and the
// next line starts with `indent` spaces, under the start of the description, not under the key. A
// word longer than the whole room stands alone and only the viewer splits it. At a width with no
// room left for words, the line goes out whole. In Chinese and Japanese a line may also break
// between ideographs, without adding a space that was not there (`pieces_of`).
void wrapped(std::string& into, std::string_view line, int indent, int wide) {
    const int room = wide - indent;

    if (room < 12 || talcite::measured(line).wide <= wide) {
        into += line;
        into += '\n';

        return;
    }

    const std::string margin(static_cast<std::size_t>(indent), ' ');

    // The start of the line (the key, or a paragraph's indent) stays as it is; what follows wraps.
    std::size_t at = 0;
    int used = 0;

    while (at < line.size() && used < indent) {
        const std::size_t was = at;

        at = talcite::cluster_after(line, at);
        used += talcite::width(line.substr(was, at - was));
        into += line.substr(was, at - was);
    }

    bool first = true;
    bool before = false;

    for (const Piece& piece : pieces_of(line, at)) {
        const int much = talcite::measured(piece.text).wide;
        const bool glued = !piece.spaced && !first;
        const bool breakable = piece.spaced || piece.ideograph || before;
        const int gap = glued ? 0 : 1;

        if (!first && breakable && used + gap + much > wide) {
            into += '\n';
            into += margin;
            used = indent;
            first = true;
        }

        if (!first && piece.spaced) {
            into += ' ';
            ++used;
        }

        into += piece.text;
        used += much;
        first = false;
        before = piece.ideograph;
    }

    into += '\n';
}

namespace {

// Writes a section of a key list: its heading, then each key padded to `column` and followed by
// what it does, wrapped to `wide`. A key wider than the column stands on its own line and what it
// does under it, in the column of the descriptions. When the column of the keys leaves too little
// room beside it, in a narrow window, every key stands on its own line and what it does on the
// lines under it, indented.
void listed(std::string& into, const std::string& head, const std::vector<Line>& from, int column, int wide) {
    into += head;
    into += "\n\n";

    const bool stacked = wide - (column + 4) < 20;

    for (const Line& one : from) {
        if (stacked) {
            into += "  " + one.press + "\n";

            wrapped(into, "      " + one.text, 6, wide);

            continue;
        }

        if (talcite::measured(one.press).wide > column) {
            into += "  " + one.press + "\n";

            wrapped(into, std::string(static_cast<std::size_t>(column + 4), ' ') + one.text, column + 4, wide);

            continue;
        }

        std::string line = "  ";

        line += one.press;

        for (int at = talcite::measured(one.press).wide; at < column; ++at) line += ' ';

        line += "  ";
        line += one.text;

        wrapped(into, line, column + 4, wide);
    }

    into += '\n';
}

// Writes a translated paragraph: each line wraps under its own indent; an empty line after it.
void paragraphs(std::string& into, std::string_view text, int wide) {
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);

        const int indent = static_cast<int>(line.find_first_not_of(' ') == std::string_view::npos ? 0 : line.find_first_not_of(' '));

        wrapped(into, line, indent, wide);

        if (end == std::string_view::npos) break;

        text.remove_prefix(end + 1);
    }

    into += '\n';
}

// The keys the help names: those of the panels, of the editor, of the viewer and of the directory
// tree, from the settings, so the help names exactly the keys that work.
struct Keyboard {
    Keys<Act> panels;
    Keys<Deed> editor;
    Keys<Sight> viewer;
    Keys<Twig> tree;
};

// The keys from the settings.
Keyboard keyboard_of(const Store& settings) {
    return {Keys<Act>::read(settings), Keys<Deed>::read(settings), Keys<Sight>::read(settings), Keys<Twig>::read(settings)};
}

// The built-in keys, for a help opened without settings.
Keyboard built_keyboard() { return {Keys<Act>::built(), Keys<Deed>::built(), Keys<Sight>::built(), Keys<Twig>::built()}; }

// A chapter of the help in the table of contents: its key (help.titles.<key> is its title there,
// terms.help.<key> its terms for Find) and whether it stands in the group of the windows.
struct Chapter {
    std::string_view key;
    bool windowed = false;
};

// The chapters in the order of the table of contents: what is looked for most comes first, the
// windows of the dialogs make a group, and what concerns few people stands at the end.
constexpr std::array<Chapter, 17> table{{{"panels"},
                                        {"opening"},
                                        {"menu"},
                                        {"terminal"},
                                        {"editor"},
                                        {"viewer"},
                                        {"tree"},
                                        {"libraries"},
                                        {"plan", true},
                                        {"candidates", true},
                                        {"card", true},
                                        {"clash", true},
                                        {"options", true},
                                        {"mail"},
                                        {"sharing"},
                                        {"sources"},
                                        {"console"}}};

// Whether a chapter concerns this system: the old Windows console exists only on Windows.
bool present(std::string_view key) {
#ifdef _WIN32
    (void)key;

    return true;
#else
    return key != "console";
#endif
}

// Whether a chapter stands in the group of the windows.
bool windowed(std::string_view key) {
    return std::any_of(table.begin(), table.end(), [key](const Chapter& one) { return one.key == key && one.windowed; });
}

// A chapter laid out for the width `wide`, with the keys from `keys`; an unknown chapter is empty.
// Each chapter computes its own key column. It ends with one line break, not with empty lines.
std::string written(std::string_view chapter, int wide, const Keyboard& keys) {
    const Lang& said = Lang::instance();

    std::string made;

    // A chapter of a key table alone: a dialog's chapter, the menu.
    const auto alone = [&made, wide](const std::string& head, const std::vector<Line>& lines) {
        listed(made, head, lines, widest({lines}, wide), wide);
    };

    if (chapter == "panels") {
        // The key bar and the panel, one key column for both, as one list.
        const std::vector<Line> bar = barred(keys.panels);
        const std::vector<Line> panels = paneled(keys.panels);
        const int column = widest({bar, panels}, wide);

        listed(made, said.get("help", "board"), bar, column, wide);
        listed(made, said.get("help", "panel"), panels, column, wide);
    } else if (chapter == "opening") {
        // How a file opens and with what program, with the keys of Open and Open with from the
        // settings.
        const Shortcuts& panels = keys.panels;

        paragraphs(made, said.get("help", "opening"), wide);
        paragraphs(made, filled(said.get("help", "opened"), {panels.shown(Act::open), panels.shown(Act::open_with), panels.shown(Act::open)}),
                   wide);
    } else if (chapter == "menu") {
        alone(said.get("help", "menus"), menued(keys.panels));
    } else if (chapter == "terminal") {
        // The one shell, the keys of a running command, the whole screen, the walk with the panel
        // and the choice of the shell, with the keys from the settings.
        const Shortcuts& panels = keys.panels;

        paragraphs(made, said.get("help", "shell"), wide);
        paragraphs(made, filled(said.get("help", "shelled"), {panels.shown(Act::terminal), panels.shown(Act::lend), panels.shown(Act::terminal)}),
                   wide);
    } else if (chapter == "editor" || chapter == "viewer") {
        // The actions of the screen under their labels from the Shortcuts page, then the keys of
        // the text, then how the screen works.
        const bool editor = chapter == "editor";

        std::vector<Line> lines = editor ? screened(keys.editor) : screened(keys.viewer);

        for (const Line& one : editor ? lined(typed) : lined(looked)) lines.push_back(one);

        alone(said.get("help", editor ? "editor" : "viewer"), lines);
        paragraphs(made, said.get("help", editor ? "edited" : "viewed"), wide);
    } else if (chapter == "tree") {
        // The tree's actions under their labels from the Shortcuts page, the keys that walk it,
        // then how it works.
        std::vector<Line> lines = screened(keys.tree);

        for (const Line& one : lined(climbed)) lines.push_back(one);

        alone(said.get("help", "tree"), lines);
        paragraphs(made, said.get("help", "treed"), wide);
    } else if (chapter == "plan" || chapter == "candidates" || chapter == "card" || chapter == "clash" || chapter == "options") {
        // A dialog's keys, then what the keys alone do not say: how the plan goes from the answers
        // of the sources to the result, what the candidates show and fetch, what a clash compares
        // and decides, how keys are written on the Shortcuts page.
        const std::string& head = said.get("help", "chapter", chapter);

        if (chapter == "plan") alone(head, lined(planned));
        if (chapter == "candidates") alone(head, lined(chosen));
        if (chapter == "card") alone(head, lined(carded));
        if (chapter == "clash") alone(head, lined(clashed));
        if (chapter == "options") alone(head, lined(optioned));

        if (chapter == "plan") paragraphs(made, said.get("help", "planned"), wide);
        if (chapter == "candidates") paragraphs(made, said.get("help", "candidated"), wide);
        if (chapter == "clash") paragraphs(made, said.get("help", "clashing"), wide);
        if (chapter == "options") paragraphs(made, said.get("help", "keyed"), wide);
    } else {
        // The chapters of text alone, each a heading and its paragraphs, taken whole from the
        // translation with their indent.
        static constexpr std::array<std::array<std::string_view, 3>, 5> texts{{{"libraries", "libraries", "shelved"},
                                                                                {"mail", "mailbox", "mailed"},
                                                                                {"sharing", "sharing", "shared"},
                                                                                {"sources", "sources", "sourced"},
                                                                                {"console", "console", "consoled"}}};

        for (const auto& [key, head, body] : texts) {
            if (key != chapter) continue;

            paragraphs(made, said.get("help", head), wide);
            paragraphs(made, said.get("help", body), wide);
        }
    }

    while (made.ends_with("\n\n")) made.pop_back();

    return made;
}

}

// The keys of the chapters of the help on this system, in the order of the table of contents.
std::vector<std::string> chapters() {
    std::vector<std::string> made;

    for (const Chapter& one : table)
        if (present(one.key)) made.emplace_back(one.key);

    return made;
}

// A chapter laid out for the width `wide` with the built-in keys, also one this system does not
// show, so its words can be checked anywhere.
std::string chapter_text(std::string_view chapter, int wide) { return written(chapter, wide, built_keyboard()); }

// The help under F1 is a dialog, not a mode. Midnight Commander's help is a centered window with
// the panels visible behind it, and that fits how it is used: one glances and goes back, rather
// than switching to another mode of work.
//
// The window is built like the options: the table of contents on the left (`Contents`, Find above
// the list of chapters, the windows of the dialogs grouped under a heading), a thin line, and one
// chapter on the right, in a viewer whose addresses are links. F1 opens it at the chapter of the
// place it was pressed in: the panels, the editor, the viewer or a dialog. The focus stays in Find,
// so letters always search; the arrows up and down choose the chapter, the page keys and Ctrl+Home
// and Ctrl+End move in it, Tab and Shift+Tab step from link to link and Enter follows the link
// stepped on. While Find holds text the list holds the chapters found, the best first, the words
// found are marked in the chapter, and Enter goes to the next of them, on into the next chapter.
// Esc clears Find first and closes the window then.
//
// Layout: `Box`, then `Frame`, then a row: the table, the line, a gap, the chapter. The `Box` is
// necessary, not decorative: the curtain sizes the box from its child's wish, and the row takes the
// whole room, so without it the window would swell to the whole screen.
//
// The size does not depend on the chapter, so the window does not jump while the chapters are
// turned: at most a hundred columns, always with a gap from the edge, and the whole height there
// is. The room is not the screen: `Modal::seat` subtracts the space for the shadow before asking
// for the wish, so the gap is measured from what we got and comes out two columns wider on screen.
//
// There is no status line. The scroll bar at the right edge shows the position instead, one truth
// about one thing rather than two, and only when the chapter does not fit.
namespace {

// The viewer of a chapter. It takes no focus, which stays in Find; the window hands it the keys
// that move in it (`pressed`) and asks it to step to a link (`linked`) or to a word found (`hit`).
// Marks of both kinds lie in it in the order of the text: links (`twa.link`) with an address, and
// the words found (`twa.found`) without one.
class Guide final : public talcite::ui::Viewer {
public:
    using Viewer::Viewer;

    // Never the focus: a click scrolls and follows links without taking it from Find.
    [[nodiscard]] bool focusable() const override { return false; }

    // Moves in the chapter as the viewer does on this key.
    bool pressed(talcite::ui::KeyEvent& what) { return Viewer::handle(what); }

    // Steps to the next link (`by` 1) or the previous one (-1), past the last one back to the
    // first; from no link stepped on, to the first one from the top of the view down, or the last
    // one above it. The words found are passed over.
    void linked(int by) {
        std::vector<std::size_t> links;

        for (std::size_t at = 0; at < marks().many(); ++at)
            if (!marks()[at].address.empty()) links.push_back(at);

        if (links.empty()) return;

        const std::optional<std::size_t> now = which();
        const std::size_t top = topmost();

        std::optional<std::size_t> next;

        if (by > 0) {
            for (const std::size_t one : links)
                if (now.has_value() ? one > *now : marks()[one].line >= top) {
                    next = one;

                    break;
                }
        } else {
            for (auto one = links.rbegin(); one != links.rend(); ++one)
                if (now.has_value() ? *one < *now : marks()[*one].line < top) {
                    next = *one;

                    break;
                }
        }

        (void)reach(next.value_or(by > 0 ? links.front() : links.back()));
    }

    // Steps to the next word found after the mark stepped on, or to the first one in the chapter
    // (`afresh`); whether there was one.
    bool hit(bool afresh) {
        const std::optional<std::size_t> now = afresh ? std::nullopt : which();

        for (std::size_t at = now.has_value() ? *now + 1 : 0; at < marks().many(); ++at)
            if (marks()[at].role == "twa.found") return reach(at);

        return false;
    }

    // Follows the link stepped on; whether there was one.
    bool follow() {
        const std::optional<std::size_t> now = which();

        if (!now.has_value() || marks()[*now].address.empty()) return false;

        followed(marks()[*now].address);

        return true;
    }
};

// The help frame with [✕] in the right corner of its top edge: the same mark as in the editor's
// windows, in the color of the edge. A click on it announces a `PickEvent`, and whoever holds the
// frame closes the window: the help, as on Esc. The mark's position is computed from the width of
// the last painting.
class Closable : public talcite::ui::Frame {
public:
    using Frame::Frame;

protected:
    // Paints the frame, then [✕] on its top edge just before the right corner, in the edge's style.
    // A frame narrower than 8 columns gets no mark.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made = Frame::paint(given, seen);

        wide_ = given.wide;

        if (given.wide < 8) return made;

        const std::u32string icon{U'[', skin().glyph("twa.editor.window.close"), U']'};

        for (int at = 0; at < 3; ++at) {
            const talcite::ui::Spot spot{given.wide - 4 + at - seen.at.x, -seen.at.y};

            if (spot.x < 0 || spot.y < 0 || spot.x >= seen.size.wide || spot.y >= seen.size.high) continue;

            made.put(spot, icon[static_cast<std::size_t>(at)], made.at(spot).style);
        }

        return made;
    }

    // A left click on [✕] announces a `PickEvent`; any other click goes to the frame.
    bool handle(talcite::ui::ClickEvent& what) override {
        const talcite::ui::Spot at = local(what.where());

        if (what.button() != talcite::ui::Mouse::left || at.y != 0 || at.x < wide_ - 4 || at.x > wide_ - 2)
            return Frame::handle(what);

        talcite::ui::PickEvent closing;

        (void)trigger(closing);

        return true;
    }

private:
    int wide_ = 0;
};

// The words of the query found in a chapter's text, as marks of the role `twa.found`, line by line.
std::vector<talcite::ui::Mark> hits_in(const std::string& text, const Query& query) {
    std::vector<talcite::ui::Mark> made;

    std::size_t line = 0;

    for (std::size_t from = 0; from <= text.size(); ++line) {
        const std::size_t end = std::min(text.find('\n', from), text.size());

        for (const Query::Stretch one : query.found(std::string_view{text}.substr(from, end - from)))
            made.push_back({line, one.from, one.upto, "twa.found"});

        from = end + 1;
    }

    return made;
}

}

struct Help::Held {
    Keyboard keys;

    std::vector<std::string> chapters;
    std::vector<std::string> texts;

    std::shared_ptr<Contents> contents;
    std::shared_ptr<Guide> guide;

    std::string shown;
    std::string found;
    int wide = 0;

    explicit Held(Keyboard given) : keys(std::move(given)) {}
};

// The help with the built-in keys, opened at `chapter` (empty or unknown: at the first one).
Help::Help(std::string_view chapter) : Help(chapter, std::make_unique<Held>(built_keyboard())) {}

// The help with the keys from the settings, opened at `chapter`.
Help::Help(std::string_view chapter, const Store& settings) : Help(chapter, std::make_unique<Held>(keyboard_of(settings))) {}

// Builds the window around the keys it holds, opened at `chapter`.
Help::Help(std::string_view chapter, std::unique_ptr<Held> held) : kept_(std::move(held)) {
    const Lang& said = Lang::instance();

    kept_->chapters = chapters();

    std::vector<Contents::Topic> topics;

    for (const std::string& one : kept_->chapters)
        topics.push_back({one, said.get("help", "titles", one), windowed(one) ? said.get("help", "titles", "windows") : std::string{}});

    kept_->contents = std::make_shared<Contents>(said.get("contents", "find"),
                                                 std::vector<std::string>{said.get("contents", "partly"), said.get("contents", "none")},
                                                 std::move(topics));

    kept_->guide = std::make_shared<Guide>(talcite::ui::ScrollShape{true, true});
    kept_->guide->role("twa.viewer");
    kept_->guide->chosen("twa.link.focus");

    // The chapter is laid out for the width beside the table, without the frame, the line, the gap
    // and the scroll bar, so it is laid out again at the first size and at every change of width:
    // only here does the window know how wide it will be. Laying it out again returns to the start
    // of the chapter, or to its first word found.
    const auto width_of = [this](talcite::ui::Size made) { return made.wide - 2 - kept_->contents->wants(made).wide - 3; };

    const talcite::ui::Box::Wish wish = [this, width_of](talcite::ui::Size room) {
        const talcite::ui::Size made{std::min(100, room.wide - 8), room.high - 2};

        if (width_of(made) != kept_->wide) composed(width_of(made));

        return made;
    };

    const auto box = std::make_shared<talcite::ui::Box>(wish);
    const auto frame = std::make_shared<Closable>(said.get("help", "title"), talcite::ui::FrameShape{talcite::ui::Border::twin});
    const auto row = std::make_shared<talcite::ui::Row>();

    row->children().add(kept_->contents);
    row->children().add(std::make_shared<Upright>());
    row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
    row->children().add(kept_->guide);

    frame->children().add(row);
    box->children().add(frame);
    children().add(box);

    const bool known = std::find(kept_->chapters.begin(), kept_->chapters.end(), chapter) != kept_->chapters.end();

    kept_->shown = known ? std::string{chapter} : kept_->chapters.front();

    composed(width_of({100, 30}));

    const std::shared_ptr<talcite::ui::Field>& field = kept_->contents->find();

    // Esc clears Find first, as in the options; a second Esc closes, like every dialog in the
    // program. The curtain does not do it itself: `Modal::handle` swallows the key, but closing
    // belongs to the caller.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        if (!kept_->found.empty()) find({});
        else close();

        return true;
    }));

    // [✕] on the frame closes just like Esc.
    keep(on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    }));

    // Typing and pasting into Find search at once.
    keep(field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
        if (kept_->contents->find()->text() != kept_->found) find(kept_->contents->find()->text());

        return false;
    }));

    keep(field->on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        if (kept_->contents->find()->text() != kept_->found) find(kept_->contents->find()->text());

        return false;
    }));

    // Enter in Find goes to the next word found while Find holds text, and follows the link stepped
    // on otherwise.
    keep(field->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        if (!kept_->found.empty()) hit();
        else (void)kept_->guide->follow();

        return true;
    }));

    // A chapter chosen on the list with the mouse or its keys shows at once, as a page in the
    // options does.
    keep(kept_->contents->list()->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        if (const std::optional<std::string> one = kept_->contents->pointed(); one && *one != kept_->shown) show(*one);

        return false;
    }));
}

Help::~Help() = default;

// The viewer of the chapter shown.
std::shared_ptr<talcite::ui::Viewer> Help::viewer() const { return kept_->guide; }

// The key of the chapter shown.
const std::string& Help::shown() const { return kept_->shown; }

// Shows a chapter and marks it on the list: from its start, or from its first word found while Find
// holds text. A chapter this system does not have changes nothing.
void Help::show(std::string_view chapter) {
    const auto found = std::find(kept_->chapters.begin(), kept_->chapters.end(), chapter);

    if (found == kept_->chapters.end()) return;

    kept_->shown = *found;
    kept_->contents->show(kept_->shown);

    kept_->guide->hold(talcite::bytes(kept_->texts[static_cast<std::size_t>(found - kept_->chapters.begin())]));

    marked();

    kept_->guide->first(0);

    if (!kept_->found.empty()) (void)kept_->guide->hit(true);
}

// The chapters the list holds now, in its order.
std::vector<std::string> Help::listed() const { return kept_->contents->listed(); }

// The text Find holds.
const std::string& Help::found() const { return kept_->found; }

// Searches all chapters for the text (`Query`): their titles, their terms (words people use for
// what a chapter tells, from the language file) and their text as the window shows it, with the
// keys of the settings in the person's language. The list holds the chapters found, the best
// first, and the best one shows with its first word found; when no chapter holds every word, those
// that hold some of them are found, and the row under Find says so. Empty text gives the whole list
// back and leaves the chapter where it is.
void Help::find(std::string text) {
    const Lang& said = Lang::instance();

    kept_->found = std::move(text);

    if (kept_->contents->find()->text() != kept_->found) kept_->contents->find()->text(kept_->found);

    if (kept_->found.empty()) {
        kept_->contents->only(std::nullopt);
        kept_->contents->note({});

        marked();

        return;
    }

    const Query query{kept_->found};

    struct Ranked {
        std::size_t at;
        Query::Score score;
    };

    std::vector<Ranked> whole;
    std::vector<Ranked> part;

    for (std::size_t at = 0; at < kept_->chapters.size() && !query.empty(); ++at) {
        const std::string& one = kept_->chapters[at];
        const Query::Score score = query.scored(said.get("help", "titles", one), said.get("terms", "help", one), kept_->texts[at]);

        if (score.matched == 0) continue;

        (score.matched == query.words() ? whole : part).push_back({at, score});
    }

    const bool partly = whole.empty();
    std::vector<Ranked>& ranked = partly ? part : whole;

    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& one, const Ranked& two) {
        if (one.score.matched != two.score.matched) return one.score.matched > two.score.matched;

        return one.score.weight > two.score.weight;
    });

    std::vector<std::string> keys;

    for (const Ranked& one : ranked) keys.push_back(kept_->chapters[one.at]);

    kept_->contents->only(keys);
    kept_->contents->note(ranked.empty() ? said.get("contents", "none") : partly ? said.get("contents", "partly") : std::string{});

    if (keys.empty()) marked();
    else show(keys.front());
}

// Lays every chapter out for the width `wide` and shows the chapter shown again.
void Help::composed(int wide) {
    kept_->wide = wide;
    kept_->texts.clear();

    for (const std::string& one : kept_->chapters) kept_->texts.push_back(written(one, wide, kept_->keys));

    show(kept_->shown);
}

// Puts the marks into the chapter shown: its links, and the words found while Find holds text.
void Help::marked() {
    const auto at = std::find(kept_->chapters.begin(), kept_->chapters.end(), kept_->shown);
    const std::string& text = kept_->texts[static_cast<std::size_t>(at - kept_->chapters.begin())];

    std::vector<talcite::ui::Mark> made = talcite::ui::addressed(text, "twa.link");

    if (!kept_->found.empty()) {
        std::vector<talcite::ui::Mark> hits = hits_in(text, Query{kept_->found});

        made.insert(made.end(), hits.begin(), hits.end());

        std::stable_sort(made.begin(), made.end(), [](const talcite::ui::Mark& one, const talcite::ui::Mark& two) {
            return one.line != two.line ? one.line < two.line : one.from < two.from;
        });
    }

    kept_->guide->marks().all(std::move(made));
}

// Enter while Find holds text: the next word found in the chapter, or the first one of the next
// chapter on the list that holds one, past the last chapter back to the first. A chapter found only
// by its title or its terms has no word to go to and is passed over.
void Help::hit() {
    if (kept_->guide->hit(false)) return;

    const std::vector<std::string> list = kept_->contents->listed();

    if (list.empty()) return;

    const Query query{kept_->found};
    const auto here = std::find(list.begin(), list.end(), kept_->shown);
    const std::size_t start = here == list.end() ? 0 : static_cast<std::size_t>(here - list.begin()) + 1;

    for (std::size_t step = 0; step < list.size(); ++step) {
        const std::string& one = list[(start + step) % list.size()];
        const auto at = std::find(kept_->chapters.begin(), kept_->chapters.end(), one);

        if (hits_in(kept_->texts[static_cast<std::size_t>(at - kept_->chapters.begin())], query).empty()) continue;

        show(one);

        return;
    }
}

// The window's own keys, whichever node of it has the focus, as long as that node lets them pass:
// the arrows up and down choose the chapter among those on the list, the page keys and Ctrl+Home
// and Ctrl+End move in the chapter, Tab and Shift+Tab step from link to link. Here, in the window's
// own handling and not in a handler on Find, so that the key ends here: past the field the window
// would move the focus with it.
bool Help::handle(talcite::ui::KeyEvent& what) {
    using talcite::ui::Code;

    const Code code = what.key().code();
    const talcite::ui::Mods mods = what.mods();

    if (mods.alt) return talcite::ui::Dialog::handle(what);

    if ((code == Code::up || code == Code::down) && !mods.ctrl && !mods.shift) {
        const std::vector<std::string> list = kept_->contents->listed();

        if (list.empty()) return true;

        const auto here = std::find(list.begin(), list.end(), kept_->shown);
        const bool down = code == Code::down;
        const int many = static_cast<int>(list.size());
        const int at = here == list.end() ? (down ? -1 : 0) : static_cast<int>(here - list.begin());

        show(list[static_cast<std::size_t>(((at + (down ? 1 : -1)) % many + many) % many)]);

        return true;
    }

    if ((code == Code::pageup || code == Code::pagedown) && !mods.ctrl && !mods.shift) {
        (void)kept_->guide->pressed(what);

        return true;
    }

    if ((code == Code::home || code == Code::end) && mods.ctrl && !mods.shift) {
        if (code == Code::home) kept_->guide->first(0);
        else kept_->guide->end();

        return true;
    }

    if (code == Code::tab && !mods.ctrl) {
        kept_->guide->linked(mods.shift ? -1 : 1);

        return true;
    }

    return talcite::ui::Dialog::handle(what);
}

}
