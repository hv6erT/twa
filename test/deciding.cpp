#include "decisions.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "planlines.hpp"

#include "proving.hpp"

// The plan window's model on its own, without the window: the person's decisions over a plan with
// the counts they keep (`Decisions`), and the shape of the list (`Lines`) checked against the list
// laid out by hand after thousands of changes, together with what each change says it replaced.

using namespace twa::shelf;
using twa::ui::Choice;
using twa::ui::Decisions;
using twa::ui::Group;
using LineKind = twa::ui::Kind;
using twa::ui::Line;
using twa::ui::Lines;
using twa::ui::Pick;

namespace {

// A candidate film with an id.
Candidate film(const std::string& id) {
    Candidate made;

    made.source = "tmdb";
    made.id = id;
    made.card.identity.title = "Film " + id;

    return made;
}

// An item of the given standing, with `candidates` candidates.
Placement standing(Standing how, std::size_t at, std::size_t candidates = 0) {
    Placement made;

    made.from = "f" + std::to_string(at) + ".mkv";
    made.to = "F" + std::to_string(at);
    made.standing = how;

    for (std::size_t one = 0; one < candidates; ++one)
        made.candidates.push_back(Ranked{film(std::to_string(at) + "-" + std::to_string(one)), 0.5});

    return made;
}

// A tidying plan with items of every standing, in a shuffled order: doubtful ones with candidates,
// certain, clashing, unknown and in order.
Plan mixed(std::size_t many) {
    Plan made;

    made.cause = Cause::tidy;

    const Standing kinds[] = {Standing::doubtful, Standing::certain, Standing::clashing, Standing::unknown, Standing::tidy};

    for (std::size_t at = 0; at < many; ++at) {
        const Standing how = kinds[(at * 7 + at / 3) % 5];

        made.placements.push_back(standing(how, at, how == Standing::doubtful ? 1 + at % 3 : 0));
    }

    return made;
}

// The shape of the list as the trial keeps it by hand.
struct Shape {
    std::map<Group, bool> open;
    std::optional<std::size_t> opened;
    std::size_t choices = 0;
    std::map<std::size_t, std::size_t> files;
    bool laying = false;
};

// The list laid out line by line from the shape, the way the window shows it.
std::vector<Line> laid(const Decisions& decisions, const Shape& shape, bool library) {
    std::vector<Line> made;

    if (library) {
        made.push_back(Line{LineKind::library});

        if (shape.laying)
            for (std::size_t at = 0; at < twa::ui::layouts.size(); ++at) made.push_back(Line{LineKind::layout, Group::decide, 0, at});
    }

    for (const Group group : twa::ui::groups) {
        const std::vector<std::size_t>& items = decisions.items(group);

        if (items.empty()) continue;

        made.push_back(Line{LineKind::group, group});

        if (group == Group::tidy || !shape.open.at(group)) continue;

        for (const std::size_t item : items) {
            made.push_back(Line{LineKind::item, group, item});

            if (shape.opened == item)
                for (std::size_t at = 0; at < shape.choices; ++at) made.push_back(Line{LineKind::choice, group, item, at});

            if (const auto at = shape.files.find(item); at != shape.files.end())
                for (std::size_t one = 0; one < at->second; ++one) made.push_back(Line{LineKind::file, group, item, one});
        }
    }

    return made;
}

// A small generator of numbers, the same on every system.
struct Dice {
    std::uint64_t state = 0x2545f4914f6cdd1dULL;

    // The next number below `below`.
    std::size_t roll(std::size_t below) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;

        return static_cast<std::size_t>((state >> 33) % below);
    }
};

// Whether the lines agree with the list laid out by hand, row by row and line by line, and the
// headings, the first item and the steady rows with it.
bool agrees(const Lines& lines, const std::vector<Line>& want) {
    if (lines.rows() != want.size()) return false;

    std::size_t steady = 0;
    std::optional<std::size_t> first;
    std::vector<std::size_t> headings;

    for (std::size_t row = 0; row < want.size(); ++row) {
        if (!(lines.at(row) == want[row])) return false;

        if (lines.row(want[row]) != row) return false;

        if (want[row].kind != LineKind::choice && want[row].kind != LineKind::layout) ++steady;

        if (want[row].kind == LineKind::item && !first) first = row;

        if (want[row].kind == LineKind::group) headings.push_back(row);
    }

    if (lines.steady() != steady || lines.first() != first.value_or(0)) return false;

    for (std::size_t row = 0; row < want.size(); ++row) {
        std::optional<std::size_t> after;
        std::optional<std::size_t> before;

        for (const std::size_t heading : headings) {
            if (heading > row && !after) after = heading;
            if (heading < row) before = heading;
        }

        if (lines.heading_after(row) != after || lines.heading_before(row) != before) return false;
    }

    return true;
}

