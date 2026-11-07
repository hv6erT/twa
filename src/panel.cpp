#include "twa/panel.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "talcite/collate.hpp"
#include "talcite/encoding.hpp"
#include "talcite/footed.hpp"
#include "talcite/fs.hpp"
#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/skin.hpp"
#include "twa/event.hpp"
#include "twa/layout.hpp"
#include "twa/lang.hpp"
#include "twa/shortcuts.hpp"
#include "archives.hpp"
#include "cells.hpp"
#include "journal.hpp"
#include "meter.hpp"
#include "names.hpp"
#include "planrows.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::fs::Entry;
using talcite::fs::Kind;

// The beat of what turns in the panel (`Panel::paced`): a tenth of a second, as in Info and the
// plan window.
constexpr std::chrono::milliseconds pacing{100};

// A button that does not take the focus: the one at the end of the status line while the quick
// filter lasts (`Panel::widen`) or a reading (`Panel::reading`). A click on it must leave the
// focus in the table, where the typed letters go, and where the focus comes back to after the
// Filter window; a focused button would keep it, and lose it when it leaves the status line.
class Aside final : public talcite::ui::Button {
public:
    using talcite::ui::Button::Button;

protected:
    // Never the focus.
    [[nodiscard]] bool takes_focus() const override { return false; }
};

// How urgent a verdict of the lens is, the most urgent first: collision, waiting for the person
// (a guess, a choice, a copy, another version, a doubt), unknown, proposed by a source, certain,
// tidy. A row with several items takes the most urgent one, and the order by state follows it.
int urgency(shelf::Verdict one) {
    switch (one) {
        case shelf::Verdict::clashing: return 0;
        case shelf::Verdict::guessed:
        case shelf::Verdict::choosing:
        case shelf::Verdict::copy:
        case shelf::Verdict::version:
        case shelf::Verdict::doubted: return 1;
        case shelf::Verdict::unknown: return 2;
        case shelf::Verdict::proposed: return 3;
        case shelf::Verdict::certain: return 4;
        case shelf::Verdict::tidy: return 5;
    }

    return 5;
}

// The values of the entries of one directory for an order by the card, by name, computed by the
// panel before the sort (`Panel::ordered`), since only the panel knows the items and the lens.
class Faces final : public Facets {
public:
    // The value of the entry with this name.
    void put(std::string name, Facet one) { held_.insert_or_assign(std::move(name), std::move(one)); }

    // The value of an entry; an entry the panel gave nothing for is no item.
    [[nodiscard]] Facet faceted(const Entry& one, Order) const override {
        const auto found = held_.find(talcite::fs::to_string(one.where.filename()));

        return found == held_.end() ? Facet{} : found->second;
    }

private:
    std::unordered_map<std::string, Facet> held_;
};

// Two bounds as the footer says them, in the unit given (`unit`, years have none): "1980–1989",
// "from 1980", "to 1989"; "100–120 min", "from 100 min".
std::string bounded(const Bounds& one, const auto& unit) {
    const Lang& said = Lang::instance();

    if (one.from && one.upto) return unit(std::to_string(*one.from) + "–" + std::to_string(*one.upto));

    if (one.from) return filled(said.get("panel", "sifted", "since"), {unit(std::to_string(*one.from))});

    return filled(said.get("panel", "sifted", "until"), {unit(std::to_string(*one.upto))});
}

// What the filter lets through, for the footer: how many of how many, the name patterns, and on a
// shelf what it asks the card, the marks kept as their glyphs, the genres, the years, the running
// time and the age rating. Empty without a filter that applies here (`Panel::filtered`).
std::string summed(const Panel& one) {
    if (!one.filtered()) return {};

    const Lang& said = Lang::instance();
    const Filter& how = one.filter();

    std::vector<std::string> parts{filled(said.get("panel", "sifted", "count"), {std::to_string(one.tally().shown), std::to_string(one.tally().of)})};

    if (!how.pattern.empty()) parts.push_back(how.pattern);

    if (one.shelved()) {
        if (!how.dropped.empty()) {
            std::string kept;

            for (const auto& [mark, word] : mark_words())
                if (!how.dropped.contains(mark)) talcite::utf8::encode(one.sign(std::string{"twa.state."} + word), kept);

            parts.push_back(kept);
        }

        if (!how.genres.empty()) parts.push_back(joined(how.genres));

        const auto plain = [](const std::string& number) { return number; };
        const auto timed = [&said](const std::string& number) { return filled(said.get("panel", "sifted", "minutes"), {number}); };

        if (how.years.from || how.years.upto) parts.push_back(bounded(how.years, plain));
        if (how.minutes.from || how.minutes.upto) parts.push_back(bounded(how.minutes, timed));
        if (!how.rated.empty()) parts.push_back(how.rated);
    }

    std::string made;

    for (const std::string& part : parts) made += (made.empty() ? "" : " · ") + part;

    return made;
}

// The bottom edge of the frame, as in Midnight Commander (display_total_marked_size): "1,234 in 3
// files" in the middle when something is marked, empty when nothing is. Directories count as
// entries with a size of zero. A filter adds what it lets through (`summed`) after the marks; a
// click on the edge opens its window (`Panel::handle`).
void footed(Panel& one, std::size_t many, std::uintmax_t much) {
    std::string said;

    if (many > 0) {
        said = Lang::instance().counted(many, "panel", "marked");

        for (const std::string& with : {cells::grouped(much), std::to_string(many)}) {
            const std::size_t at = said.find("{}");

            if (at != std::string::npos) said.replace(at, 2, with);
        }
    }

    if (const std::string sifted = summed(one); !sifted.empty()) said += (said.empty() ? "" : " · ") + sifted;

    one.footer(said);
}

// Hidden files pass only when they were asked for. `..` is subject neither to this nor to the
// filter: going up is not part of the directory's content.
bool shown(const Entry& one, bool hidden) { return hidden || !one.attributes.hidden; }

// What a shelf item is, by its identity, for the status line: "Movie · 1995", "Series ·
// 2001-2004", "Episode S01E05". The kind comes from `Lang`, the rest from the identity: the number
// when there is a parent, the years when known, the bare kind when neither is.
std::string identified(const shelf::Identity& who) {
    const Lang& said = Lang::instance();
    const std::string kind = said.get("kind", shelf::nature(who.kind).name);

    if (who.kind == shelf::Kind::season && who.number == 0) return said.get("shelf", "specials");

    // An episode is told by its code, as in the file name: "Episode S01E05", and a double one by
    // S01E05-E06.
    if (who.kind == shelf::Kind::episode && who.number.has_value() && who.parent != nullptr &&
        who.parent->number.has_value())
        return filled(said.get("shelf", "numbered"), {kind, shelf::coded(who)});

    if (who.number.has_value()) return filled(said.get("shelf", "numbered"), {kind, std::to_string(*who.number)});

    const std::string years = shelf::yeared(who.years, shelf::nature(who.kind).ranged);

    if (years.empty()) return kind;

    return filled(said.get("shelf", "dated"), {kind, years});
}

// The lens mark for a row: the item's verdict (`sign_of`), or, while the lens is still computing,
// "…" for every item whose verdict is not known yet, and for every row the memory of the library
// gives an identity until its item comes (`remembered`). An entry that is not an item gets no mark.
// Whether the entry waits in the queue of file operations goes with it, for every entry.
cells::Seen seen(const Panel& one, const Entry& entry, const shelf::Item* item) {
    cells::Seen made;

    made.judgment = one.judgment(entry.where);
    made.remembered = item == nullptr ? one.remembered(entry.where) : nullptr;
    made.queued = one.busy(entry.where);

    // At the top of the trash each entry's folder tells what made it and until when the trash
    // keeps it; a period of zero keeps it for good.
    if (const Bin* bin = one.bin(); bin != nullptr && one.bin_top()) {
        if (const auto found = bin->entries.find(entry.where); found != bin->entries.end()) {
            made.binned = &found->second;

            if (bin->keep.count() > 0) made.fades = found->second.when + bin->keep;
        }
    }

    std::string name;

    if (made.judgment != nullptr) name = sign_of(made.judgment->verdict);
    else if ((item != nullptr || made.remembered != nullptr) && one.lens_due()) name = "pending";

    if (name.empty()) return made;

    // What the lens is still working on turns, as everywhere things being worked on do.
    made.role = "twa.state." + name;
    made.mark = one.sign(name == "pending" ? pending_key(one.beat()) : made.role);

    return made;
}

// A line of the status without marks.
Inked plainly(std::string text) {
    Inked made;

    made.add(text);

    return made;
}

// The status line with the lens: the mark and what the verdict rests on, then what Tidy up (its
// shortcut) would do about it, then where the item would go, each part after the language's
// separator (`lens.then`). The place comes last, because a long path is what a narrow line may cut.
// An item waiting for approval says what proposes it (the source, with the meter of how sure the
// plan is, `metered`) or what it is guessed from (with the meter of the name alone), and whether it
// is in place already or where it would go; a choice says how many candidates wait; an unknown item
// sends to the sources; a copy, another version, a doubt and a collision send to the plan. An item
// inside the row's folder lends the row its verdict, but neither its place nor its candidates are
// the row's, so the row says neither. A tidy item says what it is, as without the lens.
Inked lensed_line(const Panel& one, const shelf::Judgment& judgment, std::string plain) {
    const Lang& said = Lang::instance();
    const std::string key = one.tidied_by();
    const bool inside = !judgment.from.empty() && std::next(judgment.from.begin()) != judgment.from.end();
    const std::string to = talcite::fs::to_string(judgment.to);

    const auto state = [&said](const char* name) { return said.get("review", "state", name); };
    const auto hinted = [&said, &key](const char* name) { return filled(said.get("lens", name), {key}); };

    const auto where = [&]() -> std::string {
        if (inside) return {};

        return judgment.moves ? filled(said.get("lens", "certain"), {to}) : state("inplace");
    };

    std::vector<std::string> parts;
    std::optional<Sureness> sure;

    switch (judgment.verdict) {
        case shelf::Verdict::tidy: parts = {std::move(plain)}; break;
        case shelf::Verdict::certain: parts = {inside ? state("approved") : filled(said.get("lens", "certain"), {to})}; break;
        case shelf::Verdict::proposed:
            sure = Sureness{Ground::source, judgment.confidence.value_or(shelf::Confidence::high)};
            parts = {said.get("sources", judgment.source), hinted("approve"), where()};
            break;
        case shelf::Verdict::guessed: {
            const std::string from = grounds(judgment.evidence, said);

            if (judgment.confidence) sure = Sureness{Ground::name, *judgment.confidence};

            parts = {from.empty() ? std::string{} : filled(state("unchecked"), {from}), hinted("approve"), where()};

            break;
        }
        case shelf::Verdict::choosing:
            parts = {inside ? std::string{} : filled(said.get("lens", "candidates"), {std::to_string(judgment.candidates)}), hinted("choose")};
            break;
        case shelf::Verdict::copy:
            parts = {filled(state("twin"), {talcite::fs::to_string(judgment.twin.filename())}), hinted("show")};
            break;
        case shelf::Verdict::version: parts = {state("rival"), hinted("show")}; break;
        case shelf::Verdict::doubted: {
            std::string doubt = judgment.doubt ? said.get("plan", "doubt", doubt_key(*judgment.doubt)) : std::string{};

            if (const std::string separator = " · "; doubt.starts_with(separator)) doubt.erase(0, separator.size());

            parts = {std::move(doubt), hinted("show")};

            break;
        }
        case shelf::Verdict::unknown: parts = {state("nameless"), hinted("ask")}; break;
        case shelf::Verdict::clashing:
            parts = {inside || to.empty() ? state("taken") : filled(said.get("plan", "row", "clash"), {to}), hinted("show")};
            break;
    }

    Inked made;

    made.add(talcite::utf8::encode(one.sign(std::string{"twa.state."} + sign_of(judgment.verdict))));

    if (sure) {
        made.add(" ");
        made.add(metered(*sure, one.worn(), 0));
    }

    const std::string& then = said.get("lens", "then");

    bool first = true;

    for (const std::string& part : parts) {
        if (part.empty()) continue;

        made.add(first ? " " : then);
        made.add(part);

        first = false;
    }

    return made;
}

