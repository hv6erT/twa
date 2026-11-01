#include "twa/outcomedialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"

#include "cells.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"

// The result window of dropping into a library: every drop-in into the library since the window
// last closed, each as a group of its items, the summary of all of them above the list, what the
// row under the cursor means in the pane under it, and three buttons that are always there: Close,
// Decide on the rest (what stayed outside the library) and Undo ticked. A button with nothing to do
// is dimmed, never hidden, and says in brackets how many items it would take. The window only
// shows and chooses: the rest goes out as a `RestEvent`, the ticks as a `RevertEvent`, Enter on an
// item brought in as a `RecognizeEvent`, and the screen does the work and tells the window back
// (`gathered`, `reverted`, `reverting`), also which files of the rest left the disk meanwhile
// (`missing`): they no longer count to it.
namespace twa::ui {

namespace {

constexpr int list_least = 8;
constexpr int pane_rows = 3;

// The path as the system spells it, with backslashes on Windows.
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

// Whether an item stayed outside the library: skipped, left unticked or never reached, and not
// decided on in a later drop-in since.
bool waiting(const Arrival& one) {
    return !one.later && (one.fate == Fate::skipped || one.fate == Fate::outside || one.fate == Fate::stopped);
}

// Whether an item stayed outside the library and is still there to decide on: its file has not
// left the disk meanwhile (`vanished`, which the screen finds out).
bool resting(const Arrival& one) { return waiting(one) && !one.vanished; }

// Whether an item came in and can be ticked to be undone: it is in the entry (`part`), and neither
// undone nor decided on later.
bool tickable(const Arrival& one) {
    return one.part.has_value() && !one.later && one.undid != Undid::undone &&
           (one.fate == Fate::brought || one.fate == Fate::lacking);
}

// Whether an item came into the library in its drop-in, whatever happened to it after.
bool came(const Arrival& one) { return one.fate == Fate::brought || one.fate == Fate::lacking; }

// Whether a drop-in tried to bring an item in: everything but what was left unticked and an
// identical copy, which had nothing to bring.
bool tried(const Arrival& one) { return one.fate != Fate::outside && one.fate != Fate::present; }

// The key of an item's mark among the glyphs, and the role it is painted in: the tones of the plan
// window's marks, so every skin already colors them.
std::pair<std::string, std::string> marked(const Arrival& one) {
    if (one.later) return {"twa.outcome.later", "twa.state.unknown"};
    if (one.undid == Undid::undone && one.stranded) return {"twa.outcome.stranded", "twa.state.doubtful"};
    if (one.undid == Undid::undone) return {"twa.outcome.undone", "twa.state.unknown"};

    switch (one.fate) {
        case Fate::brought: return {"twa.outcome.brought", "twa.state.certain"};
        case Fate::lacking: return {"twa.outcome.lacking", "twa.state.doubtful"};
        case Fate::present: return {"twa.outcome.present", "twa.state.tidy"};
        case Fate::skipped: return {"twa.outcome.skipped", "twa.state.clashing"};
        case Fate::outside: return {"twa.outcome.outside", "twa.state.unknown"};
        case Fate::stopped: return {"twa.outcome.stopped", "twa.state.clashing"};
    }

    return {"twa.outcome.brought", "twa.state.certain"};
}

// The name of the folder a thing lay in, quoted, or the whole path of a folder without a name (the
// root of a drive).
std::string quoted_folder(const std::filesystem::path& folder) {
    const std::filesystem::path name = folder.filename();

    return filled(Lang::instance().get("outcome", "folder"), {spelled(name.empty() ? folder : name)});
}

// What the second column says of an item of a drop-in (`group`): where it stands in the library, or
// why it is not there. An item undone after F6 went back to its folder, unless it could not and
// lies in the library's trash; after F5 the copy lies there.
std::string placed(const Dropping& group, const Arrival& one) {
    const Lang& said = Lang::instance();

    if (one.later) return filled(said.get("outcome", "row", "later"), {cells::clocked(*one.later)});

    if (one.undid == Undid::undone) {
        if (one.stranded || !group.moving) return said.get("outcome", "row", "undone");

        return filled(said.get("outcome", "row", "returned"), {quoted_folder(one.from.parent_path())});
    }

    if (waiting(one) && one.vanished) return said.get("outcome", "row", "vanished");

    switch (one.fate) {
        case Fate::brought:
        case Fate::lacking: return one.where;
        case Fate::present: return said.get("outcome", "row", "present");
        case Fate::outside: return said.get("outcome", "row", "outside");
        case Fate::stopped: return said.get("outcome", "row", "stopped");
        case Fate::skipped:
            switch (one.missed) {
                case shelf::Amiss::taken: return said.get("outcome", "row", "taken");
                case shelf::Amiss::gone: return said.get("outcome", "row", "gone");
                case shelf::Amiss::refused: return said.get("outcome", "row", "refused");
            }
    }

    return one.where;
}

// Where the items of a drop-in came from: the folder they lay in, quoted, or several folders.
std::string whence(const Dropping& one) {
    const Lang& said = Lang::instance();

    std::set<std::filesystem::path> folders;

    for (const Arrival& each : one.arrivals) folders.insert(each.from.parent_path());

    if (folders.size() != 1) return said.get("outcome", "folders");

    return quoted_folder(*folders.begin());
}

// Why an undo left an item of a drop-in (`group`) as it was, in the pane. A file that was to go
// back after F6 names the place the system did not let it go to.
std::string kept_said(Undid why, const Dropping& group, const Arrival& one) {
    const Lang& said = Lang::instance();

    switch (why) {
        case Undid::undone: return {};
        case Undid::altered: return said.get("outcome", "pane", "altered");
        case Undid::taken: return said.get("outcome", "pane", "blocked");
        case Undid::gone: return said.get("outcome", "pane", "nothing");
        case Undid::refused:
            return group.moving ? filled(said.get("outcome", "pane", "unreturned"), {spelled(one.from)}) : said.get("outcome", "pane", "failed");
        case Undid::stopped: return said.get("outcome", "pane", "halted");
    }

    return {};
}

}

struct OutcomeDialog::Held {
    struct Line {
        std::size_t group = 0;
        std::optional<std::size_t> item{};
    };

