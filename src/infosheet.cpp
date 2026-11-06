#include "infosheet.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <variant>

#include "talcite/ascii.hpp"
#include "talcite/encoding.hpp"
#include "talcite/share.hpp"
#include "talcite/snapshot.hpp"
#include "twa/convention.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"

#include "archives.hpp"
#include "cells.hpp"
#include "matchwords.hpp"
#include "mediawords.hpp"
#include "planrows.hpp"
#include "sheets.hpp"
#include "tagged.hpp"
#include "text.hpp"

// The sheet of Info, written as lines with roles (`Facts`, then `written` into text and marks for
// the viewer). A sheet is made of sections: a rule with the section's name and a badge after it,
// then facts (a label in a column as wide as the widest label of the whole sheet, and a value) and
// free lines (drawings, lists). Every section has its own function, fed with what is known so far;
// what is not known yet says so ("counting…" with a turning glyph), and fills in later.
//
// Some things are drawn rather than said, each to scale: the frame of a video inside a 16:9
// outline (`framed`), a page of a document, the plane of a sound's sampling with the plane of a CD
// in its corner (`sampled`), bars in eighths of a cell (`barred`), a bar of the lens's states
// (`stacked`) and a small chart of decades or lengths (`sparked`). The glyphs come from the skin,
// ASCII among them; the colors from the skin's roles.
namespace twa::ui {

namespace {

// How long a rule runs after its title; the viewer cuts it at the edge of the view.
constexpr std::size_t rule_length = 160;

// The width and height of the outline a frame or a page is drawn in, in cells, and how much higher
// a cell is than wide.
constexpr int outline_wide = 28;
constexpr int outline_high = 8;
constexpr double cell_aspect = 2.05;

// The sampling plane: its size in cells, and the corner it measures to (32 bit, 192 kHz).
constexpr int plane_wide = 28;
constexpr int plane_high = 6;
constexpr double plane_rate = 192000.0;
constexpr double plane_depth = 32.0;

// How wide a line beside a poster must be for the facts of a head to stand there, the width taken
// for a room not yet laid out, and the narrowest a paragraph is laid out for.
constexpr int beside_room = 40;
constexpr int unknown_width = 80;
constexpr int shortest_paragraph = 10;

// How many actors the head of an item names.
constexpr std::size_t named_actors = 4;

// How many cells the bars of the library and the series take.
constexpr std::size_t bar_cells = 30;

// How many lines a text needs for the chart of its lengths to say anything.
constexpr std::uint64_t chart_lines = 10;

// How wide the column of track titles in an album may grow.
constexpr std::size_t title_room = 44;

// A glyph of the skin as UTF-8.
[[nodiscard]] std::string glyph(const talcite::ui::Skin& skin, std::string_view key) { return talcite::utf8::encode(skin.glyph(key)); }

// The width of a text on the screen.
[[nodiscard]] std::size_t wide_of(std::string_view text) { return static_cast<std::size_t>(std::max(0, talcite::measured(text).wide)); }

// The text padded with spaces to the width, or cut with an ellipsis when it is wider.
[[nodiscard]] std::string fitted(const std::string& text, std::size_t width) {
    const std::size_t wide = wide_of(text);

    if (wide <= width) return text + std::string(width - wide, ' ');

    std::string made;
    std::size_t at = 0;

    while (at < text.size()) {
        std::size_t next = at;
        const char32_t one = talcite::utf8::decode(text, next);
        const std::string piece = talcite::utf8::encode(one);

        if (wide_of(made + piece) + 1 > width) break;

        made += piece;
        at = next;
    }

    made += "…";

    return made + std::string(width > wide_of(made) ? width - wide_of(made) : 0, ' ');
}

// The text with spaces before it up to the width.
[[nodiscard]] std::string righted_to(const std::string& text, std::size_t width) {
    const std::size_t wide = wide_of(text);

    return wide >= width ? text : std::string(width - wide, ' ') + text;
}

// A count with the plural of the language, from a counted key.
template <typename... Keys>
[[nodiscard]] std::string many(std::uint64_t count, const Keys&... keys) {
    return filled(Lang::instance().counted(count, keys...), {cells::grouped(count)});
}

// A word of Info.
template <typename... Keys>
[[nodiscard]] const std::string& word(const Keys&... keys) {
    return Lang::instance().get("info", keys...);
}

// The full date and time in the computer's time zone, or empty for no time: in Info precision
// matters, not room in a column (`cells::instant`).
[[nodiscard]] std::string dated(std::chrono::sys_seconds when) { return when == std::chrono::sys_seconds{} ? std::string{} : cells::instant(when); }

// The permissions as in ls -l and in octal, as in MC's Info; empty when unknown.
[[nodiscard]] std::string righted(std::filesystem::perms rights) {
    using std::filesystem::perms;

    if (rights == perms::unknown) return {};

    const unsigned bits = static_cast<unsigned>(rights) & 07777u;

    constexpr const char* letters = "rwxrwxrwx";

    std::string made;

    for (int at = 0; at < 9; ++at) made += (bits & (0400u >> at)) != 0 ? letters[at] : '-';

    char octal[8] = {};

    (void)std::snprintf(octal, sizeof octal, "%04o", bits);

    return made + " (" + octal + ")";
}

// The exact size in bytes with thousands separated, and next to it the size as the panel writes it,
// unless the two are the same.
[[nodiscard]] std::string weighed(std::uintmax_t much) {
    const std::string exact = cells::grouped(much) + " B";
    const std::string brief = spoken(much);

    return brief == exact || brief == std::to_string(much) + " B" ? exact : exact + " (" + brief + ")";
}

// The attributes of a file where the system keeps no permissions (Windows): read-only, hidden and
// system, or the word for none.
[[nodiscard]] std::string attributed(const talcite::fs::Attributes& one) {
    std::vector<std::string> made;

    if (one.readonly) made.push_back(word("flag", "readonly"));
    if (one.hidden) made.push_back(word("flag", "hidden"));
    if (one.system) made.push_back(word("flag", "system"));

    if (made.empty()) return word("flag", "none");

    std::string joined_up;

    for (const std::string& each : made) joined_up += (joined_up.empty() ? "" : ", ") + each;

    return joined_up;
}

// The permissions where the system keeps them, else the attributes, each with its change when the
// thing can be changed. Windows keeps none: talcite and std::filesystem make them up there from the
// read-only attribute (everything allowed, or nothing written), and a change of them would set an
// access list the line could never show, so on Windows the attributes stand in their place.
void rights_facts(Facts& into, const talcite::fs::Entry& one, bool changing) {
#ifdef _WIN32
    constexpr bool permitted = false;
#else
    constexpr bool permitted = true;
#endif

    if (permitted && one.rights != std::filesystem::perms::unknown) {
        fact(into, word("rights"), inked(righted(one.rights)), changing ? std::vector<Change>{Change::rights} : std::vector<Change>{});

        return;
    }

    fact(into, word("attributes"), inked(attributed(one.attributes)), changing ? std::vector<Change>{Change::attributes} : std::vector<Change>{});
}

// The owner and the group, by name when known and by number otherwise.
[[nodiscard]] std::string owned(const talcite::fs::Entry& one, const std::string& owner, const std::string& group) {
    std::string made = owner.empty() && one.owner ? std::to_string(*one.owner) : owner;
    const std::string of = group.empty() && one.group ? std::to_string(*one.group) : group;

    if (!of.empty()) made += (made.empty() ? "" : " / ") + of;

    return made;
}

// "Counting…" with the turning glyph of the beat, for what is not known yet.
[[nodiscard]] Inked counting(const talcite::ui::Skin& skin, std::size_t beat) {
    Inked made;

    made.add(pending_glyph(skin, beat), "twa.state.pending");
    made.add(" " + word("counting"), "twa.info.aside");

    return made;
}

// A piece in a small framed box: HDR10, Hi-Res.
[[nodiscard]] Inked pill(const std::string& text) { return inked(" " + text + " ", "twa.info.pill"); }

// The name of a video's container, by the type the tag reader gives; empty for one it does not
// know.
[[nodiscard]] std::string container_of(const shelf::Look& one) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 8> containers{{{"video/x-matroska", "Matroska"},
                                                                                             {"video/webm", "WebM"},
                                                                                             {"video/mp4", "MP4"},
                                                                                             {"video/quicktime", "QuickTime"},
                                                                                             {"video/x-msvideo", "AVI"},
                                                                                             {"video/ogg", "Ogg"},
                                                                                             {"audio/x-matroska", "Matroska"},
                                                                                             {"audio/webm", "WebM"}}};

    if (!one.told) return {};

    for (const auto& [type, name] : containers)
        if (one.told->type == type) return std::string{name};