// The last name of a path, also of one that ends with a separator.
std::string last_name(const stdfs::path& where) {
    stdfs::path tidy = where.lexically_normal();

    if (!tidy.has_filename()) tidy = tidy.parent_path();

    return talcite::fs::to_string(tidy.filename());
}

// What the status line says on `..`: UP--DIR, as in Midnight Commander. In a library it says where
// Enter leads instead, as This computer does: from the library's root out of the library, to the
// folder above it (or to This computer when there is none); from a folder right under the root to
// the library, by the name of its folder; deeper, to the folder above by its name, which in a
// library is the item's own name ("Breaking Bad (2008)").
std::string up_to(const Panel& one) {
    const Lang& said = Lang::instance();
    const stdfs::path& root = one.library_root();

    if (!one.shelved() || root.empty()) return said.get("panel", "updir");

    const stdfs::path up = above(one.where());

    if (one.where().lexically_normal() == root.lexically_normal())
        return filled(said.get("panel", "outward"), {up.empty() ? said.get("places", "title") : talcite::fs::to_string(up)});

    if (up.lexically_normal() == root.lexically_normal()) return filled(said.get("panel", "within"), {last_name(root)});

    return filled(said.get("panel", "upward"), {last_name(up)});
}

// The status line, as in Midnight Commander (display_mini_info in the full layout, "half type
// name"): the name, with a slash before a directory; UP--DIR for `..` (in a library where it leads,
// `up_to`); "-> target" for a link; nothing without an entry; on a shelf, what the item is. It is
// computed after every move in the table and after every change of content, because the table
// reports no move when the cursor stays in place while the entry under it has changed.
Inked stated(const Panel& one, bool upward) {
    // During a search the status line shows the searched text after a slash, as Midnight Commander
    // does (display_mini_info while quick search is active), and in the color of a field, not of the
    // panel.
    if (one.seeking()) return plainly("/" + one.search());

    // The quick filter shows its text the same way, in the color of a field (`Panel::narrow`).
    if (one.narrowing()) return plainly(filled(Lang::instance().get("panel", "narrowing"), {one.narrowed()}));

    // On This computer the status line tells where the place lies: the name in the column is often
    // a word (Downloads), and the user wants to know where Enter leads.
    if (one.computer()) {
        const Place* spot = one.place();

        return plainly(spot == nullptr ? std::string{} : talcite::fs::to_string(spot->where));
    }

    const Entry* held = one.current();

    if (held == nullptr) return {};

    // In an archive `..` tells what the archive is, that it is read only and how many files it
    // holds; a member no extraction takes says why after its name.
    if (upward && one.table()->which() == std::optional<std::size_t>{0})
        return plainly(one.inside() != nullptr ? archives::stated(one.inside()->archive) : up_to(one));

    if (const talcite::archive::Member* member = one.member(); member != nullptr && member->refusal != talcite::archive::Refusal::none)
        return plainly(filled(Lang::instance().get("archive", "skipped"),
                              {(held->kind == Kind::folder ? "/" : "") + talcite::fs::to_string(held->where.filename()), archives::refused(member->refusal)}));

    if (held->kind == Kind::link && held->target) return plainly("-> " + talcite::fs::to_string(*held->target));

    if (const shelf::Item* item = one.item(); item != nullptr) {
        if (const shelf::Judgment* judgment = one.judgment(); judgment != nullptr)
            return lensed_line(one, *judgment, identified(item->card.identity));

        return plainly(identified(item->card.identity));
    }

    // A row whose item has not come yet says what the memory of the library says it is.
    const shelf::Identity* remembered = one.remembered(held->where);

    // An entry without an item but with a lens result: a film the shelf did not recognize by name.
    if (const shelf::Judgment* judgment = one.judgment(); judgment != nullptr)
        return lensed_line(one, *judgment,
                           remembered != nullptr ? identified(*remembered)
                                                 : (held->kind == Kind::folder ? "/" : "") + talcite::fs::to_string(held->where.filename()));

    if (remembered != nullptr) return plainly(identified(*remembered));

    return plainly((held->kind == Kind::folder ? "/" : "") + talcite::fs::to_string(held->where.filename()));
}

}

// The names of the columns the panel knows, for the options window, so it does not copy the table.
std::vector<std::string> Panel::columns() { return cells::names(); }

// A panel is a frame with the path as its title and a table inside. The table starts empty, layout
// first and data later; `hold` fills it, and whoever reads the directory is outside the panel: the
// panel does no I/O, so it can be tested without a disk and without an event loop.
//
// Inside the frame, as in Midnight Commander, from the bottom: the status line, above it a rule with
// junctions (the frame draws them over the image), and the table takes the rest. Hence talcite's
// `Footed` and not `Column`, which would give the table everything. The status line has its
// own role, `twa.panel.status`, because Midnight Commander paints it with the normal color, not with
// the frame's.
//
// The role follows the table's focus: `twa.panel` normally, `twa.panel.focus` while the table inside
// has the focus, just as Midnight Commander paints the active panel's title in reverse and the
// inactive one plainly. The frame takes its lines and background from the role and the title from
// the role with .title appended; the rule gets the same role, because it is part of the frame. The
// table has the focus, not the panel, so the panel learns about it from the table's events; the
// handlers do not consume the event, so others can listen to it too.
Panel::Panel(stdfs::path where)
    : Hooked<talcite::ui::Frame>(talcite::fs::to_string(where)), where_(std::move(where)),
      table_(std::make_shared<talcite::ui::Table>()),
      line_(std::make_shared<talcite::ui::Line>()),
      status_(std::make_shared<talcite::ui::Span>("")), strip_(std::make_shared<Strip>()),
      widening_(std::make_shared<Aside>(Lang::instance().get("panel", "filter", "text"))), aside_(std::make_shared<talcite::ui::Inset>(1)),
      halting_(std::make_shared<Aside>(Lang::instance().get("panel", "halt"))), halt_(std::make_shared<talcite::ui::Inset>(1)) {
    role("twa.panel");
    line_->role("twa.panel");
    status_->role("twa.panel.status");

    table_->columns(cells::Rows{cells::picked(columns_)}.headers());

    const auto column = std::make_shared<talcite::ui::Footed>();

    strip_->children().add(status_);

    column->children().add(table_);
    column->children().add(line_);
    column->children().add(strip_);

    // Filter... at the end of the status line while the quick filter lasts, a cell off the frame:
    // the Filter window with what has been typed (`widen`).
    aside_->children().add(widening_);

    keep(widening_->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        widen();

        return true;
    }));

    // Stop at the end of the status line while the panel reads the folder it goes to (`reading`):
    // the screen gives the reading up, as Esc does (`AbandonEvent`).
    halt_->children().add(halting_);

    keep(halting_->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        AbandonEvent asked;

        (void)trigger(asked);

        return true;
    }));

    children().add(column);

    keep(table_->on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        role("twa.panel.focus");
        line_->role("twa.panel.focus");

        return false;
    }));

    keep(table_->on<talcite::ui::UnfocusEvent>([this](talcite::ui::UnfocusEvent&) {
        role("twa.panel");
        line_->role("twa.panel");

        return false;
    }));

    // A click on a column header sorts, as in Midnight Commander: by that column, and a second click
    // on the same one reverses the order. The panel does not store its state, so it announces a
    // `SortEvent`, and the screen sorts this panel and has the state keep it, the same way as the
    // sort window of its side does. The card's columns have no order and a click on
    // them does nothing; the table takes the click anyway (for the focus).
    keep(table_->on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
        if (computer_) return false;

        const std::optional<std::size_t> at = table_->column_under(what.where());
        const std::vector<cells::Column> laid = cells::picked(keyed());

        if (!at.has_value() || *at >= laid.size()) return false;

        const std::optional<Order> order = cells::order_of(laid[*at]);

        if (!order.has_value()) return false;

        Sort wanted = sort_;

        wanted.reverse = wanted.order == *order ? !wanted.reverse : false;
        wanted.order = *order;

        SortEvent told{wanted};

        (void)trigger(told);

        return true;
    }));

    // The mouse beyond the plain left click, which only moves the cursor: a gesture (`Gesture`)
    // that marks (the screen says which, `marking`; by default the right button and Ctrl with the
    // left, as in Midnight Commander and in Explorer) toggles the entry under it, and dragging with
    // the right button, when it marks, paints every row passed over with the state the first row
    // got. Any other gesture goes to the screen as `GestureEvent`, which carries out the action the
    // settings give it. The right button is taken at the press, so the click that follows the
    // release does nothing a second time.
    keep(table_->on<talcite::ui::MouseEvent>([this](talcite::ui::MouseEvent& what) {
        if (computer_) return false;

        if (what.button() == talcite::ui::Mouse::right && what.press() == talcite::ui::Press::down) {
            const std::optional<std::size_t> at = row_at(what.where());

            if (!at.has_value()) return false;

            const Gesture made{talcite::ui::Mouse::right, false, what.mods()};

            if (!marks_with(made)) {
                GestureEvent told{made, *at};

                (void)trigger(told);

                return true;
            }

            toggled(*at);

            painted_ = at;
            painting_ = *at < shown_.size() && marks_.holds(entry(*at).where);

            return true;
        }

        if (painted_.has_value() && what.press() == talcite::ui::Press::move) {
            if (const std::optional<std::size_t> at = row_at(what.where())) spread_marks(*painted_, *at, painting_);

            return true;
        }

        if (what.press() == talcite::ui::Press::up) painted_.reset();

        return false;
    }));

    keep(table_->on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
        const bool plain = what.mods() == talcite::ui::Mods{};

        if (what.button() == talcite::ui::Mouse::right || (what.button() == talcite::ui::Mouse::left && plain)) return false;

        if (what.button() != talcite::ui::Mouse::left && what.button() != talcite::ui::Mouse::middle) return false;

        const std::optional<std::size_t> at = row_at(what.where());

        if (!at.has_value()) return false;

        const Gesture made{what.button(), false, what.mods()};

        if (computer_ || !marks_with(made)) {
            GestureEvent told{made, *at};

            (void)trigger(told);

            return true;
        }

        toggled(*at);

        return true;
    }));

    // A move the person makes in the table ends the search: the arrows, the wheel and the mouse
    // reach the table before the panel, so this is how the panel learns about them. The table says
    // which moves are by hand (`ScrollEvent::by_hand`); the search's own jumps to a match and a
    // refresh keeping the cursor on its entry are not, and leave the search going. Every other move
    // only tells what stands under the cursor.
    keep(table_->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent& what) {
        if (searching_.active() && what.by_hand()) search({});
        else told();

        return false;
    }));
}