    // What the window holds, for the window it belongs to.
    explicit Held(OutcomeDialog& window) : owner(window) {}

    OutcomeDialog& owner;
    std::filesystem::path library;
    std::chrono::days keep{0};
    std::vector<Dropping> droppings;
    std::vector<Line> lines;
    std::set<std::pair<std::size_t, std::size_t>> ticked;
    bool busy = false;

    std::shared_ptr<talcite::ui::Column> summary;
    std::shared_ptr<talcite::ui::Table> table;
    std::vector<std::shared_ptr<talcite::ui::Status>> pane;
    std::shared_ptr<HintStatus> legend;
    std::shared_ptr<talcite::ui::Button> rest;
    std::shared_ptr<talcite::ui::Button> undo;

    // The rows: each drop-in's heading and its items under it, in the order they came.
    void laid() {
        lines.clear();

        for (std::size_t group = 0; group < droppings.size(); ++group) {
            lines.push_back(Line{group, std::nullopt});

            for (std::size_t item = 0; item < droppings[group].arrivals.size(); ++item) lines.push_back(Line{group, item});
        }
    }

    // The line under the cursor, if there is one.
    [[nodiscard]] std::optional<Line> line() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return std::nullopt;

        return lines[*at];
    }

    // The tick of a drop-in: [x] when all it brought is ticked, [-] when some is, [ ] when none,
    // and nothing when there is nothing in it to tick.
    [[nodiscard]] std::string group_box(std::size_t group) const {
        std::size_t can = 0;
        std::size_t on = 0;

        for (std::size_t item = 0; item < droppings[group].arrivals.size(); ++item) {
            if (!tickable(droppings[group].arrivals[item])) continue;

            ++can;

            if (ticked.contains({group, item})) ++on;
        }

        if (can == 0) return {};

        return on == 0 ? "[ ]" : on == can ? "[x]" : "[-]";
    }

    // The heading of a drop-in: when it ran and where its items came from, how many of those it
    // tried came, and whether Cancel stopped it or an undo took some or all of it back.
    [[nodiscard]] std::string headed(std::size_t group) const {
        const Lang& said = Lang::instance();
        const Dropping& one = droppings[group];

        const auto many = [&one](auto test) { return std::count_if(one.arrivals.begin(), one.arrivals.end(), test); };

        const auto brought = many(came);
        const auto all = many(tried);
        const auto undone = many([](const Arrival& each) { return each.undid == Undid::undone; });

        std::string made = filled(said.get("outcome", "group"),
                                  {cells::clocked(one.when), whence(one), std::to_string(brought), std::to_string(all)});

        if (one.halted) made += said.get("outcome", "cut");

        if (undone > 0) made += undone == brought ? said.get("outcome", "undone") : filled(said.get("outcome", "undone_some"), {std::to_string(undone)});

        return made;
    }