    return {};
}

// The languages of a video's subtitles, each once: those in the file, and those in files beside
// it.
[[nodiscard]] std::pair<std::vector<std::string>, std::vector<std::string>> subtitled(const shelf::Look& one) {
    std::vector<std::string> inside;

    if (one.told)
        for (const talcite::meta::Stream& each : one.told->streams)
            if (each.kind == talcite::meta::Stream::Kind::subtitle) {
                const std::string tongue = shelf::tongue(each.language);

                if (!tongue.empty() && std::find(inside.begin(), inside.end(), tongue) == inside.end()) inside.push_back(tongue);
            }

    std::vector<std::string> near;

    for (const std::string& each : one.beside) {
        const std::string tongue = shelf::tongue(each);

        if (!tongue.empty() && std::find(near.begin(), near.end(), tongue) == near.end()) near.push_back(tongue);
    }

    return {inside, near};
}

// The light of a picture as a pill, HDR10 or HLG; nothing for SDR.
[[nodiscard]] Inked light_of(const talcite::meta::Stream& picture) {
    if (picture.transfer == talcite::meta::Transfer::pq) return pill("HDR10");
    if (picture.transfer == talcite::meta::Transfer::hlg) return pill("HLG");

    return {};
}

// Pieces joined with the separator, the empty ones left out.
[[nodiscard]] std::string joined(const std::vector<std::string>& parts, std::string_view between = " · ") {
    std::string made;

    for (const std::string& one : parts) {
        if (one.empty()) continue;

        if (!made.empty()) made += between;

        made += one;
    }

    return made;
}

// The badge of an item's verdict: the lens's mark and a word, in the role of the mark.
[[nodiscard]] Inked verdict_badge(const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin) {
    Inked made;

    if (!judgment) return made;

    const std::string sign = sign_of(judgment->verdict);
    const std::string role = "twa.state." + sign;

    made.add(glyph(skin, role) + " " + word("verdict", sign), role);

    return made;
}

// How sure the plan is of an item, as the lens says it: a source's proposal by its confidence, a
// guess by the name's, an item in its place by its ids; nothing for the rest.
[[nodiscard]] std::optional<std::pair<Sureness, std::string>> sureness(const shelf::Item& item, const shelf::Judgment& one) {
    const Lang& said = Lang::instance();

    switch (one.verdict) {
        case shelf::Verdict::proposed:
            return std::pair{Sureness{Ground::source, one.confidence.value_or(shelf::Confidence::high)}, said.get("sources", one.source)};
        case shelf::Verdict::guessed:
            if (!one.confidence) return std::nullopt;

            return std::pair{Sureness{Ground::name, *one.confidence}, grounds(one.evidence, said)};
        case shelf::Verdict::tidy:
        case shelf::Verdict::certain: {
            const auto* ids = item.card.description.get<std::map<std::string, std::string>>(shelf::Trait::ids);

            if (ids == nullptr || ids->empty()) return std::nullopt;

            return std::pair{Sureness{Ground::source, shelf::Confidence::full}, word("from_ids")};
        }
        default: return std::nullopt;
    }
}

// The line of sureness: the meter and the level's word, in the level's role.
[[nodiscard]] Inked sure_line(const Sureness& sure, const talcite::ui::Skin& skin) {
    Inked made = metered(sure, skin, 0);

    made.add(" ");
    made.add(sure_word(sure), sure.ground == Ground::source ? std::string{"twa.meter."} + confident(sure.level) : std::string{"twa.meter.guess"});

    return made;
}

// Whether the size of a page in millimetres is a paper's, either way round, within two millimetres.
[[nodiscard]] std::string paper_of(double wide, double high) {
    constexpr std::array<std::pair<std::string_view, std::pair<double, double>>, 7> papers{{{"A3", {297, 420}},
                                                                                         {"A4", {210, 297}},
                                                                                         {"A5", {148, 210}},
                                                                                         {"A6", {105, 148}},
                                                                                         {"B5", {176, 250}},
                                                                                         {"Letter", {215.9, 279.4}},
                                                                                         {"Legal", {215.9, 355.6}}}};

    const double small = std::min(wide, high);
    const double large = std::max(wide, high);

    for (const auto& [name, size] : papers)
        if (std::abs(small - size.first) <= 2 && std::abs(large - size.second) <= 2) return std::string{name};

    return {};
}

// The key of what made a history entry, in the words of Info.
[[nodiscard]] const char* cause_key(shelf::Cause one) {
    switch (one) {
        case shelf::Cause::tidy: return "tidy";
        case shelf::Cause::undo: return "undo";
        case shelf::Cause::redo: return "redo";
        case shelf::Cause::drop: return "drop";
        case shelf::Cause::outside: return "outside";
        case shelf::Cause::sync: return "sync";
    }

    return "tidy";
}

// A field of the description by its key, without regard to case, and its text; empty when none.
[[nodiscard]] std::string field_text(const talcite::meta::Description& told, std::string_view ending) {
    for (const talcite::meta::Field& one : told.fields) {
        const std::string key = talcite::ascii::lowered(one.key);

        if (key.ends_with(ending))
            if (const auto* text = std::get_if<std::string>(&one.value)) return *text;
    }

    return {};
}

// The rows of a drawing as inked lines: each cell is a glyph and a role, and runs of one role
// become one mark.
struct Cell {
    std::string glyph = " ";
    std::string role;
};

using Grid = std::vector<std::vector<Cell>>;

// The grid as lines.
[[nodiscard]] std::vector<Inked> lined(const Grid& grid) {
    std::vector<Inked> made;

    for (const std::vector<Cell>& row : grid) {
        Inked one;

        for (const Cell& cell : row) one.add(cell.glyph, cell.role);

        made.push_back(std::move(one));
    }

    return made;
}

// Writes a label into the grid from `x` on, keeping the roles there.
void labelled(Grid& grid, int y, int x, const std::string& text, const std::string& role) {
    std::size_t at = 0;

    for (int column = x; at < text.size() && y >= 0 && y < static_cast<int>(grid.size()) && column < static_cast<int>(grid[0].size()); ++column) {
        const char32_t one = talcite::utf8::decode(text, at);

        if (column < 0) continue;

        grid[static_cast<std::size_t>(y)][static_cast<std::size_t>(column)] = Cell{talcite::utf8::encode(one), role};
    }
}

// An outline of dashes around the whole grid.
void outlined_in(Grid& grid, const talcite::ui::Skin& skin) {
    const int high = static_cast<int>(grid.size());
    const int wide = static_cast<int>(grid[0].size());

    for (int y = 0; y < high; ++y) {
        for (int x = 0; x < wide; ++x) {
            const bool top = y == 0;
            const bool bottom = y == high - 1;
            const bool left = x == 0;
            const bool right = x == wide - 1;

            std::string key;

            if ((top || bottom) && (left || right))
                key = top ? (left ? "twa.line.thin.upper.left" : "twa.line.thin.upper.right") : (left ? "twa.line.thin.lower.left" : "twa.line.thin.lower.right");
            else if (top || bottom) key = "twa.info.outline.across";
            else if (left || right) key = "twa.info.outline.upright";

            if (!key.empty()) grid[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = Cell{glyph(skin, key), "twa.info.outline"};
        }
    }
}


// The axis under the chart of line lengths, one column a bucket of `width` lengths: zero at the
// left, the longest length at the right and the length of the middle bucket in between when it
// fits with a space on both sides. A chart too narrow for both ends still names them.
[[nodiscard]] std::string axis_of(std::size_t used, std::uint64_t width, std::uint64_t longest) {
    const std::string end = std::to_string(longest);

    if (used < end.size() + 2) return "0 " + end;

    std::string made(used, ' ');

    made[0] = '0';
    made.replace(used - end.size(), end.size(), end);

    const std::size_t middle = (used - 1) / 2;
    const std::string said = std::to_string(middle * width);

    if (middle >= 2 && middle + said.size() + 1 <= used - end.size()) made.replace(middle, said.size(), said);

    return made;
}

// The text of a change's button, without its brackets: Change… for what a small window changes,
// the names of the library's own windows, and Open and Open with… for a file.
[[nodiscard]] std::string button_of(Change one) {
    switch (one) {
        case Change::recognize: return word("act", "recognize");
        case Change::card: return word("act", "card");
        case Change::open: return word("act", "open");
        case Change::open_with: return word("act", "open_with");
        default: return word("act", "change");
    }
}

}

// The sheet as text for the viewer and marks on its lines: labels padded to the widest label of
// the sheet, two spaces after them. The buttons of the facts that can be changed stand after their
// values in one column, two cells after the widest of those values, each in brackets; the buttons
// of a free line follow its text, two cells apart. Where they stand comes back with the sheet
// (`Written::chances`), in bytes of their lines. With a poster in the room, the lines that stand
// beside it (`Said::beside`) begin right of it, after a line for its margin, and what follows them
// begins under it.
Written written(const Facts& all, const Room& room) {
    std::size_t widest = 0;
    std::size_t valued = 0;

    for (const Said& one : all) {
        if (!one.fact) continue;

        widest = std::max(widest, wide_of(one.label));

        if (!one.changes.empty()) valued = std::max(valued, wide_of(one.text.text));
    }

    const std::size_t indent = static_cast<std::size_t>(text_column(room));
    const std::size_t under = static_cast<std::size_t>(poster_rows(room));

    Written made;
    std::size_t row = 0;
    bool cleared = indent == 0;

    const auto put = [&made, &row](const Inked& one) {
        for (talcite::ui::Mark mark : one.marks) {
            mark.line = row;
            made.marks.push_back(std::move(mark));
        }

        made.text += one.text;
        made.text += '\n';
        ++row;
    };

    if (!cleared && !all.empty() && all.front().beside) put(Inked{});

    for (const Said& one : all) {
        if (!cleared && !one.beside) {
            while (row < under) put(Inked{});

            cleared = true;
        }

        Inked line;

        if (one.beside && indent > 0) line.add(std::string(indent, ' '));

        if (one.fact) line.add(one.label + std::string(widest - wide_of(one.label) + 2, ' '), "twa.info.label");

        line.add(one.text);

        for (std::size_t which = 0; which < one.changes.size(); ++which) {
            if (which > 0) line.add(one.fact ? " " : "  ");
            else if (one.fact) line.add(std::string(valued - wide_of(one.text.text) + 2, ' '));
            else if (!one.text.text.empty()) line.add("  ");

            const std::size_t from = line.text.size();

            line.add("[" + button_of(one.changes[which]) + "]", "twa.info.change");

            made.chances.push_back(Chance{row, from, line.text.size(), one.changes[which]});
        }

        put(line);
    }

    while (!cleared && row < under) put(Inked{});

    return made;
}

// Whether two sheets are the same text with the same marks, so the viewer need not take it again.
bool same(const Written& one, const Written& two) {
    if (one.text != two.text || one.marks.size() != two.marks.size()) return false;

    for (std::size_t at = 0; at < one.marks.size(); ++at) {
        const talcite::ui::Mark& left = one.marks[at];
        const talcite::ui::Mark& right = two.marks[at];

        if (left.line != right.line || left.from != right.from || left.upto != right.upto || left.role != right.role || left.address != right.address)
            return false;
    }

    return true;
}

// A section's rule: an empty line before it (but before the first), the name, the badge, and the
// line on to the edge of the view.
void ruled(Facts& into, const std::string& title, const Inked& badge, const talcite::ui::Skin& skin) {
    if (!into.empty()) into.push_back(Said{});

    const std::string across = glyph(skin, "twa.info.rule");

    Inked made;

    made.add(across + " ", "twa.info.rule");
    made.add(title, "twa.info.head");

    if (!badge.text.empty()) {
        made.add("  ");
        made.add(badge);
    }

    std::string rest = " ";

    for (std::size_t one = 0; one < rule_length; ++one) rest += across;

    made.add(rest, "twa.info.rule");

    into.push_back(Said{{}, false, std::move(made)});
}

// A fact: its label and its value, and what of it can be changed; a fact without a value is no
// fact.
void fact(Facts& into, std::string label, Inked value, std::vector<Change> changes) {
    if (value.text.empty()) return;

    into.push_back(Said{std::move(label), true, std::move(value), std::move(changes)});
}

// A free line, outside the column of labels.
void line(Facts& into, Inked text) { into.push_back(Said{{}, false, std::move(text)}); }

// A free line of buttons alone, at the start of the line.
void buttons(Facts& into, std::vector<Change> changes) { into.push_back(Said{{}, false, Inked{}, std::move(changes)}); }

// A paragraph laid out word by word for the width of the room, one cell in from the edge and one
// cell short of the other, where a viewer keeps its scrollbar; a room of unknown width is taken as
// a page of 80 cells.
void paragraph(Facts& into, std::string_view text, const Room& room) {
    const int wide = std::max((room.wide > 0 ? room.wide : unknown_width) - 2, shortest_paragraph);

    for (const std::string& one : split(worded(text, wide), '\n')) line(into, inked(" " + one));
}

// The lines from `from` on stand beside the poster.
void beside_poster(Facts& into, std::size_t from) {
    for (std::size_t at = from; at < into.size(); ++at) into[at].beside = true;
}

// Whether the facts of a head fit beside its poster: there is no poster, or enough room right of
// it.
bool roomy(const Room& room) { return room.poster.wide == 0 || room.wide - text_column(room) >= beside_room; }

// A text in one role, or in none.
Inked inked(std::string_view text, const std::string& role) {
    Inked made;

    made.add(text, role);

    return made;
}

// The frame of a picture (or a page) drawn to scale: inside a dashed outline of 16:9 when
// `outlined`, as large as fits, with its label in the middle; a cell is about twice as high as
// wide.
std::vector<Inked> framed(std::uint32_t wide, std::uint32_t high, const std::string& label, bool outlined, const talcite::ui::Skin& skin) {
    Grid grid(static_cast<std::size_t>(outline_high), std::vector<Cell>(static_cast<std::size_t>(outline_wide)));

    if (wide == 0 || high == 0) return {};

    if (outlined) outlined_in(grid, skin);

    const double aspect = static_cast<double>(wide) / static_cast<double>(high);

    int frame_wide = outline_wide;
    int frame_high = static_cast<int>(std::lround(outline_wide / aspect / cell_aspect));

    if (aspect < 16.0 / 9.0) {
        frame_high = outline_high;
        frame_wide = static_cast<int>(std::lround(outline_high * cell_aspect * aspect));
    }

    frame_high = std::clamp(frame_high, 3, outline_high);
    frame_wide = std::clamp(frame_wide, 3, outline_wide);

    const int top = (outline_high - frame_high) / 2;
    const int left = (outline_wide - frame_wide) / 2;

    for (int y = top; y < top + frame_high; ++y) {
        for (int x = left; x < left + frame_wide; ++x) {
            const bool upper = y == top;
            const bool lower = y == top + frame_high - 1;
            const bool first = x == left;
            const bool last = x == left + frame_wide - 1;

            Cell cell{" ", "twa.info.inside"};

            if ((upper || lower) && (first || last))
                cell = Cell{glyph(skin, upper ? (first ? "twa.line.thin.upper.left" : "twa.line.thin.upper.right")
                                              : (first ? "twa.line.thin.lower.left" : "twa.line.thin.lower.right")),
                            "twa.info.frame"};
            else if (upper || lower) cell = Cell{glyph(skin, "twa.line.thin.across"), "twa.info.frame"};
            else if (first || last) cell = Cell{glyph(skin, "twa.line.thin.upright"), "twa.info.frame"};

            grid[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = cell;
        }
    }

    const int room = frame_wide - 2;

    if (static_cast<int>(wide_of(label)) <= room)
        labelled(grid, top + frame_high / 2, left + 1 + (room - static_cast<int>(wide_of(label))) / 2, label, "twa.info.size");

    return lined(grid);
}

// The plane of a sound's sampling to scale: across the rate, up the depth, within an outline of
// 192 kHz and 32 bit, with the plane of a CD (44.1 kHz, 16 bit) in its corner for comparison.
std::vector<Inked> sampled(std::uint32_t rate, std::uint16_t depth, const talcite::ui::Skin& skin) {
    Grid grid(static_cast<std::size_t>(plane_high), std::vector<Cell>(static_cast<std::size_t>(plane_wide)));

    if (rate == 0 || depth == 0) return {};

    outlined_in(grid, skin);

    const int inner_wide = plane_wide - 2;
    const int inner_high = plane_high - 2;
    const int file_wide = std::clamp(static_cast<int>(std::lround(inner_wide * std::min(1.0, rate / plane_rate))), 1, inner_wide);
    const int file_high = std::clamp(static_cast<int>(std::lround(inner_high * std::min(1.0, depth / plane_depth))), 1, inner_high);
    const int cd_wide = static_cast<int>(std::lround(inner_wide * 44100.0 / plane_rate));
    const int cd_high = static_cast<int>(std::lround(inner_high * 16.0 / plane_depth));
    const int floor = plane_high - 2;

    for (int y = floor - file_high + 1; y <= floor; ++y)
        for (int x = 1; x <= file_wide; ++x)
            grid[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = Cell{" ", "twa.info.sample"};

    for (int y = floor - cd_high + 1; y <= floor; ++y)
        for (int x = 1; x <= cd_wide; ++x) grid[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = Cell{" ", "twa.info.cd"};

    const std::string mine = std::to_string(depth) + "/" + pointed(std::to_string(rate / 1000) + (rate % 1000 >= 100 ? "." + std::to_string(rate % 1000 / 100) : ""));

    labelled(grid, floor - file_high + 1, 1 + std::max(cd_wide + 1, (file_wide - static_cast<int>(wide_of(mine))) / 2), mine, "twa.info.size");
    labelled(grid, floor, 1 + std::max(0, (cd_wide - 2) / 2), "CD", "twa.info.size");
    labelled(grid, 1, plane_wide - 8, "32/192", "twa.info.outline");

    return lined(grid);
}

// A drawing on the left, as wide as `left_wide`, and lines of facts on its right, two cells apart;
// the longer side sets how many lines there are.
void beside(Facts& into, const std::vector<Inked>& left, std::size_t left_wide, const std::vector<Inked>& right) {
    const std::size_t lines = std::max(left.size(), right.size());

    for (std::size_t at = 0; at < lines; ++at) {
        Inked made;

        made.add("  ");

        if (at < left.size()) {
            made.add(left[at]);
            made.add(std::string(left_wide > wide_of(left[at].text) ? left_wide - wide_of(left[at].text) : 0, ' '));
        } else {
            made.add(std::string(left_wide, ' '));
        }

        if (at < right.size()) {
            made.add("  ");
            made.add(right[at]);
        }

        line(into, std::move(made));
    }
}

// A bar of the fraction in eighths of a cell, `cells` long, in the role.
Inked barred(double fraction, std::size_t cells, const std::string& role, const talcite::ui::Skin& skin) {
    const auto eighths = static_cast<std::size_t>(std::lround(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(cells) * 8.0));

    std::string bar;

    for (std::size_t one = 0; one < eighths / 8; ++one) bar += glyph(skin, "twa.info.bar.full");

    if (eighths % 8 != 0) bar += glyph(skin, "twa.info.bar." + std::to_string(eighths % 8));

    Inked made;

    made.add(bar, role);
    made.add(std::string(cells - std::min(cells, eighths / 8 + (eighths % 8 != 0 ? 1 : 0)), ' '));

    return made;
}

// A bar of parts side by side, each in its role, as long as its share; the cells left over by
// rounding go to the parts with the largest remainders.
Inked stacked(const std::vector<std::pair<std::string, std::size_t>>& parts, std::size_t cells, const talcite::ui::Skin& skin) {
    std::size_t total = 0;

    for (const auto& [role, much] : parts) total += much;

    Inked made;

    if (total == 0) return made;

    std::vector<std::size_t> sizes;
    std::vector<std::pair<double, std::size_t>> remainders;
    std::size_t given = 0;

    for (std::size_t at = 0; at < parts.size(); ++at) {
        const double exact = static_cast<double>(parts[at].second) * static_cast<double>(cells) / static_cast<double>(total);

        sizes.push_back(static_cast<std::size_t>(exact));
        remainders.emplace_back(exact - std::floor(exact), at);
        given += sizes.back();
    }

    std::stable_sort(remainders.begin(), remainders.end(), [](const auto& one, const auto& two) { return one.first > two.first; });

    for (std::size_t at = 0; given < cells && at < remainders.size(); ++at, ++given) ++sizes[remainders[at].second];

    const std::string piece = glyph(skin, "twa.info.stack");

    for (std::size_t at = 0; at < parts.size(); ++at) {
        std::string run;

        for (std::size_t one = 0; one < sizes[at]; ++one) run += piece;

        made.add(run, parts[at].first);
    }

    return made;
}

// A small chart of the values, one cell each, in eight heights.
Inked sparked(const std::vector<std::size_t>& values, const std::string& role, const talcite::ui::Skin& skin) {
    const std::size_t most = values.empty() ? 0 : *std::max_element(values.begin(), values.end());

    std::string made;

    for (const std::size_t one : values) {
        const auto height = most == 0 ? 1 : 1 + static_cast<std::size_t>(std::lround(static_cast<double>(one) / static_cast<double>(most) * 7.0));

        made += glyph(skin, "twa.info.spark." + std::to_string(std::min<std::size_t>(height, 8)));
    }

    return inked(made, role);
}

// A running time in hours and minutes, minutes, or seconds.
std::string lasted(std::chrono::milliseconds much) {
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(much).count();
    const long long hours = seconds / 3600;
    const long long minutes = seconds / 60 % 60;

    if (hours > 0) return filled(word("lasting", "hours"), {std::to_string(hours), std::to_string(minutes)});

    if (minutes > 0) return filled(word("lasting", "minutes"), {std::to_string(minutes)});

    return filled(word("lasting", "seconds"), {std::to_string(seconds)});
}

// The proportions of a frame as a ratio to one, with two decimals.
std::string ratio_of(std::uint32_t wide, std::uint32_t high) {
    if (high == 0) return {};

    char made[16];

    (void)std::snprintf(made, sizeof made, "%.2f:1", static_cast<double>(wide) / static_cast<double>(high));

    return pointed(made);
}

// A date as PDF writes it ("D:20260302141137+01'00'") as people read it: 2026-03-02 14:11:37,
// the time as written, without the zone; the parts that are missing are left out. Anything else
// stays as it is.
std::string pdf_date(std::string_view said) {
    std::string_view digits = said;

    if (digits.starts_with("D:")) digits.remove_prefix(2);

    std::size_t many_digits = 0;

    while (many_digits < digits.size() && many_digits < 14 && std::isdigit(static_cast<unsigned char>(digits[many_digits])) != 0) ++many_digits;

    if (many_digits < 4) return std::string{said};

    std::string made{digits.substr(0, 4)};

    const auto part = [&](std::size_t at, std::string_view before) {
        if (at + 2 <= many_digits) made += std::string{before} + std::string{digits.substr(at, 2)};
    };

    part(4, "-");
    part(6, "-");
    part(8, " ");
    part(10, ":");
    part(12, ":");

    return made;
}

// The section of a file: its name, exact size, times, permissions (or attributes), owner, links and
// target; what `can` be changed has its button, and a file (or a link to one) has Open and Open
// with… on a line of their own under its name, as from the panel (the screen opens it).
void file_facts(Facts& into, const talcite::fs::Entry& one, const std::string& owner, const std::string& group, const talcite::ui::Skin& skin,
                Changeable can) {
    ruled(into, word("section", "file"), {}, skin);

    fact(into, word("name"), inked(talcite::fs::to_string(one.where.filename()), "twa.info.strong"),
         can.name ? std::vector<Change>{Change::name} : std::vector<Change>{});

    if (one.kind == talcite::fs::Kind::file || one.reach == talcite::fs::Kind::file) into.push_back(Said{{}, true, inked(" "), {Change::open, Change::open_with}});

    if (one.kind == talcite::fs::Kind::file) fact(into, word("size"), inked(weighed(one.size)));

    fact(into, word("modified"), inked(dated(one.modified)), can.time ? std::vector<Change>{Change::time} : std::vector<Change>{});
    fact(into, word("accessed"), inked(dated(one.accessed)));
    rights_facts(into, one, can.rights);
    fact(into, word("owner"), inked(owned(one, owner, group)));
    fact(into, word("links"), inked(one.links > 1 ? std::to_string(one.links) : std::string{}));

    if (one.target) fact(into, word("target"), inked(talcite::fs::to_string(*one.target)));
}

// The section of a place inside an archive, from the archive alone, without the disk: on `..` the
// archive (its name in `place`, its format, the files it holds, that it is read only), on a member
// its name, its sizes (the packed one too) and its time, and why no extraction takes it when none
// does. A file that can be taken out has Open and Open with…, which take it out first; nothing
// changes.
void archive_facts(Facts& into, const talcite::archive::Archive& archive, const std::filesystem::path& place, const talcite::fs::Entry* one,
                   const talcite::archive::Member* member, const talcite::ui::Skin& skin) {
    const Lang& said = Lang::instance();

    if (one == nullptr || member == nullptr) {
        const std::size_t many = archives::files(archive);

        ruled(into, word("section", "archive"), {}, skin);

        fact(into, word("name"), inked(talcite::fs::to_string(place.filename()), "twa.info.strong"));
        fact(into, word("packing"), inked(archives::named(archive.format())));
        fact(into, word("contents"), inked(filled(said.counted(many, "quick", "files"), {cells::grouped(many)})));
        fact(into, word("access"), inked(said.get("archive", "readonly")));

        return;
    }

    const bool file = member->kind == talcite::fs::Kind::file;

    ruled(into, word("section", file ? "file" : "folder"), {}, skin);

    fact(into, word("name"), inked(talcite::fs::to_string(one->where.filename()), "twa.info.strong"));

    if (file && member->refusal == talcite::archive::Refusal::none) into.push_back(Said{{}, true, inked(" "), {Change::open, Change::open_with}});

    if (file) {
        fact(into, word("size"), inked(weighed(member->size)));
        fact(into, word("packed"), inked(weighed(member->packed)));
    }

    fact(into, word("modified"), inked(dated(member->modified)));

    if (member->refusal != talcite::archive::Refusal::none) fact(into, word("refused"), inked(archives::refused(member->refusal)));
}

// The section of a folder: its name, its size once it is weighed, what it holds once it is read,
// its time, permissions (or attributes) and owner; what `can` be changed has its button. A `brief`
// one, a shelf item's, says its size as the panel writes it and what it holds in one line.
void folder_facts(Facts& into, const std::filesystem::path& where, const talcite::fs::Entry* one, std::optional<std::uintmax_t> weight,
                  const std::optional<FolderCount>& contents, const std::string& owner, const std::string& group, const talcite::ui::Skin& skin,
                  std::size_t beat, Changeable can, bool brief) {
    ruled(into, word("section", "folder"), {}, skin);

    const std::string name = talcite::fs::to_string(where.filename());

    fact(into, word("name"), inked(name.empty() ? talcite::fs::to_string(where) : name, "twa.info.strong"),
         can.name ? std::vector<Change>{Change::name} : std::vector<Change>{});
    const Lang& said = Lang::instance();
    const Inked held = contents ? inked(joined({filled(said.counted(contents->files, "quick", "files"), {cells::grouped(contents->files)}),
                                               filled(said.counted(contents->folders, "quick", "folders"), {cells::grouped(contents->folders)})}))
                                : counting(skin, beat);

    if (brief) {
        Inked both = weight ? inked(spoken(*weight)) : counting(skin, beat);

        both.add(" · ");
        both.add(held);

        fact(into, word("size"), both);
    } else {
        fact(into, word("size"), weight ? inked(weighed(*weight)) : counting(skin, beat));
        fact(into, word("contents"), held);
    }

    if (one == nullptr) return;

    fact(into, word("modified"), inked(dated(one->modified)), can.time ? std::vector<Change>{Change::time} : std::vector<Change>{});
    rights_facts(into, *one, can.rights);
    fact(into, word("owner"), inked(owned(*one, owner, group)));
}

// Under the name of a library item: the name is the layout's, made from what the item is, so it is
// changed through Recognize as... and the card, not by hand.
void named_by_layout(Facts& into) {
    for (auto at = into.rbegin(); at != into.rend(); ++at) {
        if (at->fact && at->label == word("name")) {
            into.insert(at.base(), Said{{}, true, inked(word("layout_named"), "twa.info.aside")});

            return;
        }
    }
}

// The head of a shelf item, beside its poster: its title, strong, with the lens's verdict after it,
// and under it in one dim line the original title, the years, the kind, the number, the running
// time and the rating. Where little stands beside the poster (`roomy`), that line breaks between
// its pieces and the verdict goes under it.
void headline(Facts& into, const shelf::Item& one, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
              const Room& room) {
    const Lang& said = Lang::instance();
    const shelf::Identity& identity = one.card.identity;
    const shelf::Nature& nature = shelf::nature(identity.kind);
    const shelf::Description& told = one.card.description;
    const std::size_t from = into.size();
    const bool wide = roomy(room);
    const Inked badge = verdict_badge(judgment, skin);

    Inked title = inked(identity.title, "twa.info.strong");

    if (wide && !badge.text.empty()) {
        title.add("  ");
        title.add(badge);
    }

    line(into, std::move(title));

    std::string original;

    if (const std::string* given = told.get<std::string>(shelf::Trait::original); given != nullptr && *given != identity.title) original = *given;

    const std::chrono::minutes* runtime = told.get<std::chrono::minutes>(shelf::Trait::runtime);
    const std::string* rated = told.get<std::string>(shelf::Trait::rated);

    std::vector<std::string> pieces;

    for (std::string& each : std::vector<std::string>{original, shelf::yeared(identity.years, nature.ranged), said.get("kind", std::string{nature.name}),
                                                     identity.number ? "#" + std::to_string(*identity.number) : std::string{},
                                                     runtime != nullptr && runtime->count() > 0 ? lasted(*runtime) : std::string{},
                                                     rated != nullptr ? *rated : std::string{}})
        if (!each.empty()) pieces.push_back(std::move(each));

    if (wide) {
        line(into, inked(joined(pieces), "twa.info.aside"));
    } else {
        const std::size_t room_left = static_cast<std::size_t>(std::max(room.wide - text_column(room) - 1, 1));
        std::string piece_line;

        for (const std::string& each : pieces) {
            if (!piece_line.empty() && wide_of(piece_line + " · " + each) > room_left) {
                line(into, inked(piece_line, "twa.info.aside"));
                piece_line.clear();
            }

            piece_line = joined({piece_line, each});
        }

        if (!piece_line.empty()) line(into, inked(piece_line, "twa.info.aside"));

        if (!badge.text.empty()) line(into, badge);
    }

    beside_poster(into, from);
}

// A shelf item: its head (`headline`), then what it is (genres, director, the first actors, the
// premiere), how sure the plan is of it, its ids, which description files it has and what it is
// made of; a `changeable` item ends with Recognize as... and its card. All of it stands beside the
// poster when there is room there (`roomy`), else in a section of its own under the poster.
void item_facts(Facts& into, const shelf::Item& one, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
                bool changeable, const Room& room) {
    const Lang& said = Lang::instance();
    const shelf::Description& told = one.card.description;

    headline(into, one, judgment, skin, room);

    const bool wide = roomy(room);
    const std::size_t from = into.size();

    if (!wide) ruled(into, word("section", "item"), {}, skin);

    // Each group of facts after an empty line, when it says anything; the first one under the rule
    // of a narrow head comes without it.
    bool first = !wide;

    const auto grouped = [&into, &first](std::size_t since) {
        if (into.size() == since) return;

        if (!first) into.insert(into.begin() + static_cast<std::ptrdiff_t>(since), Said{});

        first = false;
    };

    std::size_t since = into.size();

    if (const auto* genres = told.get<std::vector<std::string>>(shelf::Trait::genre); genres != nullptr)
        fact(into, said.get("card", "trait", "genre"), inked(joined(*genres)));

    if (const auto* directors = told.get<std::vector<std::string>>(shelf::Trait::director); directors != nullptr)
        fact(into, said.get("card", "trait", "director"), inked(joined(*directors, ", ")));

    if (const auto* cast = told.get<std::vector<shelf::Actor>>(shelf::Trait::cast); cast != nullptr) {
        std::vector<std::string> names;

        for (const shelf::Actor& actor : *cast) {
            if (names.size() == named_actors) break;

            names.push_back(actor.name);
        }

        fact(into, word("section", "cast"), inked(joined(names, ", ")));
    }

    if (const auto* day = told.get<std::chrono::year_month_day>(shelf::Trait::premiered); day != nullptr)
        fact(into, said.get("card", "trait", "premiered"), inked(shelf::texted(shelf::Value{*day})));

    grouped(since);
    since = into.size();

    if (judgment) {
        if (const auto sure = sureness(one, *judgment)) {
            fact(into, word("sure"), sure_line(sure->first, skin));

            if (!sure->second.empty()) fact(into, {}, inked(sure->second, "twa.info.aside"));
        }
    }

    if (const auto* ids = told.get<std::map<std::string, std::string>>(shelf::Trait::ids); ids != nullptr && !ids->empty()) {
        std::vector<std::string> parts;

        for (const auto& [key, value] : *ids) parts.push_back(key + " " + value);

        fact(into, word("ids"), inked(joined(parts)));
    }

    const auto had = [&skin](bool held, const std::string& what) {
        Inked made;

        made.add(what + " ");
        made.add(glyph(skin, held ? "twa.info.yes" : "twa.info.no"), held ? "twa.info.yes" : "twa.info.no");

        return made;
    };

    Inked described = had(!one.nfo.empty(), word("nfo"));

    described.add(" · ");
    described.add(had(!one.poster.empty(), word("poster")));
    described.add(" · ");
    described.add(had(!one.fanart.empty(), word("fanart")));

    fact(into, word("described"), described);
    fact(into, word("made"), inked(composition(one)));
    grouped(since);

    if (changeable) {
        since = into.size();
        buttons(into, {Change::recognize, Change::card});
        grouped(since);
    }

    if (wide) beside_poster(into, from);
}

// The plot of a shelf item in a section of its own, as a paragraph for the width of the room; its
// outline when the card has no plot, and no section when it has neither.
void plot_facts(Facts& into, const shelf::Item& one, const talcite::ui::Skin& skin, const Room& room) {
    const shelf::Description& told = one.card.description;
    const std::string* plot = told.get<std::string>(shelf::Trait::plot);

    if (plot == nullptr || plot->empty()) plot = told.get<std::string>(shelf::Trait::outline);

    if (plot == nullptr || plot->empty()) return;

    ruled(into, word("section", "plot"), {}, skin);
    paragraph(into, *plot, room);
}

// The section of a video's picture: the frame to scale and beside it its size, proportions,
// codec, depth and light, running time and rate, and the container; the badge is its rung.
void picture_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin) {
    const talcite::meta::Stream* picture = shelf::picture_of(one);

    if (picture == nullptr) return;

    const std::optional<std::string> rung = shelf::rung(*picture);

    ruled(into, word("section", "picture"), inked(rung.value_or(std::string{}), "twa.info.badge"), skin);

    const std::uint32_t wide = picture->width.value_or(0);
    const std::uint32_t high = picture->height.value_or(0);
    const std::string times = glyph(skin, "twa.info.times");

    std::vector<Inked> facts;

    facts.push_back(inked(word("frame"), "twa.info.aside"));

    if (wide > 0 && high > 0) {
        facts.push_back(inked(filled(word("pixels"), {std::to_string(wide) + " " + times + " " + std::to_string(high)}), "twa.info.strong"));

        const double aspect = static_cast<double>(wide) / static_cast<double>(high);
        const char* kind = aspect >= 2.0 ? "cinema" : aspect >= 1.6 ? "wide" : "screen";

        Inked shape = inked(ratio_of(wide, high), "twa.info.strong");

        shape.add(" · " + word("aspect", kind), "twa.info.aside");
        facts.push_back(std::move(shape));
    }

    facts.push_back(Inked{});

    Inked coded = inked(joined({codec_name(picture->codec), picture->depth ? filled(Lang::instance().get("clash", "bit"), {std::to_string(*picture->depth)}) : std::string{}}));

    coded.add(" · ");

    if (const Inked light = light_of(*picture); !light.text.empty()) coded.add(light);
    else coded.add("SDR");

    facts.push_back(std::move(coded));

    const std::optional<std::chrono::milliseconds> length = shelf::lasting(one);
    const std::optional<std::uint64_t> pace = shelf::pace_of(one);

    facts.push_back(inked(joined({length ? lasted(*length) : std::string{}, pace ? paced(*pace) : std::string{}})));

    if (const std::string box = container_of(one); !box.empty()) facts.push_back(inked(box, "twa.info.aside"));

    if (wide > 0 && high > 0) beside(into, framed(wide, high, std::to_string(wide) + " " + times + " " + std::to_string(high), true, skin),
                                     static_cast<std::size_t>(outline_wide), facts);
    else
        for (Inked& each : facts) line(into, std::move(each));
}

// The section of a video's sound: each track with its number, codec and layout, language and name.
void sound_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin) {
    const std::vector<const talcite::meta::Stream*> voices = shelf::voices_of(one);

    if (voices.empty()) return;

    ruled(into, word("section", "sound"), {}, skin);

    std::size_t number = 0;

    for (const talcite::meta::Stream* voice : voices) {
        Inked made;

        made.add(righted_to(std::to_string(++number), 2) + "  ", "twa.info.aside");
        made.add(fitted(joined({codec_name(voice->codec), voice->channels ? channels_of(*voice->channels) : std::string{}}, " "), 18));
        made.add(fitted(shelf::tongue(voice->language), 5), "twa.info.strong");
        made.add(voice->name, "twa.info.aside");

        line(into, std::move(made));
    }
}

// The section of a video's subtitles: the languages in the file and in files beside it.
void subtitle_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin) {
    const auto [inside, near] = subtitled(one);

    if (inside.empty() && near.empty()) return;

    ruled(into, word("section", "subtitles"), {}, skin);

    fact(into, word("inside"), inked(joined(inside)));
    fact(into, word("beside"), inked(joined(near)));
}

// The file of a shelf item's content in one section of a few lines: its name with its size, its
// container and its running time; then the picture (size, proportions, codec and depth, rate), the
// sounds and the subtitles, a line each. The badge is the picture's rung with its light.
void content_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin) {
    const talcite::meta::Stream* picture = shelf::picture_of(one);

    if (picture == nullptr) return;

    Inked badge = inked(shelf::rung(*picture).value_or(std::string{}), "twa.info.badge");

    if (const Inked light = light_of(*picture); !light.text.empty()) {
        if (!badge.text.empty()) badge.add(" · ");

        badge.add(light);
    }

    ruled(into, word("section", "file"), badge, skin);

    const std::optional<std::chrono::milliseconds> length = shelf::lasting(one);
    const std::optional<std::uint64_t> pace = shelf::pace_of(one);

    Inked named = inked(talcite::fs::to_string(one.name.filename()), "twa.info.strong");

    if (const std::string about = joined({one.size > 0 ? spoken(one.size) : std::string{}, container_of(one), length ? lasted(*length) : std::string{}});
        !about.empty())
        named.add("   " + about, "twa.info.aside");

    line(into, std::move(named));

    const std::uint32_t wide = picture->width.value_or(0);
    const std::uint32_t high = picture->height.value_or(0);

    std::vector<std::string> shown;

    if (wide > 0 && high > 0) {
        const double aspect = static_cast<double>(wide) / static_cast<double>(high);
        const char* kind = aspect >= 2.0 ? "cinema" : aspect >= 1.6 ? "wide" : "screen";

        shown.push_back(std::to_string(wide) + " " + glyph(skin, "twa.info.times") + " " + std::to_string(high));
        shown.push_back(ratio_of(wide, high) + " " + word("aspect", kind));
    }

    shown.push_back(joined({codec_name(picture->codec), picture->depth ? filled(Lang::instance().get("clash", "bit"), {std::to_string(*picture->depth)}) : std::string{}}, " "));
    shown.push_back(pace ? paced(*pace) : std::string{});

    fact(into, word("section", "picture"), inked(joined(shown)));

    Inked sounds;

    for (const talcite::meta::Stream* voice : shelf::voices_of(one)) {
        if (!sounds.text.empty()) sounds.add(" · ");

        sounds.add(joined({codec_name(voice->codec), voice->channels ? channels_of(*voice->channels) : std::string{}, shelf::tongue(voice->language)}, " "));

        if (!voice->name.empty()) sounds.add(" " + voice->name, "twa.info.aside");
    }

    fact(into, word("section", "sound"), sounds);

    const auto [inside, near] = subtitled(one);

    fact(into, word("section", "subtitles"),
         inked(joined({inside.empty() ? std::string{} : filled(word("subtitled", "inside"), {joined(inside, ", ")}),
                       near.empty() ? std::string{} : filled(word("subtitled", "beside"), {joined(near, ", ")})})));
}