// The directory and its content come in one call, because they are one truth about the panel. A
// separate setter for the path would leave a gap in which the title and the trail already show the
// new directory while the table still holds the old content and `upward_` computed for the previous
// directory: an invariant held by the order of calls instead of by construction.
//
// The entries are sorted, with `..` first. The row source reads the rows that pass the sift
// (`shown_`, places in `whole_`) on every paint, so replacing the entries replaces the whole
// content. The items are an `optional`: nothing means "not a shelf", an empty vector means a shelf
// on which the scan recognized nothing. Without this distinction `only` would have nothing to hide
// on an empty shelf and would hide everything outside a shelf. A library shown as a folder takes
// no items (`bare`), and the trash and that showing end outside their folders.
void Panel::hold(stdfs::path where, std::vector<Entry> given, std::optional<std::vector<shelf::Item>> items,
                 std::map<stdfs::path, shelf::Identity> remembered) {
    inside_.reset();
    membered_.clear();

    if (bin_ && !twa::within(where, bin_->top)) bin_.reset();

    if (bare_ && !twa::within(where, *bare_)) bare_.reset();

    // Shown as a folder, the library keeps nothing of the shelf, not even the marks of the lens
    // from before, which a refresh of the same folder would otherwise keep.
    if (bare_) {
        items.reset();
        remembered.clear();
        judgments_.clear();
        lens_due_ = false;
    }

    held(std::move(where), std::move(given), std::move(items), std::move(remembered));
}

// A folder of an archive as the panel's content, read only: `inner` of the given level is the
// folder within the archive, the empty path its root, and `place` the path through which the
// archive is seen: its file, or for an archive inside another one the path through the outer one
// (C:\Films\extras.zip\menu\more.tar). The entries are its members under that path, so the
// title, the trail, `..` and the cursor on the folder we came out of work as in any folder, and
// leaving an archive at its root puts the cursor on the archive's file. `where` is empty here: no
// folder on the disk stands behind the entries, and whatever works on the folder of the panel has
// nothing to work on; `location` gives the path.
void Panel::hold(Inside given) {
    const stdfs::path where = given.location();
    const talcite::archive::Archive& archive = given.archive;

    std::vector<Entry> listed;

    membered_.clear();
    bin_.reset();

    for (const std::size_t at : archive.within(given.inner)) {
        const talcite::archive::Member& one = archive.members()[at];

        Entry made;

        made.where = where / one.name.filename();
        made.kind = one.kind;
        made.reach = one.kind;
        made.size = one.size;
        made.modified = one.modified;
        made.rights = one.rights.value_or(stdfs::perms::unknown);

        membered_.insert_or_assign(made.where, at);
        listed.push_back(std::move(made));
    }

    inside_ = std::move(given);

    held(where, std::move(listed), std::nullopt, {});
}

// The member of the archive under the cursor, or null outside an archive and on `..`.
const talcite::archive::Member* Panel::member() const {
    if (upward() || current() == nullptr) return nullptr;

    return member(current()->where);
}

// The member of the archive the panel stands in that is the entry at this path, or null.
const talcite::archive::Member* Panel::member(const stdfs::path& where) const {
    if (!inside_) return nullptr;

    const auto found = membered_.find(where);

    return found == membered_.end() ? nullptr : &inside_->archive.members()[found->second];
}

// The library's trash the panel stands in (`Bin`), given before its content: the folder of the
// trash, the library's name, each entry's folder with what made it and when, and how long the
// trash keeps things. At the top of the trash the rows are the entries' folders, with their cause,
// moment and the time left (`keyed`), and the title names the trash, not the folder of twa. A
// content outside the trash ends it (`hold`).
void Panel::bin(std::optional<Bin> given) { bin_ = std::move(given); }

// A library shown as a plain folder, from its root (`root`) down: the panel holds no shelf there,
// whatever it is given, with the plain columns and no marks of the lens, and its title says so.
// What happens to the files does not change: the library's plans and its history stay. Content
// outside that library ends it (`hold`), as does This computer; nothing ends it inside an archive,
// which holds no shelf anyway.
void Panel::bare(std::optional<stdfs::path> root) { bare_ = std::move(root); }

// Whether the panel stands at the top of a library's trash, among the folders of its entries.
bool Panel::bin_top() const { return bin_ && twa::same(where_, bin_->top); }

// The columns the rows have now: those of the trash at its top, those of a shelf on a shelf, and
// the plain ones anywhere else.
std::vector<std::string> Panel::keyed() const {
    if (bin_top()) return {"name", "cause", "written", "stays"};

    return shelved_ ? shelf_columns_ : columns_;
}

// What both kinds of content have in common: the path, the entries, the cursor, the marks and the
// sift (see `hold`).
void Panel::held(stdfs::path where, std::vector<Entry> given, std::optional<std::vector<shelf::Item>> items,
                 std::map<stdfs::path, shelf::Identity> remembered) {
    const bool elsewhere = where != where_;

    // Where the cursor goes: in the same directory it stays on its entry; going up it stands on the
    // directory we came out of, as in Midnight Commander, so that `..` and Enter lead back; anywhere
    // else it starts on the first row, since an entry of the same name there is another entry.
    // A refresh of the same directory keeps the view as it was (`standing`): the cursor and the
    // first visible row stay on their entries, and a new entry only comes in at its place.
    Standing was = elsewhere ? Standing{} : standing();

    if (elsewhere)
        if (const std::optional<stdfs::path> below = twa::inside(where_, where); below && *below != ".")
            was.name = talcite::fs::to_string(*below->begin());

    // The lens speaks about the directory it was computed in: another directory starts without it,
    // while the same one (a refresh) keeps the old marks until new ones arrive. A search speaks about
    // the directory it was typed in too, as in Midnight Commander; a refresh leaves it going.
    if (elsewhere) {
        judgments_.clear();
        lens_due_ = false;
        waiting_ = 0;

        searching_.stop();

        // A quick filter ends in another directory as Enter ends it: the filter stays.
        if (narrowing_.active()) narrowed_to(true);
    }

    where_ = std::move(where);
    computer_ = false;
    shelving_ = false;
    places_.clear();
    shelved_ = items.has_value();
    items_ = items.has_value() ? std::move(*items) : std::vector<shelf::Item>{};

    // A refresh of the same library folder keeps the finished scan its items came from, until a
    // new scan brings its own (`shelve`): Info counts the library from it rather than scanning the
    // folder again. On Windows a refresh comes even from a write inside the library's .twa folder,
    // which changes the folder's time.
    if (elsewhere || !shelved_) scanned_.reset();
    remembered_ = shelved_ ? std::move(remembered) : std::map<stdfs::path, shelf::Identity>{};

    // The item of an entry is found by path through an index, not by searching all items for every
    // entry: in a library with a thousand films that would cost a million path comparisons per
    // sift.
    placed_.clear();

    for (std::size_t at = 0; at < items_.size(); ++at) placed_.emplace(items_[at].path, at);

    entitle();

    trail_.went(where_);

    // `..` is always there, also at a root: from the root of a drive or a share it leads to This
    // computer (`above` gives an empty path then), as in Explorer. Without it there would be no way
    // from C:\ to D:\ other than the command line, which does not take drive letters.
    upward_ = !where_.empty();

    ordered(given.begin(), given.end());

    if (upward_) {
        Entry up;

        up.where = above(where_);
        up.kind = Kind::folder;
        up.reach = Kind::folder;

        given.insert(given.begin(), std::move(up));
    }

    // Everything stays in `whole_`, and the table gets what passes the filter, so a change of the
    // filter reaches the whole without reading the disk. `..` is not filtered. The rows point into
    // the entries (`rows_`), so they go first and come back with the sift.
    rows_.clear();

    // A refresh keeps the old order for the cursor's neighbours (`standing`).
    if (!elsewhere) {
        was.entries = std::move(whole_);
        was.rows = std::move(shown_);
    }

    whole_ = std::move(given);

    // Marks survive a refresh of the same directory, but not a change of directory, as in Midnight
    // Commander. Carried over, a mark would land on an entry of the same name elsewhere (every film
    // folder has its poster.jpg), and F8 would delete what nobody marked.
    if (elsewhere) marks_.clear();

    sift_to(was, elsewhere ? Keep::nothing : Keep::view);
}

// The root of the library the panel's folder lies in, or an empty path outside a library; the
// status line on `..` says by it where Enter leads (`up_to`). The panel's owner knows the library
// and gives it before the listing.
void Panel::library_root(stdfs::path given) { library_root_ = std::move(given); }

// The shelf items of the folder, after its listing: the panel shows the entries at once and fills in
// the card columns when the scan is done, because on a network share the scan of a library root
// takes many times longer than its listing. The cursor and the marks stay, as in any sift.
void Panel::shelve(std::vector<shelf::Item> items) {
    shelving_ = false;

    if (!shelved_ || computer_) return;

    items_ = std::move(items);
    scanned_ = std::make_shared<const std::vector<shelf::Item>>(items_);
    placed_.clear();

    for (std::size_t at = 0; at < items_.size(); ++at) placed_.emplace(items_[at].path, at);

    // The cards have come: an order by the card can only now be kept.
    if (carded(sort_.order) && !whole_.empty()) resorted();
    else sift();
}

