#include "twa/reviewdialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/choice.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"
#include "talcite/table.hpp"
#include "talcite/tick.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/carddialog.hpp"
#include "twa/clash.hpp"
#include "twa/clashdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/convention.hpp"
#include "twa/event.hpp"
#include "twa/inquiry.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "twa/match.hpp"
#include "twa/places.hpp"

#include "approvals.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"
#include "messages.hpp"
#include "meter.hpp"
#include "pathtree.hpp"
#include "planrows.hpp"
#include "review.hpp"
#include "reviewrows.hpp"
#include "serials.hpp"
#include "text.hpp"

// The plan window: what tidying up, a drop, an undo or a redo would do, item by item, and the
// person's say about it. It shows a review of the plan (`Review`) and turns keys into the review's
// methods; it holds no state of its own about the items.
//
// The list is the sections of the review with their headings, each item one row: its tick, its name
// as it lies now, what it is and how that stands. The sections are fixed when the window opens, so
// a row never moves under the cursor; the cursor walks the items and passes over the headings.
// Tidying up a folder inside the library (`Plan::scope`) lists only the items of that folder, the
// tidy ones among them, and a choice under the pane widens the list to the whole library, where the
// tidy section is a count; only what is in view is asked about and carried out. Below the list a
// pane tells about the item under the cursor: what it is and how that is known, what the sources
// were asked, where it goes, and why Space does nothing there, when it does not.
//
// Space ticks: when tidying, that approves what the row shows; a click on the tick does the same,
// a click elsewhere only moves the cursor. Enter (or a double click) opens the decision: the
// candidates of the sources with a search for another title, and offers of the window's own
// (describe by hand, keep the guess, leave the file alone, ask again, take the approval back); a
// copy of another film and another version get a question instead. `+` and `-` tick and untick the
// section under the cursor, Ctrl with an arrow leaps between the sections.
//
// The window opens at once and asks the sources in the background (`inquire`): at most four items
// at a time, each its own question, the answer a value that reaches only the item it was asked for
// and only in the turn it was asked in. Abort gives the turn up; what came stays, the rest says it
// was not asked, and "Ask again" asks it. The answers go to the match memory when the asking ends.
// Every change of what an item follows is computed on the pool (`shelf::drawn`), one computation at
// a time; the review knows which result is the one awaited. Carry out waits for it.
//
// `chosen()` gives the plan to carry out; Carry out announces it (`ChosenEvent`) and closes the
// window. Whoever runs the plan may open the same window again with the result (`finished`).
namespace twa::ui {

namespace {

// How many items ask the sources at once.
constexpr std::size_t lanes = 4;

// The fewest rows of the list, so that a short plan does not turn the window into a bar.
constexpr int plan_least = 8;

// The rows of the pane under the list.
constexpr int pane_rows = 5;

// How often what turns in the list moves on (`paced`): ten times a second, as a gauge of the
// library turns, and only while something does.
constexpr std::chrono::milliseconds pacing{100};

// What the window is doing: letting the person choose, or telling how the run of the choice went.
enum class Phase : std::uint8_t { choosing, finished };

// What an offer of the decision window does.
enum class Offered : std::uint8_t { describe, guessed, framed, leave, bring, again, revoke, apart, collection };

// An offer of the decision window: what it does, and for a collection of films which one, as it
// stood when the window opened.
struct Way {
    Offered kind = Offered::describe;
    std::optional<shelf::Collection> collection{};
};

// Where the video of a file that a drop into a series folder let go would stand as the episode it
// was dropped as (`Placement::otherwise`), while it is a thing of its own; nothing for anything
// else.
std::optional<std::filesystem::path> kept_at(const shelf::Placement& one) {
    if (!one.otherwise || !one.parts.empty()) return std::nullopt;

    for (const shelf::Step& step : one.otherwise->steps)
        if (const auto* brought = std::get_if<shelf::Brought>(&step); brought != nullptr && brought->origin == one.from) return brought->at;

    return std::nullopt;
}

// A button's hotkey from the language file, when it has one.
void lettered(talcite::ui::Button& one, const std::string& letter) {
    one.keys().clear();

    hotkeyed(one.keys(), letter);
}

}

struct ReviewDialog::Held {
    // The window over a plan; the folders of things its items were found in are taken once, as the
    // sections are, so no row moves out of its folder when the plan is computed anew.
    Held(ReviewDialog& window, const Store& from, shelf::Plan plan) : owner(window), settings(from), review(std::move(plan)) {
        const std::vector<shelf::Placement>& placements = review.plan().placements;

        kept_in.resize(placements.size());

        for (std::size_t at = 0; at < placements.size(); ++at) {
            const std::filesystem::path& folder = placements[at].container;

            if (folder.empty()) continue;

            const auto found = std::find(containers.begin(), containers.end(), folder);

            kept_in[at] = static_cast<std::size_t>(found - containers.begin());

            if (found == containers.end()) containers.push_back(folder);
        }
    }

    ReviewDialog& owner;

    // The settings outlive the window, as the program's do; the card for a description by hand
    // reads its keys from them, and Carry out reads whether posters and covers are fetched
    // (metadata.pictures).
    const Store& settings;

    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;

    Review review;

    // The rows of the list: the headings and the items of the sections in view, under each unfolded
    // item its files, and the row of each item that has one.
    std::vector<ListLine> lines;
    std::map<std::size_t, std::size_t> rows;
    std::set<std::size_t> unfolded;

    // The folders of things the items of a drop were found in (`Placement::container`), the folder
    // of each item, the row of each folder in each section it has items in, and the folders
    // unfolded there; a folder starts folded.
    std::vector<std::filesystem::path> containers;
    std::vector<std::optional<std::size_t>> kept_in;
    std::map<std::pair<Section, std::size_t>, std::size_t> holders;
    std::set<std::pair<Section, std::size_t>> opened;

    // The row the cursor stood on, to tell which way it went onto a heading.
    std::optional<std::size_t> last;

    // Whether the person did anything the window would lose.
    bool touched = false;

    Phase phase = Phase::choosing;

    std::shared_ptr<talcite::ui::Table> table;
    std::vector<std::shared_ptr<talcite::ui::Span>> pane;
    std::shared_ptr<talcite::ui::Span> legend;
    std::shared_ptr<talcite::ui::Column> troubles;
    std::shared_ptr<talcite::ui::Column> banner;
    std::shared_ptr<talcite::ui::Column> controls;
    std::shared_ptr<talcite::ui::Choice> scoping;
    std::shared_ptr<talcite::ui::Tick> rechecking;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<talcite::ui::Button> asker;
    std::shared_ptr<talcite::ui::Button> keyed;

    // A sentence for the last line of the pane in place of the item's own (a trouble, a refusal),
    // until the cursor moves.
    std::optional<std::string> note;

    // The hooks of the buttons of the current phase, and of the controls under the list; the
    // buttons and their hooks go together when the phase changes.
    Hooks button_hooks;
    Hooks control_hooks;

    // The asking: its turn, the preparation on the pool and whether another one waits for it, what
    // the memory holds, the questions by item, the items waiting for a lane, the questions in
    // flight, the sources a key trouble closed, and the answers heard, for the memory.
    std::uint64_t turn = 0;
    std::optional<talcite::Promise<void>> preparing;
    bool more = false;
    std::shared_ptr<const shelf::Remembrance> memory;
    std::map<std::filesystem::path, shelf::Question> questions;
    std::deque<std::size_t> queue;
    std::map<std::uint64_t, talcite::Promise<void>> flights;
    std::uint64_t flown = 0;
    std::vector<std::string> closed;
    std::vector<shelf::Answer> heard;

    // The memory being written, and whether it must be written once more when that is over.
    std::optional<talcite::Promise<void>> remembering;
    bool again = false;

    // The computation of the plan on the pool, and whether Carry out waits for it.
    std::optional<talcite::Promise<void>> drawing;
    bool waiting = false;

    std::optional<shelf::Plan> chosen;

    // The beat of what turns in the list while the sources are asked or the pool computes (the
    // glyph of the mark, the light of the meter), and its next step while it runs.
    std::size_t beat = 0;
    std::optional<talcite::Promise<void>> beating;

    // Both files of a version clash, read on the pool before its window opens, and the round of
    // questions about the clashes of an album (`disputing`).
    std::optional<talcite::Promise<void>> rivalling;
    std::optional<talcite::Promise<void>> arguing;

    // Alive while the window is: an answer from the pool that reaches the loop after the window
    // closed finds it expired and touches nothing.
    std::shared_ptr<int> life = std::make_shared<int>(0);

    // Whether the window may ask the sources: when it chooses and has a search with some source in
    // it. Without a source nobody can be asked, and the rows stay as the disk recognized them.
    [[nodiscard]] bool searching() const { return review.choosing() && search.has_value() && !search->sources.empty(); }

    // Whether the asking is under way.
    [[nodiscard]] bool busy_asking() const { return preparing.has_value() || !flights.empty() || !queue.empty(); }

    // The item under the cursor, if the cursor stands on one or on one of its files: what is done
    // on a file is done on its item. A folder of things is not an item.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size() || lines[*at].heading || lines[*at].folder) return std::nullopt;

        return lines[*at].item;
    }