    // The row of a line: a heading spans the row after its tick; an item has its tick, its mark,
    // what it is and where it stands now.
    [[nodiscard]] talcite::ui::TableRow row_of(const Line& at) const {
        if (!at.item) {
            return {talcite::ui::TableCell{group_box(at.group), "twa.table.mark"}, talcite::ui::TableCell{},
                    talcite::ui::TableCell{headed(at.group), "twa.plan.group", true}};
        }

        const Arrival& one = droppings[at.group].arrivals[*at.item];
        const auto [glyph, role] = marked(one);
        const std::string box = tickable(one) ? (ticked.contains({at.group, *at.item}) ? "[x]" : "[ ]") : std::string{};
        const bool faded = one.later || one.undid == Undid::undone;

        return {talcite::ui::TableCell{box, "twa.table.mark"},
                talcite::ui::TableCell{talcite::utf8::encode(owner.skin().glyph(glyph)), role},
                talcite::ui::TableCell{one.what, faded ? "twa.review.aside" : std::string{}},
                talcite::ui::TableCell{placed(droppings[at.group], one), faded || !came(one) ? "twa.review.aside" : std::string{}}};
    }

    // Gives the table its rows anew, for as many lines as there are now. The rows are made when the
    // table shows them, so a long list costs only what is in view.
    void sourced() {
        table->source(
            [this](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < lines.size() && made.size() < most; ++at) made.push_back(row_of(lines[at]));

                return made;
            },
            lines.size());
    }

    // The summary above the list, over all the drop-ins: how many items came of how many tried
    // (with the number of drop-ins when there are several), or where Cancel stopped; what stayed
    // outside and why; what came with gaps; and what was undone or could not be.
    void summarized() {
        const Lang& said = Lang::instance();

        std::size_t all = 0;
        std::size_t brought = 0;
        std::size_t skipped = 0;
        std::size_t unticked = 0;
        std::size_t stopped = 0;
        std::size_t undescribed = 0;
        std::size_t unpostered = 0;
        std::size_t uncovered = 0;
        std::size_t undone = 0;
        std::size_t kept = 0;
        std::size_t strays = 0;
        bool halted = false;

        for (const Dropping& group : droppings) {
            halted = halted || group.halted;

            for (const Arrival& one : group.arrivals) {
                if (tried(one)) ++all;
                if (came(one)) ++brought;

                if (resting(one)) {
                    if (one.fate == Fate::skipped) ++skipped;
                    if (one.fate == Fate::outside) ++unticked;
                    if (one.fate == Fate::stopped) ++stopped;
                }

                if (one.undid == Undid::undone) ++undone;
                else if (one.undid) ++kept;

                if (one.undid == Undid::undone && one.stranded) ++strays;

                if (!came(one) || one.undid == Undid::undone) continue;

                if (one.undescribed) ++undescribed;
                if (one.unpictured) ++(group.covered ? uncovered : unpostered);
            }
        }

        const std::string done = std::to_string(brought);
        const std::string whole = std::to_string(all);

        std::vector<std::string> said_lines;

        if (droppings.size() == 1)
            said_lines.push_back(halted ? filled(said.counted(all, "plan", "halted"), {done, whole})
                                        : filled(said.counted(all, "drop", "done"), {done, whole}));
        else
            said_lines.push_back(filled(said.counted(all, "outcome", halted ? "halted" : "done"), {done, whole, std::to_string(droppings.size())}));

        if (const std::size_t outside = skipped + unticked + stopped; outside > 0) {
            std::string why;

            for (const auto& [many, key] : {std::pair{skipped, "skipped"}, std::pair{unticked, "unticked"}, std::pair{stopped, "stopped"}}) {
                if (many == 0) continue;

                if (!why.empty()) why += ", ";

                why += filled(said.get("outcome", "part", key), {std::to_string(many)});
            }

            said_lines.push_back(filled(said.get("outcome", "outside"), {std::to_string(outside), why}));
        }

        if (undescribed > 0) said_lines.push_back(filled(said.get("plan", "undescribed"), {std::to_string(undescribed)}));
        if (unpostered > 0) said_lines.push_back(filled(said.get("plan", "unpostered"), {std::to_string(unpostered)}));
        if (uncovered > 0) said_lines.push_back(filled(said.get("plan", "uncovered"), {std::to_string(uncovered)}));
        if (undone > 0) said_lines.push_back(filled(said.get("outcome", "reverted"), {std::to_string(undone)}));
        if (strays > 0) said_lines.push_back(filled(said.get("outcome", "strays"), {std::to_string(strays)}));
        if (kept > 0) said_lines.push_back(filled(said.get("outcome", "kept"), {std::to_string(kept)}));

        summary->children().clear();

        for (std::string& one : said_lines) {
            const auto line = std::make_shared<talcite::ui::Span>(std::move(one));

            line->wrapped(true);
            summary->children().add(line);
        }

        // An empty row parts the summary from the list.
        summary->children().add(std::make_shared<talcite::ui::Span>(" "));
    }

    // Fills the pane for the line under the cursor: on a heading when and whence the drop-in came,
    // its entry in the history and what its tick does; on an item what became of it, where it came
    // from and what can still be done with it.
    void told() {
        const Lang& said = Lang::instance();

        std::array<std::string, pane_rows> lines_of{" ", " ", " "};

        if (const std::optional<Line> at = line(); at && !at->item) {
            const Dropping& one = droppings[at->group];

            lines_of[0] = filled(said.get("outcome", "pane", "group"), {cells::clocked(one.when), whence(one)});

            if (one.entry != 0) lines_of[1] = filled(said.get("outcome", "pane", "entry"), {std::to_string(one.entry)});

            if (!group_box(at->group).empty()) lines_of[2] = said.get("outcome", "pane", "ticks");
        } else if (at) {
            const Dropping& group = droppings[at->group];
            const Arrival& one = group.arrivals[*at->item];
            const std::string whence_said =
                filled(said.get("outcome", "pane", group.moving ? "moved" : "copied"), {spelled(one.from)});
            const std::string target = spelled(library.filename()) + spelled(std::filesystem::path{"/"}) + one.where;

            if (one.later) {
                lines_of = {one.what, filled(said.get("outcome", "pane", "later"), {cells::clocked(*one.later)}), whence_said};
            } else if (one.undid == Undid::undone && one.stranded) {
                const shelf::Stranded& stray = *one.stranded;
                const std::size_t days = static_cast<std::size_t>(std::max<long long>(keep.count(), 0));

                lines_of = {filled(said.get("outcome", "pane", "stranded"), {one.what, spelled(stray.origin)}),
                            stray.why == shelf::Amiss::taken ? said.get("outcome", "pane", "occupied")
                                                             : filled(said.get("outcome", "pane", "unreachable"), {spelled(stray.home)}),
                            days == 0 ? said.get("outcome", "pane", "binned_ever")
                                      : filled(said.counted(days, "outcome", "pane", "binned"), {std::to_string(days)})};
            } else if (one.undid == Undid::undone) {
                lines_of = {filled(said.get("outcome", "pane", "brought"), {one.what, target}),
                            group.moving ? filled(said.get("outcome", "pane", "returned"), {spelled(one.from)}) : said.get("outcome", "pane", "undone"),
                            said.get("outcome", "pane", "redo")};
            } else if (came(one)) {
                std::string notes;

                const auto add = [&notes](const std::string& more) {
                    if (more.empty()) return;

                    if (!notes.empty()) notes += " ";

                    notes += more;
                };

                if (one.undid) add(kept_said(*one.undid, group, one));
                if (one.undescribed) add(said.get("outcome", "pane", "undescribed"));
                if (one.unpictured) add(said.get("outcome", "pane", group.covered ? "uncovered" : "unpostered"));

                if (notes.empty()) notes = said.get("outcome", "pane", one.part ? "recognize" : "history");

                lines_of = {filled(said.get("outcome", "pane", "brought"), {one.what, target}), whence_said, notes};
            } else if (one.fate == Fate::present) {
                lines_of = {one.what, said.get("outcome", "pane", "present"), whence_said};
            } else {
                const char* why = one.fate == Fate::outside   ? "outside"
                                  : one.fate == Fate::stopped ? "stopped"
                                  : one.missed == shelf::Amiss::taken ? "taken"
                                  : one.missed == shelf::Amiss::gone  ? "gone"
                                                                      : "refused";

                // A refusal says in the system's own words what was refused, when it gave them.
                const bool worded = one.fate == Fate::skipped && one.missed == shelf::Amiss::refused && !one.detail.empty();
                const std::string reason = worded ? filled(said.get("outcome", "pane", "refused_for"), {one.detail}) : said.get("outcome", "pane", why);

                if (one.vanished) lines_of = {reason, filled(said.get("outcome", "pane", "vanished"), {spelled(one.from)}), said.get("outcome", "pane", "unrested")};
                else lines_of = {reason, filled(said.get("outcome", "pane", "stayed"), {spelled(one.from.parent_path())}), said.get("outcome", "pane", "rest")};
            }
        }

        for (std::size_t at = 0; at < pane.size(); ++at) pane[at]->text(lines_of[at]);
    }

    // What stays outside the library to decide on, in the order of the drop-ins.
    [[nodiscard]] std::size_t rested() const {
        std::size_t made = 0;

        for (const Dropping& group : droppings) made += static_cast<std::size_t>(std::count_if(group.arrivals.begin(), group.arrivals.end(), resting));

        return made;
    }

    // The buttons follow what there is: how many items stay outside, how many are ticked; neither
    // works while an undo of this window runs.
    void buttoned() {
        const Lang& said = Lang::instance();
        const std::size_t outside = rested();
        const std::size_t chosen = ticked.size();

        const auto counted = [&said](const char* key, std::size_t many) {
            const std::string text = said.get("outcome", key, "text");

            return many == 0 ? text : filled(said.get("outcome", "counted"), {text, std::to_string(many)});
        };

        rest->text(counted("rest", outside));
        rest->enabled(outside > 0 && !busy);
        undo->text(counted("undo", chosen));
        undo->enabled(chosen > 0 && !busy);
    }

    // Everything that shows follows the drop-ins and the ticks; the list keeps its rows and its
    // cursor.
    void refreshed() {
        table->refresh();
        summarized();
        told();
        buttoned();
    }

    // Space on an item ticks it or takes the tick off; on a heading it ticks all the drop-in
    // brought, or takes all the ticks off when all were on.
    void toggled(const Line& at) {
        const Dropping& group = droppings[at.group];

        if (at.item) {
            if (!tickable(group.arrivals[*at.item])) return;

            const std::pair<std::size_t, std::size_t> key{at.group, *at.item};

            if (!ticked.erase(key)) ticked.insert(key);
        } else {
            const bool all = group_box(at.group) == "[x]";

            for (std::size_t item = 0; item < group.arrivals.size(); ++item) {
                if (!tickable(group.arrivals[item])) continue;

                if (all) ticked.erase({at.group, item});
                else ticked.insert({at.group, item});
            }
        }

        refreshed();
    }

    // + and - tick everything that can be undone, or take every tick off.
    void all_of(bool on) {
        ticked.clear();

        if (on)
            for (std::size_t group = 0; group < droppings.size(); ++group)
                for (std::size_t item = 0; item < droppings[group].arrivals.size(); ++item)
                    if (tickable(droppings[group].arrivals[item])) ticked.insert({group, item});

        refreshed();
    }

    // The rest to decide on, as a drop-in of its own: the items outside the library from the
    // drop-ins into the same folder that took or copied as the first of them did, since one plan
    // drops into one folder in one way. What came from elsewhere waits for the next press, which
    // the button's count tells. `only` narrows the rest to one item, for Enter on its row.
    [[nodiscard]] std::optional<Rest> rest_of(std::optional<std::pair<std::size_t, std::size_t>> only) const {
        std::optional<Rest> made;

        for (std::size_t group = 0; group < droppings.size(); ++group) {
            const Dropping& one = droppings[group];

            for (std::size_t item = 0; item < one.arrivals.size(); ++item) {
                if (!resting(one.arrivals[item])) continue;

                if (only && *only != std::pair{group, item}) continue;

                if (!made) made = Rest{one.into, one.moving, {}};

                if (made->into == one.into && made->moving == one.moving) made->these.push_back(one.arrivals[item].from);
            }
        }

        return made;
    }

    // Hands the rest to the screen, which opens the plan of a drop-in over it; the window stays,
    // and the result of that drop-in joins it.
    void decided(std::optional<std::pair<std::size_t, std::size_t>> only) {
        std::optional<Rest> rest_now = rest_of(only);

        if (!rest_now || busy) return;

        RestEvent what{std::move(*rest_now)};

        (void)owner.trigger(what);
    }

    // Enter: on an item outside the library its own plan, as Decide on the rest for it alone; on
    // an item brought in, Recognize as... for it.
    void entered() {
        const std::optional<Line> at = line();

        if (!at || !at->item) return;

        const Arrival& one = droppings[at->group].arrivals[*at->item];

        if (resting(one)) {
            decided(std::pair{at->group, *at->item});

            return;
        }

        if (!came(one) || one.undid == Undid::undone || one.later || one.at.empty()) return;

        RecognizeEvent what{one.at};

        (void)owner.trigger(what);
    }

    // Undo ticked: the ticks by entry, the newest entry first, since undoing goes back in time. The
    // window waits for the answer (`reverted`), its buttons dimmed.
    void reverted_now() {
        if (ticked.empty() || busy) return;

        std::map<std::uint64_t, std::vector<std::size_t>, std::greater<>> by_entry;

        for (const auto& [group, item] : ticked) {
            const Dropping& one = droppings[group];

            if (const std::optional<std::size_t> part = one.arrivals[item].part; part && one.entry != 0) by_entry[one.entry].push_back(*part);
        }

        std::vector<Reverting> chosen;

        for (auto& [entry, parts] : by_entry) chosen.push_back(Reverting{entry, std::move(parts)});

        busy = true;
        buttoned();

        RevertEvent what{std::move(chosen)};

        (void)owner.trigger(what);
    }

    // A click on the tick of a row ticks as Space does; anywhere else the table has only moved the
    // cursor.
    void clicked(const talcite::ui::ClickEvent& what) {
        if (what.button() != talcite::ui::Mouse::left) return;

        const talcite::ui::Spot here = table->local(what.where());

        if (here.y < 1 || here.x < 0 || here.x >= 3) return;

        const std::size_t row = table->first() + static_cast<std::size_t>(here.y - 1);

        if (row < lines.size()) toggled(lines[row]);
    }

    // The keys of the list: Space, + and -, and Enter.
    bool keyed_in(const talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl || what.mods().alt) return false;

        const char32_t letter = what.key().letter();

        if (letter == U'+' || letter == U'-') {
            all_of(letter == U'+');

            return true;
        }

        if (letter == U' ') {
            if (const std::optional<Line> at = line()) toggled(*at);

            return true;
        }

        if (what.key().code() == talcite::ui::Code::enter) {
            entered();

            return true;
        }

        return false;
    }
};