// What a job of the queue has just put in this folder under `name`, with the identity its plan
// gave it: until the scan or the library's memory gives its item, its row shows that identity, as
// one the memory remembers (`remembered`). A refresh during the job carries it on. Where Files only
// or an order or filter by the card decides which rows stand where, the folder is sifted anew, as
// when an item comes.
void Panel::remember(std::filesystem::path name, shelf::Identity identity) {
    if (!shelved_ || computer_) return;

    remembered_.insert_or_assign(std::move(name), std::move(identity));

    if (carded(sort_.order) && !whole_.empty()) resorted();
    else if (only_ || carded(filter_)) sift();
    else table_->refresh();
}

// A portion of the shelf items, while the scan goes on: they join the items the panel has,
// replacing an item of the same path (one from before a refresh), and the rows show them on the
// next paint, since a row looks its item up itself. The scan is still pending; its end gives all
// the items through `shelve`.
//
// Only an order by the card, Files only and a filter by the card change which rows stand where;
// then the folder is sifted anew, but at most every quarter of a second (`resifting`), so a scan
// of ten thousand entries in portions of two dozen does not sift ten thousand entries four
// hundred times. Such a view rearranges itself in steps while the scan goes on; the sift of the
// last portion comes with the end of the scan.
void Panel::shelved(std::vector<shelf::Item> more) {
    constexpr std::chrono::milliseconds resifting{250};

    if (!shelved_ || computer_) return;

    for (shelf::Item& one : more) {
        if (const auto found = placed_.find(one.path); found != placed_.end()) {
            items_[found->second] = std::move(one);

            continue;
        }

        placed_.emplace(one.path, items_.size());
        items_.push_back(std::move(one));
    }

    table_->refresh();

    if (!carded(sort_.order) && !only_ && !carded(filter_)) return;

    const auto now = std::chrono::steady_clock::now();

    if (now - resifted_ < resifting) return;

    resifted_ = now;

    if (carded(sort_.order) && !whole_.empty()) resorted();
    else sift();
}

// The next at most `most` entries the scan should take of those still `pending`, in the order of
// the panel: the rows on the screen, then the rows after them, then the rows before them, nearest
// first, and last the entries the filter or the hidden files keep off the table. `..` is none of
// them. The walk stops as soon as it has enough, so a portion costs its rows, not the folder.
std::vector<stdfs::path> Panel::ahead(const std::map<stdfs::path, std::size_t>& pending, std::size_t most) const {
    std::vector<stdfs::path> made;

    if (computer_) return made;

    // Takes the entry when it is pending; whether there is room for more.
    const auto taken = [&made, &pending, most](const stdfs::path& one) {
        if (pending.contains(one)) made.push_back(one);

        return made.size() < most;
    };

    if (most == 0) return made;

    const std::size_t from = upward_ ? 1 : 0;
    const std::size_t count = shown_.size();
    const std::size_t top = std::clamp(table_->first(), from, std::max(count, from));

    for (std::size_t at = top; at < count; ++at)
        if (!taken(entry(at).where)) return made;

    for (std::size_t at = top; at > from; --at)
        if (!taken(entry(at - 1).where)) return made;

    for (std::size_t at = from; at < whole_.size(); ++at)
        if (!rows_.contains(&whole_[at].where) && !taken(whole_[at].where)) return made;

    return made;
}

// How many rows the table has room for, at least one: what one screen of the folder is.
std::size_t Panel::high() const {
    return static_cast<std::size_t>(std::max(table_->area().size.high - (table_->heading() ? 1 : 0), 1));
}

// What the rows of the folder show, for the memory of the library: each entry that the lens, its
// item or the memory itself gives an identity, with the stamp of the entry (date and size) by which
// the memory knows the next time whether it still holds.
std::vector<shelf::Recalled> Panel::recalled() const {
    std::vector<shelf::Recalled> made;

    if (!shelved_ || computer_) return made;

    for (std::size_t at = upward_ ? 1 : 0; at < whole_.size(); ++at)
        if (const shelf::Identity* who = known(whole_[at]); who != nullptr)
            made.push_back(shelf::Recalled{shelf::spelled(whole_[at].where.filename()), whole_[at].modified, whole_[at].size, *who});

    return made;
}

// The identity the memory of the library gives the entry at this path until its item comes; null
// when it gives none.
const shelf::Identity* Panel::remembered(const stdfs::path& where) const {
    const auto found = remembered_.find(where.filename());

    return found == remembered_.end() ? nullptr : &found->second;
}

// The identity a row shows: the lens's candidate, else its item's, else the one the memory of the
// library gives it; null when there is none.
const shelf::Identity* Panel::known(const Entry& one) const {
    if (const shelf::Judgment* lens = judgment(one.where); lens != nullptr && lens->identity) return &*lens->identity;

    if (const shelf::Item* item = placed(one.where); item != nullptr) return &item->card.identity;

    return remembered(one.where);
}

// The whole listing of the folder, whatever the filter lets through, without `..`; nothing on This
// computer. It points into the panel and holds until the panel takes another listing.
std::span<const Entry> Panel::listing() const {
    const std::span<const Entry> whole{whole_};

    return upward_ && !whole.empty() ? whole.subspan(1) : whole;
}

// The entries the table shows, `..` first when there is one: a copy, for whoever looks at all of
// them at once; a row alone is `entry`.
std::vector<Entry> Panel::entries() const {
    std::vector<Entry> made;

    made.reserve(shown_.size());

    for (const std::size_t at : shown_) made.push_back(whole_[at]);

    return made;
}

// Marks the shelf scan of the folder as pending (true) or given up (false); `shelve` clears it too.
// A change is announced like any other (`told`): Info waits for the scan's items on `..`, and must
// learn both that the scan began and that it was given up.
void Panel::shelving(bool given) {
    if (shelving_ == given) return;

    shelving_ = given;

    told();
}

// Whether the panel shows a library folder whose shelf items have not come yet.
bool Panel::shelving() const { return shelving_; }

// This computer as the panel's content: an empty path, places instead of entries. The panel stays a
// panel (frame, table, status line, trail), only the rows come from places and there are no
// entries, so everything that works on entries (F3 to F8, marking, the filter, the order) has
// nothing to act on, without separate guards. The cursor goes to the deepest place that contains
// `focus`, because the drive D:\ and the library D:\Films are two places and we came out of the
// library.
void Panel::hold(std::vector<Place> given, const stdfs::path& focus) {
    judgments_.clear();
    remembered_.clear();
    lens_due_ = false;
    where_.clear();
    inside_.reset();
    bin_.reset();
    bare_.reset();
    membered_.clear();
    computer_ = true;
    shelved_ = false;
    shelving_ = false;
    upward_ = false;
    items_.clear();
    scanned_.reset();
    placed_.clear();
    whole_.clear();
    shown_.clear();
    rows_.clear();
    lows_.clear();
    places_ = std::move(given);

    trail_.went(where_);

    spread(focus);
}

// Puts the places into the table, with the cursor on the deepest one containing `focus`, or on the
// first one.
void Panel::spread(const stdfs::path& focus) {
    title(Lang::instance().get("places", "title"));

    table_->columns(cells::place_headers());

    table_->source(
        [this](std::size_t which, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = which; at < places_.size() && made.size() < most; ++at)
                made.push_back(cells::place_row(places_[at]));

            return made;
        },
        places_.size());

    std::optional<std::size_t> best;
    std::size_t deepest = 0;

    for (std::size_t at = 0; at < places_.size(); ++at) {
        if (!twa::within(focus, places_[at].where)) continue;

        const auto depth = static_cast<std::size_t>(std::distance(places_[at].where.begin(), places_[at].where.end()));

        if (!best.has_value() || depth > deepest) {
            best = at;
            deepest = depth;
        }
    }

    if (best.has_value()) table_->which(*best);

    searching_.stop();
    told();

    footer({});
}

// Details of a place that arrived from the pool, matched by path and group, because the same path
// can be a drive and a library at once (/ on Linux). The cursor and everything else stay. A panel
// in a directory has no places, so late details have nothing to change.
//
// A library whose root holds no library any more (`vacant`) leaves the list; the cursor stays on
// the place it stood on, or, when that was the library, goes to the place the root lies in.
void Panel::detailed(const Place& one) {
    const auto alike = [&one](const Place& mine) { return mine.group == one.group && mine.where == one.where; };

    if (one.group == Place::Group::library && one.vacant) {
        if (std::none_of(places_.begin(), places_.end(), alike)) return;

        const Place* spot = place();

        const stdfs::path focus = spot != nullptr ? spot->where : stdfs::path{};

        std::erase_if(places_, alike);

        spread(focus);

        told();

        return;
    }

    for (Place& mine : places_)
        if (alike(mine)) mine = one;

    table_->refresh();

    told();
}

// The place under the cursor on This computer, or null elsewhere.
const Place* Panel::place() const {
    if (!computer_) return nullptr;

    const std::optional<std::size_t> which = table_->which();

    return which && *which < places_.size() ? &places_[*which] : nullptr;
}

// A panel that holds nothing yet but knows where it is going: at startup, when a slow network share
// takes seconds to answer. The title says where, the status line says at once that we read it
// (`reading`), since there is nothing else to show; the content and the trail come with `hold`, so
// `where()` stays as it was.
void Panel::expect(const stdfs::path& where) {
    title(talcite::fs::to_string(where));

    const stdfs::path name = where.filename();

    reading(talcite::fs::to_string(name.empty() ? where : name));
}

// The panel reads the folder it goes to, named `folder`, and still shows the one it stands in; the
// screen says so once the reading has taken a while, and ends it with the reading (nothing). The
// status line then says what is being read, with the turning glyph of things being worked on, and
// Stop at its end gives the reading up. Stop takes the place of Filter... while it lasts, which
// comes back after it while the quick filter does.
void Panel::reading(std::optional<std::string> folder) {
    if (reading_ == folder) return;

    const bool was = reading_.has_value();

    reading_ = std::move(folder);

    if (reading_ && !was) {
        halting_->text(Lang::instance().get("panel", "halt"));

        (void)strip_->children().remove(aside_.get());

        strip_->children().add(halt_);
    } else if (!reading_ && was) {
        (void)strip_->children().remove(halt_.get());

        if (narrowing_.active()) strip_->children().add(aside_);
    }

    told();
}

// The status line while the panel reads where it goes: the turning glyph at the panel's beat, in
// the color of things being worked on, and the folder.
void Panel::readout() {
    Inked made;

    made.add(talcite::utf8::encode(sign(pending_key(beat_))), "twa.state.pending");
    made.add(" " + filled(Lang::instance().get("panel", "reading"), {*reading_}));

    status_->text(made.text);
    status_->marks().all(made.marks);
    status_->role("twa.panel.status");
}

// Keeps the beat while something in the panel turns: the status line of a reading and the marks
// of the items the lens has not judged yet. Every tenth of a second (`pacing`) the beat moves on
// and both are drawn anew; once nothing turns, the beat stops, and the next frame that has
// something turning starts it again.
void Panel::paced() {
    if ((!reading_ && !lens_due_) || beating_.active()) return;

    talcite::ui::Root* const top = root();

    if (top == nullptr) return;

    beating_ = top->schedule().every(pacing, [this] {
        if (!reading_ && !lens_due_) {
            beating_.stop();

            return;
        }

        ++beat_;

        if (lens_due_) table_->refresh();

        if (reading_) readout();
    });
}

