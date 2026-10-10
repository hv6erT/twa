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
#include "talcite/frame.hpp"
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

namespace {

// A line of the list: the key is written in the code, its description in the translation. F5, Alt+.
// and Ctrl+R are names of keys, not sentences; there is nothing in them to translate, and in the
// language file they would only be one more place where they could drift apart from what the
// program really reads. The hint column of the File menu does the same. The exception is twa's own
// shortcuts (`owned`): they depend on the language, so they live in it, but the key handling reads
// them from the same entry, so they cannot drift apart.
struct Said {
    const char* press;
    const char* key;
};

// Keys listed here must work: the list leads to actions and does not announce intentions, just like
// the menu.
constexpr std::array<Said, 10> board{{{"F1", "self"},
                                      {"F2", "menu"},
                                      {"F3", "view"},
                                      {"F4", "edit"},
                                      {"F5", "copy"},
                                      {"F6", "move"},
                                      {"F7", "mkdir"},
                                      {"F8", "delete"},
                                      {"F9", "pull"},
                                      {"F10", "quit"}}};

constexpr std::array<Said, 15> panel{{{"Tab", "other"},
                                      {"Enter", "enter"},
                                      {"Insert Ctrl+T", "mark"},
                                      {"Shift+↑ ↓ PgUp PgDn", "range"},
                                      {"Ctrl+A", "all"},
                                      {"Ctrl+C Ctrl+X X", "clip"},
                                      {"Ctrl+V Ctrl+X V", "paste"},
                                      {"+  -  *", "group"},
                                      {"a-z 0-9", "seek"},
                                      {"Backspace", "back"},
                                      {"Esc", "stop"},
                                      {"Ctrl+R", "rescan"},
                                      {"Alt+.", "hidden"},
                                      {"Alt+↑ Alt+↓", "trail"},
                                      {"Alt+F1 Alt+F2", "computer"}}};

constexpr std::array<Said, 5> menus{{{"F9", "bar"},
                                     {"← →", "sides"},
                                     {"↓", "drop"},
                                     {"a-z", "letter"},
                                     {"Esc", "close"}}};

// Chapters for dialogs: F1 in the plan, candidates, card and options dialogs opens help right at
// that dialog's chapter. The keys are the ones the dialog really takes, as above.
constexpr std::array<Said, 6> planned{{{"↑ ↓", "walk"},
                                       {"PgUp PgDn", "leaf"},
                                       {"→ ←", "unfold"},
                                       {"Space", "tick"},
                                       {"Enter", "choose"},
                                       {"Esc", "shut"}}};

constexpr std::array<Said, 5> chosen{{{"↑ ↓", "walk"},
                                      {"Enter", "take"},
                                      {"Tab", "aside"},
                                      {"Shift+Tab", "back_aside"},
                                      {"Esc", "shut"}}};

constexpr std::array<Said, 3> carded{{{"Tab", "aside"}, {"Shift+Tab", "back_aside"}, {"Esc", "shut"}}};

constexpr std::array<Said, 5> optioned{{{"a-z", "sift"},
                                        {"↑ ↓", "flip"},
                                        {"Tab", "aside"},
                                        {"Ctrl+D", "restore"},
                                        {"Esc", "unsift"}}};

// A line ready to be written out. The key is a string because not all of them are in the code: twa's
// own shortcuts come from `Lang` and depend on the language.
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

// Adds twa's own shortcuts to the list, from the same entry the key handling reads, and only when
// they can be read: the list leads to actions, and a malformed entry starts none.
void owned(std::vector<Line>& into, const Lang& said) {
    const std::array<std::pair<const char*, const char*>, 5> entries{{{"command", "card"},
                                                                    {"command", "tidy"},
                                                                    {"command", "undo"},
                                                                    {"command", "redo"},
                                                                    {"panel", "destination"}}};

    for (const auto& [section, item] : entries)
        if (std::string shown = key_shown(said.get(section, item, "shortcut")); !shown.empty())
            into.push_back({std::move(shown), item});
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

        used += talcite::width(talcite::utf8::decode(line, at));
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
Text help_text(int wide) {
    const Lang& said = Lang::instance();

    std::vector<Line> panels = lined(panel);

    owned(panels, said);

    const std::vector<Line> keys = lined(board);
    const std::vector<Line> bar = lined(menus);
    const std::vector<Line> plan = lined(planned);
    const std::vector<Line> candidates = lined(chosen);
    const std::vector<Line> card = lined(carded);
    const std::vector<Line> options = lined(optioned);

    const int column = widest({keys, panels, bar, plan, candidates, card, options});

    std::string made;
    Text text;

    listed(made, said, said.get("help", "board"), keys, column, wide);
    listed(made, said, said.get("help", "panel"), panels, column, wide);
    listed(made, said, said.get("help", "menus"), bar, column, wide);

    for (const auto& [chapter, lines] : {std::pair{"plan", &plan}, std::pair{"candidates", &candidates},
                                        std::pair{"card", &card}, std::pair{"options", &options}}) {
        text.chapters.emplace_back(chapter, lines_in(made));

        listed(made, said, said.get("help", "chapter", chapter), *lines, column, wide);
    }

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
// Help has chapters for dialogs and opens at the given one (`section`): F1 in the plan dialog puts
// it at "Plan window". There is one list; only its first line on screen changes.
namespace {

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

// Builds the help dialog, opened at the chapter `section` (empty or unknown: at the start).
Help::Help(std::string_view section) : viewer_(std::make_shared<talcite::ui::Viewer>(talcite::ui::ScrollShape{true, true})) {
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

    composed(77);

    frame->children().add(viewer_);
    box->children().add(frame);
    children().add(box);

    // Esc closes, like every dialog in the program. The curtain does not do it itself: `Modal::handle`
    // swallows the key, but closing belongs to the caller, because only it knows whether there is
    // something to abandon.
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        close();

        return true;
    });

    // [✕] on the frame closes just like Esc.
    (void)on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    });
}

// Lays the help text out for the width `wide`. A window opened with F1 from another dialog stands
// at that dialog's chapter; an unknown chapter means the start.
void Help::composed(int wide) {
    wide_ = wide;

    Text text = help_text(wide);

    viewer_->hold(std::move(text.bytes));

    for (const auto& [chapter, line] : text.chapters)
        if (chapter == section_) viewer_->first(line);
}

}