// Whether a change says truly which rows it replaced: what stood before it and after it stays.
bool told(const std::vector<Line>& was, const std::vector<Line>& now, Lines::Change change) {
    if (change.gone == 0 && change.came == 0) return was == now;

    if (change.at + change.gone > was.size() || change.at + change.came > now.size()) return false;

    if (was.size() - change.gone + change.came != now.size()) return false;

    for (std::size_t at = 0; at < change.at; ++at)
        if (!(was[at] == now[at])) return false;

    for (std::size_t at = change.at + change.gone; at < was.size(); ++at)
        if (!(was[at] == now[at - change.gone + change.came])) return false;

    return true;
}

// Walks the lines through random changes, checking each against the list laid out by hand.
void walked(bool library) {
    const Decisions decisions{mixed(60), std::nullopt};

    Lines lines{decisions, library};
    Shape shape;

    for (const Group group : twa::ui::groups) shape.open[group] = lines.open(group);

    std::vector<Line> was = laid(decisions, shape, library);

    ought(agrees(lines, was));

    Dice dice;

    for (int turn = 0; turn < 3000; ++turn) {
        const std::size_t item = dice.roll(decisions.size());
        const bool shown = decisions.group(item) != Group::tidy;

        Lines::Change change;

        switch (dice.roll(5)) {
            case 0:
                if (shape.opened) {
                    change = lines.closing();
                    shape.opened.reset();
                    shape.choices = 0;
                } else if (shown) {
                    shape.opened = item;
                    shape.choices = 1 + dice.roll(4);
                    change = lines.opening(item, shape.choices);
                }

                break;
            case 1:
                if (shown) {
                    const std::size_t many = dice.roll(4);

                    change = lines.unfolding(item, many);

                    if (many == 0) shape.files.erase(item);
                    else shape.files[item] = many;
                }

                break;
            case 2: {
                const Group group = twa::ui::groups[dice.roll(twa::ui::groups.size())];
                const bool open = dice.roll(2) == 0;

                change = lines.folding(group, open);

                if (group != Group::tidy && !decisions.items(group).empty() && shape.open[group] != open) {
                    if (!open && shape.opened && decisions.group(*shape.opened) == group) {
                        shape.opened.reset();
                        shape.choices = 0;
                    }

                    shape.open[group] = open;
                }

                break;
            }
            case 3: {
                const bool open = dice.roll(2) == 0;

                change = lines.laid(open);

                if (library) shape.laying = open;

                break;
            }
            default: {
                // A line that is not in the list has no row.
                const Line choice{LineKind::choice, decisions.group(item), item, 7};
                const Line file{LineKind::file, decisions.group(item), item, 5};

                ought(!lines.row(choice).has_value());
                ought(!lines.row(file).has_value());

                break;
            }
        }

        const std::vector<Line> now = laid(decisions, shape, library);

        ought(told(was, now, change));
        ought(agrees(lines, now));
        ought(lines.opened() == shape.opened);

        was = now;
    }
}

}

TRIAL("Plan lines: rows and lines agree with the list laid out by hand through random changes") {
    walked(false);
    walked(true);
}

// The resting shape: what waits is open, what is ready open only when nothing waits, the unknown
// only when dropping, the clashes open, the in-order group a heading; a line's row and the row's
// line, with the fallbacks of `nearest`.
TRIAL("Plan lines: the resting shape, and the nearest row for a line that is not there") {
    const Decisions decisions{mixed(20), std::nullopt};
    const Lines lines{decisions, false};

    ought(lines.open(Group::decide));
    ought(!lines.open(Group::ready));
    ought(lines.open(Group::clashing));
    ought(!lines.open(Group::unknown));
    ought(!lines.open(Group::tidy));

    const std::size_t item = decisions.items(Group::decide).front();
    const std::size_t ready = decisions.items(Group::ready).front();

    same(lines.first(), std::size_t{1});
    ought(lines.at(1) == Line{LineKind::item, Group::decide, item});

    // A choice that is not open goes to its item, an item of a folded group to its heading.
    same(lines.nearest(Line{LineKind::choice, Group::decide, item, 0}), std::size_t{1});
    same(lines.nearest(Line{LineKind::item, Group::ready, ready}), *lines.row(Line{LineKind::group, Group::ready}));

    // A library row asked of a list without one goes to the first item.
    same(lines.nearest(Line{LineKind::library}), std::size_t{1});
}

