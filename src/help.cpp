#include "twa/help.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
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
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"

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

constexpr std::array<Mixed, 32> panel{{{"Tab", {{}, "other"}},
                                       {"Enter", {{}, "enter"}},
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

constexpr std::array<Said, 4> clashed{{{"↑ ↓ Tab", "stops"}, {"Enter", "press"}, {"a-z", "letter"}, {"Esc", "unclash"}}};

constexpr std::array<Said, 8> optioned{{{"a-z", "sift"},
                                        {"↑ ↓", "flip"},
                                        {"← →", "turn"},
                                        {"Tab", "aside"},
                                        {"Ctrl+D", "restore"},
                                        {"Enter", "picks"},
                                        {"Ctrl+↑ ↓", "moves"},
                                        {"Esc", "unsift"}}};

// A line ready to be written out: the keys as shown and the description's key in the translation.
struct Line {
    std::string press;
    const char* key;
};

// The lines of a fixed table, ready to be written out.
template <std::size_t Many>
std::vector<Line> lined(const std::array<Said, Many>& from) {
    std::vector<Line> made;

    for (const Said one : from) made.push_back({one.press, one.key});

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

    if (!press.empty()) into.push_back({std::move(press), one.key});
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
        if (one.press != nullptr) made.push_back({one.press, one.acted.key});
        else acted(made, one.acted, keys);
    }

    return made;
}

// The menu bar's lines: the key that opens it, then the fixed keys inside it.
std::vector<Line> menued(const Shortcuts& keys) {
    std::vector<Line> made;

    acted(made, {{Act::pull}, "bar"}, keys);

    for (const Said one : menus) made.push_back({one.press, one.key});

    return made;
}

// The width of the key column is computed, not fixed: the widest key in the whole list sets the
// indent of the descriptions. A fixed constant would break at the first longer key, and it has to
// be measured anyway, because Alt+↑ is six bytes and four cells on screen: `measured` knows the
// difference, size() does not.
int widest(const std::vector<std::vector<Line>>& all) {
    int most = 0;

    for (const std::vector<Line>& some : all)
        for (const Line& one : some) most = std::max(most, talcite::measured(one.press).wide);

    return most;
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

// Writes a section of the key list: its heading, then each key padded to `column` and followed by
// its translated description, wrapped to `wide`.
void listed(std::string& into, const Lang& said, const std::string& head, const std::vector<Line>& from, int column,
            int wide) {
    into += head;
    into += "\n\n";

    for (const Line& one : from) {
        std::string line = "  ";

        line += one.press;

        for (int at = talcite::measured(one.press).wide; at < column; ++at) line += ' ';

        line += "  ";
        line += said.get("help", one.key);

        wrapped(into, line, column + 4, wide);
    }

    into += '\n';
}

// Writes a translated paragraph: each line wraps under its own indent.
void paragraphs(std::string& into, std::string_view text, int wide) {
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);

        const int indent = static_cast<int>(line.find_first_not_of(' ') == std::string_view::npos ? 0 : line.find_first_not_of(' '));

        wrapped(into, line, indent, wide);

        if (end == std::string_view::npos) break;

        text.remove_prefix(end + 1);
    }
}

// The help text and the lines where the dialog chapters start.
struct Text {
    talcite::Bytes bytes;
    std::vector<std::pair<std::string, std::size_t>> chapters;
};

// The number of lines written so far, which is the line a chapter added next starts on.
std::size_t lines_in(const std::string& made) { return static_cast<std::size_t>(std::count(made.begin(), made.end(), '\n')); }

