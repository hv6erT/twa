#include "twa/plandialog.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <version>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/tick.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/match.hpp"
#include "cells.hpp"

#include "decisions.hpp"
#include "dialogs.hpp"
#include "drafts.hpp"
#include "pictures.hpp"
#include "planlines.hpp"
#include "planpane.hpp"
#include "planrows.hpp"
#include "serials.hpp"
#include "tallies.hpp"
#include "text.hpp"

// The plan window is a list in groups, read from the top: first what waits for a decision, then
// what is ready, then what stays where it is. Every item is one row: the name it has now, what will
// become of it in words, and how sure the plan is of what it is (`shelf::confidence`), as a word on
// a colored badge rather than a percentage. A decision is taken in the list itself: under the item
// at the cursor its choices open as rows (the candidates, "none of them", another title; for a
// copy: stay or go to the trash; for another version: beside, in its place, or skip), and Enter or
// Space takes the one at the cursor. The arrow right opens the files the item carries (its moves,
// one row each, from and to), and the arrow left folds them; on a group heading the two arrows fold
// and open the group. Below the list a pane tells about the row at the cursor (`PlanPane`), and
// below the pane a line names the keys.
//
// The window holds three things apart: the plan with the person's decisions (`Decisions`), the
// shape of the list (`Lines`), and the words of its rows (`row_of`). The table asks for a row only
// when it shows it, and every change of the list's shape tells the table which rows it replaced
// (`Table::changed`), so a cursor move, a tick or opening an item's choices costs what is in view,
// however long the plan, and the list stays where it stands on the screen. Only a plan computed
// anew, or a new phase, lays the list again, keeping its shape and its place.
//
// The groups are settled when the window opens and do not change: an item decided in the window
// stays in its place, so the list does not jump under the cursor; the heading counts what is still
// waiting. A choice computes the plan anew on the pool (`chosen`, `rivaled`); meanwhile the window
// takes no other. The window chooses: `chosen()` returns a copy of the plan with only the ticked
// items, all as certain, because `carried` carries out only certain items, and `plan()` returns the
// whole plan with the user's choices, for the match cache. The caller carries it out. A window that
// stays open for it (`stays`) shows the course as well: the sources' answers coming in before the
// choosing (`matching`, `matched`), the bar of the run (`running`) and the result (`finished`).
namespace twa::ui {

namespace {

// The fewest rows of the list, so that a short plan does not turn the window into a bar.
constexpr int plan_least = 8;

// The width of the title field of the search under the list.
constexpr int lettering = 40;

// The width of the year field of the search under the list.
constexpr int yearly = 6;

// The width of the artist field of an album entered by hand.
constexpr int artistic = 24;

// What the window is doing: waiting for the sources' answers, letting the person choose, carrying
// out the choice, or telling how it went.
enum class Phase : std::uint8_t { matching, choosing, running, finished };

// What to search for an item: its recognition, or without one the name on disk without extension.
shelf::Identity wanted_for(const shelf::Placement& one) {
    if (one.recognition) return one.recognition->identity;

    shelf::Identity made;

    made.title = talcite::fs::to_string(one.from.stem());

    return made;
}

// The moment in a report's name: 20261009-153000. `std::format` is C++20; Apple's libc++ provides
// it only from macOS 13.3 (twa targets 11) and otherwise does not define __cpp_lib_format, so there
// we build it by hand.
std::string compacted(std::chrono::sys_seconds when) {
#if defined(__cpp_lib_format)
    return std::format("{:%Y%m%d-%H%M%S}", when);
#else
    const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(when);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss<std::chrono::seconds> time{when - day};

    return std::to_string(static_cast<int>(date.year())) + padded(static_cast<int>(static_cast<unsigned>(date.month()))) +
           padded(static_cast<int>(static_cast<unsigned>(date.day()))) + "-" + padded(static_cast<int>(time.hours().count())) +
           padded(static_cast<int>(time.minutes().count())) + padded(static_cast<int>(time.seconds().count()));
#endif
}

// A path as the system writes it.
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

}

struct PlanDialog::Held {
    PlanDialog* owner = nullptr;

    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;
    shelf::Cause cause = shelf::Cause::tidy;

    // The plan with the person's decisions, and the shape of the list over it. Both are made anew
    // with every plan the window takes (`planted`).
    std::optional<Decisions> decisions;
    std::optional<Lines> lines;

    // The choices of the item whose choices are open, and the file rows of the unfolded items, made
    // when they open, not for every row the table fetches.
    std::vector<Choice> choices;
    std::map<std::size_t, std::vector<talcite::ui::DiffRow>> files;

    // Whether the library was founded just now by twa, from its own guess (`founded`): it stands as
    // the first row, its layouts as its choices.
    bool fresh = false;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<PlanPane> pane;
    std::shared_ptr<talcite::ui::Span> legend;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<talcite::ui::Tick> posters;

    // The hooks of the buttons of the current phase; the buttons and their hooks go together when
    // the phase changes (`aborting`, `armed`, `PlanDialog::finished`).
    Hooks button_hooks;

    // What the window does now; whether it stays open to carry out the choice and tell the result
    // (`stays`), and the tally of the sources' answers or of the run it shows meanwhile.
    Phase phase = Phase::choosing;
    bool staying = false;
    std::shared_ptr<shelf::Tally> tally;

    // The rows that change with the plan and the phase: the sources' problems above the list, the
    // progress or the result above them, and the poster box under the pane.
    std::shared_ptr<talcite::ui::Column> troubles;
    std::shared_ptr<talcite::ui::Column> banner;
    std::shared_ptr<talcite::ui::Column> pictures;

    // The search for another title: a row that stands under the list only while it is in use.
    std::shared_ptr<talcite::ui::Column> slot;
    std::shared_ptr<talcite::ui::Row> seeker;
    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> year;
    std::optional<std::size_t> searching;