// The sections of a piece of music: what it is from its tags (title, artists, album with its year,
// track and disc, genres; for a shelf item also the lens's verdict and how sure it is), and how it
// sounds, with its sampling plane drawn to scale; a reader that says nothing of the sound leaves
// that section out.
void track_facts(Facts& into, const shelf::Look& one, const std::optional<shelf::Judgment>& judgment, bool shelved,
                 const talcite::ui::Skin& skin) {
    if (!one.told) return;

    const Lang& said = Lang::instance();
    const talcite::meta::Description& told = *one.told;
    const shelf::Tagged tags = shelf::tags_of(told);

    ruled(into, word("section", "track"), shelved ? verdict_badge(judgment, skin) : Inked{}, skin);

    fact(into, word("titled"), inked(tags.title.empty() ? talcite::fs::to_string(one.name.stem()) : tags.title, "twa.info.strong"));
    fact(into, word("artist"), inked(joined(tags.artists, ", ")));

    std::string album = tags.album;

    if (const std::optional<int> year = tags.released ? tags.released : tags.original; year && !album.empty())
        album += " · " + std::to_string(*year);

    fact(into, said.get("sound", "album"), inked(album));

    std::vector<std::string> place;

    if (tags.track) place.push_back(tags.tracks ? filled(word("of"), {std::to_string(*tags.track), std::to_string(*tags.tracks)}) : std::to_string(*tags.track));

    if (tags.disc)
        place.push_back(filled(word("disc"), {tags.discs ? filled(word("of"), {std::to_string(*tags.disc), std::to_string(*tags.discs)})
                                                         : std::to_string(*tags.disc)}));

    fact(into, said.get("sound", "track"), inked(joined(place)));
    fact(into, said.get("card", "trait", "genre"), inked(joined(tags.genres, ", ")));

    const talcite::meta::Properties& sound = told.properties;
    const std::string codec = told.streams.empty() ? std::string{} : told.streams.front().codec;
    const std::optional<std::chrono::milliseconds> length = sound.duration ? sound.duration : tags.duration;
    const std::string track_gain = field_text(told, "replaygain_track_gain");
    const std::string album_gain = field_text(told, "replaygain_album_gain");

    if (!sound.rate && !sound.depth && !sound.channels && !sound.bitrate && !length && codec.empty() && track_gain.empty() && album_gain.empty())
        return;

    std::string badge;

    if (sound.rate && sound.depth) badge = std::to_string(*sound.depth) + "/" + pointed(std::to_string(*sound.rate / 1000) + (*sound.rate % 1000 >= 100 ? "." + std::to_string(*sound.rate % 1000 / 100) : ""));

    ruled(into, word("section", "sound"), inked(badge, "twa.info.badge"), skin);

    std::vector<Inked> facts;

    if (sound.rate || sound.depth) facts.push_back(inked(word("sampling"), "twa.info.aside"));

    if (sound.rate || sound.depth)
        facts.push_back(inked(joined({sound.depth ? filled(said.get("clash", "bit"), {std::to_string(*sound.depth)}) : std::string{},
                                      sound.rate ? rated(*sound.rate) : std::string{}}),
                              "twa.info.strong"));

    Inked kind;

    if ((sound.rate && *sound.rate > 48000) || (sound.depth && *sound.depth > 16)) {
        kind.add(pill(word("hires")));
        kind.add(" ");
    }

    if (!codec.empty()) kind.add(said.get("clash", shelf::lossless(codec) ? "lossless" : "lossy"), "twa.info.aside");

    facts.push_back(std::move(kind));
    facts.push_back(inked(joined({codec_name(codec), sound.channels ? channels_of(*sound.channels) : std::string{}})));
    facts.push_back(inked(joined({length ? lasted(*length) : std::string{}, sound.bitrate ? paced(*sound.bitrate) : std::string{}})));

    if (!track_gain.empty() || !album_gain.empty()) facts.push_back(inked("ReplayGain " + joined({track_gain, album_gain}), "twa.info.aside"));

    if (sound.rate && sound.depth) {
        beside(into, sampled(*sound.rate, *sound.depth, skin), static_cast<std::size_t>(plane_wide), facts);
        line(into, inked("  " + word("plane"), "twa.info.aside"));
    } else {
        for (Inked& each : facts)
            if (!each.text.empty()) line(into, std::move(each));
    }
}