    // The folder of things under the cursor, with its section, if the cursor stands on its row.
    [[nodiscard]] std::optional<std::pair<Section, std::size_t>> holder_here() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size() || !lines[*at].folder) return std::nullopt;

        return std::pair{review.section(lines[*at].item), *lines[*at].container};
    }

    // The items of a folder of things in a section, in their order.
    [[nodiscard]] std::vector<std::size_t> inside(Section section, std::size_t folder) const {
        std::vector<std::size_t> made;

        for (const std::size_t item : review.items(section))
            if (kept_in[item] == folder) made.push_back(item);

        return made;
    }

    // The line under the cursor, if there is one.
    [[nodiscard]] std::optional<ListLine> line_here() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return std::nullopt;

        return lines[*at];
    }

    // The section the cursor stands in: its item's, or the heading's.
    [[nodiscard]] std::optional<Section> section_here() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return std::nullopt;

        return lines[*at].heading ? lines[*at].heading : std::optional{review.section(lines[*at].item)};
    }

    // The first item row after a row.
    [[nodiscard]] std::optional<std::size_t> item_after(std::size_t row) const {
        for (std::size_t at = row + 1; at < lines.size(); ++at)
            if (!lines[at].heading) return at;

        return std::nullopt;
    }

    // The nearest item row before a row.
    [[nodiscard]] std::optional<std::size_t> item_before(std::size_t row) const {
        for (std::size_t at = row; at > 0; --at)
            if (!lines[at - 1].heading) return at - 1;

        return std::nullopt;
    }

    // The lines of the list: the sections in their order, each with its heading when there is more
    // than one, the tidy ones as a count unless the list is narrowed to a folder, undoing's tidy
    // ones always (that count is a heading, so it stands also alone); under an unfolded item its
    // files, or one line for them while the item is being computed. The items a drop found in a
    // folder of things stand under that folder's own line, at the place of its first item, and only
    // while it is unfolded. Each line carries its place in the list with everything unfolded
    // (`ListLine::order`): the section, the place of the item or folder in it, the item's place in
    // its folder, and the line's place under its item; so two lists laid at different times can be
    // told apart line by line (`relined`).
    void lined() {
        lines.clear();
        rows.clear();
        holders.clear();

        const auto filled_sections = std::count_if(sections.begin(), sections.end(), [this](Section one) { return !review.items(one).empty(); });

        for (std::size_t rank = 0; rank < sections.size(); ++rank) {
            const Section section = sections[rank];
            const std::vector<std::size_t>& these = review.items(section);

            if (these.empty()) continue;

            const bool counted_only = section == Section::tidy && (!review.choosing() || !review.narrowed());

            if (filled_sections > 1 || counted_only) lines.push_back(ListLine{.heading = section, .order = {rank, 0, 0, 0}});

            if (counted_only) continue;

            const auto itemed = [this, rank](std::size_t item, std::size_t slot, std::size_t held) {
                rows.emplace(item, lines.size());
                lines.push_back(ListLine{.item = item, .container = kept_in[item], .order = {rank, slot, held, 0}});

                if (!unfolded.contains(item)) return;

                if (review.pending(item)) {
                    lines.push_back(
                        ListLine{.item = item, .computing = true, .container = kept_in[item], .order = {rank, slot, held, 1}});

                    return;
                }

                const std::size_t many = files_of(review, item).size();

                for (std::size_t file = 0; file < many; ++file)
                    lines.push_back(
                        ListLine{.item = item, .file = file, .container = kept_in[item], .order = {rank, slot, held, 2 + file}});
            };

            for (std::size_t at = 0; at < these.size(); ++at) {
                const std::size_t item = these[at];
                const std::optional<std::size_t> folder = kept_in[item];

                if (!folder) {
                    itemed(item, at + 1, 0);

                    continue;
                }

                if (holders.contains({section, *folder})) continue;

                holders.emplace(std::pair{section, *folder}, lines.size());
                lines.push_back(ListLine{.item = item, .container = folder, .folder = true, .order = {rank, at + 1, 0, 0}});

                if (!opened.contains({section, *folder})) continue;

                const std::vector<std::size_t> held = inside(section, *folder);

                for (std::size_t one = 0; one < held.size(); ++one) itemed(held[one], at + 1, one + 1);
            }
        }
    }

    // The row of a line: a heading, an item, one of its files, or the line for its files while it
    // is being computed.
    [[nodiscard]] talcite::ui::TableRow row_of(const ListLine& one) const {
        if (one.heading) return heading_row(review, *one.heading);

        if (one.folder) {
            const Section section = review.section(one.item);

            return container_row(review, containers[*one.container], inside(section, *one.container),
                                 opened.contains({section, *one.container}), owner.skin());
        }

        if (one.computing) return computing_row(owner.skin(), beat);

        if (one.file) return file_row(review, one.item, *one.file, owner.skin());

        talcite::ui::TableRow made = item_row(review, one.item, owner.skin(), beat);

        // An item of a folder of things goes by its own name, under the folder's line and set in,
        // without the folders on the way to it.
        if (one.container && made.size() > 3) made[3].text = "  " + natively(review.plan().placements[one.item].from.filename());

        return made;
    }

    // The row of the item, or the row of the folder of things that holds it when the folder is
    // folded; nothing when the item has no row.
    [[nodiscard]] std::optional<std::size_t> row_for(std::size_t item) const {
        if (const auto found = rows.find(item); found != rows.end()) return found->second;

        if (kept_in[item])
            if (const auto found = holders.find({review.section(item), *kept_in[item]}); found != holders.end()) return found->second;

        return std::nullopt;
    }

    // Lays the list anew (`lined`), the cursor on `aim`, else the first item.
    void laid(std::optional<std::size_t> aim) {
        lined();

        table->source(
            [this](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < lines.size() && made.size() < most; ++at) made.push_back(row_of(lines[at]));

                return made;
            },
            lines.size());

        if (lines.empty()) return;

        last.reset();

        const std::optional<std::size_t> found = aim ? row_for(*aim) : std::nullopt;

        if (found) table->which(*found);
        else table->which(lines.front().heading ? item_after(0).value_or(0) : 0);
    }

    // A folder of things unfolded or folded in its section, the list keeping its place on the
    // screen (`relined`); the cursor stays on the folder's line, or goes to it from an item that
    // folds under it.
    void opened_as(std::pair<Section, std::size_t> holder, bool open) {
        if (open == opened.contains(holder)) return;

        if (open) opened.insert(holder);
        else opened.erase(holder);

        relined();
        told();
    }

    // Space on a folder of things: all its items in the section ticked as Space would tick each,
    // or, when all that can be are ticked already, all unticked. Each is the person's word on its
    // item.
    void toggled_all(std::pair<Section, std::size_t> holder) {
        const std::vector<std::size_t> items = inside(holder.first, holder.second);

        const bool full = std::all_of(items.begin(), items.end(), [this](std::size_t item) {
            return review.ticked(item) || review.refusal(item) != Refusal::none;
        });

        for (const std::size_t item : items)
            if (review.ticked(item) == full) (void)review.tick(item);

        touched = true;
        note.reset();

        redrawn();
        refreshed();
    }

    // Follows the list when lines come and go: an item being computed shows one line for its files,
    // a computed one its files anew, an item folded or unfolded loses or gets them, and so does a
    // folder of things its items. Both lists stand in the order of the list with everything
    // unfolded (`ListLine::order`), so walking them side by side tells each run of lines gone and
    // lines come. The table keeps the rows that stay (`changed`, from the bottom up, so that the
    // rows above keep their numbers), and so the list keeps its place on the screen. The cursor
    // stays on its line, or goes to the row of its item when the line is gone: the item's own, or
    // that of the folder that folded over it.
    void relined() {
        const std::vector<ListLine> before = lines;
        const std::optional<ListLine> was = line_here();

        lined();

        struct Run {
            std::size_t at = 0;
            std::size_t gone = 0;
            std::size_t came = 0;
        };

        std::vector<Run> runs;

        for (std::size_t old = 0, now = 0; old < before.size() || now < lines.size();) {
            if (old < before.size() && now < lines.size() && before[old] == lines[now]) {
                ++old;
                ++now;

                continue;
            }

            Run run{old};

            while ((old < before.size() || now < lines.size()) &&
                   !(old < before.size() && now < lines.size() && before[old] == lines[now])) {
                const bool out = now == lines.size() || (old < before.size() && before[old].order <= lines[now].order);
                const bool in = old == before.size() || (now < lines.size() && lines[now].order <= before[old].order);

                if (out) {
                    ++run.gone;
                    ++old;
                }

                if (in) {
                    ++run.came;
                    ++now;
                }
            }

            runs.push_back(run);
        }

        for (std::size_t at = runs.size(); at-- > 0;) table->changed(runs[at].at, runs[at].gone, runs[at].came);

        if (was) {
            const auto same = std::find(lines.begin(), lines.end(), *was);

            if (same != lines.end()) table->which(static_cast<std::size_t>(same - lines.begin()));
            else if (const std::optional<std::size_t> row = row_for(was->item)) table->which(*row);
        }

        // The rows moved under the cursor: the way it last went is told from where it stands now.
        last = table->which();
    }

    // The arrows right and left: an item's files unfolded under it, or folded, from the item or
    // from any of its files, the cursor going to the item when they fold. The arrow left on an item
    // of a folder of things whose files are folded, with the cursor on the item, folds the folder.
    void folded(std::size_t item, bool open) {
        const std::optional<ListLine> line = line_here();

        if (!open && !unfolded.contains(item) && kept_in[item] && line && !line->file && !line->computing) {
            opened_as({review.section(item), *kept_in[item]}, false);

            return;
        }

        if (open == unfolded.contains(item)) {
            if (!open)
                if (const auto found = rows.find(item); found != rows.end()) table->which(found->second);

            return;
        }

        if (const auto found = rows.find(item); found != rows.end() && !open) table->which(found->second);

        if (open) unfolded.insert(item);
        else unfolded.erase(item);

        relined();
        told();
    }

    // Ctrl with the arrows right and left: every item of the section under the cursor unfolded, or
    // folded, and so every folder of things in it, the list keeping its place on the screen. The
    // cursor stays on its line, or goes to its item, or to the folder that holds it when that
    // folds.
    void folded_all(bool open) {
        const std::optional<Section> section = section_here();

        if (!section) return;

        for (const std::size_t item : review.items(*section)) {
            if (open) unfolded.insert(item);
            else unfolded.erase(item);

            if (!kept_in[item]) continue;

            if (open) opened.insert({*section, *kept_in[item]});
            else opened.erase({*section, *kept_in[item]});
        }

        relined();
        told();
    }

    // The cursor moved: onto a heading it goes on to the nearest item in the direction it came from
    // (from above, the next one; from below, the previous one), and when there is none that way,
    // the other way. Then the pane follows it.
    void stepped() {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return;

        if (lines[*at].heading) {
            const bool down = !last || *at > *last;

            std::optional<std::size_t> to = down ? item_after(*at) : item_before(*at);

            if (!to) to = down ? item_before(*at) : item_after(*at);

            if (to) {
                last = *at;
                table->which(*to);

                return;
            }
        }

        last = *at;
        note.reset();

        told();
    }

    // Fills the pane: on an item what it is, how sure twa is of it and on what grounds, what was
    // asked, where it goes, after how many files it unfolds, and what Space does; on one of its
    // files what the item is, then where the file lies and where it goes, in full and elided from
    // the start, so the file name stays, and that Space and Enter work on the item; while its files
    // are being computed, that they are; on a heading what its section means.
    void told() {
        const Lang& said = Lang::instance();

        std::array<std::string, pane_rows> lines_of{" ", " ", " ", " ", " "};
        Inked sure;

        const std::optional<ListLine> line = line_here();
        const bool filed = line && !line->heading && line->file && !line->computing;

        if (line && line->folder) {
            const Section section = review.section(line->item);

            lines_of = container_pane(review, containers[*line->container], inside(section, *line->container));
        } else if (line && !line->heading) {
            const std::size_t item = line->item;

            if (line->computing) {
                lines_of = {about_of(review, item), " ", " ", said.get("review", "state", "computing"), " "};
            } else if (filed) {
                const auto [from, to] = paths_of(review, item, *line->file);

                lines_of = {about_of(review, item), " ", from, to, said.get("review", "pane", review.choosing() ? "file" : "file_plain")};
            } else {
                const std::string fate = fate_of(review, item);
                const std::string many = unfolding_of(review, item);
                const bool blank = fate.find_first_not_of(' ') == std::string::npos;

                sure = sured_of(review, item, owner.skin(), beat);

                lines_of = {about_of(review, item), sure.text, asked_of(review, item), many.empty() ? fate : blank ? many : many + " · " + fate,
                            hint_of(review, item)};
            }
        } else if (const std::optional<Section> section = section_here()) {
            lines_of[0] = meant(review, *section);
        }

        if (note) lines_of[4] = *note;

        pane[2]->elide(filed ? talcite::ui::Elide::left : talcite::ui::Elide::none);
        pane[3]->elide(filed ? talcite::ui::Elide::left : talcite::ui::Elide::none);

        for (std::size_t at = 0; at < pane.size(); ++at) pane[at]->text(lines_of[at]);

        if (!sure.text.empty()) pane[1]->marks().all(sure.marks);
    }

    // A sentence in the last line of the pane, until the cursor moves.
    void noted(std::string text) {
        note = std::move(text);

        told();
    }

    // The sources' problems above the list, wrapped, the column giving the list what is left. When
    // some source lacked a key, or did not accept it, a button asks for the key (`KeylessEvent`):
    // that source was not asked, while the others were.
    void troubled_by() {
        troubles->children().clear();

        if (review.hitches().empty()) return;

        const auto hitch = std::make_shared<talcite::ui::Span>(hitched(review.hitches(), Lang::instance()));

        hitch->role("twa.hint");
        hitch->wrapped(true);

        troubles->children().add(hitch);

        const bool keyless = std::any_of(review.hitches().begin(), review.hitches().end(), [](const shelf::Hitch& one) {
            return one.why == shelf::SourceTrouble::Why::keyless || one.why == shelf::SourceTrouble::Why::refused;
        });

        if (!keyless || keyed || phase != Phase::choosing) return;

        keyed = buttoned_as(owner, "plan", "keyed");

        button_hooks.push_back(keyed->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            KeylessEvent what;

            (void)owner.trigger(what);

            return true;
        }));
    }

    // The number of things to carry out on the button, with what still waits for approval, enabled
    // only when there is something; the asking button: Abort while the sources are asked, "Ask
    // again" with the number of items not asked otherwise. The asking button comes and goes with
    // what it can do (`asks`): the buttons are laid anew when that changes, and lay their texts.
    void counted() {
        const Lang& said = Lang::instance();

        if (phase == Phase::choosing && asks() != (asker != nullptr)) {
            armed();

            return;
        }

        if (carry) {
            const std::size_t many = review.ticked_many();
            const std::size_t left = review.choosing() ? review.waiting() : 0;

            std::string text = filled(said.get(branch(review.plan().cause), "carry", "text"), {std::to_string(many)});

            if (left > 0) text += filled(said.counted(left, "plan", "waiting"), {std::to_string(left)});

            carry->text(text);
            carry->enabled(many > 0 && phase == Phase::choosing);
        }

        if (asker) {
            if (busy_asking()) {
                asker->text(said.get("review", "halt", "text"));
                lettered(*asker, said.get("review", "halt", "key"));
                asker->enabled(true);
            } else {
                const std::size_t left = aborted_many();

                asker->text(filled(said.get("review", "ask", "text"), {std::to_string(left)}));
                lettered(*asker, said.get("review", "ask", "key"));
                asker->enabled(phase == Phase::choosing);
            }
        }
    }

    // Whether the asking button has something to do: the sources are being asked, which it can
    // abort, or the asking left items unasked, which it can ask again.
    [[nodiscard]] bool asks() const { return searching() && (busy_asking() || aborted_many() > 0); }

    // How many items in view the asking left unasked.
    [[nodiscard]] std::size_t aborted_many() const {
        std::size_t made = 0;

        for (std::size_t at = 0; at < review.plan().placements.size(); ++at)
            if (review.within(at) && review.asking(at) == Asking::aborted) ++made;

        return made;
    }

    // The rows in view, the headings' counts, the buttons, the troubles and the pane, after
    // anything that changes words; of the shape of the list only the lines under unfolded items
    // change (`relined`).
    void refreshed() {
        relined();
        table->refresh();
        troubled_by();
        counted();
        told();
        paced();
    }

    // Whether anything in the list turns: an item asked about or computed.
    [[nodiscard]] bool turning() const {
        for (std::size_t at = 0; at < review.plan().placements.size(); ++at)
            if (review.pending(at) || review.asking(at) == Asking::waiting) return true;

        return false;
    }

    // Keeps the beat while something in the list turns: every tenth of a second (`pacing`) the beat
    // moves on, and the rows in view and the pane are drawn anew with it; once nothing turns, the
    // beat stops, and the next change that makes something turn (`refreshed`) starts it again. An
    // answer that comes meanwhile draws the list itself, so the beat never holds anything back.
    void paced() {
        if (beating || !turning()) return;

        beating.emplace(talcite::later(pacing).here().then([this, alive = std::weak_ptr<int>{life}] {
            if (alive.expired()) return;

            beating.reset();
            ++beat;
            table->refresh();
            told();
            paced();
        }));
    }

    // Has the pool compute what changed, one computation at a time; the result is taken only when
    // it is the one awaited. A Carry out that waited goes on once the plan shows everything
    // decided.
    void redrawn() {
        if (drawing) return;

        std::optional<Redraw> wanted = review.redraw();

        if (!wanted) {
            if (waiting && review.settled()) carried();

            return;
        }

        const std::uint64_t token = wanted->token;

        drawing.emplace(shelf::drawn(std::move(wanted->plan), std::move(wanted->changes), search.value_or(shelf::Search{}), codecs::json())
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}, token](shelf::Plan made) {
                                if (alive.expired()) return;

                                (void)review.drawn(token, std::move(made));
                                drawing.reset();
                                refreshed();
                                redrawn();
                            })
                            .recover([this, alive = std::weak_ptr<int>{life}, token](const std::exception& why) {
                                if (alive.expired()) return;

                                review.undrawn(token);
                                drawing.reset();
                                waiting = false;
                                refreshed();
                                noted(why.what());
                                redrawn();
                            }));
    }

    // Starts the asking in the current turn: every item in view the plan asks about
    // (`shelf::askable`), but none the person already decided, none answered and none asked
    // already, waits for an answer; the preparation on the pool gives the memory's answers at once
    // and the questions for the rest, which go to the lanes. With nothing to ask about nothing
    // starts. It runs when the window opens, and again when the list widens to the whole library,
    // for what came into view; one preparation at a time, so one that comes while another runs
    // waits for it (`more`), and the later ones take the memory the first one read (`memory`).
    void inquire() {
        if (!searching()) return;

        if (preparing) {
            more = true;

            return;
        }

        const std::uint64_t now = turn;

        std::vector<std::size_t> these;

        for (const std::size_t item : shelf::askable(review.plan())) {
            const shelf::Placement& one = review.plan().placements[item];

            if (!review.within(item) || review.decision(item) || review.section(item) != Section::approve || !one.recognition ||
                review.asking(item) != Asking::none)
                continue;

            review.asked(item, now, one.recognition->identity);
            these.push_back(item);
        }

        if (these.empty()) return;

        preparing.emplace(shelf::prepared(review.plan(), these, *search, codecs::json(), memory)
                              .here()
                              .then([this, alive = std::weak_ptr<int>{life}, now, these](shelf::Prepared got) {
                                  if (alive.expired()) return;

                                  preparing.reset();

                                  if (now != turn) return;

                                  memory = std::move(got.memory);

                                  for (const shelf::Answer& one : got.answers) (void)review.answered(one, now);

                                  for (shelf::Question& one : got.questions) {
                                      const std::optional<std::size_t> item = review.item_of(one.from);

                                      if (!item || review.asking(*item) != Asking::waiting) continue;

                                      questions.insert_or_assign(one.from, std::move(one));
                                      queue.push_back(*item);
                                  }

                                  // What the preparation did not reach (it stops when cancelled)
                                  // has no question: it is left unasked.
                                  for (const std::size_t at : these)
                                      if (review.asking(at) == Asking::waiting && !questions.contains(review.plan().placements[at].from))
                                          (void)review.abandoned(at, now);

                                  prepared_more();
                                  pumped();
                                  refreshed();
                                  redrawn();
                              })
                              .recover([this, alive = std::weak_ptr<int>{life}, now, these](const std::exception& why) {
                                  if (alive.expired()) return;

                                  preparing.reset();

                                  for (const std::size_t at : these) (void)review.abandoned(at, now);

                                  prepared_more();
                                  refreshed();
                                  noted(why.what());
                                  redrawn();
                              }));

        counted();
    }

    // The preparation that waited for the one just over (`more`), for what came into view
    // meanwhile.
    void prepared_more() {
        if (!more) return;

        more = false;
        inquire();
    }

    // Gives the waiting items to the free lanes, each its own question; an answer of the current
    // turn reaches the review, closes the sources a key trouble closed, and frees its lane for the
    // next item. When nothing is asked any more, the answers go to the memory.
    void pumped() {
        while (flights.size() < lanes && !queue.empty()) {
            const std::size_t item = queue.front();

            queue.pop_front();

            if (review.asking(item) != Asking::waiting) continue;

            const auto question = questions.find(review.plan().placements[item].from);

            if (question == questions.end()) continue;

            const std::uint64_t key = ++flown;
            const std::uint64_t now = turn;

            flights.emplace(key, shelf::inquired(*search, question->second, closed)
                                     .here()
                                     .then([this, alive = std::weak_ptr<int>{life}, key, now](shelf::Answer got) {
                                         if (alive.expired()) return;

                                         flights.erase(key);

                                         if (now != turn) return;

                                         for (const std::string& one : got.closed)
                                             if (std::find(closed.begin(), closed.end(), one) == closed.end()) closed.push_back(one);

                                         if (review.answered(got, now) && got.fresh) heard.push_back(std::move(got));

                                         pumped();
                                         refreshed();
                                         redrawn();
                                     })
                                     .recover([this, alive = std::weak_ptr<int>{life}, key, now, item](const std::exception& why) {
                                         if (alive.expired()) return;

                                         flights.erase(key);

                                         if (now != turn) return;

                                         (void)review.abandoned(item, now);
                                         pumped();
                                         refreshed();
                                         noted(why.what());
                                         redrawn();
                                     }));
        }

        if (!busy_asking()) remembered();
    }

    // Abort: the turn is given up, and with it the questions in flight and those waiting; what came
    // stays, the rest is left unasked. The answers heard go to the memory.
    void aborted() {
        const std::uint64_t was = turn++;

        flights.clear();
        queue.clear();
        preparing.reset();
        more = false;

        (void)review.aborted(was);

        remembered();
        refreshed();
        redrawn();
    }

    // Asks one item again, or every item in view left unasked: in the current turn, with the
    // question it had, or a new one from its recognition and the running time the last answer knew.
    void asked_again(std::optional<std::size_t> only) {
        if (!searching()) return;

        const std::uint64_t now = turn;

        for (std::size_t at = 0; at < review.plan().placements.size(); ++at) {
            if (only ? at != *only : !review.within(at) || review.asking(at) != Asking::aborted) continue;

            const shelf::Placement& one = review.plan().placements[at];

            if (!one.recognition || one.twin || shelf::disputed(one) || review.asking(at) == Asking::waiting) continue;

            auto question = questions.find(one.from);

            if (question == questions.end()) question = questions.emplace(one.from, shelf::question_of(one)).first;

            question->second.had.clear();
            question->second.skipped.clear();

            review.asked(at, now, question->second.known.identity);
            queue.push_back(at);
        }

        pumped();
        refreshed();
    }

    // Writes the answers heard into the match memory, one writing at a time; answers heard
    // meanwhile go in a writing after it. Without the memory read by the preparation there is
    // nothing to write into. A failed writing spoils nothing: the next run asks the network.
    void remembered() {
        if (!memory || heard.empty()) return;

        if (remembering) {
            again = true;

            return;
        }

        remembering.emplace(shelf::remembered(review.plan(), memory, heard)
                                .recover([](const std::exception&) {})
                                .here()
                                .then([this, alive = std::weak_ptr<int>{life}] {
                                    if (alive.expired()) return;

                                    remembering.reset();

                                    if (!again) return;

                                    again = false;
                                    remembered();
                                }));
    }

    // Space on an item: ticks or unticks it, as the review allows; a refusal is told in the pane.
    void toggled(std::size_t item) {
        (void)review.tick(item);

        touched = true;
        note.reset();

        redrawn();
        refreshed();
    }

    // A dropped item brought in as it is, unapproved: the review takes it, or the pane says why
    // not.
    void landed(std::size_t item) {
        if (const Refusal why = review.brought(item); why != Refusal::none) {
            noted(refusal_said(why));

            return;
        }

        touched = true;
        note.reset();

        redrawn();
        refreshed();
    }

    // `+` and `-`: the section under the cursor ticked or unticked as far as the review allows.
    void all_of(bool on) {
        const std::optional<Section> section = section_here();

        if (!section) return;

        if (review.tick_all(*section, on) > 0) touched = true;

        redrawn();
        refreshed();
    }

    // The cursor to the first item of the next section in view below, or of the previous one above.
    void leapt(bool down) {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return;

        const std::optional<Section> here = section_here();

        if (down) {
            for (std::size_t row = *at + 1; row < lines.size(); ++row)
                if (lines[row].heading && lines[row].heading != here)
                    if (const std::optional<std::size_t> to = item_after(row); to && lines[*to].heading == std::nullopt &&
                                                                              review.section(lines[*to].item) == *lines[row].heading) {
                        table->which(*to);

                        return;
                    }

            return;
        }

        std::optional<std::size_t> heading;

        for (std::size_t row = *at; row > 0; --row)
            if (lines[row - 1].heading) {
                heading = row - 1;

                break;
            }

        if (!heading) return;

        for (std::size_t row = *heading; row > 0; --row)
            if (lines[row - 1].heading) {
                if (const std::optional<std::size_t> to = item_after(row - 1); to && review.section(lines[*to].item) == *lines[row - 1].heading)
                    table->which(*to);

                return;
            }
    }

    // The person's decision taken: it ticks the item and the pool computes it.
    void decided(std::size_t item, Decision made) {
        review.decide(item, std::move(made));

        touched = true;

        redrawn();
        refreshed();
    }

    // Enter on an item: its decision. A copy of another film asks whether it goes to the trash,
    // another version what to do with it, an album what to do with the tracks and files it meets
    // at its place; anything else gets the candidates window.
    void entered(std::size_t item) {
        if (phase != Phase::choosing || !review.choosing()) return;

        const shelf::Placement& one = review.plan().placements[item];

        if (review.pending(item)) {
            noted(Lang::instance().get("review", "pane", "refused", "busy"));

            return;
        }

        if (one.twin) {
            if (review.plan().cause == shelf::Cause::tidy) twinned(item);

            return;
        }

        if (one.rival) {
            rivaled(item);

            return;
        }

        if (!one.contests.empty()) {
            argued(item);

            return;
        }

        chose(item);
    }

    // The file an item brings as the new version of a film at its place: from outside on a drop,
    // otherwise the item itself.
    [[nodiscard]] std::filesystem::path incoming_of(const shelf::Placement& one) const {
        const shelf::Plan& plan = review.plan();

        if (plan.cause == shelf::Cause::drop)
            for (const shelf::Step& step : one.steps)
                if (const auto* brought = std::get_if<shelf::Brought>(&step); brought != nullptr && shelf::media(brought->origin) == shelf::Media::video)
                    return brought->origin;

        return plan.library.root / one.from;
    }

    // Both files of a clash, read on the pool before its window opens, the names taken in the
    // folder of the one there, and whether the two hold the same bytes (only for one size).
    struct Both {
        shelf::Look incoming;
        shelf::Look present;
        std::vector<std::string> taken;
        std::optional<bool> same;
    };

    // Both sides of a clash and the names taken in the folders given, on the pool (their entries,
    // what talcite reads in them, the subtitles beside them). A folder that cannot be listed takes
    // no name; the plan still refuses what it cannot do.
    static talcite::Promise<Both> both_read(std::filesystem::path mine, std::filesystem::path theirs, codecs::Meta meta,
                                            std::vector<std::filesystem::path> folders) {
        Both made;

        made.incoming = co_await shelf::looked(mine, meta);
        made.present = co_await shelf::looked(theirs, meta);

        if (made.incoming.size == made.present.size)
            made.same = co_await talcite::run(talcite::io(), [mine, theirs] { return shelf::same_bytes(mine, theirs); });

        for (const std::filesystem::path& folder : folders) {
            try {
                for (const talcite::fs::Entry& each : co_await talcite::fs::list(folder))
                    made.taken.push_back(talcite::fs::to_string(each.where.filename()));
            } catch (const talcite::Cancelled&) {
                throw;
            } catch (const std::exception&) {
            }
        }

        co_return made;
    }

    // The names of the files and folders an item brings into a folder of the library, its leader
    // for another version that comes with it.
    [[nodiscard]] static std::vector<std::string> brought_into(const shelf::Placement& one, const std::filesystem::path& folder) {
        std::vector<std::string> made;

        for (const shelf::Step& step : one.steps) {
            std::filesystem::path at;

            if (const auto* brought = std::get_if<shelf::Brought>(&step)) at = brought->at;
            else if (const auto* moved = std::get_if<shelf::Moved>(&step)) at = moved->to;
            else if (const auto* wrote = std::get_if<shelf::Wrote>(&step)) at = wrote->at;
            else if (const auto* folded = std::get_if<shelf::Made>(&step)) at = folded->at;

            if (!at.empty() && at.parent_path() == folder) made.push_back(talcite::fs::to_string(at.filename()));
        }

        return made;
    }

    // Whether the bytes of two files of one size are the same, as read with them: a film and its
    // copy face each other in a clash too; of two sizes nothing needs telling.
    [[nodiscard]] static std::optional<bool> same_of(const Both& both) { return both.same; }

    // The window of the clash about a copy of another film (`Placement::twin`): both copies
    // compared, read on the pool first. To the trash ticks the copy, Replace keeps it and sends the
    // other copy to the trash in its place, Keep both keeps both, Skip takes the tick off, and Esc
    // decides nothing. Replace waits for the item that holds the other copy; without one it is dim.
    void twinned(std::size_t item) {
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];

        std::filesystem::path mine = plan.library.root / one.from;

        for (const shelf::Step& step : one.steps)
            if (const auto* gone = std::get_if<shelf::Trashed>(&step)) {
                mine = plan.library.root / gone->from;

                break;
            }

        const bool held = std::any_of(plan.placements.begin(), plan.placements.end(), [&one](const shelf::Placement& each) {
            return !each.twin && !each.from.empty() && shelf::meets(*one.twin, each.from);
        });

        rivalling = both_read(mine, plan.library.root / *one.twin, search ? search->meta : codecs::Meta{}, {})
                        .here()
                        .then([this, item, mine, held, alive = std::weak_ptr<int>{life}](Both both) {
                            if (alive.expired()) return;

                            copied_about(item, mine, std::move(both), held);
                        })
                        .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                            if (!alive.expired()) noted(why.what());
                        });
    }

    // Opens the window of the clash about a copy (`twinned`) over the plan window, and takes its
    // answer.
    void copied_about(std::size_t item, const std::filesystem::path& mine, Both both, bool held) {
        const Lang& said = Lang::instance();
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];

        ClashDialog::Setting setting;

        setting.place = ClashDialog::Place::library;
        setting.copy = true;
        setting.swappable = held;
        setting.title = filled(said.get("clash", "title"), {talcite::fs::to_string(plan.library.root.filename())});
        setting.counter = talcite::fs::to_string(mine.parent_path().filename());
        setting.source = talcite::fs::to_string(mine.parent_path().filename());
        setting.target = natively(*one.twin);
        setting.present_from = talcite::fs::to_string(one.twin->parent_path().filename());
        setting.proposed = talcite::fs::to_string(mine.filename());

        const std::optional<bool> same = same_of(both);
        const auto window = std::make_shared<ClashDialog>(std::move(setting), std::move(both.incoming), std::move(both.present), same,
                                                          std::vector<std::string>{});
        const std::weak_ptr<ClashDialog> weak = window;

        window->keep(window->on<talcite::ui::CloseEvent>([this, weak, item, alive = std::weak_ptr<int>{life}](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept || alive.expired()) return false;

            if (const std::optional<ClashDialog::Answer> answer = kept->answer()) settled_copy(item, answer->way);

            return false;
        }));

        if (talcite::ui::Modals* modals = layered(owner)) modals->open(window);
    }

    // The answer of the clash window about a copy: the tick for To the trash and Skip, a new plan
    // for Replace and Keep both.
    void settled_copy(std::size_t item, ClashDialog::Answer::Way way) {
        using Way = ClashDialog::Answer::Way;

        switch (way) {
            case Way::trash:
                if (!review.ticked(item)) toggled(item);

                return;
            case Way::skip:
                if (review.ticked(item)) toggled(item);

                return;
            case Way::replace:
            case Way::both:
                review.twinned(item, way == Way::replace ? shelf::Twinned::replacing : shelf::Twinned::kept);

                touched = true;

                redrawn();
                refreshed();

                return;
            case Way::abort:
            case Way::identity: return;
        }
    }

    // The window of the clash about another version of a film at an item's place (`ClashDialog`):
    // both files compared, read on the pool first (`both_read`). Replace sends the old file to the
    // library's trash, Keep both brings the names the person gave both files (the plan's proposal
    // when unchanged), Skip skips, What is it… opens the decision window, and Esc decides nothing.
    //
    // Another version that comes to the same place with the item (`Placement::coming`) is read
    // where it lies now and shows under the name it gets there; the names its leader brings into
    // the folder are taken too (`brought_into`), and those of a folder it moves there as a whole.
    void rivaled(std::size_t item) {
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];
        const std::filesystem::path there = plan.library.root / *one.rival;
        const std::filesystem::path read = one.coming ? one.coming->file : there;

        std::vector<std::filesystem::path> folders{there.parent_path()};
        std::vector<std::string> coming;

        if (one.coming)
            if (const std::optional<std::size_t> leader = review.item_of(one.coming->item)) {
                const shelf::Placement& leading = plan.placements[*leader];

                coming = brought_into(leading, one.rival->parent_path());

                for (const shelf::Step& step : leading.steps)
                    if (const auto* moved = std::get_if<shelf::Moved>(&step); moved != nullptr && moved->to == one.rival->parent_path())
                        folders.push_back(plan.library.root / moved->from);
            }

        rivalling = both_read(incoming_of(one), read, search ? search->meta : codecs::Meta{}, std::move(folders))
                        .here()
                        .then([this, item, there, coming = std::move(coming), named = one.coming.has_value(),
                               alive = std::weak_ptr<int>{life}](Both both) {
                            if (alive.expired()) return;

                            if (named) both.present.name = there;

                            for (const std::string& each : coming)
                                if (std::find(both.taken.begin(), both.taken.end(), each) == both.taken.end()) both.taken.push_back(each);

                            const std::optional<bool> same = same_of(both);

                            asked_about(item, std::move(both.incoming), std::move(both.present), std::move(both.taken), same);
                        })
                        .recover([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                            if (!alive.expired()) noted(why.what());
                        });
    }

    // A round of questions about the clashes of an album with the one at its place: the item, its
    // clashes as the round began, the next one to answer, the answers given so far, and the row of
    // the rest as the person left it, with the last choice for "do the same".
    struct Dispute {
        std::size_t item = 0;
        std::vector<shelf::Contest> contests;
        std::size_t next = 0;
        std::vector<shelf::Ruling> given;
        ClashDialog::Answer::Rest rest = ClashDialog::Answer::Rest::ask;
        std::optional<ClashDialog::Answer::Way> repeated;
    };

    // Enter on an album that meets tracks and files of the album at its place: its clashes one by
    // one (`disputing`), from the first one still without an answer, or from the first of all when
    // every one has one, so that the answers can be given again.
    void argued(std::size_t item) {
        Dispute round;

        round.item = item;
        round.contests = review.plan().placements[item].contests;

        const std::vector<shelf::Ruling>& had = review.rulings(item);

        const auto open = std::find_if(round.contests.begin(), round.contests.end(), [&had](const shelf::Contest& one) {
            return std::none_of(had.begin(), had.end(), [&one](const shelf::Ruling& each) { return each.incoming == one.incoming; });
        });

        round.next = open == round.contests.end() ? 0 : static_cast<std::size_t>(open - round.contests.begin());

        arguing = disputing(std::move(round), std::weak_ptr<int>{life});
    }

    // The round, clash after clash. Do the same answers one at once; otherwise both files are read
    // on the pool, keep the better answers when the weighing is clear, as a copy in the panels does
    // (the better one replaces only when the other leads on nothing, an equal or worse one is
    // skipped), and the clash window asks about the rest (`asked_in_album`). Esc ends the round and
    // keeps what was answered, What is it… does the same and opens the decision window. At the end
    // the answers go to the item (`concluded`). The window may be gone after any wait; then nothing
    // is touched.
    talcite::Promise<void> disputing(Dispute round, std::weak_ptr<int> alive) {
        using Way = ClashDialog::Answer::Way;
        using Rest = ClashDialog::Answer::Rest;

        const std::filesystem::path root = review.plan().library.root;
        const codecs::Meta meta = search ? search->meta : codecs::Meta{};

        std::optional<std::string> failed;
        bool deciding = false;

        try {
            for (; round.next < round.contests.size(); ++round.next) {
                const shelf::Contest contest = round.contests[round.next];

                if (round.rest == Rest::same && round.repeated) {
                    round.given.push_back(ruling_for(contest, *round.repeated, {}, {}));

                    continue;
                }

                std::vector<std::filesystem::path> folders{(root / contest.present).parent_path()};

                if (contest.at.parent_path() != contest.present.parent_path()) folders.push_back(root / contest.at.parent_path());

                Both both = co_await both_read(contest.incoming, root / contest.present, meta, std::move(folders)).here();

                if (alive.expired()) co_return;

                if (round.rest == Rest::better)
                    if (const std::optional<Way> way =
                            kept_better(both, review.plan().cause == shelf::Cause::tidy && shelf::episodic(review.plan().placements[round.item]))) {
                        round.given.push_back(ruling_for(contest, *way, {}, {}));

                        continue;
                    }

                const std::string proposed = talcite::fs::to_string(contest.suggested.filename());
                const std::string original = talcite::fs::to_string(contest.present.filename());

                const std::optional<ClashDialog::Answer> answer = co_await asked_in_album(round, std::move(both)).here();

                if (alive.expired()) co_return;

                if (!answer || answer->way == Way::abort) break;

                if (answer->way == Way::identity) {
                    deciding = true;

                    break;
                }

                round.given.push_back(ruling_for(contest, answer->way, answer->incoming == proposed ? std::string{} : answer->incoming,
                                                 answer->present == original ? std::string{} : answer->present));
                round.rest = answer->rest;
                round.repeated = answer->way;
            }
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception& why) {
            failed = why.what();
        }

        if (alive.expired()) co_return;

        concluded(round);

        if (failed) noted(*failed);

        if (deciding) chose(round.item);
    }

    // What keep the better says about a clash (`ClashDialog::kept_better`); nothing when it is not
    // clear, and the window asks. Of two files of one episode in the library (`beside`), the same
    // or the worse one goes to the trash, and of two equal ones the window asks: skipping would
    // keep the duplicate.
    [[nodiscard]] static std::optional<ClashDialog::Answer::Way> kept_better(const Both& both, bool beside) {
        using Way = ClashDialog::Answer::Way;

        const shelf::Weighing weighing = shelf::judged(both.incoming, both.present, same_of(both));

        if (!beside) return ClashDialog::kept_better(weighing);

        if (weighing.way == shelf::Weighing::Way::identical) return Way::trash;

        if (weighing.way == shelf::Weighing::Way::better && weighing.side == shelf::Side::present) return Way::trash;

        if (weighing.way == shelf::Weighing::Way::equal) return std::nullopt;

        return ClashDialog::kept_better(weighing);
    }

    // The clash window for the clash of the round at hand, over the plan window: a track at the
    // seat the album already fills, or another file of the album, with the rest of the album
    // counted. Its answer when it closes; nothing when it closes without one, or cannot open.
    talcite::Promise<std::optional<ClashDialog::Answer>> asked_in_album(const Dispute& round, Both both) {
        const Lang& said = Lang::instance();
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[round.item];
        const shelf::Contest& contest = round.contests[round.next];

        ClashDialog::Setting setting;

        setting.place = ClashDialog::Place::library;
        setting.title = filled(said.get("clash", "title"), {talcite::fs::to_string(plan.library.root.filename())});
        setting.counter = talcite::fs::to_string(one.to.filename());
        setting.source = talcite::fs::to_string(both.incoming.name.parent_path().filename());
        setting.target = talcite::fs::to_string(contest.present.parent_path().filename());
        setting.more = round.next + 1 < round.contests.size();
        setting.remaining = round.contests.size() - round.next - 1;
        setting.rest = round.rest;
        setting.naming.library = true;
        setting.naming.layout = plan.library.layout;
        setting.naming.folder = talcite::fs::to_string(one.to.filename());
        setting.proposed = talcite::fs::to_string(contest.suggested.filename());

        // An episode the season holds, or a track at the seat the album fills; Keep both of an
        // episode only where the server shows versions of it (Plex).
        if (contest.number && shelf::episodic(one)) {
            setting.episode = ClashDialog::Episode{contest.disc.value_or(1), *contest.number};
            setting.versions = plan.library.layout == shelf::Layout::plex;
        } else if (contest.number) {
            setting.seat = ClashDialog::Seat{contest.disc.value_or(1), *contest.number};
        }

        // Two files of one episode when tidying up: both stand in the library, in the season named
        // by its path there.
        if (setting.episode && plan.cause == shelf::Cause::tidy) {
            setting.present = ClashDialog::There::beside;
            setting.target = natively(contest.at.parent_path());
        }

        const std::optional<bool> same = same_of(both);

        auto [answer, settle] = talcite::promised<std::optional<ClashDialog::Answer>>();

        talcite::ui::Modals* modals = layered(owner);

        if (modals == nullptr) {
            settle.value(std::nullopt);

            return std::move(answer);
        }

        const auto window =
            std::make_shared<ClashDialog>(std::move(setting), std::move(both.incoming), std::move(both.present), same, std::move(both.taken));
        const std::weak_ptr<ClashDialog> weak = window;
        const auto settling = std::make_shared<talcite::Settle<std::optional<ClashDialog::Answer>>>(std::move(settle));

        window->keep(window->on<talcite::ui::CloseEvent>([weak, settling](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            settling->value(kept ? kept->answer() : std::nullopt);

            return false;
        }));

        modals->open(window);

        return std::move(answer);
    }

    // The answer about one clash of an album as the plan takes it: Keep both with the names the
    // person gave (empty for the proposal and for the old name kept).
    [[nodiscard]] static shelf::Ruling ruling_for(const shelf::Contest& contest, ClashDialog::Answer::Way way, std::string named,
                                                  std::string displaced) {
        using Way = ClashDialog::Answer::Way;

        shelf::Ruling made;

        made.incoming = contest.incoming;
        made.way = way == Way::replace ? shelf::Ruling::Way::replace
                   : way == Way::both  ? shelf::Ruling::Way::both
                   : way == Way::trash ? shelf::Ruling::Way::trash
                                       : shelf::Ruling::Way::skip;

        if (made.way == shelf::Ruling::Way::both) {
            made.named = std::move(named);
            made.displaced = std::move(displaced);
        }

        return made;
    }

    // The end of a round: the answers given go to the item, which is computed anew; a round without
    // any changes nothing.
    void concluded(const Dispute& round) {
        if (round.given.empty()) return;

        review.ruled(round.item, round.given);

        touched = true;

        redrawn();
        refreshed();
    }

    // Opens the clash window over the plan window with both sides read, and takes its answer.
    void asked_about(std::size_t item, shelf::Look incoming, shelf::Look present, std::vector<std::string> taken,
                     std::optional<bool> same) {
        const Lang& said = Lang::instance();
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];

        const std::filesystem::path folder = one.rival->parent_path();

        ClashDialog::Setting setting;

        setting.place = ClashDialog::Place::library;
        setting.title = filled(said.get("clash", "title"), {talcite::fs::to_string(plan.library.root.filename())});
        setting.counter = talcite::fs::to_string(folder.filename());
        setting.source = talcite::fs::to_string(incoming.name.parent_path().filename());
        setting.target = talcite::fs::to_string(folder.filename());
        setting.naming.library = true;
        setting.naming.film = true;
        setting.naming.layout = plan.library.layout;
        setting.naming.folder = talcite::fs::to_string(folder.filename());
        setting.proposed = talcite::fs::to_string((one.suggested.empty() ? incoming.name : one.suggested).filename());

        // Another version that comes with the item, from outside on a drop, or one that stands in
        // the same folder when tidying up.
        if (one.coming) {
            setting.present = plan.cause == shelf::Cause::drop ? ClashDialog::There::comes_from_outside
                              : one.from.parent_path() == folder ? ClashDialog::There::beside
                                                                 : ClashDialog::There::comes;
            setting.present_from = talcite::fs::to_string(one.coming->file.parent_path().filename());
        }

        const std::string proposed = setting.proposed;
        const std::string original = talcite::fs::to_string(one.rival->filename());

        const auto window = std::make_shared<ClashDialog>(std::move(setting), std::move(incoming), std::move(present), same, std::move(taken));
        const std::weak_ptr<ClashDialog> weak = window;

        window->keep(window->on<talcite::ui::CloseEvent>(
            [this, weak, item, proposed, original, alive = std::weak_ptr<int>{life}](talcite::ui::CloseEvent&) {
                const auto kept = weak.lock();

                if (!kept || alive.expired()) return false;

                const std::optional<ClashDialog::Answer> answer = kept->answer();

                if (answer) settled_as(item, *answer, proposed, original);

                return false;
            }));

        if (talcite::ui::Modals* modals = layered(owner)) modals->open(window);
    }

    // The answer of the clash window for an item: What is it… opens the decision window, Skip
    // skips, Replace and Keep both answer about the version. Abort is not offered in a library.
    void settled_as(std::size_t item, const ClashDialog::Answer& answer, const std::string& proposed, const std::string& original) {
        using Way = ClashDialog::Answer::Way;

        switch (answer.way) {
            case Way::identity:
                chose(item);

                return;
            case Way::skip:
                review.skipped(item);

                touched = true;
                note.reset();

                redrawn();
                refreshed();

                return;
            case Way::replace: review.versioned(item, shelf::Rivalry::replace); break;
            case Way::both:
                review.versioned(item, shelf::Rivalry::version, answer.incoming == proposed ? std::string{} : answer.incoming,
                                 answer.present == original ? std::string{} : answer.present);

                break;
            case Way::abort:
            case Way::trash: return;
        }

        touched = true;

        redrawn();
        refreshed();
    }

    // Opens a question over the window and hands its answer to `then` when it closes with one.
    template <typename Then> void answered_by(const std::shared_ptr<Question>& asked, Then then) {
        const std::weak_ptr<Question> weak = asked;

        asked->keep(asked->on<talcite::ui::CloseEvent>([weak, then, alive = std::weak_ptr<int>{life}](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept || alive.expired() || !kept->changed()) return false;

            then(kept->value());

            return false;
        }));

        if (talcite::ui::Modals* modals = layered(owner)) modals->open(asked);
    }

    // The candidates window for an item: the candidates it offers now, with the search for another
    // title, and the window's own offers under them. A pick is the person's decision with the list
    // it was taken from; an offer does what it says.
    void chose(std::size_t item) {
        const Lang& said = Lang::instance();
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];

        shelf::Identity wanted;

        if (const std::optional<shelf::Identity>& as = review.asked_as(item)) wanted = *as;
        else if (const std::optional<shelf::Identity> shown = review.proposal(item)) wanted = *shown;
        else if (one.recognition) wanted = one.recognition->identity;
        else wanted.title = talcite::fs::to_string(one.from.stem());

        std::vector<CandidatesDialog::Offer> offers;
        std::vector<Way> kinds;

        const auto offer = [&offers, &kinds, &said](Offered kind, const char* key, std::string text,
                                                    std::optional<shelf::Collection> which = std::nullopt) {
            offers.push_back(CandidatesDialog::Offer{std::move(text), said.get("review", "offer", std::string{key} + "_about")});
            kinds.push_back(Way{kind, std::move(which)});
        };

        offer(Offered::describe, "describe", said.get("review", "offer", "describe"));

        // A file a drop into a series folder let go may still go there, as the episode it was
        // dropped as; that is the guess about it, not the one its name alone makes.
        if (const std::optional<std::filesystem::path> there = kept_at(one))
            offer(Offered::framed, "framed", filled(said.get("review", "offer", "framed"), {natively(*there)}));
        else if (one.recognition)
            offer(Offered::guessed, "guessed", filled(said.get("review", "offer", "guessed"), {entitled(one.recognition->identity)}));

        if (plan.cause == shelf::Cause::tidy) offer(Offered::leave, "leave", said.get("review", "offer", "leave"));

        // A dropped item comes in as it is only from here, unless it already does with a plan that
        // shows it.
        if (plan.cause == shelf::Cause::drop && review.section(item) == Section::approve &&
            (!(review.decision(item) && review.decision(item)->brought) || review.unplanned(item)))
            offer(Offered::bring, "bring", said.get("review", "offer", "bring"));

        if (searching() && one.recognition && review.asking(item) != Asking::waiting)
            offer(Offered::again, "again", said.get("review", "offer", "again"));

        if (review.section(item) == Section::tidy && review.ticked(item)) offer(Offered::revoke, "revoke", said.get("review", "offer", "revoke"));

        // A series the plan made of a sequence of names may be a series of films ("Rambo 1", "Rambo
        // 2"); only the person knows.
        if (review.section(item) == Section::approve && sequenced(one)) {
            offer(Offered::apart, "apart", said.get("review", "offer", "apart"));

            // The collections of films the sources found under its title: each film of the folder
            // follows one of them.
            for (const shelf::Collection& found : review.collections(item)) {
                const std::size_t many = found.films.size();

                offer(Offered::collection, "collection",
                      filled(said.get("review", "offer", "collection"),
                             {found.name, filled(said.counted(many, "review", "films"), {std::to_string(many)})}),
                      found);
            }
        }

        const auto window = std::make_shared<CandidatesDialog>(wanted, review.offered(item), search.value_or(shelf::Search{}), images, offers);
        const std::weak_ptr<CandidatesDialog> weak = window;

        window->keep(window->on<talcite::ui::CloseEvent>([this, weak, item, kinds, alive = std::weak_ptr<int>{life}](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept || alive.expired() || phase != Phase::choosing) return false;

            const std::optional<CandidatesDialog::Answer> answer = kept->answer();

            if (!answer) return false;

            if (answer->kind == CandidatesDialog::Answer::Kind::picked && answer->chosen < answer->candidates.size()) {
                Decision made;
                made.follows = answer->candidates[answer->chosen].candidate;
                made.offered = answer->candidates;

                decided(item, std::move(made));

                return false;
            }

            if (answer->kind != CandidatesDialog::Answer::Kind::offered || answer->chosen >= kinds.size()) return false;

            offered(item, kinds[answer->chosen], answer->candidates);

            return false;
        }));

        if (talcite::ui::Modals* modals = layered(owner)) modals->open(window);
    }

    // An offer of the decision window taken: the card form for a description by hand, the guess
    // from the name, the episode a drop into a series folder made of a file kept there all the same
    // (its item turns back to it, following the series, `shelf::drawn`), the file left alone, a
    // dropped item brought in as it is, the item asked again, its approval taken back, or its
    // folder held apart as films, alone or following a collection.
    void offered(std::size_t item, Way way, std::vector<shelf::Ranked> listed) {
        const shelf::Placement& one = review.plan().placements[item];

        switch (way.kind) {
            case Offered::describe: described(item); return;
            case Offered::guessed: {
                Decision made;
                made.follows = shelf::handmade(one.recognition->identity);
                made.offered = std::move(listed);

                decided(item, std::move(made));

                return;
            }
            case Offered::framed: {
                const shelf::Placement& other = *one.otherwise;

                Decision made;
                if (const shelf::Candidate* framed = shelf::candidate_of(other)) made.follows = *framed;

                made.offered = std::move(listed);

                decided(item, std::move(made));

                return;
            }
            case Offered::leave: {
                Decision made;
                made.stays = true;

                decided(item, std::move(made));

                return;
            }
            case Offered::bring: landed(item); return;
            case Offered::again: asked_again(item); return;
            case Offered::revoke:
                if (review.ticked(item)) toggled(item);

                return;
            case Offered::apart: parted(item, nullptr); return;
            case Offered::collection:
                if (way.collection) parted(item, &*way.collection);

                return;
        }
    }

    // Whether an item is a series the plan made of a sequence of names: some of its episodes have a
    // season neither a code nor a folder gave (`Part::guessed`).
    [[nodiscard]] static bool sequenced(const shelf::Placement& one) {
        return std::any_of(one.parts.begin(), one.parts.end(), [](const shelf::Part& part) { return part.guessed; });
    }

    // "Separate films, not episodes": the folder of the item is held apart (`ApartEvent`), with
    // what the window holds so far (`Review::resumed`), and the window closes; the plan is drawn
    // again with the folder as a folder of films, and a new window over it takes over. The asking
    // stops first, so that what it would bring does not come to a window that is gone; what it left
    // unasked the new window asks again.
    //
    // Following a collection (`followed`), each video of the folder follows one of its films, in
    // order: the lowest number the first film by its year, and on; a video past the films, or a
    // film past the videos, stays without a pair. Each video's choice goes over as the person's
    // decision, ticked, as if made in the new window.
    void parted(std::size_t item, const shelf::Collection* followed) {
        if (busy_asking()) aborted();

        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];
        const std::filesystem::path& from = one.from;

        Resumed kept = review.resumed();

        if (followed != nullptr) {
            std::vector<const shelf::Part*> parts;

            for (const shelf::Part& part : one.parts) parts.push_back(&part);

            std::stable_sort(parts.begin(), parts.end(), [](const shelf::Part* left, const shelf::Part* right) {
                return left->counted.value_or(*left->identity.number) < right->counted.value_or(*right->identity.number);
            });

            for (std::size_t at = 0; at < parts.size() && at < followed->films.size(); ++at) {
                const shelf::Candidate& film = followed->films[at];

                shelf::Change made;
                made.candidates = {shelf::Ranked{film, 1.0, 1.0}};
                made.chosen = 0;
                made.confirmed = true;
                made.approval = shelf::approval_of(film);

                kept.changes.emplace_back(parts[at]->from, std::move(made));
                kept.ticks[parts[at]->from] = true;
            }
        }

        ApartEvent what{from.is_absolute() ? from : plan.library.root / from, std::move(kept)};

        const auto held = owner.shared_from_this();

        (void)owner.trigger(what);

        owner.close();
    }

    // The card form for what the item is, by hand: it starts from what the row shows (the decision,
    // the candidate the plan follows, the recognition, or the bare name), and the card it gives is
    // the item's decision, an entry by hand with the whole description.
    void described(std::size_t item) {
        const shelf::Plan& plan = review.plan();
        const shelf::Placement& one = plan.placements[item];

        shelf::Item given;

        if (const std::optional<Decision>& made = review.decision(item); made && made->follows) given.card = made->follows->card;
        else if (const shelf::Candidate* followed = shelf::candidate_of(one)) given.card = followed->card;
        else if (one.recognition) given.card.identity = one.recognition->identity;
        else given.card.identity.title = talcite::fs::to_string(one.from.stem());

        given.path = plan.library.root / one.from;
        given.content = one.content.empty() ? std::filesystem::path{} : plan.library.root / one.content;

        const auto card = std::make_shared<CardDialog>(settings, std::move(given), plan.library, codecs::Xml{}, search, images,
                                                       CardDialog::Purpose::describing);
        const std::weak_ptr<CardDialog> weak = card;

        card->keep(card->on<talcite::ui::CloseEvent>([this, weak, item, alive = std::weak_ptr<int>{life}](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept || alive.expired() || !kept->described() || phase != Phase::choosing) return false;

            shelf::Candidate made = shelf::handmade(kept->described()->identity);

            made.card = *kept->described();

            Decision taken;
            taken.follows = std::move(made);
            taken.offered = review.offered(item);

            decided(item, std::move(taken));

            return false;
        }));

        if (talcite::ui::Modals* modals = layered(owner)) modals->open(card);
    }

    // The keys of the list. Outside the choosing the list only shows: the arrows walk, fold and
    // unfold, nothing is ticked or decided, and Enter closes the window, as Close does, since the
    // window opened again with its result gives the focus to the list; the letters of the buttons
    // still reach them.
    bool keyed_in(const talcite::ui::KeyEvent& what) {
        const char32_t letter = what.key().letter();
        const talcite::ui::Code code = what.key().code();

        if (what.mods().ctrl) {
            if (code == talcite::ui::Code::down || code == talcite::ui::Code::up) {
                leapt(code == talcite::ui::Code::down);

                return true;
            }

            if (code == talcite::ui::Code::right || code == talcite::ui::Code::left) {
                folded_all(code == talcite::ui::Code::right);

                return true;
            }

            return false;
        }

        if (what.mods().alt) return false;

        // The arrows only show: they fold and unfold in every phase.
        if (code == talcite::ui::Code::right || code == talcite::ui::Code::left) {
            if (const std::optional<std::pair<Section, std::size_t>> holder = holder_here())
                opened_as(*holder, code == talcite::ui::Code::right);
            else if (const std::optional<std::size_t> item = current())
                folded(*item, code == talcite::ui::Code::right);

            return true;
        }

        const bool ours = code == talcite::ui::Code::enter || letter == U' ' || letter == U'+' || letter == U'-';

        if (!ours) return false;

        if (phase != Phase::choosing) {
            if (code == talcite::ui::Code::enter) {
                const auto held = owner.shared_from_this();

                owner.close();
            }

            return true;
        }

        if (letter == U'+' || letter == U'-') {
            all_of(letter == U'+');

            return true;
        }

        // On a folder of things Enter unfolds or folds it, and Space ticks all it holds.
        if (const std::optional<std::pair<Section, std::size_t>> holder = holder_here()) {
            if (code == talcite::ui::Code::enter) opened_as(*holder, !opened.contains(*holder));
            else toggled_all(*holder);

            return true;
        }

        const std::optional<std::size_t> item = current();

        if (!item) return true;

        if (code == talcite::ui::Code::enter) entered(*item);
        else toggled(*item);

        return true;
    }

    // A click: on the tick of an item's row it ticks as Space does; on a folder of things' row
    // the tick ticks all it holds and the rest of the row, its name, unfolds or folds it, as it
    // has nothing else to do; elsewhere, a file's row included, the table has only moved the
    // cursor.
    void clicked(const talcite::ui::ClickEvent& what) {
        if (phase != Phase::choosing || what.button() != talcite::ui::Mouse::left) return;

        const talcite::ui::Spot here = table->local(what.where());

        if (here.y < 1 || here.x < 0) return;

        const std::size_t row = table->first() + static_cast<std::size_t>(here.y - 1);

        if (row >= lines.size() || lines[row].heading || lines[row].file || lines[row].computing) return;

        if (lines[row].folder) {
            const std::pair<Section, std::size_t> holder{review.section(lines[row].item), *lines[row].container};

            if (here.x < 3) toggled_all(holder);
            else opened_as(holder, !opened.contains(holder));

            return;
        }

        if (here.x >= 3) return;

        const std::size_t item = lines[row].item;

        if (!review.choosing() && review.section(item) != Section::ready) return;

        toggled(item);
    }

    // The list narrowed to the folder tidying up was asked for, or widened to the whole library:
    // the window's title says which, the list is laid anew with the cursor on its item when it
    // stays in view, the controls follow what the list holds, and what came into view is asked
    // about.
    void scoped(bool narrow) {
        review.narrow(narrow);

        titled();
        labelled();
        laid(current());
        controlled();
        refreshed();
        inquire();
    }

    // The window's title for tidying up a folder inside the library: the library with the folder
    // while the list is narrowed to it, the library alone once widened. Any other window keeps the
    // title it got.
    void titled() {
        const shelf::Plan& plan = review.plan();

        if (plan.scope.empty()) return;

        const std::filesystem::path name = plan.library.root.filename();

        owner.title(filled(Lang::instance().get("plan", "title"), {natively(review.narrowed() ? name / plan.scope : name)}));
    }

    // The keys under the pane; with one section in the list there is nothing to leap between, and
    // + and - take all of it.
    void labelled() {
        const auto filled_sections = std::count_if(sections.begin(), sections.end(), [this](Section one) { return !review.items(one).empty(); });
        const std::string keys = std::string{review.choosing() ? "tidy" : "plain"} + (filled_sections > 1 ? "" : "_one");

        legend->text(Lang::instance().get("review", "keys", keys));
    }

    // The controls under the pane: in tidying up a folder inside the library, which part of it the
    // list shows (`scoped`); and, in tidying up with sources to ask, the check of the sources for
    // changes in every film in order (`rechecked`) in what the list shows, ticked and spent once
    // that was checked (`Plan::checked`, a folder or the whole library holding it).
    void controlled() {
        const Lang& said = Lang::instance();

        controls->children().clear();
        control_hooks.clear();

        scoping.reset();
        rechecking.reset();

        const shelf::Plan& plan = review.plan();

        if (review.choosing() && !plan.scope.empty()) {
            scoping = std::make_shared<talcite::ui::Choice>(
                std::vector<std::string>{filled(said.get("review", "scope", "folder"), {natively(plan.scope.filename())}),
                                         filled(said.get("review", "scope", "library"), {natively(plan.library.root.filename())})},
                review.narrowed() ? 0 : 1);

            control_hooks.push_back(scoping->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
                scoped(scoping->which() == std::optional<std::size_t>{0});

                return true;
            }));

            controls->children().add(scoping);
        }

        if (searching() && plan.cause == shelf::Cause::tidy && (!review.items(Section::tidy).empty() || !review.items(Section::fill).empty())) {
            const std::filesystem::path shown = review.narrowed() ? plan.scope : std::filesystem::path{};
            const bool checked = plan.checked && twa::within(shown, *plan.checked);

            rechecking = std::make_shared<talcite::ui::Tick>(said.get("review", "recheck", "text"), checked);
            rechecking->enabled(!checked);

            hotkeyed(rechecking->keys(), said.get("review", "recheck", "key"));

            control_hooks.push_back(rechecking->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
                rechecked();

                return true;
            }));

            controls->children().add(rechecking);
        }
    }

    // "Check the sources for changes": every film in order is to be asked about again, with what
    // the window holds so far (`Review::resumed`), and the window closes (`RecheckEvent`); the plan
    // is drawn again and a new window over it takes over, as after "Separate films". The asking
    // stops first, so that what it would bring does not come to a window that is gone.
    void rechecked() {
        if (busy_asking()) aborted();

        RecheckEvent what{review.resumed()};

        const auto held = owner.shared_from_this();

        (void)owner.trigger(what);

        owner.close();
    }

    // Carry out: the plan of what is ticked, once the plan shows everything decided; the asking
    // stops first, since nothing it brings could change what goes. The window announces the choice
    // and closes; the run waits its turn elsewhere.
    void carried() {
        waiting = false;

        if (busy_asking()) aborted();

        chosen = review.chosen(settings.get<bool>("metadata", "pictures"), search);

        const auto held = owner.shared_from_this();

        ChosenEvent what;

        (void)owner.trigger(what);

        owner.close();
    }

    // The buttons of the choosing: carry out, the asking (Abort or Ask again) while there is
    // something to abort or to ask again (`asks`), Cancel, and the key a source lacks
    // (`troubled_by`).
    void armed() {
        const Lang& said = Lang::instance();
        const char* own = branch(review.plan().cause);

        // A button that had the focus goes with the others; the focus then goes to the list, so the
        // window keeps its keys.
        const auto& before = owner.buttons().all();
        const bool held = std::any_of(before.begin(), before.end(), [](const auto& one) { return one->focused(); });

        owner.buttons().clear();
        button_hooks.clear();

        carry = owner.buttons().add(std::string{});
        lettered(*carry, said.get(own, "carry", "key"));
        carry->primary(true);

        asker.reset();

        if (asks()) asker = owner.buttons().add(std::string{});

        const auto cancel = owner.buttons().add(said.get("dialog", "cancel", "text"));

        lettered(*cancel, said.get("dialog", "cancel", "key"));

        button_hooks.push_back(carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            if (phase != Phase::choosing) return true;

            if (busy_asking()) aborted();

            if (drawing || !review.settled()) {
                waiting = true;
                noted(Lang::instance().get("review", "pane", "waiting"));
                redrawn();

                return true;
            }

            carried();

            return true;
        }));

        if (asker)
            button_hooks.push_back(asker->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
                if (busy_asking()) aborted();
                else asked_again(std::nullopt);

                return true;
            }));

        button_hooks.push_back(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            closing();

            return true;
        }));

        // The button that asks for a source's key went with the others; the troubles bring it back.
        keyed.reset();
        troubled_by();
        counted();

        if (held && owner.root() != nullptr) table->focus();
    }

    // Closing while choosing: with nothing done in the window at once; after the person ticked or
    // decided something, only once a question says so, since all of it would be lost.
    void closing() {
        if (!touched) {
            const auto held = owner.shared_from_this();

            owner.close();

            return;
        }

        const Lang& said = Lang::instance();

        const auto asked =
            std::make_shared<Question>(owner.title(), said.get("review", "close"), false, std::vector<const char*>{"yes", "no"});

        answered_by(asked, [this](const std::string& value) {
            if (value != "yes") return;

            const auto held = owner.shared_from_this();

            owner.close();
        });
    }
};