// The whole help text laid out for the width `wide`, with the starting line of every chapter.
Text help_text(int wide, const Shortcuts& shortcuts) {
    const Lang& said = Lang::instance();

    const std::vector<Line> panels = paneled(shortcuts);
    const std::vector<Line> keys = barred(shortcuts);
    const std::vector<Line> bar = menued(shortcuts);
    const std::vector<Line> plan = lined(planned);
    const std::vector<Line> candidates = lined(chosen);
    const std::vector<Line> card = lined(carded);
    const std::vector<Line> clash = lined(clashed);
    const std::vector<Line> options = lined(optioned);

    const int column = widest({keys, panels, bar, plan, candidates, card, clash, options});

    std::string made;
    Text text;

    listed(made, said, said.get("help", "board"), keys, column, wide);
    listed(made, said, said.get("help", "panel"), panels, column, wide);
    listed(made, said, said.get("help", "menus"), bar, column, wide);

    for (const auto& [chapter, lines] : {std::pair{"plan", &plan}, std::pair{"candidates", &candidates},
                                        std::pair{"card", &card}, std::pair{"clash", &clash}, std::pair{"options", &options}}) {
        text.chapters.emplace_back(chapter, lines_in(made));

        listed(made, said, said.get("help", "chapter", chapter), *lines, column, wide);

        // The plan chapter ends with how the window goes from the sources' answers to the result,
        // what its groups and confidence words mean, and the two cases of a drop: the headings
        // name a group, while the keys alone do not say why an item waits.
        if (std::string_view{chapter} == "plan") {
            paragraphs(made, said.get("help", "planned"), wide);
            made += '\n';
        }

        // The candidates chapter ends with what the window shows and when it fetches it, and with
        // the links the search field takes.
        if (std::string_view{chapter} == "candidates") {
            paragraphs(made, said.get("help", "candidated"), wide);
            made += '\n';
        }

        // The clash chapter ends with what the window compares, what each choice does where, the
        // second step with the names, and what the rest row decides for the clashes that follow.
        if (std::string_view{chapter} == "clash") {
            paragraphs(made, said.get("help", "clashing"), wide);
            made += '\n';
        }
    }

    // The options chapter ends with how keys are written on the Shortcuts page, which the page
    // itself only points to: a paragraph of rules above the fields would push them down at once.
    paragraphs(made, said.get("help", "keyed"), wide);
    made += '\n';

    // The chapter "The terminal under the panels": the one shell, the keys of a running command,
    // the whole screen, the walk with the panel and the choice of the shell; from the translation,
    // with the keys from the settings.
    text.chapters.emplace_back("terminal", lines_in(made));

    paragraphs(made, said.get("help", "shell"), wide);
    made += '\n';
    paragraphs(made,
               filled(said.get("help", "shelled"),
                      {shortcuts.shown(Act::terminal), shortcuts.shown(Act::lend), shortcuts.shown(Act::terminal)}),
               wide);
    made += '\n';

    // The Libraries chapter: what a library is and where it lives, founding one and the choices of
    // its window, its own settings against those new libraries start with, and the two ways of
    // removing it; from the translation. The library windows open the help here with F1.
    text.chapters.emplace_back("libraries", lines_in(made));

    paragraphs(made, said.get("help", "libraries"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "shelved"), wide);
    made += '\n';

    // The Mailboxes chapter: what a mailbox is, its kinds and modes, and the consent dialog; taken
    // whole from the translation, like the sources below.
    text.chapters.emplace_back("mail", lines_in(made));

    paragraphs(made, said.get("help", "mailbox"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "mailed"), wide);
    made += '\n';

    // The Sharing chapter: the invitation with a code, addresses, the lists on both sides; from the
    // translation.
    text.chapters.emplace_back("sharing", lines_in(made));

    paragraphs(made, said.get("help", "sharing"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "shared"), wide);
    made += '\n';

    // The chapter "The old Windows console": the raster font, the switch to TrueType done by talcite,
    // and what to choose when that fails; from the translation.
    text.chapters.emplace_back("console", lines_in(made));

    paragraphs(made, said.get("help", "console"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "consoled"), wide);
    made += '\n';

    // The chapter "Metadata sources": where tidying up takes titles from, how to get a key, and the
    // sentence the TMDB terms require. The text is in the translation whole, with its indent.
    text.chapters.emplace_back("sources", lines_in(made));

    paragraphs(made, said.get("help", "sources"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "sourced"), wide);

    text.bytes = talcite::bytes(made);

    return text;
}

}