// The section of an album: its tracks in order with their running times, the one pointed at
// marked; the badge is how many there are, how long (when any running time is known) and how large
// together. While the tracks are still being read, the badge turns.
void album_facts(Facts& into, const std::vector<Song>& songs, const std::filesystem::path& current, bool complete,
                 const talcite::ui::Skin& skin, std::size_t beat) {
    if (songs.size() < 2) return;

    std::chrono::milliseconds total{};
    bool timed = false;
    std::uintmax_t bytes = 0;

    for (const Song& one : songs) {
        if (one.length) {
            total += *one.length;
            timed = true;
        }

        bytes += one.size;
    }

    Inked badge = inked(joined({many(songs.size(), "info", "tracks"), timed ? lasted(total) : std::string{}, spoken(bytes)}), "twa.info.aside");

    if (!complete) {
        badge.add(" ");
        badge.add(pending_glyph(skin, beat), "twa.state.pending");
    }

    ruled(into, word("section", "album"), badge, skin);

    std::size_t widest = 0;

    for (const Song& one : songs) widest = std::max(widest, std::min(title_room, wide_of(one.title)));

    const std::size_t digits = std::to_string(songs.size()).size();
    std::size_t number = 0;

    for (const Song& one : songs) {
        const bool here = one.where == current;
        const std::string role = here ? "twa.info.badge" : std::string{};

        Inked made;

        made.add(here ? glyph(skin, "twa.info.pointer") : " ", "twa.info.badge");
        made.add(righted_to(std::to_string(++number), digits + 1) + "  ", here ? role : std::string{"twa.info.aside"});
        made.add(fitted(one.title, widest), role);
        made.add(righted_to(one.length ? clocked(*one.length) : std::string{}, 8), here ? role : std::string{"twa.info.aside"});

        line(into, std::move(made));
    }
}