// A mailbox is waiting: the title of a panel standing in a mailbox tells how many changes wait for
// consent. The screen gives the number after looking the mailbox over; entering another directory
// removes it (`hold`).
void Panel::waiting(std::size_t much) {
    waiting_ = much;

    if (!computer_ && !where_.empty()) entitle();
}

// Sets the title: the path, or in a library's trash its name and the path below it, with the
// waiting count before it, and with the sign of a library shown as a folder (`bare`). The frame
// cuts a long path on the right, and how much waits must always stay visible.
void Panel::entitle() {
    std::string made = talcite::fs::to_string(where_);

    if (bin_) {
        const std::optional<stdfs::path> below = twa::inside(where_, bin_->top);

        made = filled(Lang::instance().get("bin", "title"), {bin_->library});

        if (below && *below != ".") made += ": " + talcite::fs::to_string(*below);
    } else if (bare_) {
        made = filled(Lang::instance().get("panel", "bare", "title"), {made});
    }

    if (waiting_ > 0) made = filled(Lang::instance().get("mail", "waiting"), {std::to_string(waiting_)}) + " " + made;

    title(std::move(made));
}

// The trail from the previous run, which the screen gives from the stored state.
void Panel::trail(std::vector<stdfs::path> given) { trail_.laid(std::move(given)); }

// The rows' names as they are seen, lowercased; quick search looks through them, also on This
// computer.
std::vector<std::string> Panel::spoken() const {
    std::vector<std::string> made;

    if (computer_) {
        for (const Place& one : places_) {
            std::string name = cells::place_name(one);

            if (!name.empty() && name.front() == '/' && one.group == Place::Group::folder) name.erase(0, 1);

            made.push_back(lowered(name));
        }

        return made;
    }

    for (const std::size_t one : shown_) made.push_back(lowered(talcite::fs::to_string(whole_[one].where.filename())));

    return made;
}

// Sifts the whole content into the table, with everything that follows from it: the table, the
// marks, the cursor, the status line and the footer. This is the only way content reaches the
// table, which is why `..` is handled once here and not in every setter, and why the order, the
// filter and hiding need not go through `hold` with a copy of everything.
// A new order or filter keeps the cursor on its entry and at the same height in the view.
void Panel::sift() { sift_to(standing(), Keep::offset); }

// The folder in its order anew and sifted: where the panel stands is taken before the entries move,
// since the rows name the entries by their places in the folder (`shown_`).
void Panel::resorted() {
    const Standing was = standing();

    rows_.clear();

    ordered(whole_.begin() + (upward_ ? 1 : 0), whole_.end());

    sift_to(was, Keep::offset);
}

// Where the panel stands now, for a sift to come back to: the entry under the cursor (its path and
// its name), the first visible row (its path, or that the view starts at the top), how far below
// it the cursor stands, and the cursor's row. A refresh also hands over the old order itself
// (`Standing::entries`, `Standing::rows`, moved there in `hold` when the new listing takes its
// place), so that when the cursor's entry is gone, its nearest neighbour still there is found in
// it; nothing of a large folder is gathered beforehand for a case that rarely comes.
Panel::Standing Panel::standing() const {
    Standing made;

    made.name = pointed_name();
    made.upward = upward_;

    if (!made.name.empty()) made.where = current()->where;

    const std::optional<std::size_t> at = table_->which();

    if (!at || shown_.empty()) return made;

    const std::size_t top = std::min(table_->first(), shown_.size() - 1);

    made.upmost = top == 0;
    made.top = made.upmost ? std::filesystem::path{} : entry(top).where;
    made.offset = *at >= top ? *at - top : 0;
    made.at = *at;

    return made;
}

// The name of the entry under the cursor, by which the cursor survives a sift; empty on `..`, whose
// path is the directory above, so its name would put the cursor on an entry that only shares it.
std::string Panel::pointed_name() const {
    const Entry* held = current();

    if (held == nullptr || (upward_ && table_->which() == std::optional<std::size_t>{0})) return {};

    return talcite::fs::to_string(held->where.filename());
}

// The sift, coming back to where the panel stood (`was`): the cursor on its entry, or on the first
// row when there is none (`..` included). A refresh (`Keep::view`) also keeps the first visible row
// on its entry, or at the top when the view started there, so that the view does not move and a new
// entry only comes in at its place; and when the entry under the cursor is gone, the cursor goes to
// the nearest one after it that is still there, otherwise before it, as in Midnight Commander. A
// new order or filter (`Keep::offset`) keeps the cursor at the same height in the view. Entering a
// directory (`Keep::nothing`) starts at the top.
void Panel::sift_to(const Standing& was, Keep keep) {
    // The cursor survives the sift by name, as in a refresh in Midnight Commander
    // (panel_set_current_by_name): after the replacement row numbers mean something else, names
    // mean the same. The marks are kept by path (`Marks`), so the table, which `Table::source`
    // leaves without marks, gets them back from there, also those of entries the filter hid before
    // and lets through now.
    shown_.clear();
    lows_.clear();

    // On a shelf with `only` set, only entries with an item stay (by path, as in `item()`); `..`
    // always stays. On a shelf the filter asks the card too (`carded_of`); elsewhere there is no
    // card to ask, and only the name counts. The tally counts what the filter lets through of what
    // the panel would show without it.
    //
    // A film or a series on a shelf is mostly a folder, and it is what the person looks for, so the
    // name pattern takes the items whatever Files only says; the folders that are no items pass as
    // Files only lets them.
    const auto recognized = [this](const Entry& one) { return !only_ || !shelved_ || placed(one.where) != nullptr || remembered(one.where) != nullptr; };
    const bool asking = shelved_ && carded(filter_);

    Filter loose = filter_;

    loose.only = false;

    const Patterns items{loose};
    const Patterns others{filter_};

    const auto named = [this, &items, &others](const Entry& one) {
        return shelved_ && (placed(one.where) != nullptr || remembered(one.where) != nullptr) ? items.passes(one) : others.passes(one);
    };

    tally_ = {};

    for (std::size_t at = 0; at < whole_.size(); ++at) {
        if (upward_ && at == 0) {
            shown_.push_back(at);

            continue;
        }

        if (!shown(whole_[at], hidden_) || !recognized(whole_[at])) continue;

        ++tally_.of;

        if (!named(whole_[at]) || (asking && !passed(carded_of(whole_[at]), filter_))) continue;

        ++tally_.shown;
        shown_.push_back(at);
    }

    rows_.clear();

    for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at) rows_.emplace(&entry(at).where, at);

    // The columns are computed on every sift, because the directory may have become a shelf or
    // stopped being one. A row looks its item up when it is painted, a hash by path for each row on
    // the screen, so an item a scan brings shows on the next paint without a sift (`shelved`).
    const auto rows = std::make_shared<const cells::Rows>(cells::picked(keyed()));

    table_->columns(rows->headers());

    table_->source(
        [this, rows](std::size_t which, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = which; at < shown_.size() && made.size() < most; ++at) {
                const Entry& one = entry(at);
                const shelf::Item* item = placed(one.where);

                made.push_back(rows->row(one, item, upward_ && at == 0, seen(*this, one, item)));
            }

            return made;
        },
        shown_.size());

    marks_.sifted(whole_, shown_);

    if (!marks_.empty())
        for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at)
            if (marks_.holds(entry(at).where)) table_->chosen().add(at);

    // The rows by name, gathered only when a name must be looked up: the cursor's own entry, its
    // neighbours and the first visible row are found by their paths among the rows (`rows_`), and
    // only a step up out of a folder asks for a name.
    std::optional<std::unordered_map<std::string, std::size_t>> found;

    // Where a name stands now, if it is still there.
    const auto spot = [this, &found](const std::string& name) -> std::optional<std::size_t> {
        if (!found.has_value()) {
            found.emplace();

            for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at) found->emplace(talcite::fs::to_string(entry(at).where.filename()), at);
        }

        const auto one = found->find(name);

        return one != found->end() ? std::optional{one->second} : std::nullopt;
    };

    // Where an entry of the old order stands now, by its path, if it is still there.
    const auto kept = [this](const stdfs::path& where) -> std::optional<std::size_t> {
        const auto row = rows_.find(&where);

        return row != rows_.end() ? std::optional{row->second} : std::nullopt;
    };

    // The cursor's entry by its path; by its name when only the name is known (the folder the
    // panel came up out of).
    std::optional<std::size_t> cursor;

    if (!was.where.empty()) cursor = kept(was.where);
    else if (!was.name.empty()) cursor = spot(was.name);

    // The cursor's entry gone in a refresh: the nearest entry after it in the old order that is
    // still there, otherwise the nearest before it.
    if (!cursor && !was.name.empty() && keep == Keep::view && was.at < was.rows.size()) {
        const std::size_t from = was.upward ? 1 : 0;

        for (std::size_t one = was.at + 1; one < was.rows.size() && !cursor; ++one) cursor = kept(was.entries[was.rows[one]].where);

        for (std::size_t one = was.at; one > from && !cursor; --one) cursor = kept(was.entries[was.rows[one - 1]].where);
    }

    if (shown_.empty()) {
        told();
        counted();

        return;
    }

    const std::size_t at = cursor.value_or(0);

    std::size_t top = 0;

    if (keep == Keep::view && !was.upmost) top = kept(was.top).value_or(at >= was.offset ? at - was.offset : 0);
    else if (keep != Keep::nothing && !(keep == Keep::view && was.upmost)) top = at >= was.offset ? at - was.offset : 0;

    // The cursor stays in view, and the view does not end in empty rows while rows above it are
    // hidden.
    const std::size_t high = this->high();

    top = std::min(top, shown_.size() > high ? shown_.size() - high : 0);
    top = std::min(top, at);

    if (at >= top + high) top = at - high + 1;

    // The moves are the sift's own, not the person's (`ScrollEvent::by_hand` says so), so a search
    // in progress goes on: a scan or a refresh arriving meanwhile must not end it.
    table_->first(top);
    table_->which(at);

    told();

    counted();
}


// A change of order re-sorts what the panel holds in place, without reading the disk and without
// copying everything. `..` stands first and is not sorted, so the order covers the rest. The cursor
// stays on the same entry, because `sift` puts it back by name.
void Panel::sort(Sort given) {
    sort_ = given;

    if (whole_.empty()) return;

    resorted();
}