// The key list under F1 is a dialog, not a mode. Midnight Commander's help is a centered window with
// the panels visible behind it, and that fits how it is used: one glances and goes back, rather than
// switching to another mode of work.
//
// Layout: `Box`, then `Frame`, then `Viewer`. The `Box` is necessary, not decorative: the curtain
// sizes the box from its child's wish, and `Page::wants` returns the whole room, so without it the
// window would swell to the whole screen and the frame would change nothing.
//
// The size is computed, not fixed: at most eighty columns, always with a gap from the edge. MC has
// its own computation from COLS; ours is simpler, because we take the whole height there is. The
// list has thirty-odd lines, so the more is visible, the less scrolling.
//
// The room is not the screen: `Modal::seat` subtracts the space for the shadow before asking for the
// wish, so the gap is measured from what we got and comes out two columns wider on screen.
//
// There is no status line. The scroll bar at the right edge shows the position instead, one truth
// about one thing rather than two, and only when the list does not fit (`needed`).
//
// Help has chapters for dialogs and opens at the given one (`section`): F1 in the plan window puts
// it at "Plan window". There is one list; only its first line on screen changes.
namespace {

// The viewer of the help, in which the addresses of the text are links (`talcite::ui::addressed`):
// Tab and Shift+Tab step from link to link, the way they step from field to field in a window, past
// the last one back to the first, and Enter follows the link stepped on (`Page::handle`). Taking
// Tab here keeps it from the window, whose only field the viewer is anyway.
class Guide final : public talcite::ui::Viewer {
public:
    using Viewer::Viewer;

protected:
    using Viewer::handle;

    // Steps to the next link on Tab and to the previous one on Shift+Tab; any other key as in any
    // viewer.
    bool handle(talcite::ui::KeyEvent& what) override {
        if (what.key().code() != talcite::ui::Code::tab || what.mods().ctrl || what.mods().alt) return Viewer::handle(what);

        if (marks().empty()) return true;

        const int by = what.mods().shift ? -1 : 1;

        if (!step(by)) (void)reach(by > 0 ? 0 : marks().many() - 1);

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

}

// Builds the help dialog, opened at the chapter `section` (empty or unknown: at the start), with the
// keys of the panel screen from `shortcuts`.
Help::Help(std::string_view section, Shortcuts shortcuts)
    : shortcuts_(std::move(shortcuts)), viewer_(std::make_shared<Guide>(talcite::ui::ScrollShape{true, true})) {
    const Lang& said = Lang::instance();

    section_ = std::string{section};

    // The text is laid out for the width inside the window (without the frame and the scroll bar),
    // so it is laid out again at the first size and at every change of width: only here does the
    // window know how wide it will be. Laying it out again returns to the start of the chapter.
    const talcite::ui::Box::Wish wish = [this](talcite::ui::Size room) {
        const talcite::ui::Size made{std::min(80, room.wide - 8), room.high - 2};

        if (made.wide - 3 != wide_) composed(made.wide - 3);

        return made;
    };

    const auto box = std::make_shared<talcite::ui::Box>(wish);

    const auto frame = std::make_shared<Closable>(said.get("help", "title"), talcite::ui::FrameShape{talcite::ui::Border::twin});

    viewer_->role("twa.viewer");
    viewer_->chosen("twa.link.focus");

    composed(77);

    frame->children().add(viewer_);
    box->children().add(frame);
    children().add(box);

    // Esc closes, like every dialog in the program. The curtain does not do it itself: `Modal::handle`
    // swallows the key, but closing belongs to the caller, because only it knows whether there is
    // something to abandon.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        close();

        return true;
    }));

    // [✕] on the frame closes just like Esc.
    keep(on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    }));
}

// Lays the help text out for the width `wide`, with its addresses as links. A window opened with F1
// from another dialog stands at that dialog's chapter; an unknown chapter means the start.
void Help::composed(int wide) {
    wide_ = wide;

    Text text = help_text(wide, shortcuts_);

    std::vector<talcite::ui::Mark> links = talcite::ui::addressed(talcite::text(text.bytes), "twa.link");

    viewer_->hold(std::move(text.bytes));
    viewer_->marks().all(std::move(links));

    for (const auto& [chapter, line] : text.chapters)
        if (chapter == section_) viewer_->first(line);
}

}