// The sections of a PDF document: what it is (its information dictionary, its version on the
// badge), its pages with the most common size drawn to scale, and what it holds (text or a scan,
// fonts, a form). An encrypted document says only that it is.
void document_facts(Facts& into, const talcite::meta::Description& told, const talcite::ui::Skin& skin) {
    if (!told.document) return;

    const talcite::meta::Document& document = *told.document;
    const Inked version = inked(document.version.empty() ? std::string{"PDF"} : "PDF " + document.version, "twa.info.badge");

    ruled(into, word("section", "document"), version, skin);

    if (document.encrypted) {
        fact(into, word("protection"), inked(word("encrypted"), "twa.info.warn"));

        return;
    }

    const auto field = [&told](std::string_view key) {
        for (const talcite::meta::Field& one : told.fields)
            if (one.scheme == talcite::meta::Scheme::pdf && one.key == key)
                if (const auto* text = std::get_if<std::string>(&one.value)) return *text;

        return std::string{};
    };

    fact(into, word("titled"), inked(field("Title"), "twa.info.strong"));
    fact(into, word("subject"), inked(field("Subject")));
    fact(into, word("author"), inked(field("Author")));
    fact(into, word("keywords"), inked(field("Keywords")));
    fact(into, word("creator"), inked(field("Creator")));
    fact(into, word("producer"), inked(field("Producer")));

    if (const std::string made = field("CreationDate"); !made.empty()) fact(into, word("created"), inked(pdf_date(made)));
    if (const std::string changed = field("ModDate"); !changed.empty()) fact(into, word("changed"), inked(pdf_date(changed)));

    ruled(into, word("section", "pages"), inked(cells::grouped(document.pages), "twa.info.badge"), skin);

    const talcite::meta::Sheet* most = nullptr;

    for (const talcite::meta::Sheet& one : document.sheets)
        if (most == nullptr || one.pages > most->pages) most = &one;

    std::vector<Inked> facts;

    if (most != nullptr) {
        const double wide_mm = most->width * 25.4 / 72.0;
        const double high_mm = most->height * 25.4 / 72.0;
        const std::string times = glyph(skin, "twa.info.times");
        const std::string millimetres = std::to_string(std::lround(wide_mm)) + " " + times + " " + std::to_string(std::lround(high_mm)) + " mm";

        facts.push_back(inked(word("sheet"), "twa.info.aside"));
        facts.push_back(inked(joined({paper_of(wide_mm, high_mm), millimetres}), "twa.info.strong"));

        const char* turned = std::abs(wide_mm - high_mm) < 2 ? "square" : wide_mm > high_mm ? "landscape" : "portrait";

        facts.push_back(inked(joined({word("orientation", turned), document.sheets.size() == 1 ? word("alike") : many(document.sheets.size(), "info", "sizes")}),
                              "twa.info.aside"));
    }

    facts.push_back(Inked{});
    facts.push_back(inked(many(document.pages, "info", "pages_count")));

    if (document.bookmarks > 0) facts.push_back(inked(many(document.bookmarks, "info", "bookmarks")));
    if (document.links > 0) facts.push_back(inked(many(document.links, "info", "links_count")));

    if (most != nullptr) {
        const std::string label = std::to_string(std::lround(most->width * 25.4 / 72.0)) + glyph(skin, "twa.info.times") +
                                  std::to_string(std::lround(most->height * 25.4 / 72.0));

        beside(into,
               framed(static_cast<std::uint32_t>(std::lround(most->width * 10)), static_cast<std::uint32_t>(std::lround(most->height * 10)), label,
                      false, skin),
               static_cast<std::size_t>(outline_wide), facts);
    } else {
        for (Inked& each : facts) line(into, std::move(each));
    }

    ruled(into, word("section", "content"), {}, skin);

    Inked text = inked(filled(word("texted"), {cells::grouped(document.with_text), cells::grouped(document.pages)}));

    if (document.pages > 0 && document.with_text == 0) text.add(" · " + word("scan"), "twa.info.warn");

    fact(into, word("text"), text);

    if (document.fonts == 0) fact(into, word("fonts"), inked(word("none"), "twa.info.aside"));
    else if (document.embedded == document.fonts) fact(into, word("fonts"), inked(filled(word("embedded_all"), {cells::grouped(document.fonts)})));
    else if (document.embedded == 0) fact(into, word("fonts"), inked(filled(word("embedded_none"), {cells::grouped(document.fonts)}), "twa.info.warn"));
    else fact(into, word("fonts"), inked(filled(word("embedded_some"), {cells::grouped(document.fonts), cells::grouped(document.embedded)})));

    fact(into, word("form"), inked(word(document.form ? "yes" : "no")));
}