// Opening the choices of a second item while those of the first are open is a mistake of the
// caller, and says so.
TRIAL("Plan lines: only one item has its choices open") {
    const Decisions decisions{mixed(10), std::nullopt};

    Lines lines{decisions, false};

    const std::vector<std::size_t>& items = decisions.items(Group::decide);

    (void)lines.opening(items[0], 2);

    bool refused = false;

    try {
        (void)lines.opening(items[1], 2);
    } catch (const std::logic_error&) {
        refused = true;
    }

    ought(refused);
}

// The counts follow every decision: the ticked items; what is undecided (the heading of the
// decisions counts it); what is held back, neither ticked nor decided (the button counts it).
TRIAL("Plan decisions: the counts follow ticks, a whole group and a plan computed anew") {
    Plan plan;

    plan.cause = Cause::tidy;

    for (std::size_t at = 0; at < 3; ++at) plan.placements.push_back(standing(Standing::doubtful, at, 2));

    plan.placements.push_back(standing(Standing::certain, 3));

    Decisions decisions{plan, std::nullopt};

    same(decisions.ticked_many(), std::size_t{1});
    same(decisions.undecided(), std::size_t{3});
    same(decisions.waiting(), std::size_t{3});

    // Two candidates, "none of them" and the entry by hand; without sources no other title.
    same(decisions.reach(), std::size_t{4});
    ought(decisions.choices(0) == std::vector<Choice>({Choice{Pick::candidate, 0}, Choice{Pick::candidate, 1}, Choice{Pick::none},
                                                       Choice{Pick::own}}));

    decisions.tick(0, true);

    same(decisions.ticked_many(), std::size_t{2});
    same(decisions.undecided(), std::size_t{2});
    same(decisions.waiting(), std::size_t{2});

    // Ticking the whole group decides nothing: the items stay undecided, but nothing is held back.
    ought(decisions.tick_all(Group::decide, true));
    ought(!decisions.tick_all(Group::decide, true));

    same(decisions.ticked_many(), std::size_t{4});
    same(decisions.undecided(), std::size_t{2});
    same(decisions.waiting(), std::size_t{0});

    decisions.tick(1, false);

    same(decisions.waiting(), std::size_t{0});
    same(decisions.undecided(), std::size_t{1});

    // A list found in the window: its candidates are offered, and the most choices grow with it.
    std::vector<Ranked> found;

    for (std::size_t at = 0; at < 5; ++at) found.push_back(Ranked{film("x" + std::to_string(at)), 0.5});

    decisions.found(2, found);

    ought(decisions.found(2));
    same(decisions.choices_many(2), std::size_t{7});
    same(decisions.reach(), std::size_t{7});

    // A plan computed anew after a choice: the item is ticked and decided, the found list goes.
    Plan again = decisions.plan();

    again.placements[2].chosen = 0;
    again.placements[2].confirmed = true;

    decisions.replaced(std::move(again), 2, true);

    ought(!decisions.found(2));
    ought(decisions.ticked(2));
    ought(decisions.settled(2));
    same(decisions.reach(), std::size_t{4});
    same(decisions.undecided(), std::size_t{0});
}

// A drop ticks what waits for a decision, since it lands as it is: the heading counts it as
// undecided, the button holds nothing back.
TRIAL("Plan decisions: a drop ticks what waits, and holds nothing back") {
    Plan plan;

    plan.cause = Cause::drop;
    plan.placements.push_back(standing(Standing::doubtful, 0, 1));

    const Decisions decisions{plan, std::nullopt};

    ought(decisions.ticked(0));
    same(decisions.undecided(), std::size_t{1});
    same(decisions.waiting(), std::size_t{0});
}

// A list without headings, as the history window lays the items of an entry: only items, the
// first on the top row, no heading to leap to, and the files of an item under it.
TRIAL("Plan lines: a list without headings has only its items") {
    Lines::Shape shape;

    shape.headed = false;
    shape.open[static_cast<std::size_t>(Group::decide)] = true;
    shape.items[static_cast<std::size_t>(Group::decide)] = {0, 1, 2};

    Lines lines{shape};

    same(lines.rows(), std::size_t{3});
    same(lines.first(), std::size_t{0});
    ought(lines.at(2) == Line{LineKind::item, Group::decide, 2});
    ought(!lines.heading_after(0).has_value());
    ought(!lines.heading_before(2).has_value());
    ought(!lines.row(Line{LineKind::group, Group::decide}).has_value());

    const Lines::Change change = lines.unfolding(1, 2);

    same(change.at, std::size_t{2});
    same(change.came, std::size_t{2});
    ought(lines.at(3) == Line{LineKind::file, Group::decide, 1, 1});
    same(lines.row(Line{LineKind::item, Group::decide, 2}), std::optional<std::size_t>{4});
}