    // What an item is, entered by hand: the same kind of row, with the kind (a film or a series;
    // in a music library an album with its artist), the title and the year.
    std::shared_ptr<talcite::ui::Row> enterer;
    std::shared_ptr<talcite::ui::Select> kind;
    std::shared_ptr<talcite::ui::Field> named;
    std::shared_ptr<talcite::ui::Field> dated;
    std::shared_ptr<talcite::ui::Field> artist;
    std::optional<std::size_t> entering;

    // A search on the pool, for another title or every source at once, and the item it is for.
    std::optional<talcite::Promise<void>> seeking;
    std::optional<std::size_t> sought;

    // A choice computes the plan anew on the pool; until then the window takes no other.
    std::optional<talcite::Promise<void>> choosing;

    // The report being written on the pool; meanwhile a second press does nothing.
    std::optional<talcite::Promise<void>> reporting;

    std::optional<shelf::Plan> chosen;

    // Alive while the window is: an answer from the pool that reaches the loop after the window
    // closed finds it expired and touches nothing. Dropping a promise lets go of its links, but an
    // answer already on its way to the loop still carries its own.
    std::shared_ptr<int> life = std::make_shared<int>(0);

    // Whether the window chooses at all: tidying and dropping recognize things, undo and redo only
    // go back.
    [[nodiscard]] bool choosing_kind() const { return cause == shelf::Cause::tidy || cause == shelf::Cause::drop; }

    // Whether the person may choose for the item just now.
    [[nodiscard]] bool choosy(std::size_t item) const { return phase == Phase::choosing && decisions->choosy(item); }

    // What the rows and the pane need to say what they say.
    [[nodiscard]] Looks looks() const {
        return Looks{*decisions, *lines, choices, files, pane->details(), phase == Phase::matching};
    }

    // The line under the cursor, if there is one.
    [[nodiscard]] std::optional<Line> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines->rows()) return std::nullopt;