// The sections of a text file: how it is written (coding, ends of lines, the end of the file),
// how much it holds, which characters outside ASCII, its longest line and tabs; then how long its
// lines are, as a small chart.
void prose_facts(Facts& into, const Prose& one, const talcite::ui::Skin& skin) {
    static constexpr std::array<std::string_view, 5> codings{"ascii", "utf8", "utf16le", "utf16be", "eight"};

    const std::string coding = word("coding", std::string{codings[static_cast<std::size_t>(one.coding)]});

    Inked badge = inked(coding, "twa.info.badge");

    if (one.cut) badge.add(" · " + filled(word("cut"), {spoken(most_read)}), "twa.info.aside");

    ruled(into, word("section", "text"), badge, skin);

    fact(into, word("coding_label"), inked(joined({coding, one.coding == Coding::utf16le || one.coding == Coding::utf16be ? std::string{}
                                                            : word(one.marked ? "marked" : "unmarked")})));

    const std::size_t kinds = (one.crlf > 0 ? 1 : 0) + (one.lf > 0 ? 1 : 0) + (one.cr > 0 ? 1 : 0);

    if (kinds > 1) {
        Inked mixed;

        mixed.add("! ", "twa.state.clashing");
        mixed.add(word("mixed"), "twa.info.warn");

        fact(into, word("endings"), mixed);

        std::vector<std::string> counts;

        if (one.crlf > 0) counts.push_back("CRLF " + glyph(skin, "twa.info.times") + cells::grouped(one.crlf));
        if (one.lf > 0) counts.push_back("LF " + glyph(skin, "twa.info.times") + cells::grouped(one.lf));
        if (one.cr > 0) counts.push_back("CR " + glyph(skin, "twa.info.times") + cells::grouped(one.cr));

        std::string said = joined(counts);

        if (one.switched) said += " " + filled(word("since"), {cells::grouped(*one.switched)});

        fact(into, {}, inked(said, "twa.info.aside"));
    } else if (kinds == 1) {
        fact(into, word("endings"), inked(one.crlf > 0 ? "CRLF (Windows)" : one.lf > 0 ? "LF (Unix)" : "CR"));
    }

    if (one.lines > 0) fact(into, word("end"), inked(word(one.ended ? "terminated" : "unterminated"), one.ended ? std::string{} : "twa.info.warn"));

    Inked lines = inked(cells::grouped(one.lines));

    if (one.empty > 0) lines.add(" · " + filled(word("empty"), {cells::grouped(one.empty)}), "twa.info.aside");

    fact(into, word("lines"), lines);
    fact(into, word("words"), inked(cells::grouped(one.words)));

    Inked characters = inked(cells::grouped(one.characters));

    if (one.characters != one.bytes) characters.add(" · " + filled(word("bytes"), {cells::grouped(one.bytes)}), "twa.info.aside");

    fact(into, word("characters"), characters);

    if (one.foreign > 0) {
        Inked foreign = inked(cells::grouped(one.foreign));

        std::string letters;

        for (const char32_t each : one.letters) letters += (letters.empty() ? "" : " ") + talcite::utf8::encode(each);

        if (!letters.empty()) foreign.add(" · " + letters, "twa.info.aside");

        fact(into, word("foreign"), foreign);
    }

    if (one.lines > 0) {
        Inked longest = inked(many(one.measure.longest, "info", "chars"));

        longest.add(" · " + filled(word("line_at"), {cells::grouped(one.measure.longest_at)}), "twa.info.aside");

        fact(into, word("longest"), longest);
    }

    fact(into, word("tabs"), inked(one.tabs == 0 ? word("none") : cells::grouped(one.tabs)));

    if (one.lines < chart_lines || one.measure.longest == 0) return;

    constexpr std::size_t buckets = 20;

    const std::uint64_t longest = std::min<std::uint64_t>(one.measure.longest, most_length);
    const std::uint64_t width = (longest + buckets) / buckets;
    const std::size_t used = static_cast<std::size_t>(longest / width) + 1;

    std::vector<std::size_t> counts(used, 0);

    for (std::uint64_t length = 0; length <= longest; ++length)
        counts[static_cast<std::size_t>(length / width)] += static_cast<std::size_t>(one.measure.lengths[length]);

    ruled(into, word("section", "lengths"), {}, skin);

    fact(into, {}, sparked(counts, "twa.info.bar", skin));
    fact(into, {}, inked(axis_of(used, width, longest), "twa.info.aside"));

    const std::size_t top = static_cast<std::size_t>(std::max_element(counts.begin(), counts.end()) - counts.begin());
    const std::uint64_t from = top * width;
    const std::uint64_t upto = std::min(longest, (top + 1) * width - 1);
    const std::string span = from == upto ? std::to_string(from) : std::to_string(from) + "–" + std::to_string(upto);

    fact(into, {}, inked(filled(word("mostly"), {filled(Lang::instance().counted(upto, "info", "chars"), {span})}), "twa.info.aside"));
}