// Builds the window for the library at `library`, whose trash keeps what goes there for `trash`
// days (none: for good), empty: the drop-ins come with `gathered`. The summary stands above the
// list; under it the pane, the keys and the buttons.
OutcomeDialog::OutcomeDialog(std::filesystem::path library, std::chrono::days trash)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("outcome", "title"), {spelled(library.filename())})),
      kept_(std::make_unique<Held>(*this)) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.library = std::move(library);
    kept.keep = trash;

    kept.summary = std::make_shared<talcite::ui::Column>();

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->role("twa.table");
    kept.table->columns({talcite::ui::TableColumn{std::string{}, 3, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{std::string{}, 1, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("outcome", "what"), 0, talcite::ui::Justify::left, 2},
                         talcite::ui::TableColumn{said.get("outcome", "where"), 0, talcite::ui::Justify::left, 3}});

    for (int at = 0; at < pane_rows; ++at) kept.pane.push_back(std::make_shared<talcite::ui::Status>());

    kept.legend = std::make_shared<HintStatus>(said.get("outcome", "keys"));

    const auto lower = std::make_shared<talcite::ui::Column>();

    for (const std::shared_ptr<talcite::ui::Status>& one : kept.pane) lower->children().add(one);

    lower->children().add(kept.legend);

    // The list is as tall as its rows, but not taller than the room left by the summary above it
    // and what stands under it, and never shorter than a few rows.
    const Held* mine = &kept;
    const std::weak_ptr<talcite::ui::Column> under = lower;

    const auto box = std::make_shared<talcite::ui::Box>([mine, under](talcite::ui::Size room) {
        const auto below = under.lock();
        const int taken = (below ? below->wants(room).high : 0) + mine->summary->wants(room).high;
        const auto rows = static_cast<int>(std::min<std::size_t>(1 + mine->lines.size(), 1U << 20U));
        const int most = std::max(room.high - taken, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, list_least), most)};
    });

    box->children().add(kept.table);

    body()->children().add(kept.summary);
    body()->children().add(box);
    body()->children().add(lower);

    spare(*this);
    keep(helpful(*this, "plan"));
    keep(escapable(*this));

    const auto closing = buttoned_as(*this, "history", "close");

    closing->primary(true);

    kept.rest = buttoned_as(*this, "outcome", "rest");
    kept.undo = buttoned_as(*this, "outcome", "undo");

    closes(*closing);

    keep(kept.rest->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->decided(std::nullopt);

        return true;
    }));

    keep(kept.undo->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->reverted_now();

        return true;
    }));

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->told();

        return true;
    }));

    keep(kept.table->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return kept_->keyed_in(what); }));

    keep(kept.table->on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
        kept_->clicked(what);

        return false;
    }));

    keep(kept.table->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        kept_->entered();

        return true;
    }));

    kept.laid();
    kept.sourced();
    kept.refreshed();
}