        return lines->at(*at);
    }

    // The row of an item.
    [[nodiscard]] std::optional<std::size_t> item_row(std::size_t item) const {
        return lines->row(Line{Kind::item, decisions->group(item), item});
    }

    // The most rows the list can have open at once: the most choices of one item, or the layouts of
    // the new library. The window is as tall as the list with those open, so it does not grow and
    // shrink as the cursor walks from item to item.
    [[nodiscard]] std::size_t reach() const {
        const std::size_t laid = fresh && phase == Phase::choosing ? layouts.size() : 0;

        return std::max(decisions->reach(), laid);
    }

    // Gives the table the list anew: rows made only when it fetches them, the cursor on `aim` (or
    // on the first item), the view from `top`.
    void sourced(std::optional<Line> aim, std::size_t top) {
        table->source(
            [this](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;
                const Looks seen = looks();

                for (std::size_t at = from; at < lines->rows() && made.size() < most; ++at) made.push_back(row_of(seen, lines->at(at)));

                return made;
            },
            lines->rows());

        if (lines->rows() == 0) return;

        // The cursor first, on its line, so that the move it announces finds the list as it is (it may
        // open or close choices, moving the cursor's row); then the view where it stood, as far as
        // the cursor stays in it, and the open choices in view.
        table->which(aim ? lines->nearest(*aim) : lines->first());

        const std::size_t at = table->which().value_or(0);
        const auto high = static_cast<std::size_t>(std::max(table->area().size.high - 1, 1));

        table->first(std::clamp(top, at + 1 > high ? at + 1 - high : 0, at));
        shown();
    }

    // Tells the table which rows a change of the list's shape replaced.
    void reshaped(Lines::Change one) {
        if (one.gone > 0 || one.came > 0) table->changed(one.at, one.gone, one.came);
    }

    // Closes the open choices. A cursor on one of them goes to their item first, so that it never
    // stands on a row that goes away.
    void closed() {
        if (!lines->opened()) return;

        if (const std::optional<Line> line = current(); line && line->kind == Kind::choice)
            if (const std::optional<std::size_t> at = item_row(line->item)) table->which(*at);

        reshaped(lines->closing());
        choices.clear();
    }

    // Opens the choices of an item, closing those of another, or opens them anew when the item's
    // list changed; the cursor goes to `aim` when it is given.
    void opened(std::size_t item, std::optional<Line> aim) {
        closed();

        // An answer that comes after the choosing ended (a search still on its way when Carry out
        // was pressed) opens nothing.
        if (!choosy(item)) return;

        choices = decisions->choices(item);
        reshaped(lines->opening(item, choices.size()));

        if (aim) table->which(lines->nearest(*aim));

        shown();
    }

    // Lays the list anew over a plan computed anew or a new phase, in the shape it had: the same
    // groups open, the same items unfolded (with their files as they are now), the same item's
    // choices open while choosing; the view stays and the cursor goes to `aim`.
    void rebuilt(std::optional<Line> aim) {
        const std::size_t top = table->first();
        const std::optional<std::size_t> was = lines->opened();
        const bool lay = lines->laying() && phase == Phase::choosing;

        Lines made(*decisions, fresh);

        for (const Group group : groups)
            if (made.open(group) != lines->open(group)) (void)made.folding(group, lines->open(group));

        (void)made.laid(lay);

        for (auto& [item, rows] : files) {
            rows = rowed(decisions->plan().placements[item], cause);
            (void)made.unfolding(item, rows.size());
        }

        choices.clear();

        if (was && choosy(*was)) {
            choices = decisions->choices(*was);
            (void)made.opening(*was, choices.size());
        }

        lines = std::move(made);

        sourced(aim, top);
    }

    // Scrolls the list so that the choices of the opened item, or the layouts of the new library,
    // stand in view below it, as far as they fit, with the cursor in view. Only the view moves: the
    // table announces it, and `followed` finds nothing to change.
    void shown() {
        const std::optional<std::size_t> at = table->which();

        if (!at) return;

        std::optional<std::size_t> last;

        if (lines->opened() && !choices.empty()) last = lines->row(Line{Kind::choice, Group::decide, *lines->opened(), choices.size() - 1});

        if (lines->laying()) last = lines->row(Line{Kind::layout, Group::decide, 0, layouts.size() - 1});

        if (!last) return;

        const auto high = static_cast<std::size_t>(std::max(table->area().size.high - 1, 1));

        if (*last >= table->first() + high) table->first(std::min(*last - high + 1, *at));
    }

    // Opens the choices of the item under the cursor when it waits for a decision, and closes those
    // of an item the cursor left; on the new library its layouts open, as the choices of an item
    // do. No row under the cursor goes away here, so the table never moves the cursor by itself,
    // and a second call in the same place changes nothing; a view moved meanwhile is announced and
    // finds it so.
    void followed() {
        const std::optional<Line> line = current();

        // Past the choosing the layouts close; a cursor on one of them goes to the library first,
        // and that move does the rest.
        if (line && line->kind == Kind::layout && phase != Phase::choosing) {
            table->which(0);

            return;
        }

        std::optional<std::size_t> now = lines->opened();

        const bool library = line && (line->kind == Kind::library || line->kind == Kind::layout);
        const bool lay = library && phase == Phase::choosing;

        if (!line || line->kind == Kind::group || library) now.reset();
        else if (line->item != lines->opened())
            now = line->group == Group::decide && choosy(line->item) ? std::optional{line->item} : std::nullopt;

        if (now != lines->opened() || lay != lines->laying()) {
            if (now != lines->opened()) {
                reshaped(lines->closing());
                choices.clear();

                if (now) {
                    choices = decisions->choices(*now);
                    reshaped(lines->opening(*now, choices.size()));
                }
            }

            reshaped(lines->laid(lay));
            shown();
        }

        widen();
        told();
    }

    // Asks every source at once about the opened item when the plan's list may be partial: the
    // sources are asked in turn while planning, and the asking stops once a candidate decides. The
    // answers join the list the window offers; an item decided meanwhile keeps its own.
    void widen() {
        const std::optional<std::size_t> open = lines->opened();

        if (!open || !decisions->searchable() || seeking || decisions->widened(*open)) return;

        const shelf::Placement& one = decisions->plan().placements[*open];

        if (one.twin || one.rival || !one.chosen || one.confirmed) return;

        const std::size_t item = *open;

        decisions->widening(item);
        sought = item;

        seeking.emplace(shelf::sought(*search, wanted_for(one))
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}, item](std::vector<shelf::Ranked> got) {
                                if (alive.expired()) return;

                                decisions->found(item, shelf::joined(decisions->offered(item), std::move(got), *search));
                                seeking.reset();
                                sought.reset();

                                if (lines->opened() == item) opened(item, current());

                                table->refresh();
                                told();
                            })
                            .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                if (alive.expired()) return;

                                pane->said(troubled(why, Lang::instance()));
                                seeking.reset();
                                sought.reset();
                            }));
    }

    // Fills the pane below the list for the line under the cursor.
    void told() { pane->told(looks(), current(), sought && lines->opened() == sought); }

    // The number of ticked items on the carry-out button, with the decisions still waiting, and the
    // button enabled only when something is ticked. Outside the choosing there is no such button.
    void counted() {
        if (!carry) return;

        const Lang& said = Lang::instance();
        const std::size_t many = decisions->ticked_many();
        const std::size_t waiting = decisions->waiting();

        std::string text = filled(said.get(branch(cause), "carry", "text"), {std::to_string(many)});

        if (waiting > 0) text += filled(said.counted(waiting, "plan", "waiting"), {std::to_string(waiting)});

        carry->text(text);
        carry->enabled(many > 0);
    }

    // The rows in view, the button and the pane after a decision that changes words, not the shape.
    void refreshed() {
        table->refresh();
        counted();
        told();
    }

    // Ticks or unticks an item, as a decision taken.
    void toggled(std::size_t item) {
        if (!decisions->tickable(item)) return;

        decisions->tick(item, !decisions->ticked(item));

        refreshed();
    }

    // Takes a choice: a candidate or none of them computes the plan anew on the pool (with the
    // series' years and episode titles from the source), another version is placed anew; a copy and
    // a skip only tick or untick. The search opens the fields for another title.
    void take(const Line& line) {
        if (choosing || line.index >= choices.size()) return;

        const std::size_t item = line.item;
        const Choice choice = choices[line.index];

        switch (choice.pick) {
            case Pick::search: opened_search(item); return;
            case Pick::own: opened_entry(item); return;
            case Pick::keep:
            case Pick::skip:
                decisions->tick(item, false);
                refreshed();
                return;
            case Pick::bin:
                decisions->tick(item, true);
                refreshed();
                return;
            case Pick::version:
            case Pick::replace: {
                const shelf::Rivalry how = choice.pick == Pick::replace ? shelf::Rivalry::replace : shelf::Rivalry::version;

                recomputed(shelf::rivaled(decisions->plan(), item, how), item, true, line);
                return;
            }
            case Pick::candidate:
            case Pick::none: break;
        }

        followed_up(item, choice.pick == Pick::candidate ? std::optional{choice.index} : std::nullopt, line);
    }

    // Has the item follow one of the candidates it offers, or none of them, and computes the plan
    // anew on the pool (with the series' years and episode titles from the source), the cursor going
    // to `aim` after it.
    void followed_up(std::size_t item, std::optional<std::size_t> candidate, Line aim) {
        shelf::Plan given = decisions->plan();

        given.placements[item].candidates = decisions->offered(item);

        const shelf::Search kept = search.value_or(shelf::Search{});

        recomputed(shelf::chosen(std::move(given), item, candidate).then([kept](shelf::Plan made) {
            return shelf::aired(std::move(made), kept, codecs::json());
        }),
                   item, candidate.has_value(), aim);
    }

    // Waits for a plan computed anew on the pool after a choice about `item`, then ticks the item or
    // not (never a clash), counts it as decided, and lays the list anew with the cursor on `aim`.
    // The plan's list of candidates is the one the window offered, so the choices stand as they
    // stood and the cursor finds the one taken in its place.
    void recomputed(talcite::Promise<shelf::Plan> made, std::size_t item, bool tick, Line aim) {
        choosing.emplace(std::move(made)
                             .here()
                             .then([this, alive = std::weak_ptr<int>{life}, item, tick, aim](shelf::Plan got) {
                                 if (alive.expired()) return;

                                 decisions->replaced(std::move(got), item, tick);
                                 rebuilt(aim);
                                 counted();
                                 told();
                                 choosing.reset();
                             })
                             .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                 if (alive.expired()) return;

                                 pane->said(why.what());
                                 choosing.reset();
                             }));
    }

    // Opens the fields for another title under the list, filled with what the item is known as, and
    // puts the cursor in the title.
    void opened_search(std::size_t item) {
        if (!decisions->searchable() || !choosing_kind()) return;

        const shelf::Identity wanted = wanted_for(decisions->plan().placements[item]);

        closed_entry();

        searching = item;
        title->text(wanted.title);
        year->text(wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

        if (!slot->children().contains(seeker.get())) slot->children().add(seeker);

        title->focus();
    }

    // Closes the fields for another title and gives the list the cursor back.
    void closed_search() {
        searching.reset();

        if (slot->children().contains(seeker.get())) (void)slot->children().remove(seeker.get());

        table->focus();
    }

    // Opens the fields for what the item is, entered by hand, filled with what it is known as, and
    // puts the cursor in the title.
    void opened_entry(std::size_t item) {
        if (!choosing_kind() || phase != Phase::choosing) return;

        closed_search();

        const shelf::Identity wanted = wanted_for(decisions->plan().placements[item]);

        entering = item;
        named->text(wanted.title);
        dated->text(wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

        if (artist) artist->text(wanted.by);

        if (kind) kind->which(wanted.kind == shelf::Kind::series ? 1 : 0);

        if (!slot->children().contains(enterer.get())) slot->children().add(enterer);

        named->focus();
    }

    // Closes the fields of an entry by hand and gives the list the cursor back.
    void closed_entry() {
        entering.reset();

        if (slot->children().contains(enterer.get())) (void)slot->children().remove(enterer.get());

        table->focus();
    }

    // Takes what the fields say the item is: a candidate made of it (`shelf::handmade`) joins the
    // list the item offers, or stands where the same entry already does, and the item follows it at
    // once, as it would a candidate from a source. A title is needed; a year that is not a number
    // stops with a sentence, an empty one means no year.
    void typed_in() {
        if (!entering || choosing) return;

        const Lang& said = Lang::instance();
        const std::size_t item = *entering;

        shelf::Identity made;

        made.title = named->text();

        if (made.title.empty()) {
            pane->said(said.get("plan", "entering", "untitled"));

            return;
        }

        const std::optional<shelf::Years> years = years_in(dated->text());

        if (!years) {
            pane->said(said.get("candidates", "badyear"));

            return;
        }

        made.years = *years;

        if (decisions->plan().library.realm == shelf::Realm::music) {
            made.kind = shelf::Kind::album;
            made.by = artist ? artist->text() : std::string{};
        } else {
            made.kind = kind && kind->which() == std::optional<std::size_t>{1} ? shelf::Kind::series : shelf::Kind::movie;
        }

        const shelf::Candidate by_hand = shelf::handmade(std::move(made));

        std::vector<shelf::Ranked> list = decisions->offered(item);

        const auto same = std::find_if(list.begin(), list.end(), [&by_hand](const shelf::Ranked& one) {
            return keyed(one.candidate) == keyed(by_hand);
        });

        const auto at = static_cast<std::size_t>(same - list.begin());

        if (same == list.end()) list.push_back(shelf::Ranked{by_hand, 1.0});

        decisions->found(item, std::move(list));
        closed_entry();

        const Line aim{Kind::choice, decisions->group(item), item, at};

        opened(item, aim);
        followed_up(item, at, aim);
        refreshed();
    }

    // Searches for another title from the fields, the kind from what the item is known as. A year
    // that is not a number stops the search with a sentence; an empty one means no year. The answer
    // becomes the list the item offers, and the cursor goes to its first candidate; nothing found
    // leaves the list as it was, with a sentence.
    void searched() {
        if (!searching) return;

        // A search started by hand takes the place of one still on its way (asking every source, or
        // an earlier title).
        seeking.reset();
        sought.reset();

        const Lang& said = Lang::instance();
        const std::size_t item = *searching;

        shelf::Identity asked;

        asked.kind = wanted_for(decisions->plan().placements[item]).kind;
        asked.title = title->text();

        const std::optional<shelf::Years> years = years_in(year->text());

        if (!years) {
            pane->said(said.get("candidates", "badyear"));

            return;
        }

        asked.years = *years;

        pane->said(said.get("candidates", "searching"));
        sought = item;

        seeking.emplace(shelf::sought(*search, asked)
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}, item](std::vector<shelf::Ranked> got) {
                                if (alive.expired()) return;

                                // Nothing found leaves the item's choices as they were.
                                const bool empty = got.empty();

                                if (!empty) decisions->found(item, std::move(got));

                                seeking.reset();
                                sought.reset();
                                closed_search();

                                const Group group = decisions->group(item);

                                opened(item, empty ? Line{Kind::item, group, item} : Line{Kind::choice, group, item, 0});
                                refreshed();

                                if (empty) pane->said(Lang::instance().get("candidates", "empty"));
                            })
                            .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                if (alive.expired()) return;

                                pane->said(troubled(why, Lang::instance()));
                                seeking.reset();
                                sought.reset();
                            }));
    }

    // Opens or closes a group; the in-order group is only a count. The cursor stands on the heading,
    // above the rows that go or come.
    void folded(Group group, bool open) {
        if (group == Group::tidy || lines->open(group) == open) return;

        if (const std::optional<std::size_t> at = lines->row(Line{Kind::group, group})) table->which(*at);

        reshaped(lines->folding(group, open));

        if (!lines->opened()) choices.clear();

        told();
    }

    // Ticks or unticks every box of a group.
    void all_of(Group group, bool tick) {
        if (decisions->tick_all(group, tick)) refreshed();
    }

    // Shows the files of an item under it (and under its choices), or folds them; the cursor goes
    // to the item first, above the rows that go or come.
    void unfolded(std::size_t item, bool open) {
        if (open == (lines->unfolded(item) > 0)) return;

        std::vector<talcite::ui::DiffRow> rows;

        if (open) {
            rows = rowed(decisions->plan().placements[item], cause);

            if (rows.empty()) return;
        }

        if (const std::optional<std::size_t> at = item_row(item)) table->which(*at);

        const std::size_t many = rows.size();

        if (open) files[item] = std::move(rows);

        reshaped(lines->unfolding(item, many));

        if (!open) files.erase(item);

        told();
    }

    // The cursor to the next group heading below, or the previous one above (and from inside a
    // group, its own heading first).
    void leapt(bool down) {
        const std::optional<std::size_t> at = table->which();

        if (!at) return;

        if (const std::optional<std::size_t> to = down ? lines->heading_after(*at) : lines->heading_before(*at)) table->which(*to);
    }

    // The keys of the list. Space ticks an item or takes a choice, Enter takes a choice or goes to an
    // item's choices, the arrows fold and unfold, `/` searches another title, `=` enters what the item
    // is by hand, `+` and `-` tick and untick a whole group, Ctrl with an arrow leaps between groups.
    bool keyed_in(const talcite::ui::KeyEvent& what) {
        const std::optional<Line> line = current();

        if (!line) return false;

        // Outside the choosing the list only shows: the arrows walk and fold, nothing is ticked or
        // chosen; the letters of the buttons still reach them.
        if (phase != Phase::choosing) {
            const char32_t letter = what.key().letter();

            if (what.key().code() == talcite::ui::Code::enter || letter == U' ' || letter == U'/' || letter == U'=' || letter == U'+' ||
                letter == U'-')
                return true;

            if (what.key().code() != talcite::ui::Code::left && what.key().code() != talcite::ui::Code::right) return false;
        }

        // On the new library and its layouts: Enter and Space take the layout at the cursor, and the
        // keys of the items do nothing.
        if ((line->kind == Kind::library || line->kind == Kind::layout) && !what.mods().ctrl && !what.mods().alt) {
            const char32_t letter = what.key().letter();

            if (what.key().code() == talcite::ui::Code::enter || letter == U' ') {
                entered(*line);

                return true;
            }

            if (what.key().code() == talcite::ui::Code::left || what.key().code() == talcite::ui::Code::right || letter == U'/' ||
                letter == U'=' || letter == U'+' || letter == U'-')
                return true;

            return false;
        }

        if (what.mods().ctrl) {
            if (what.key().code() == talcite::ui::Code::down || what.key().code() == talcite::ui::Code::up) {
                leapt(what.key().code() == talcite::ui::Code::down);

                return true;
            }

            return false;
        }

        if (what.mods().alt) return false;

        switch (what.key().code()) {
            case talcite::ui::Code::enter: entered(*line); return true;
            case talcite::ui::Code::right:
                if (line->kind == Kind::group) folded(line->group, true);
                else unfolded(line->item, true);

                return true;
            case talcite::ui::Code::left:
                if (line->kind == Kind::group) folded(line->group, false);
                else if (lines->unfolded(line->item) > 0) unfolded(line->item, false);
                else if (line->kind != Kind::item)
                    if (const std::optional<std::size_t> at = item_row(line->item)) table->which(*at);

                return true;
            default: break;
        }

        const char32_t letter = what.key().letter();

        if (letter == U' ') {
            if (line->kind == Kind::group) folded(line->group, !lines->open(line->group));
            else if (line->kind == Kind::choice) take(*line);
            else toggled(line->item);

            return true;
        }

        if (letter == U'+' || letter == U'-') {
            all_of(line->group, letter == U'+');

            return true;
        }

        if (letter == U'/') {
            const shelf::Placement* one = line->kind != Kind::group ? &decisions->plan().placements[line->item] : nullptr;

            if (one != nullptr && choosy(line->item) && !one->twin && !one->rival) opened_search(line->item);

            return true;
        }

        if (letter == U'=') {
            const shelf::Placement* one = line->kind != Kind::group ? &decisions->plan().placements[line->item] : nullptr;

            if (one != nullptr && choosy(line->item) && !one->twin && !one->rival) opened_entry(line->item);

            return true;
        }

        return false;
    }

    // Enter: a choice is taken; on an item that has choices the cursor goes to the one it follows,
    // or the first, opening them when the item is not waiting for a decision; on a heading the
    // group opens or closes.
    void entered(const Line& line) {
        if (phase != Phase::choosing && line.kind != Kind::group) return;

        // On the new library the cursor goes to its present layout; a layout other than the present
        // one is announced (`LaidEvent`) for the caller to found the library anew and plan again.
        if (line.kind == Kind::library) {
            const auto at = std::find(layouts.begin(), layouts.end(), decisions->plan().library.layout);

            table->which(lines->nearest(Line{Kind::layout, Group::decide, 0, static_cast<std::size_t>(at - layouts.begin())}));

            return;
        }

        if (line.kind == Kind::layout) {
            if (layouts[line.index] == decisions->plan().library.layout) return;

            LaidEvent what{layouts[line.index]};

            (void)owner->trigger(what);

            return;
        }

        if (line.kind == Kind::group) {
            folded(line.group, !lines->open(line.group));

            return;
        }

        if (line.kind == Kind::choice) {
            take(line);

            return;
        }

        if (!choosy(line.item)) return;

        const std::vector<Choice> all = decisions->choices(line.item);

        std::size_t aim = 0;

        for (std::size_t at = 0; at < all.size(); ++at)
            if (decisions->taken(line.item, all[at])) aim = at;

        opened(line.item, Line{Kind::choice, line.group, line.item, aim});
        widen();
        told();
    }

    // Takes a plan to show: the person's decisions over it and the list in its resting shape, the
    // sources' problems above the list, and the poster box when some candidate has a picture. What
    // was found, opened or unfolded for an earlier plan goes.
    void planted(shelf::Plan made) {
        const Lang& said = Lang::instance();

        decisions.emplace(std::move(made), search);
        lines.emplace(*decisions, fresh);
        choices.clear();
        files.clear();

        const shelf::Plan& plan = decisions->plan();

        // A problem with a source stands above the list, wrapped: the column gives the list what is
        // left.
        troubles->children().clear();

        if (!plan.hitches.empty()) {
            const auto hitch = std::make_shared<talcite::ui::Span>(hitched(plan.hitches, said));

            hitch->role("twa.hint");
            hitch->wrapped(true);

            troubles->children().add(hitch);
        }

        // Posters and album covers, on request, for the ticked items that follow a candidate with a
        // picture: when tidying or dropping with sources and some candidate in the plan has one,
        // even one not chosen, because the person may still choose it.
        const bool postered = decisions->searchable() && choosing_kind() &&
                              std::any_of(plan.placements.begin(), plan.placements.end(), [this](const shelf::Placement& one) {
                                  return std::any_of(one.candidates.begin(), one.candidates.end(), [this](const shelf::Ranked& each) {
                                      return shelf::picturable(*search, each.candidate);
                                  });
                              });

        pictures->children().clear();
        posters.reset();
        pane->pictorial(postered && images.bound());

        if (postered) {
            const char* words = plan.library.realm == shelf::Realm::music ? "covers" : "posters";

            posters = std::make_shared<talcite::ui::Tick>(said.get("plan", words, "text"));

            if (std::size_t at = 0; !said.get("plan", words, "key").empty())
                posters->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("plan", words, "key"), at)});

            pictures->children().add(posters);
        }
    }

    // Shows a plan just taken: the cursor on the first item, in what waits for a decision when
    // anything does, its choices open, and the list from its top, the first heading in view.
    void opening_view() {
        sourced(std::nullopt, 0);
        followed();
        table->first(0);
        counted();
        told();
    }

    // The bar of a phase above the list: the counts of the tally under the `Lang` key (`after`
    // once `over` is set), and the bar itself.
    void barred(const char* key, std::shared_ptr<const std::atomic<bool>> over, std::string after) {
        banner->children().clear();
        banner->children().add(std::make_shared<Counted>(tally, key, std::move(over), std::move(after)));
        banner->children().add(std::make_shared<Tallied>(50, tally));
    }

    // Abort as the only button while the sources answer or the plan is carried out: the tally stops
    // after what is under way, and what came stays.
    void aborting() {
        const Lang& said = Lang::instance();

        owner->buttons().clear();
        button_hooks.clear();
        carry.reset();

        const auto halt = owner->buttons().add(said.get("dialog", "abort", "text"));

        if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
            halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

        button_hooks.push_back(halt->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            if (tally) tally->halt();

            return true;
        }));

        // The focus may have stood on a button that is gone; in the window it goes to the list.
        if (owner->root() != nullptr) table->focus();
    }

    // The buttons of the choosing: carry out (counting the ticked ones and what still waits), the
    // report, and Cancel. Carry out hands over the ticked items as certain; a window that stays
    // announces the choice and waits for the run, any other closes.
    void armed() {
        const Lang& said = Lang::instance();
        PlanDialog& self = *owner;

        self.buttons().clear();
        button_hooks.clear();

        carry = self.buttons().add(std::string{});

        const auto report = self.buttons().add(said.get("plan", "report", "text"));
        const auto cancel = self.buttons().add(said.get("dialog", "cancel", "text"));

        for (const auto& [button, part, key] :
             {std::tuple{carry, branch(cause), "carry"}, std::tuple{report, "plan", "report"}, std::tuple{cancel, "dialog", "cancel"}}) {
            std::size_t at = 0;

            const std::string& letter = said.get(part, key, "key");

            if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
        }

        carry->primary(true);

        // The report goes to .twa/reports in the library root, under the date and time, next to
        // the history twa keeps there anyway, without asking for a place. It is written on the
        // pool; the first line of the pane says where it lies. The promise is released in the last
        // link, not in `finally`, because that link itself belongs to the promise being released.
        button_hooks.push_back(report->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            if (reporting) return true;

            const shelf::Plan& plan = decisions->plan();
            const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
            const std::string stamp = compacted(cells::localized(now));
            const std::filesystem::path folder = plan.library.root / ".twa" / "reports";
            const std::filesystem::path where = folder / talcite::fs::from_string("plan-" + stamp + ".txt");
            const std::string text = reported(plan);

            reporting.emplace(talcite::fs::make_folder(folder)
                                  .then([where, text] { return talcite::fs::write(where, talcite::bytes(text)); })
                                  .here()
                                  .then([this, alive = std::weak_ptr<int>{life}, where] {
                                      if (alive.expired()) return;

                                      pane->said(filled(Lang::instance().get("plan", "report", "saved"), {spelled(where)}));
                                      reporting.reset();
                                  })
                                  .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                      if (alive.expired()) return;

                                      pane->said(filled(Lang::instance().get("plan", "report", "failed"), {why.what()}));
                                      reporting.reset();
                                  }));

            return true;
        }));

        button_hooks.push_back(carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            PlanDialog& window = *owner;
            const auto held = window.shared_from_this();

            // A choice still being computed has not reached the plan yet: carrying out now would
            // leave it out.
            if (choosing) return true;

            chosen = decisions->carried(posters && posters->ticked());

            if (!staying) {
                window.close();

                return true;
            }

            // Until the run shows its bar the window is already past the choosing: a second press,
            // or a key in the list, would start or change a run that is on its way.
            phase = Phase::running;
            carry->enabled(false);

            ChosenEvent what;

            (void)window.trigger(what);

            return true;
        }));

        button_hooks.push_back(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            PlanDialog& window = *owner;
            const auto held = window.shared_from_this();

            window.close();

            return true;
        }));
    }
};