namespace {

// The free space of a volume in words, and a bar of what is taken with its share; nothing for a
// volume whose size is not known.
[[nodiscard]] std::pair<std::string, Inked> spaced(const talcite::fs::Volume& volume, const talcite::ui::Skin& skin) {
    if (volume.space.total == 0) return {};

    const std::uintmax_t percent = std::min<std::uintmax_t>(100, volume.space.free / std::max<std::uintmax_t>(1, volume.space.total / 100));

    Inked bar = barred(1.0 - static_cast<double>(volume.space.free) / static_cast<double>(volume.space.total), bar_cells,
                       percent < 10 ? "twa.info.warn" : "twa.info.bar", skin);

    bar.add("  " + filled(word("taken"), {std::to_string(100 - percent)}), "twa.info.aside");

    return {filled(word("space"), {spoken(volume.space.free), spoken(volume.space.total), std::to_string(percent)}), std::move(bar)};
}

// The volume of a shelf item in two lines: where it lies (the share, else the volume with its
// label), its file system and its free space; then the bar of what is taken.
void brief_volume(Facts& into, const std::string& share, const std::optional<talcite::fs::Volume>& volume, const talcite::ui::Skin& skin) {
    std::string named = share;

    if (named.empty() && volume) {
        named = talcite::fs::to_string(volume->where);

        if (!volume->label.empty()) named += " (" + volume->label + ")";
    }

    if (!volume) {
        line(into, inked(named));

        return;
    }

    const auto [free, bar] = spaced(*volume, skin);

    Inked made = inked(named);

    if (const std::string rest = joined({volume->format, free}); !rest.empty()) made.add(" · " + rest, "twa.info.aside");

    line(into, std::move(made));

    if (!bar.text.empty()) line(into, bar);
}

}

// The section of the volume: the share the path lies on, the volume with its label, the file
// system, and the free space with a bar of what is taken; a `brief` one, a shelf item's, says it
// in two lines (`brief_volume`).
void volume_facts(Facts& into, const std::filesystem::path& where, const std::optional<talcite::fs::Volume>& volume,
                  const talcite::ui::Skin& skin, bool brief) {
    const auto share = talcite::fs::shared(where);

    if (!share && !volume) return;

    ruled(into, word("section", "volume"), {}, skin);

    if (brief) {
        brief_volume(into, share ? talcite::fs::written(talcite::fs::Share{share->server, share->name, {}, {}}) : std::string{}, volume, skin);

        return;
    }

    if (share) fact(into, word("share"), inked(talcite::fs::written(talcite::fs::Share{share->server, share->name, {}, {}})));

    if (!volume) return;

    std::string named = talcite::fs::to_string(volume->where);

    if (!volume->label.empty()) named += " (" + volume->label + ")";

    fact(into, word("volume"), inked(named));
    fact(into, word("format"), inked(volume->format));

    const auto [free, bar] = spaced(*volume, skin);

    if (free.empty()) return;

    fact(into, word("free"), inked(free));
    fact(into, {}, bar);
}