OutcomeDialog::~OutcomeDialog() = default;

// A drop-in has ended: its group joins the list below the others, and the items an earlier group
// left outside that this one took up again are decided on later, at the moment of this one. The
// cursor stays where it was; a first group puts it on its heading.
void OutcomeDialog::gathered(Dropping one) {
    Held& kept = *kept_;

    std::set<std::filesystem::path> taken_up;

    for (const Arrival& each : one.arrivals) taken_up.insert(each.from);

    for (Dropping& group : kept.droppings)
        for (Arrival& each : group.arrivals)
            if (resting(each) && taken_up.contains(each.from)) each.later = one.when;

    const std::size_t was = kept.lines.size();

    kept.droppings.push_back(std::move(one));
    kept.laid();

    if (was == 0) kept.sourced();
    else kept.table->changed(was, 0, kept.lines.size() - was);

    kept.refreshed();
}

// The undo of the items of entry `entry` has ended: each item it was asked to undo is undone or
// says why not (`how`, by the item's place in the entry), an item taken with F6 that could not go
// back says why it lies in the library's trash, and each loses its tick.
void OutcomeDialog::reverted(std::uint64_t entry, const std::map<std::size_t, Reverted>& how) {
    Held& kept = *kept_;

    for (std::size_t group = 0; group < kept.droppings.size(); ++group) {
        Dropping& one = kept.droppings[group];

        if (one.entry != entry) continue;

        for (std::size_t item = 0; item < one.arrivals.size(); ++item) {
            Arrival& each = one.arrivals[item];

            if (!each.part) continue;

            const auto found = how.find(*each.part);

            if (found == how.end()) continue;

            each.undid = found->second.how;
            each.stranded = found->second.stranded;
            kept.ticked.erase({group, item});
        }
    }

    kept.refreshed();
}