// Builds the window: the sources' problems above the list, then the progress or the result, the
// list in its groups, the fields for another title while they are in use, the pane and the line of
// keys below it, the poster box, and the buttons of the phase.
PlanDialog::PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search,
                       talcite::Seam<talcite::ImageProvider> images)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("plan", "title"), {spelled(plan.library.root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.owner = this;
    kept.search = std::move(search);
    kept.images = std::move(images);
    kept.cause = plan.cause;

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->role("twa.table");

    // The badge column is as wide as the longest word of confidence or its heading, with a cell on
    // each side, so the colored badge reads as a badge. Undo and redo recognize nothing and have no
    // such column.
    std::vector<talcite::ui::TableColumn> columns{talcite::ui::TableColumn{said.get("plan", "before"), 0, talcite::ui::Justify::left},
                                                  talcite::ui::TableColumn{said.get(branch(kept.cause), "after"), 0, talcite::ui::Justify::left}};

    if (kept.choosing_kind()) {
        int badge = talcite::measured(said.get("plan", "confidence", "title")).wide;

        for (const shelf::Confidence level : {shelf::Confidence::full, shelf::Confidence::high, shelf::Confidence::medium,
                                              shelf::Confidence::low, shelf::Confidence::minimal})
            badge = std::max(badge, talcite::measured(said.get("plan", "confidence", confident(level))).wide + 2);

        columns.push_back(talcite::ui::TableColumn{said.get("plan", "confidence", "title"), badge, talcite::ui::Justify::center});
    }

    kept.table->columns(std::move(columns));

    kept.pane = std::make_shared<PlanPane>(kept.search, kept.images);
    kept.legend = std::make_shared<talcite::ui::Span>(
        said.get("plan", "keys", kept.choosing_kind() && kept.search && !kept.search->sources.empty() ? "full"
                                 : kept.choosing_kind()                                               ? "chosen"
                                                                                                      : "plain"));
    kept.legend->role("twa.hint");

    kept.title = std::make_shared<talcite::ui::Field>(lettering);
    kept.year = std::make_shared<talcite::ui::Field>(yearly);
    kept.seeker = std::make_shared<talcite::ui::Row>(1);
    kept.seeker->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
    kept.seeker->children().add(kept.title);
    kept.seeker->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
    kept.seeker->children().add(kept.year);
    kept.slot = std::make_shared<talcite::ui::Column>();

    // In a film library the kind is a film or a series; in a music library an album, with its artist.
    kept.named = std::make_shared<talcite::ui::Field>(lettering);
    kept.dated = std::make_shared<talcite::ui::Field>(yearly);
    kept.enterer = std::make_shared<talcite::ui::Row>(1);

    if (plan.library.realm == shelf::Realm::music) {
        kept.artist = std::make_shared<talcite::ui::Field>(artistic);
        kept.enterer->children().add(std::make_shared<talcite::ui::Span>(said.get("plan", "entering", "artist")));
        kept.enterer->children().add(kept.artist);
    } else {
        kept.kind = std::make_shared<talcite::ui::Select>(std::vector<std::string>{said.get("kind", "movie"), said.get("kind", "series")});
        kept.enterer->children().add(kept.kind);
    }

    kept.enterer->children().add(std::make_shared<talcite::ui::Span>(said.get("plan", "entering", "title")));
    kept.enterer->children().add(kept.named);
    kept.enterer->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
    kept.enterer->children().add(kept.dated);

    kept.troubles = std::make_shared<talcite::ui::Column>();
    kept.banner = std::make_shared<talcite::ui::Column>();
    kept.pictures = std::make_shared<talcite::ui::Column>();

    // The window is as tall as the list, but not taller than the room (`spare` has taken the menu and
    // key bar rows from it): a row for the column titles and a row for each line, with the most rows
    // an item opens. The wish must give the same answer when asked for the size and when painting
    // (`Footed` in talcite), so it subtracts only what stands below the list in the same column;
    // otherwise every question would subtract from a smaller room, and the excess would go into
    // empty rows by the buttons.
    const Held* mine = &kept;

    const auto box = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        const int below = 1 + mine->pane->rows() + (mine->posters ? 1 : 0) + (mine->searching || mine->entering ? 1 : 0);
        const auto rows = static_cast<int>(std::min<std::size_t>(1 + mine->lines->steady() + mine->reach(), INT32_MAX));
        const int most = std::max(room.high - below, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, plan_least), most)};
    });

    box->children().add(kept.table);

    // The progress or the result above the list takes its rows only in those phases, as many as
    // its lines need at the width of the window.
    const auto banner = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, mine->banner->wants(room).high};
    });

    banner->children().add(kept.banner);

    const auto pane = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::min(mine->pane->rows(), room.high)};
    });

    pane->children().add(kept.pane);

    // The fields for another title, or for an entry by hand, take their row only while they are in
    // use.
    const auto seeking = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return mine->searching || mine->entering ? talcite::ui::Size{room.wide, std::min(1, room.high)} : talcite::ui::Size{};
    });

    seeking->children().add(kept.slot);

    body()->children().add(kept.troubles);
    body()->children().add(banner);
    body()->children().add(box);
    body()->children().add(seeking);
    body()->children().add(pane);
    body()->children().add(kept.legend);
    body()->children().add(kept.pictures);

    spare(*this);
    keep(helpful(*this, "plan"));

    kept.planted(std::move(plan));
    kept.armed();
    kept.opening_view();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return true;
    }));

    keep(kept.table->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return kept_->keyed_in(what); }));

    // A double click takes what Enter takes.
    keep(kept.table->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        if (const std::optional<Line> line = kept_->current()) kept_->entered(*line);

        return true;
    }));

    // A candidate's details came: its row shows its direction too.
    keep(kept.pane->on<DetailedEvent>([this](DetailedEvent&) {
        kept_->table->refresh();

        return true;
    }));

    // Enter in a field of the search searches; Esc there closes the search, not the window.
    keep(kept.seeker->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        kept_->searched();

        return true;
    }));

    for (const std::shared_ptr<talcite::ui::Field>& field : {kept.title, kept.year})
        keep(field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            kept_->closed_search();

            return true;
        }));

    // Enter in a field of an entry by hand takes it; Esc there closes the fields.
    keep(kept.enterer->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        kept_->typed_in();

        return true;
    }));

    std::vector<std::shared_ptr<talcite::ui::Node>> entries{kept.named, kept.dated};

    if (kept.artist) entries.push_back(kept.artist);
    if (kept.kind) entries.push_back(kept.kind);

    for (const std::shared_ptr<talcite::ui::Node>& field : entries)
        keep(field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            kept_->closed_entry();

            return true;
        }));

    // Esc closes the window while choosing and after the result; while the sources answer or the
    // plan is carried out it is Abort, as in the windows with a bar.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        Held& mine = *kept_;

        if (mine.phase == Phase::matching || mine.phase == Phase::running) {
            if (mine.tally) mine.tally->halt();

            return true;
        }

        const auto held = shared_from_this();

        close();

        return true;
    }));
}