// Sorts entries of the directory by the panel's order. An order by the card gets the value of every
// entry from what the panel shows in that column: the title and the year of the candidate the lens
// says the item will follow, otherwise those of its card; genre, running time and rating from the
// card; the state from the lens. Equal values go by that title. An entry without an item has no
// value and stands after the items.
void Panel::ordered(std::vector<Entry>::iterator from, std::vector<Entry>::iterator upto) {
    if (!carded(sort_.order)) {
        sorted(from, upto, sort_, nullptr, &keys_);

        return;
    }

    Faces faces;

    for (auto at = from; at != upto; ++at) {
        const shelf::Item* item = placed(at->where);
        const shelf::Judgment* lens = judgment(at->where);
        const shelf::Identity* known = this->known(*at);

        if (item == nullptr && lens == nullptr && known == nullptr) continue;

        Facet made;

        made.item = true;

        if (known != nullptr && !known->title.empty()) made.title = known->title;

        switch (sort_.order) {
            case Order::title:
                if (known != nullptr && !known->title.empty()) made.text = known->title;
                break;
            case Order::year:
                if (known != nullptr && known->years.from) made.number = *known->years.from;
                break;
            case Order::genre:
                if (item != nullptr)
                    if (const auto* genres = item->card.description.get<std::vector<std::string>>(shelf::Trait::genre))
                        made.text = joined(*genres);
                break;
            case Order::runtime:
                if (item != nullptr)
                    if (const auto* minutes = item->card.description.get<std::chrono::minutes>(shelf::Trait::runtime))
                        made.number = minutes->count();
                break;
            case Order::rated:
                if (item != nullptr)
                    if (const auto* rated = item->card.description.get<std::string>(shelf::Trait::rated)) made.text = *rated;
                break;
            case Order::state:
                if (lens != nullptr) made.number = urgency(lens->verdict);
                break;
            default: break;
        }

        faces.put(talcite::fs::to_string(at->where.filename()), std::move(made));
    }

    sorted(from, upto, sort_, &faces, &keys_);
}

// A change of filter sifts the whole content without the disk; the cursor stays on the same entry
// if it passed, and goes to the first one if it did not.
void Panel::filter(Filter given) {
    filter_ = std::move(given);

    if (whole_.empty()) return;

    sift();
}

// Whether a filter applies here: a name pattern anywhere, and what the filter asks the card only on
// a shelf, where there are cards (`carded`).
bool Panel::filtered() const { return !filter_.pattern.empty() || (shelved_ && carded(filter_)); }

// The values the cards of this folder hold for an order by the card that has words (the genres, the
// age ratings), each once, in the order of the program's language; the filter window offers them.
// Nothing outside a shelf.
std::vector<std::string> Panel::values_of(Order order) const {
    std::vector<std::string> made;

    if (!shelved_) return made;

    for (const shelf::Item& one : items_) {
        if (order == Order::genre) {
            if (const auto* genres = one.card.description.get<std::vector<std::string>>(shelf::Trait::genre))
                made.insert(made.end(), genres->begin(), genres->end());
        } else if (order == Order::rated) {
            if (const auto* rated = one.card.description.get<std::string>(shelf::Trait::rated); rated != nullptr && !rated->empty())
                made.push_back(*rated);
        }
    }

    const talcite::Collation by{Lang::instance().code(), talcite::CollationShape{.numeric = true}};

    std::sort(made.begin(), made.end(), [&by](const std::string& one, const std::string& two) { return by.key(one) < by.key(two); });

    made.erase(std::unique(made.begin(), made.end()), made.end());

    return made;
}

// What the card and the lens say of an entry, for a filter that asks the card: the mark of the lens
// (`sign_of`), the years and genres, the running time and the age rating, the years from the
// candidate the lens says the item will follow, otherwise from its card, as the columns show them.
// An entry without an item says nothing but its mark.
Carded Panel::carded_of(const Entry& one) const {
    Carded made;

    const shelf::Item* item = placed(one.where);
    const shelf::Judgment* lens = judgment(one.where);

    if (lens != nullptr) made.mark = worded_mark(sign_of(lens->verdict));

    if (const shelf::Identity* known = this->known(one); known != nullptr) made.years = Bounds{known->years.from, known->years.to};

    if (item == nullptr) return made;

    if (const auto* genres = item->card.description.get<std::vector<std::string>>(shelf::Trait::genre)) made.genres = *genres;

    if (const auto* minutes = item->card.description.get<std::chrono::minutes>(shelf::Trait::runtime))
        made.minutes = static_cast<int>(minutes->count());

    if (const auto* rated = item->card.description.get<std::string>(shelf::Trait::rated)) made.rated = *rated;

    return made;
}

// The quick filter key (Ctrl+F): the first press starts a filter by the letters typed after it, as
// the quick search starts (`seek`), which it ends; a press during it ends it and keeps the filter,
// as Enter does. While it lasts the filter's name pattern is the typed text anywhere in a name,
// folders included (`narrow(std::string)`); what the filter asks the card stays. A quick filter
// kept from before starts with its text (`phrase_of`), so that it can be shortened, changed or
// erased; a pattern from the Filter window starts with none.
void Panel::narrow() {
    if (computer_) return;

    if (narrowing_.active()) {
        narrowed_to(true);

        return;
    }

    if (searching_.active()) search({});

    narrowing_.start(filter_);

    widening_->text(Lang::instance().get("panel", "filter", "text"));

    // During a reading Stop holds the end of the line; Filter... comes after it (`reading`).
    if (!reading_ && !strip_->children().contains(aside_.get())) strip_->children().add(aside_);

    told();
}

// The typed text of the quick filter: the panel shows what has it anywhere in its name, case aside,
// with the filter the quick filter answers (`QuickFilter::typed`).
void Panel::narrow(std::string given) {
    const std::optional<Filter> made = narrowing_.typed(std::move(given));

    if (!made) return;

    filter(*made);
    told();
}

// Ends the quick filter: keeping what it filters (Enter, Ctrl+F again, another directory), and then
// the screen hears of the change (`FilteredEvent`) to keep it in the state, or bringing back the
// filter from before it (Esc).
void Panel::narrowed_to(bool keep) {
    if (!narrowing_.active()) return;

    const std::optional<Filter> before = narrowing_.ended();

    (void)strip_->children().remove(aside_.get());

    if (!keep && before) filter(*before);

    told();

    if (keep && before && *before != filter_) {
        FilteredEvent heard;

        (void)trigger(heard);
    }
}

// From the quick filter to the Filter window (Tab, or Filter... at the end of the status line): the
// quick filter ends with what it filters, and the screen opens the window of this panel with that
// filter, its pattern the typed text, and with the filter from before the quick filter as the one
// Cancel brings back (`FilterEvent`). The quick filter does not announce a change of its own: the
// window keeps it with OK, or Cancel takes it back, so nothing goes into the state twice.
void Panel::widen() {
    if (!narrowing_.active()) return;

    const Filter before = *narrowing_.ended();

    (void)strip_->children().remove(aside_.get());

    told();

    FilterEvent asked{before};

    (void)trigger(asked);
}

// The marked entries the panel shows, in table order; never `..`. A mark the filter hides is not
// among them, as in Midnight Commander: what the person does not see, nothing acts on.
std::vector<const Entry*> Panel::marked() const {
    std::vector<const Entry*> made;

    for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at)
        if (marks_.holds(entry(at).where)) made.push_back(&entry(at));

    return made;
}

// The + and - of Midnight Commander: marks or unmarks by pattern, with the same rules as the
// filter, skipping directories when `only` is set.
void Panel::mark(const Filter& how, bool on) {
    const Patterns patterns{how};

    for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at) {
        const Entry& one = entry(at);

        // With `only` the filter always lets directories through; marking must skip them then.
        if (how.only && one.kind == Kind::folder) continue;

        if (!patterns.passes(one)) continue;

        marked_at(at, on);
    }

    table_->refresh();

    counted();
}

// Showing or hiding hidden files sifts the whole content without the disk, like the filter and by
// the same way.
void Panel::hidden(bool given) {
    if (hidden_ == given) return;

    hidden_ = given;

    if (whole_.empty()) return;

    sift();
}

// The scrollbar at the right side of the frame, as Far Manager has it, while the list is longer
// than the panel (`panel.scrollbar`; the screen gives the value, as with `hidden`). The table keeps
// its bar's column and lies over the frame's side (`overlaid`), so that column is the side: the
// frame's line where the bar is not needed, the bar on it where it is, and the columns of the table
// as wide as without it. The track is the panel's line and the thumb its color, in the focus color
// in the active panel (`twa.panel.scroll`). The status line keeps off the side (`Strip::spare`).
void Panel::scrollbar(bool given) {
    table_->scrollbar(given);
    table_->scrollbar_role("twa.panel.scroll");

    overlaid(given);

    strip_->spare(given ? 1 : 0);
}

// The lists of columns outside a shelf and on a shelf. As with `hidden`, the panel does not know
// the settings; the screen gives them from `panel.columns` and `shelf.columns`. A change sifts at
// once, so the screen need not reread directories after the options. Without a list the panel has
// the three columns of Midnight Commander.
void Panel::columns(std::vector<std::string> plain, std::vector<std::string> shelved) {
    if (columns_ == plain && shelf_columns_ == shelved) return;

    columns_ = std::move(plain);
    shelf_columns_ = std::move(shelved);

    reword();
}

// After a change of language: the column headers, UP--DIR and SUB-DIR, the status line and the
// marked total come from `Lang` during a sift, so the panel sifts what it holds, without the disk;
// the alphabet is the language's too, so it sorts what it holds first. The panel does not know the
// language; the screen calls this once `Lang` speaks the new one.
void Panel::reword() {
    if (computer_) {
        const Place* held = place();

        spread(held != nullptr ? held->where : stdfs::path{});

        return;
    }

    if (whole_.empty()) {
        table_->columns(cells::Rows{cells::picked(columns_)}.headers());

        return;
    }

    resorted();
}

// The key of Tidy up, which the status line names in the lens sentences; the screen gives it from
// its keys (`Shortcuts`), and the status line says it at once.
void Panel::tidied_by(std::string shown) {
    tidied_by_ = std::move(shown);

    told();
}

// The key of Tidy up as given by the screen; a panel on its own names the built-in one.
std::string Panel::tidied_by() const { return tidied_by_.has_value() ? *tidied_by_ : Shortcuts::built().shown(Act::tidy); }

// Shows only shelf items. As with `hidden`, it is a switch on the panel, and the screen sets it on
// both panels from the settings (`shelf.only`). Outside a shelf it changes nothing, so there is
// nothing to sift.
void Panel::only(bool given) {
    if (only_ == given) return;

    only_ = given;

    if (whole_.empty() || !shelved_) return;

    sift();
}