// The sections of a series: its seasons with a dot for every episode, two columns of them for many
// seasons; then the pictures of the episodes by rung and proportion, counted one file after
// another.
void episode_facts(Facts& into, const std::vector<shelf::Episode>& episodes, const Pictures& pictures, const talcite::ui::Skin& skin,
                   std::size_t beat) {
    if (episodes.empty()) return;

    std::map<int, std::size_t> seasons;
    std::size_t loose = 0;

    for (const shelf::Episode& one : episodes) {
        if (one.identity.parent && one.identity.parent->number) ++seasons[*one.identity.parent->number];
        else ++loose;
    }

    ruled(into, word("section", "episodes"),
          inked(joined({many(seasons.size(), "info", "seasons"), many(episodes.size(), "info", "episodes")}), "twa.info.aside"), skin);

    std::size_t most = 0;

    for (const auto& [season, count] : seasons) most = std::max(most, count);

    const std::size_t dots = std::min<std::size_t>(most, 15);
    const std::string dot = glyph(skin, "twa.info.dot");

    std::vector<Inked> cells_of;

    for (const auto& [season, count] : seasons) {
        Inked made;
        std::string row;

        for (std::size_t one = 0; one < std::min(count, dots); ++one) row += dot;

        char name[8];

        (void)std::snprintf(name, sizeof name, "S%02d ", season);

        made.add(name, "twa.info.aside");
        made.add(row, "twa.info.dot");
        made.add(std::string(dots - std::min(count, dots), ' ') + righted_to(std::to_string(count), 4), "twa.info.strong");

        cells_of.push_back(std::move(made));
    }

    const std::size_t half = cells_of.size() > 7 ? (cells_of.size() + 1) / 2 : cells_of.size();

    for (std::size_t at = 0; at < half; ++at) {
        Inked made;

        made.add(" ");
        made.add(cells_of[at]);

        if (at + half < cells_of.size()) {
            made.add("    ");
            made.add(cells_of[at + half]);
        }

        line(into, std::move(made));
    }

    if (loose > 0) line(into, inked(" " + filled(word("unseasoned"), {std::to_string(loose)}), "twa.info.aside"));

    if (pictures.total == 0 || (pictures.looked == pictures.total && pictures.rungs.empty())) return;

    Inked badge = inked(many(pictures.total, "info", "files"), "twa.info.aside");

    if (pictures.looked < pictures.total) {
        badge = Inked{};
        badge.add(pending_glyph(skin, beat), "twa.state.pending");
        badge.add(" " + filled(word("of"), {cells::grouped(pictures.looked), cells::grouped(pictures.total)}), "twa.info.aside");
    }

    ruled(into, word("section", "picture"), badge, skin);

    std::size_t top = 0;

    for (const auto& [rung, count] : pictures.rungs) top = std::max(top, count);

    std::vector<std::pair<std::string, std::size_t>> rungs(pictures.rungs.begin(), pictures.rungs.end());

    std::sort(rungs.begin(), rungs.end(), [](const auto& one, const auto& two) { return std::stoi(one.first) > std::stoi(two.first); });

    for (const auto& [rung, count] : rungs) {
        Inked made = inked(fitted(rung, 7));

        made.add(barred(top == 0 ? 0.0 : static_cast<double>(count) / static_cast<double>(top), bar_cells, "twa.info.bar", skin));
        made.add(righted_to(cells::grouped(count), 7), "twa.info.strong");

        line(into, std::move(made));
    }

    std::vector<std::pair<std::string, std::size_t>> aspects(pictures.aspects.begin(), pictures.aspects.end());

    std::sort(aspects.begin(), aspects.end(), [](const auto& one, const auto& two) { return one.second > two.second; });

    if (aspects.size() > 3) aspects.resize(3);

    std::vector<std::string> parts;

    for (const auto& [aspect, count] : aspects) parts.push_back(pointed(aspect) + " " + glyph(skin, "twa.info.times") + cells::grouped(count));

    fact(into, word("aspects"), inked(joined(parts)));
}

// The sections of a library's root: what it holds (items of every kind, seasons and episodes), how
// the lens judges them, how many have their description and poster, ids, the history; then the
// pictures of all its videos, counted one file after another; the running time (in hours and
// minutes under a day, beyond that in whole hours and days) and the decades; and the average size
// of a film and of an episode. The badge is the library's layout.
void library_facts(Facts& into, const Census& census, const shelf::Library& library, const talcite::ui::Skin& skin, std::size_t beat) {
    const Lang& said = Lang::instance();

    ruled(into, word("section", "library"), inked(said.get("layout", std::string{shelf::convention(library.layout).name}), "twa.info.badge"), skin);

    if (!census.listed) {
        fact(into, word("items"), counting(skin, beat));

        return;
    }

    std::vector<std::string> kinds;

    for (const auto& [kind, count] : census.kinds)
        if (kind != shelf::Kind::episode && kind != shelf::Kind::season) kinds.push_back(many(count, "info", "kinds", std::string{shelf::nature(kind).name}));

    Inked items = inked(cells::grouped(census.items), "twa.info.strong");

    if (!kinds.empty()) items.add(" · " + joined(kinds));

    fact(into, word("items"), items);

    std::vector<std::string> inner;

    if (census.seasons > 0) inner.push_back(many(census.seasons, "info", "seasons"));

    if (const auto episodes = census.kinds.find(shelf::Kind::episode); episodes != census.kinds.end())
        inner.push_back(many(episodes->second, "info", "episodes"));

    if (!inner.empty()) fact(into, {}, inked(joined(inner), "twa.info.aside"));

    if (!census.verdicts.empty()) {
        std::map<std::string, std::size_t> signs;

        for (const auto& [verdict, count] : census.verdicts) signs[sign_of(verdict)] += count;

        static constexpr std::array<std::string_view, 6> order{"tidy", "certain", "proposed", "doubtful", "clashing", "unknown"};

        std::vector<std::pair<std::string, std::size_t>> parts;
        Inked legend;

        for (const std::string_view sign : order) {
            const auto found = signs.find(std::string{sign});

            if (found == signs.end() || found->second == 0) continue;

            const std::string role = "twa.state." + std::string{sign};

            parts.emplace_back(role, found->second);

            if (!legend.text.empty()) legend.add("  ");

            legend.add(glyph(skin, role) + " " + cells::grouped(found->second), role);
        }

        fact(into, word("state"), stacked(parts, 40, skin));
        fact(into, {}, legend);
    }

    if (census.items > 0) {
        Inked described = inked(word("nfo") + " ", "twa.info.aside");

        described.add(barred(static_cast<double>(census.nfo) / static_cast<double>(census.items), 10, "twa.info.bar", skin));
        described.add(" " + cells::grouped(census.nfo) + "  ");
        described.add(word("poster") + " ", "twa.info.aside");
        described.add(barred(static_cast<double>(census.posters) / static_cast<double>(census.items), 10, "twa.info.bar", skin));
        described.add(" " + cells::grouped(census.posters));

        fact(into, word("described"), described);
        fact(into, word("ids"), inked(filled(word("identified"), {cells::grouped(census.identified), cells::grouped(census.items)})));
    }

    if (census.entries) {
        std::vector<std::string> parts{many(*census.entries, "info", "entries")};

        if (census.last && census.last_cause)
            parts.push_back(filled(word("last"), {dated(*census.last).substr(0, 10), word("cause", cause_key(*census.last_cause))}));

        fact(into, word("history"), inked(joined(parts)));
    }

    const Pictures& pictures = census.pictures;

    if (pictures.total > 0 && !(pictures.looked == pictures.total && pictures.rungs.empty())) {
        Inked badge = inked(many(pictures.total, "info", "files"), "twa.info.aside");

        if (pictures.looked < pictures.total) {
            badge = Inked{};
            badge.add(pending_glyph(skin, beat), "twa.state.pending");
            badge.add(" " + filled(word("of"), {cells::grouped(pictures.looked), cells::grouped(pictures.total)}), "twa.info.aside");
        }

        ruled(into, word("section", "picture"), badge, skin);

        std::size_t top = 0;

        for (const auto& [rung, count] : pictures.rungs) top = std::max(top, count);

        std::vector<std::pair<std::string, std::size_t>> rungs(pictures.rungs.begin(), pictures.rungs.end());

        std::sort(rungs.begin(), rungs.end(), [](const auto& one, const auto& two) { return std::stoi(one.first) > std::stoi(two.first); });

        for (const auto& [rung, count] : rungs) {
            Inked made = inked(fitted(rung, 7));

            made.add(barred(top == 0 ? 0.0 : static_cast<double>(count) / static_cast<double>(top), bar_cells, "twa.info.bar", skin));
            made.add(righted_to(cells::grouped(count), 7), "twa.info.strong");

            line(into, std::move(made));
        }

        if (pictures.pq > 0 || pictures.hlg > 0)
            fact(into, "HDR", inked(joined({pictures.pq > 0 ? cells::grouped(pictures.pq) + " PQ" : std::string{},
                                           pictures.hlg > 0 ? cells::grouped(pictures.hlg) + " HLG" : std::string{}})));

        std::vector<std::pair<std::string, std::size_t>> aspects(pictures.aspects.begin(), pictures.aspects.end());

        std::sort(aspects.begin(), aspects.end(), [](const auto& one, const auto& two) { return one.second > two.second; });

        if (aspects.size() > 3) aspects.resize(3);

        std::vector<std::string> parts;

        for (const auto& [aspect, count] : aspects) parts.push_back(pointed(aspect) + " " + glyph(skin, "twa.info.times") + cells::grouped(count));

        fact(into, word("aspects"), inked(joined(parts)));
    }

    if (pictures.lasting.count() > 0 || !census.decades.empty()) {
        ruled(into, word("section", "times"), {}, skin);

        if (pictures.lasting.count() > 0) {
            const auto hours = std::chrono::duration_cast<std::chrono::hours>(pictures.lasting).count();

            Inked total = inked(hours >= 24 ? filled(word("hours"), {cells::grouped(static_cast<std::uintmax_t>(hours))}) : lasted(pictures.lasting),
                                "twa.info.strong");

            if (hours >= 24) total.add("  " + many(static_cast<std::uint64_t>(hours / 24), "info", "days"), "twa.info.aside");

            fact(into, word("total"), total);
        }

        if (!census.decades.empty()) {
            const int first = census.decades.begin()->first;
            const int last = census.decades.rbegin()->first;

            std::vector<std::size_t> values;

            for (int decade = first; decade <= last; decade += 10) {
                const auto found = census.decades.find(decade);

                values.push_back(found == census.decades.end() ? 0 : found->second);
            }

            Inked years = inked(std::to_string(first) + " ", "twa.info.aside");

            years.add(sparked(values, "twa.info.bar", skin));
            years.add(" " + std::to_string(last + 9), "twa.info.aside");

            fact(into, word("years"), years);

            const auto best = std::max_element(census.decades.begin(), census.decades.end(),
                                               [](const auto& one, const auto& two) { return one.second < two.second; });

            fact(into, {}, inked(filled(word("decade"), {std::to_string(best->first), std::to_string(best->first + 9)}), "twa.info.aside"));
        }
    }

    std::vector<std::string> averages;

    for (const auto& [kind, count] : census.sized)
        if (count > 0) averages.push_back(filled(word("each", std::string{shelf::nature(kind).name}), {spoken(census.bytes.at(kind) / count)}));

    if (!averages.empty()) {
        ruled(into, word("section", "room"), {}, skin);

        fact(into, word("average"), inked(joined(averages)));
    }
}

}