PlanDialog::~PlanDialog() = default;

// The plan to carry out: only the ticked items, all as certain; nothing when the window was
// cancelled.
std::optional<shelf::Plan> PlanDialog::chosen() const { return kept_->chosen; }

// The whole plan with the user's choices, for the match cache.
const shelf::Plan& PlanDialog::plan() const { return kept_->decisions->plan(); }

// The window stays open after Carry out: it announces the choice (`ChosenEvent`) and waits for the
// run to show its progress (`running`) and its result (`finished`).
void PlanDialog::stays() { kept_->staying = true; }

// The plan's library was founded just now by twa from its own guess: it stands as the first row of
// the list, its layouts as its choices, and taking another one is announced (`LaidEvent`). The
// cursor may stand on the library itself, when there is no item to start on: its layouts open at
// once.
void PlanDialog::founded() {
    Held& mine = *kept_;

    mine.fresh = true;
    mine.rebuilt(mine.current());
    mine.followed();
    mine.table->first(0);
    mine.told();
}

// The sources are being asked: the window shows the plan as it stands, with a bar of the answers
// above it, and Abort; nothing can be chosen until the answers are in (`matched`).
void PlanDialog::matching(std::shared_ptr<shelf::Tally> tally) {
    Held& mine = *kept_;

    mine.phase = Phase::matching;
    mine.tally = std::move(tally);
    mine.barred("matching", nullptr, {});
    mine.aborting();
    mine.rebuilt(mine.current());
    mine.told();
}