// An undo of this window runs (`on`), or has ended: meanwhile neither Undo nor the rest works.
void OutcomeDialog::reverting(bool on) {
    kept_->busy = on;
    kept_->buttoned();
}

// The files of the items that stayed outside the library, those gone from the disk too, so that
// the screen can look whether they are there (`missing`); in the order of the drop-ins.
std::vector<std::filesystem::path> OutcomeDialog::outside() const {
    std::vector<std::filesystem::path> made;

    for (const Dropping& group : kept_->droppings)
        for (const Arrival& one : group.arrivals)
            if (waiting(one)) made.push_back(one.from);

    return made;
}

// Which of those files the disk no longer has (`gone`): their items no longer count to the rest
// and say so; one that came back counts again.
void OutcomeDialog::missing(const std::set<std::filesystem::path>& gone) {
    bool changed = false;

    for (Dropping& group : kept_->droppings)
        for (Arrival& one : group.arrivals) {
            if (!waiting(one)) continue;

            const bool now = gone.contains(one.from);

            changed = changed || now != one.vanished;
            one.vanished = now;
        }

    if (changed) kept_->refreshed();
}

// The drop-ins the window holds, in the order they came.
const std::vector<Dropping>& OutcomeDialog::droppings() const { return kept_->droppings; }

// The root of the library the drop-ins went into.
const std::filesystem::path& OutcomeDialog::library() const { return kept_->library; }

}