// Quick search: the cursor jumps to the first entry whose name starts with the typed text, ignoring
// case, because that is how Midnight Commander searches and how people search. No match leaves the
// cursor where it was; an empty text ends the search and the status line returns to the current
// entry. Where the cursor goes is the search's answer (`QuickSearch::typed`); the panel gives it
// the lowercase names, computed once per sift at the first search, and moves the cursor. The jump
// is the search's own move, not the person's, so it does not end the search
// (`ScrollEvent::by_hand`).
void Panel::search(std::string given) {
    const std::size_t rows = computer_ ? places_.size() : shown_.size();

    if (lows_.size() != rows) lows_ = spoken();

    if (const std::optional<std::size_t> to = searching_.typed(std::move(given), lows_, upward_ ? 1 : 0, table_->which()))
        table_->which(*to);

    told();
}

// The search key (Ctrl+S as in Midnight Commander): the first press starts a search with an empty
// text, so that the letters that follow go to the search and not to the command line, and ends a
// quick filter, keeping it (`narrow`); a press during a search with a text goes to the next entry
// whose name starts with it, from the top again after the last.
void Panel::seek() {
    if (!searching_.active()) {
        narrowed_to(true);

        searching_.start();
        told();

        return;
    }

    if (searching_.text().empty()) return;

    const std::size_t rows = computer_ ? places_.size() : shown_.size();

    if (lows_.size() != rows) lows_ = spoken();

    // The move is the search's own, not the person's, so it does not end it.
    if (const std::optional<std::size_t> to = searching_.next(lows_, upward_ ? 1 : 0, table_->which())) table_->which(*to);

    told();
}

// The * of Midnight Commander: inverts the marks of all shown entries except `..`.
void Panel::invert() {
    for (std::size_t at = upward_ ? 1 : 0; at < shown_.size(); ++at) marked_at(at, !marks_.holds(entry(at).where));

    table_->refresh();

    counted();
}

// The entry under the cursor, or null (also on This computer, which has no entries).
const Entry* Panel::current() const {
    const std::optional<std::size_t> which = table_->which();

    return which && *which < shown_.size() ? &entry(*which) : nullptr;
}

// Whether the cursor stands on `..`, whose entry is the directory above: it is entered, never
// opened or offered to a program.
bool Panel::upward() const { return upward_ && table_->which() == std::optional<std::size_t>{0} && !computer_; }

// What stands under the cursor, in one piece, for Quick view and Info, which take the other
// panel's place and do not know the panel. It is a copy, not pointers: the panel's content is
// replaced on every directory read, and the preview reads its data on the pool, long after this
// moment.
Pointed Panel::pointed() const {
    Pointed made;

    if (const Place* spot = place()) made.place = *spot;

    if (const Entry* held = current()) made.entry = *held;

    if (const shelf::Item* one = item()) made.item = *one;

    made.state = stated(*this, upward_).text;
    made.upward = upward();
    made.folder = where_;

    // Inside an archive Info and Quick view take what the archive says of the member: its entry is
    // no file on the disk.
    if (inside_) made.archived = *inside_;

    if (const talcite::archive::Member* one = member()) made.member = *one;

    if (const shelf::Judgment* judged = judgment(); judged != nullptr && made.item) made.judgment = *judged;

    // On `..` of a library's folder, Info counts the library: the lens's verdicts of all its items
    // go with the pointing, which is rare enough for the copy, and so do the items of the finished
    // scan, shared, or the word that the scan still runs, so that Info need not scan the folder a
    // second time over the same share.
    if (made.upward && shelved_) {
        for (const auto& [where, one] : judgments_) made.verdicts.push_back(one.verdict);

        made.items = scanned_;
        made.scanning = shelving_;
    }

    return made;
}

// The header tells how the panel stands: the sort column carries the direction sign from the skin
// (`twa.panel.sort.up` and `twa.panel.sort.down`, like sort-sign-up in Midnight Commander, before
// the title), and the name column carries the filter pattern in brackets while the filter is on;
// otherwise a directory with filtered files would look incomplete. This is computed at layout,
// because only then is the skin known, and the order and filter change without re-sifting the
// headers. The table gets new columns only when they differ; otherwise every frame would recompute
// the rows. Then the frame lays its content out.
void Panel::layout(talcite::ui::Size given) {
    paced();

    if (!computer_) {
        const std::vector<cells::Column> laid = cells::picked(keyed());

        std::vector<talcite::ui::TableColumn> heads = cells::Rows{laid}.headers();

        for (std::size_t at = 0; at < laid.size() && at < heads.size(); ++at) {
            if (cells::order_of(laid[at]) == sort_.order) {
                std::string sign;

                talcite::utf8::encode(skin().glyph(sort_.reverse ? "twa.panel.sort.down" : "twa.panel.sort.up"), sign);

                heads[at].title = sign + heads[at].title;
            }

        }

        const std::vector<talcite::ui::TableColumn>& now = table_->columns();

        const bool same = now.size() == heads.size() &&
                          std::equal(now.begin(), now.end(), heads.begin(), [](const auto& one, const auto& two) {
                              return one.title == two.title && one.wide == two.wide && one.justify == two.justify;
                          });

        if (!same) table_->columns(std::move(heads));
    }

    Frame::layout(given);
}

// Renews the status line and announces that the pointed entry may have changed. It is one place,
// because every change of the status line (a move, new content, a lens result, a search) is exactly
// a moment when the preview next to the panel should look again. Listeners compare for themselves;
// the panel does not know who is watching. The line's color goes with what it says, so it is set
// here too, from the mode alone: during a quick search or a quick filter the line is a field the
// person types into (`twa.input`), otherwise the panel's status.
void Panel::told() {
    if (reading_) {
        readout();
    } else {
        const Inked state = stated(*this, upward_);

        status_->text(state.text);
        status_->marks().all(state.marks);
        status_->role(searching_.active() || narrowing_.active() ? "twa.input" : "twa.panel.status");
    }

    PointedEvent what;

    (void)trigger(what);
}

// The entries an action works on, as in Midnight Commander: the marked ones, or without marks the
// one under the cursor. Never `..`: the marked entries never contain it (`marked`), and the cursor
// on it gives nothing. This knowledge lives here, because only the panel knows whether the first
// row is `..` (`upward_`). What the queue will take away from here is the screen's to leave out
// (`Panels::targets`), since only the screen holds the queue.
std::vector<const Entry*> Panel::targets() const {
    std::vector<const Entry*> made = marked();

    if (!made.empty()) return made;

    const Entry* held = current();

    if (held != nullptr && !(upward_ && table_->which() == std::optional<std::size_t>{0})) made.push_back(held);

    return made;
}

// The shelf item under the cursor, matched by the entry's path, since that is what the panel knows
// about items: the scan saw the same directory as the read, so the entry and the item share their
// path. Files the shelf does not recognize give null, and so does `..`, because its path is the
// directory above, while items lie below.
const shelf::Item* Panel::item() const {
    const Entry* held = current();

    return held == nullptr ? nullptr : placed(held->where);
}

// The lens is computing. Items without a known state get "…", and the old marks of the same
// directory stay until new ones arrive.
void Panel::lensed() {
    lens_due_ = true;

    table_->refresh();
}

// The lens result for the directory the panel holds. The plan's paths are relative to the library
// root, and the lens is computed at the root, so the row is the first part of the path. Several
// items under one row (a folder with two films) give the most urgent verdict (`urgency`).
void Panel::judged(std::vector<shelf::Judgment> given) {
    lens_due_ = false;
    judgments_.clear();

    for (shelf::Judgment& one : given) {
        if (one.from.empty()) continue;

        const bool inside = std::next(one.from.begin()) != one.from.end();
        const std::string row = talcite::fs::to_string(*one.from.begin());

        // An item inside the row's directory lends it its verdict, but not its identity or target.
        if (inside) {
            one.identity.reset();
            one.candidates = 0;
            one.to.clear();
            one.moves = false;
        }

        const auto found = judgments_.find(row);

        if (found == judgments_.end()) judgments_.emplace(row, std::move(one));
        else if (urgency(one.verdict) < urgency(found->second.verdict)) found->second = std::move(one);
    }

    // The lens tells titles, years and states, so an order by the card sorts again, and a filter
    // that asks the card sifts again. Not during a search: a sift would move the cursor under the
    // search's feet; the next sort catches up.
    const bool reordered = carded(sort_.order);

    if ((reordered || (shelved_ && carded(filter_))) && !searching_.active() && !whole_.empty()) {
        if (reordered) resorted();
        else sift();

        return;
    }

    table_->refresh();

    if (!searching_.active()) told();
}

// The lens result for an entry of the current directory, or null.
const shelf::Judgment* Panel::judgment(const stdfs::path& where) const {
    if (judgments_.empty() || where.parent_path() != where_) return nullptr;

    const auto found = judgments_.find(talcite::fs::to_string(where.filename()));

    return found == judgments_.end() ? nullptr : &found->second;
}

// A glyph from the panel's skin, for the lens, which draws state marks in the table's cells.
char32_t Panel::sign(std::string_view key) const { return skin().glyph(key); }

// The skin the panel wears, for what it draws as text with marks (the meter of the lens line).
const talcite::ui::Skin& Panel::worn() const { return skin(); }

// The lens result for the entry under the cursor. `..` needs no guard: its path is the directory
// above, not an entry of this directory.
const shelf::Judgment* Panel::judgment() const {
    const Entry* held = current();

    return held == nullptr ? nullptr : judgment(held->where);
}

// The shelf item at the path, through the index, or null.
const shelf::Item* Panel::placed(const stdfs::path& where) const {
    const auto found = placed_.find(where);

    return found == placed_.end() ? nullptr : &items_[found->second];
}

// The size of a container that arrived after the scan (`Panels::Scales`), matched by path as in
// `item()`. The table caches the rows it showed, so it rereads them and the size column shows the
// new size, but only when the row is in view: two thousand film folders weighed one after another
// would otherwise reread the whole page two thousand times, mostly for rows nobody sees. A row
// scrolled into view later is read anew anyway.
void Panel::weighed(const stdfs::path& item, std::uintmax_t size) {
    const auto found = placed_.find(item);

    if (found == placed_.end()) return;

    items_[found->second].size = size;

    const std::size_t top = table_->first();
    const std::size_t end = std::min(shown_.size(), top + table_->shown());

    for (std::size_t at = top; at < end; ++at)
        if (entry(at).where == item) {
            table_->refresh();

            break;
        }

    // The size of the entry under the cursor is news for the preview next to the panel (Info shows
    // it).
    if (this->item() == &items_[found->second]) told();
}