// Builds the window: the sources' problems above the list, the list in its sections, the pane, the
// line of keys and the controls below it, the progress or the result of a run under all of that,
// right above the buttons (the form parts it from them with an empty row), and the buttons of the
// choosing; then the asking starts. A window that takes over from one before it (`resumed`, after a
// folder was held apart) takes its ticks and answers first, so that nothing answered is asked
// again.
ReviewDialog::ReviewDialog(const Store& settings, shelf::Plan plan, std::optional<shelf::Search> search,
                           talcite::Seam<talcite::ImageProvider> images, std::optional<Resumed> resumed)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get(plan.cause == shelf::Cause::drop ? "drop" : "plan", "title"),
                                       {natively(plan.library.root.filename())})),
      kept_(std::make_unique<Held>(*this, settings, std::move(plan))) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.search = std::move(search);
    kept.images = std::move(images);

    const bool choosing = kept.review.choosing();
    const shelf::Cause cause = kept.review.plan().cause;

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->role("twa.table");

    // The tick, the meter and the mark have their own width, the meter's as wide as its title when
    // the language's word is longer than the meter; the name and what it is share the rest two to
    // three, since the words say more than a name and the mark keeps the state when they are cut.
    const std::string sure = choosing ? said.get("plan", "confidence", "title") : std::string{};
    const int metering = choosing ? std::max(static_cast<int>(meter_cells), talcite::width(sure)) : 0;

    kept.table->columns({talcite::ui::TableColumn{std::string{}, 3, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{sure, metering, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{std::string{}, 1, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("plan", "before"), 0, talcite::ui::Justify::left, 2},
                         talcite::ui::TableColumn{choosing ? said.get("review", "column") : said.get(branch(cause), "after"), 0,
                                                  talcite::ui::Justify::left, 3}});

    for (int at = 0; at < pane_rows; ++at) kept.pane.push_back(std::make_shared<talcite::ui::Status>());

    kept.pane.back()->role("twa.hint");

    // What the window before held comes first, the breadth of the list with it, so the list, the
    // title and the keys are laid as they will stand.
    if (resumed) kept.review.resume(*resumed);

    kept.legend = std::make_shared<HintStatus>();
    kept.labelled();
    kept.titled();

    kept.troubles = std::make_shared<talcite::ui::Column>();
    kept.banner = std::make_shared<talcite::ui::Column>();
    kept.controls = std::make_shared<talcite::ui::Column>();

    const auto lower = std::make_shared<talcite::ui::Column>();

    for (const std::shared_ptr<talcite::ui::Span>& one : kept.pane) lower->children().add(one);

    lower->children().add(kept.legend);
    lower->children().add(kept.controls);
    lower->children().add(kept.banner);

    // The window is as tall as the list, but not taller than the room: a row for the column titles
    // and a row for each line. What stands under the list is measured, so that the size asked for
    // and the size painted agree.
    const Held* mine = &kept;
    const std::weak_ptr<talcite::ui::Column> under = lower;

    const auto box = std::make_shared<talcite::ui::Box>([mine, under](talcite::ui::Size room) {
        const auto below = under.lock();
        const int taken = below ? below->wants(room).high : 0;
        const auto rows = static_cast<int>(std::min<std::size_t>(1 + mine->lines.size(), 1U << 20U));
        const int most = std::max(room.high - taken, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, plan_least), most)};
    });

    box->children().add(kept.table);

    body()->children().add(kept.troubles);
    body()->children().add(box);
    body()->children().add(lower);

    spare(*this);
    keep(helpful(*this, "plan"));

    // A dropped item made of several files pointed at one by one comes unfolded: each of them, and
    // where it goes, is in view at once (`assembled`).
    for (std::size_t at = 0; at < kept.review.plan().placements.size(); ++at)
        if (assembled(kept.review.plan(), kept.review.plan().placements[at])) kept.unfolded.insert(at);

    // The list starts from its top, its first heading in view above the cursor.
    kept.laid(std::nullopt);
    kept.table->first(0);
    kept.controlled();
    kept.armed();
    kept.told();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->stepped();

        return true;
    }));

    keep(kept.table->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return kept_->keyed_in(what); }));

    keep(kept.table->on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
        kept_->clicked(what);

        return false;
    }));

    // On a folder of things' row the click before has already done what the row does.
    keep(kept.table->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        if (kept_->holder_here()) return true;

        if (const std::optional<std::size_t> item = kept_->current()) kept_->entered(*item);

        return true;
    }));

    // Esc closes the window, asking first when something done in it would be lost.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        Held& self = *kept_;

        if (self.phase == Phase::choosing) {
            self.closing();

            return true;
        }

        const auto held = shared_from_this();

        close();

        return true;
    }));

    kept.inquire();
    kept.refreshed();

    if (resumed) {
        kept.refreshed();
        kept.redrawn();
    }

    // What a drop shows as certain and does not wait for the sources is ticked at once; the rest
    // when its answer comes and its row is computed (`Review::assured`).
    if (kept.review.assured() > 0) {
        kept.refreshed();
        kept.redrawn();
    }
}