// The plan with the sources' answers: the window shows it anew, and the person chooses.
void PlanDialog::matched(shelf::Plan plan) {
    Held& mine = *kept_;

    mine.phase = Phase::choosing;
    mine.tally.reset();
    mine.banner->children().clear();
    mine.planted(std::move(plan));
    mine.armed();

    // The buttons are new, so the focus, which may have stood on Abort, goes to the list.
    if (root() != nullptr) mine.table->focus();

    mine.opening_view();
}

// The choice is being carried out: the bar of the run above the list (descriptions and posters
// first when `over` is not yet set), and Abort.
void PlanDialog::running(std::shared_ptr<shelf::Tally> tally, std::shared_ptr<const std::atomic<bool>> over) {
    Held& mine = *kept_;
    const bool covered = mine.decisions->plan().library.realm == shelf::Realm::music;

    mine.phase = Phase::running;
    mine.tally = std::move(tally);
    mine.closed_search();
    mine.closed_entry();
    mine.barred(covered ? "covering" : "readying", std::move(over), Lang::instance().get(branch(mine.cause), "carrying"));
    mine.aborting();
    mine.rebuilt(mine.current());
    mine.told();
}

// The result of the run, in the sentences of the message it replaces, and Close; the caller adds
// what follows from it (Undo, Show the rest).
void PlanDialog::finished(std::string said) {
    Held& mine = *kept_;

    mine.phase = Phase::finished;
    mine.tally.reset();
    mine.banner->children().clear();

    const auto told = std::make_shared<talcite::ui::Span>(said);

    told->wrapped(true);
    mine.banner->children().add(told);

    buttons().clear();
    mine.button_hooks.clear();

    const auto closing = buttons().add(Lang::instance().get("history", "close", "text"));

    if (std::size_t at = 0; !Lang::instance().get("history", "close", "key").empty())
        closing->keys().add(talcite::ui::Key{talcite::utf8::decode(Lang::instance().get("history", "close", "key"), at)});

    closing->primary(true);

    mine.button_hooks.push_back(closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    // The focus, which may have stood on Abort, goes to Close, so that Enter closes the window.
    if (root() != nullptr) closing->focus();

    mine.rebuilt(mine.current());
    mine.told();
}

// Keeps the hook of a button someone else added to the buttons of the current phase. The hook goes
// together with those buttons when the phase changes, as the hooks of the window's own buttons do.
void PlanDialog::keep_in_phase(talcite::ui::Hook one) { kept_->button_hooks.push_back(std::move(one)); }

}