// Enter on a directory is announced as an event, not through a callback, just as `Button::pick` and
// `ListItem::pick` do in talcite, and for the same reason: a callback would bypass the whole event
// mechanism and be the one place where the event cannot be seen. `PickEvent` bubbles, so the screen
// listens with one handler however many panels there are, and `Event::target()` tells which one;
// no path needs to travel, because the panel answers with its current entry.
//
// Files are filtered out here: only a directory is picked, because a directory is all the panel can
// ask for, including a link that leads to a directory (`reach`), as in Midnight Commander. On This
// computer any place is picked. A file is the screen's to open (`Panels::open_entry`), which picks
// only what is no file.
void Panel::pick() {
    if (computer_) {
        if (place() == nullptr) return;

        talcite::ui::PickEvent one;

        (void)trigger(one);

        return;
    }

    const Entry* held = current();

    if (held == nullptr || (held->kind != Kind::folder && held->reach != Kind::folder)) return;

    talcite::ui::PickEvent one;

    (void)trigger(one);
}

// Toggles the mark of one row. `..` is never marked, and This computer has nothing to mark. The
// count and total of the footer move by this one entry (`Marks::set`), so holding Insert down a
// long directory costs a row per row.
//
// An entry waiting in the queue of file operations is not toggled but taken out of the queue: its
// mark goes, if it had one, and the panel says so (`WithdrawEvent`) to the screen, which holds the
// queue. An entry under way is not toggled at all: its job is on its way and takes nothing back.
// The ones done are no longer busy, so they toggle as any other.
void Panel::toggled(std::size_t at) {
    if (computer_ || (upward_ && at == 0) || at >= shown_.size()) return;

    const bool waits = queued(entry(at).where);

    if (!waits && busy(entry(at).where)) return;

    marked_at(at, !waits && !marks_.holds(entry(at).where));

    counted();

    if (!waits) return;

    WithdrawEvent told{entry(at).where};

    (void)trigger(told);
}

// Takes the mark off the entry at `where`: a file operation is done with it. A mark the filter
// hides goes too, and an unmarked entry is left as it is.
void Panel::unmark(const stdfs::path& where) {
    marks_.take(where);

    if (const auto found = rows_.find(&where); found != rows_.end()) table_->chosen().remove(found->second);

    counted();
}

// Counts the entry at `where` in or out of the queue of file operations (`on`); the marks keep the
// count whatever folder the panel shows (`Marks::waiting`), so coming back to the folder finds the
// entries still dimmed. The rows in view are read again when the panel shows the entry.
void Panel::queued(const stdfs::path& where, bool on) {
    marks_.waiting(where, on);

    if (rows_.contains(&where)) table_->refresh();
}

// Whether the entry at `where` waits in the queue of file operations.
bool Panel::queued(const stdfs::path& where) const { return marks_.waits(where); }

// Counts the entry at `where` in or out of a job that has taken it and works on it (`on`); it stays
// dimmed meanwhile, as one that waits.
void Panel::underway(const stdfs::path& where, bool on) {
    marks_.underway(where, on);

    if (rows_.contains(&where)) table_->refresh();
}

// Whether the queue still has the entry at `where`: waiting for its turn, or under way.
bool Panel::busy(const stdfs::path& where) const { return marks_.busy(where); }

// Sets the mark of every row from `from` to `to` (in either order) to `on`, `..` aside.
void Panel::spread_marks(std::size_t from, std::size_t to, bool on) {
    if (computer_) return;

    const std::size_t low = std::min(from, to);
    const std::size_t high = std::max(from, to);

    for (std::size_t at = low; at <= high && at < shown_.size(); ++at)
        if (!(upward_ && at == 0)) marked_at(at, on);

    counted();
}

// Marks the shown row `at` (`on`) or takes its mark off, in the marks and in the table that shows
// them. The caller keeps `..` out and puts the count in the footer once it is done.
void Panel::marked_at(std::size_t at, bool on) {
    if (on) table_->chosen().add(at);
    else table_->chosen().remove(at);

    marks_.set(entry(at), on);
}

// Puts the count and the total of the shown marks in the footer.
void Panel::counted() { footed(*this, marks_.many(), marks_.bytes()); }

// The row of the table under a screen cell, or nothing on the heading, below the last row and on
// the scrollbar's column. The same count as the table's own: the rows start at `first`, under the
// heading.
std::optional<std::size_t> Panel::row_at(talcite::ui::Spot where) const {
    const talcite::ui::Spot here = table_->local(where);

    // The scrollbar's column is the frame's side, not a row's cell.
    if (table_->scrollbar() && here.x >= table_->area().size.wide - 1) return std::nullopt;

    const int y = here.y - (table_->heading() ? 1 : 0);

    if (y < 0) return std::nullopt;

    const std::size_t at = table_->first() + static_cast<std::size_t>(y);

    if (at >= table_->rows()) return std::nullopt;

    return at;
}

// Marking with Shift, as in Midnight Commander (MarkUp, MarkDown, MarkPageUp and the rest): Shift
// with an arrow toggles the current entry and moves one row; Shift with Page Up, Page Down, Home or
// End moves there and sets every row passed over, the current one included, to the opposite of the
// current one's mark. The screen calls this before the table sees the key, because the table would
// take Shift with an arrow for a plain arrow. Returns whether the key was one of these.
bool Panel::stretched(const talcite::ui::KeyEvent& what) {
    const talcite::ui::Mods mods = what.mods();

    if (!mods.shift || mods.ctrl || mods.alt) return false;

    const talcite::ui::Code code = what.key().code();

    const bool arrow = code == talcite::ui::Code::up || code == talcite::ui::Code::down;
    const bool far = code == talcite::ui::Code::pageup || code == talcite::ui::Code::pagedown ||
                     code == talcite::ui::Code::home || code == talcite::ui::Code::end;

    if (!arrow && !far) return false;

    const std::optional<std::size_t> from = table_->which();

    if (!from.has_value()) return true;

    if (arrow) {
        toggled(*from);

        table_->step(code == talcite::ui::Code::up ? -1 : 1, talcite::ui::Moved::by_hand);

        return true;
    }

    const bool on = *from >= shown_.size() || !marks_.holds(entry(*from).where);

    // The moves are the person's keys, carried out by the panel instead of the table, and say so.
    if (code == talcite::ui::Code::pageup) table_->page(-1, talcite::ui::Moved::by_hand);
    else if (code == talcite::ui::Code::pagedown) table_->page(1, talcite::ui::Moved::by_hand);
    else if (code == talcite::ui::Code::home) table_->which(0, talcite::ui::Moved::by_hand);
    else table_->end(talcite::ui::Moved::by_hand);

    spread_marks(*from, table_->which().value_or(*from), on);

    return true;
}

namespace {

// Whether a character extends a quick search: an ASCII letter or digit, a dot, an underscore, or any
// character beyond ASCII. The + - and * keys are not here: in Midnight Commander they mark, and
// marking is older than searching and more of a reflex. As in Midnight Commander, a search starts
// with its own key (`seek`), because the letters belong to the command line.
bool seekable(char32_t one) {
    return one == U'.' || one == U'_' ||
           (one < 128 && std::isalnum(static_cast<int>(one)) != 0) || one > 127;
}

}

// The panel's keys. During a search the searchable characters extend it, Backspace shortens it, and
// Backspace on an empty text or Esc ends it. Enter, like marking with Insert and the other keys of
// the screen, lives in `Shortcuts` (opening, `Act::open`), so it can be changed in the settings;
// the panel lets it go up to the screen.
bool Panel::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Mods mods = what.mods();

    // The quick filter takes every printable character (also + - * of marking, which a name may
    // hold), Backspace, Esc (the filter from before comes back), Enter (the filter stays, and
    // Enter opens nothing) and Tab (on to the Filter window, `widen`).
    if (!mods.ctrl && !mods.alt && narrowing_.active()) {
        const talcite::ui::Code code = what.key().code();

        if (code == talcite::ui::Code::escape || code == talcite::ui::Code::enter) {
            narrowed_to(code == talcite::ui::Code::enter);

            return true;
        }

        if (code == talcite::ui::Code::tab) {
            widen();

            return true;
        }

        if (code == talcite::ui::Code::backspace) {
            narrow(backspaced(narrowing_.text()));

            return true;
        }

        if (const char32_t letter = what.key().letter(); letter >= U' ') {
            std::string said = narrowing_.text();

            talcite::utf8::encode(letter, said);

            narrow(std::move(said));

            return true;
        }
    }

    if (!mods.ctrl && !mods.alt) {
        if (what.key().code() == talcite::ui::Code::escape && searching_.active()) {
            search({});

            return true;
        }

        if (what.key().code() == talcite::ui::Code::backspace && searching_.active()) {
            search(backspaced(searching_.text()));

            return true;
        }

        if (const char32_t letter = what.key().letter(); searching_.active() && letter != 0 && seekable(letter)) {
            std::string said = searching_.text();

            talcite::utf8::encode(letter, said);

            search(std::move(said));

            return true;
        }
    }

    return Frame::handle(what);
}

// Toggles the mark of the current entry and moves one row down, as Insert does in Midnight
// Commander; `..` is never marked, but the cursor still moves. The keys come from the screen
// (`Shortcuts`).
void Panel::flip() {
    const std::optional<std::size_t> which = table_->which();

    if (!which.has_value()) return;

    toggled(*which);

    table_->step(1, talcite::ui::Moved::by_hand);
}

// Marks every entry, files and folders, except `..`; This computer has nothing to mark.
void Panel::mark_all() {
    if (!computer_ && table_->rows() > 0) spread_marks(0, table_->rows() - 1, true);
}

// A click on the bottom edge of the frame while a filter applies opens the filter window (the
// screen opens it for this panel, `FilterEvent`): the footer says what the filter lets through, and
// the mouse reaches it where it reads it. Elsewhere on the frame a click does nothing.
bool Panel::handle(talcite::ui::ClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left || !filtered() || computer_) return false;

    if (local(what.where()).y != area().size.high - 1) return false;

    FilterEvent asked;

    (void)trigger(asked);

    return true;
}

// A double click with the left button is a gesture like the others (`DoubleClick`, by default the
// gesture of opening): the table lets it through only from a data row and makes that row current,
// and the panel toggles the row when the gesture marks, or hands it to the screen, which carries
// out its action as Enter carries out its own. The right button's double click is no gesture.
bool Panel::handle(talcite::ui::DoubleClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left) return true;

    const std::optional<std::size_t> at = table_->which();

    if (!at.has_value()) return true;

    // The quick filter keeps its filter first: the gesture is the double click's, not the filter's.
    narrowed_to(true);

    const Gesture made{talcite::ui::Mouse::left, true, what.mods()};

    if (!computer_ && marks_with(made)) {
        toggled(*at);

        return true;
    }

    GestureEvent told{made, *at};

    (void)trigger(told);

    return true;
}

// The gestures that mark, from the screen's settings (`Act::mark`).
void Panel::marking(std::vector<Gesture> given) { marking_ = std::move(given); }

// Whether the gesture marks.
bool Panel::marks_with(const Gesture& made) const { return std::find(marking_.begin(), marking_.end(), made) != marking_.end(); }

}