ReviewDialog::~ReviewDialog() = default;

// The plan to carry out: the ticked items, all as certain, the approvals where the person decided;
// nothing when the window was cancelled.
std::optional<shelf::Plan> ReviewDialog::chosen() const { return kept_->chosen; }

// The whole plan as the window holds it now.
const shelf::Plan& ReviewDialog::plan() const { return kept_->review.plan(); }

// Whether the sources are being asked just now.
bool ReviewDialog::asking() const { return kept_->busy_asking(); }

// The result of the run, in the sentences of the message it replaces, and Close; the caller adds
// what follows from it (Undo, Show the rest) and opens the window again.
void ReviewDialog::finished(std::string said) {
    Held& mine = *kept_;

    mine.phase = Phase::finished;
    mine.banner->children().clear();

    const auto told = std::make_shared<talcite::ui::Span>(std::move(said));

    told->wrapped(true);
    mine.banner->children().add(told);

    buttons().clear();
    mine.button_hooks.clear();
    mine.carry.reset();
    mine.asker.reset();
    mine.keyed.reset();

    const auto closing = buttons().add(Lang::instance().get("history", "close", "text"));

    lettered(*closing, Lang::instance().get("history", "close", "key"));
    closing->primary(true);

    mine.button_hooks.push_back(closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    // The focus goes to Close, so that Enter closes the window. A window opened again gives it to
    // the list, where Enter closes it too (`keyed_in`).
    if (root() != nullptr) closing->focus();

    mine.controlled();
    mine.refreshed();
}

// Keeps the hook of a button someone else added to the buttons of the current phase. The hook goes
// together with those buttons when the phase changes, as the hooks of the window's own buttons do.
void ReviewDialog::keep_in_phase(talcite::ui::Hook one) { kept_->button_hooks.push_back(std::move(one)); }

}
