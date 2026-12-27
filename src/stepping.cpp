#include "stepping.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "altering.hpp"
#include "comicfiles.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "moments.hpp"
#include "trashledger.hpp"

// The steps of a tidying or of a coming in, carried out through a log in the library: written
// before each step and after it, so that one cut short (a power cut, a share gone) is known, can be
// finished or taken back. The log is two files: the plan of the steps, written as they are planned
// or change, and the marks of how far each is, a character a step, written with every step; so a
// coming in of thousands of files does not write all it plans thousands of times.

namespace twa {

namespace {

constexpr std::array<std::string_view, 7> deed_names{"make", "move", "clear", "copy", "trash", "tag", "bind"};

// The marks a step has, one bit each, put together in a character after '0'.
constexpr int mark_doing = 1;
constexpr int mark_done = 2;
constexpr int mark_skipped = 4;
constexpr int mark_noted = 8;

// The number of whole seconds since the epoch at `when`.
std::int64_t seconds_of(std::chrono::system_clock::time_point when) { return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count()); }

// The marks of the steps of `log` as their file keeps them, with the plan they are of: when it
// began, and its turn.
std::string marks_saved(const TidyLog& log) {
    tal::json::Value made = tal::json::Value::object();
    std::string steps;

    for (const TidyStep& one : log.steps) steps += static_cast<char>('0' + (one.doing ? mark_doing : 0) + (one.done ? mark_done : 0) + (one.skipped ? mark_skipped : 0) + (one.noted ? mark_noted : 0));

    made.put("when", seconds_of(log.when));
    made.put("turn", static_cast<std::int64_t>(log.turn));
    made.put("steps", std::move(steps));

    return tal::json::written(made, true);
}

// Gives the steps of `log` the marks in `text` (`marks_saved`); marks of another plan, or of none,
// are passed.
void take_marks(TidyLog& log, std::string_view text) {
    tal::json::Value held;

    try {
        held = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return;
    }

    if (held.kind() != tal::json::Kind::object) return;

    const tal::json::Value* when = held.find("when");
    const tal::json::Value* turn = held.find("turn");
    const tal::json::Value* steps = held.find("steps");

    if (when == nullptr || turn == nullptr || steps == nullptr || when->kind() != tal::json::Kind::integer || turn->kind() != tal::json::Kind::integer || steps->kind() != tal::json::Kind::string) return;

    const std::string marks = steps->string();

    if (when->integer() != seconds_of(log.when) || turn->integer() != static_cast<std::int64_t>(log.turn) || marks.size() != log.steps.size()) return;

    for (std::size_t at = 0; at < marks.size(); ++at) {
        const int mark = marks[at] - '0';
        TidyStep& one = log.steps[at];

        one.doing = (mark & mark_doing) != 0;
        one.done = (mark & mark_done) != 0;
        one.skipped = (mark & mark_skipped) != 0;
        one.noted = (mark & mark_noted) != 0;
    }
}

// The text of the file at `file` of `files`, empty when it is not there or cannot be read.
tal::Task<std::string> text_at(tal::Port<tal::fs::Files> files, tal::Path file) {
    try {
        if (const std::optional<tal::Bytes> bytes = co_await files->read(file)) co_return tal::text::of(*bytes);
    } catch (const tal::Trouble&) {
    }

    co_return std::string{};
}

// Whether `where` is there on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(where);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// The log at `file` of `files` with the marks its steps have (`take_marks`), under `root`; none
// when it is not there or not a log.
tal::Task<std::optional<TidyLog>> log_at(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path file) {
    const std::string text = co_await text_at(files, file);

    if (text.empty()) co_return std::nullopt;

    std::optional<TidyLog> made;

    try {
        made = TidyLog::read(tal::json::parsed(text));
    } catch (const tal::Trouble&) {
    }

    if (made) {
        const tal::Path beside = marks_file(root, *made);
        const std::string marks = co_await text_at(files, beside);

        if (!marks.empty()) take_marks(*made, marks);
    }

    co_return made;
}

}

// The file of `log` under `root`: that of a coming in (`shelve_log`), else of a tidying.
tal::Path log_file(const tal::Path& root, const TidyLog& log) { return log.shelving ? shelve_log(root) : tidy_log(root); }

// The file of the marks of `log` under `root`, beside its own.
tal::Path marks_file(const tal::Path& root, const TidyLog& log) { return root / den / (log.shelving ? "shelve-marks.json" : "tidy-marks.json"); }

// Writes `log` under `root`: the marks of its steps, or first of all and once its plan changed
// (`TidyLog::replanned`) the whole of it, in a new turn that the marks before it are not of. A log
// that cannot be written is passed: the work goes on, only no longer to be finished after a cut.
tal::Task<void> write_log(tal::Port<tal::fs::Files> files, tal::Path root, TidyLog& log) {
    const bool whole = log.replanned;

    if (whole) ++log.turn;

    const tal::Path file = whole ? log_file(root, log) : marks_file(root, log);
    std::string text = whole ? tal::json::written(log.saved(), true) : marks_saved(log);

    log.replanned = true;

    try {
        co_await files->write(file, tal::bytes(text));
        log.replanned = false;
    } catch (const tal::Trouble&) {
    }
}

// Takes `log` away from under `root`: its plan first, without which its marks say nothing.
tal::Task<void> remove_log(tal::Port<tal::fs::Files> files, tal::Path root, const TidyLog& log) {
    const std::vector<tal::Path> both{log_file(root, log), marks_file(root, log)};

    for (const tal::Path& one : both) {
        try {
            co_await files->remove(one);
        } catch (const tal::Trouble&) {
        }
    }
}

// The step that alters an entry as `one` does, kept with what it had and what it takes.
TidyStep tag_step(const Operation::Trace& one) {
    TidyStep made{TidyStep::Deed::tag, one.from, {}};

    made.was = one.before;
    made.as = one.after;

    return made;
}

// The step that makes the comic `from` the CBZ `to` as `binding` says.
TidyStep bind_step(tal::Path from, tal::Path to, ComicBinding binding) {
    TidyStep made{TidyStep::Deed::bind, std::move(from), std::move(to)};

    made.as.comic = std::move(binding);

    return made;
}

// The trace of `step`, done, as the journal keeps it (a thing thrown into the trash with where the
// trash keeps it); none for a folder cleared, a move taken back making its folder again.
std::optional<Operation::Trace> trace_of(const TidyStep& step) {
    switch (step.deed) {
        case TidyStep::Deed::clear: break;
        case TidyStep::Deed::tag: return Operation::Trace{Operation::Deed::altered, step.from, step.from, {}, step.was, step.as};
        case TidyStep::Deed::bind: return Operation::Trace{Operation::Deed::bound, step.from, step.to, step.as.comic ? step.as.comic->kept : tal::Path{}, {}, step.as};
        case TidyStep::Deed::move: return Operation::Trace{Operation::Deed::moved, step.from, step.to, {}, {}, {}};
        case TidyStep::Deed::copy: return Operation::Trace{Operation::Deed::copied, step.from, step.to, {}, {}, {}};
        case TidyStep::Deed::trash: return Operation::Trace{Operation::Deed::trashed, step.from, {}, step.to, {}, {}};
        case TidyStep::Deed::make: return Operation::Trace{Operation::Deed::made, {}, step.to, {}, {}, {}};
    }

    return std::nullopt;
}

// The traces of the steps of `log` that were done (`trace_of`); a folder there already, done
// without making it, has none.
std::vector<Operation::Trace> traced(const TidyLog& log) {
    std::vector<Operation::Trace> made;

    for (const TidyStep& one : log.steps) {
        if (!one.done || one.doing || one.skipped) continue;

        if (const std::optional<Operation::Trace> trace = trace_of(one)) made.push_back(*trace);
    }

    return made;
}

// Clears `step`, a folder left by the moves before it, of the tidying in `log` under `root`: gone
// when it is empty, kept (done, having changed nothing) when something stayed in it or it is gone
// already; the log written through `records` before and after. A folder that cannot go is kept as
// well: a tidying is not broken over an empty folder.
tal::Task<void> clear_step(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step) {
    bool empty = false;

    try {
        const std::vector<tal::fs::Entry> inside = co_await files->list(step.to);

        empty = inside.empty();
    } catch (const tal::Trouble&) {
    }

    step.doing = true;
    co_await write_log(records, root, log);

    if (empty) {
        try {
            co_await files->remove(step.to, tal::fs::Removing{false, false});
            step.doing = false;
        } catch (const tal::Trouble&) {
        }
    }

    step.done = true;
    co_await write_log(records, root, log);
}

// How many steps are done.
std::size_t TidyLog::done() const { return static_cast<std::size_t>(std::count_if(steps.begin(), steps.end(), [](const TidyStep& one) { return one.done; })); }

// The log as its file keeps it: of a tidying or of a coming in, when it began, why it stopped, and
// every step with whether it was begun and done, skipped, or noted in the journal already. A
// folder there was already is a step done that made nothing ("doing" stays on).
tal::json::Value TidyLog::saved() const {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value list = tal::json::Value::array();

    for (const TidyStep& one : steps) {
        tal::json::Value step = tal::json::Value::object();

        step.put("deed", std::string{deed_names[static_cast<std::size_t>(one.deed)]});
        step.put("from", std::string{one.from.stored()});
        step.put("to", std::string{one.to.stored()});
        step.put("doing", one.doing);
        step.put("done", one.done);

        if (one.skipped) step.put("skipped", true);

        if (one.noted) step.put("noted", true);

        if (one.deed == TidyStep::Deed::tag || one.deed == TidyStep::Deed::bind) {
            step.put("before", alteration_saved(one.was));
            step.put("after", alteration_saved(one.as));
        }

        list.push(std::move(step));
    }

    made.put("kind", std::string{shelving ? "shelve" : "tidy"});
    made.put("when", seconds_of(when));
    made.put("turn", static_cast<std::int64_t>(turn));
    made.put("trouble", trouble);
    made.put("steps", std::move(list));

    return made;
}

// The log in `record` (`saved`), or none for what is not one.
std::optional<TidyLog> TidyLog::read(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* steps = record.find("steps");

    if (steps == nullptr || steps->kind() != tal::json::Kind::array) return std::nullopt;

    TidyLog made;

    if (const tal::json::Value* at = record.find("when"); at != nullptr && at->kind() == tal::json::Kind::integer)
        if (const std::optional<std::chrono::system_clock::time_point> moment = moment_of(std::chrono::seconds{at->integer()})) made.when = *moment;

    if (const tal::json::Value* turn = record.find("turn"); turn != nullptr && turn->kind() == tal::json::Kind::integer && turn->integer() >= 0) made.turn = static_cast<std::uint64_t>(turn->integer());

    if (const tal::json::Value* why = record.find("trouble"); why != nullptr && why->kind() == tal::json::Kind::string) made.trouble = why->string();

    if (const tal::json::Value* kind = record.find("kind"); kind != nullptr && kind->kind() == tal::json::Kind::string) made.shelving = kind->string() == "shelve";

    for (std::size_t at = 0; at < steps->size(); ++at) {
        const tal::json::Value& one = steps->at(at);
        const tal::json::Value* deed = one.kind() == tal::json::Kind::object ? one.find("deed") : nullptr;
        const tal::json::Value* from = deed != nullptr ? one.find("from") : nullptr;
        const tal::json::Value* to = deed != nullptr ? one.find("to") : nullptr;

        if (deed == nullptr || from == nullptr || to == nullptr || deed->kind() != tal::json::Kind::string || from->kind() != tal::json::Kind::string || to->kind() != tal::json::Kind::string) return std::nullopt;

        const auto named = std::find(deed_names.begin(), deed_names.end(), deed->string());

        if (named == deed_names.end()) return std::nullopt;

        TidyStep step{static_cast<TidyStep::Deed>(named - deed_names.begin()), tal::Path::restored(from->string()), tal::Path::restored(to->string())};

        if (const tal::json::Value* doing = one.find("doing"); doing != nullptr && doing->kind() == tal::json::Kind::boolean) step.doing = doing->boolean();

        if (const tal::json::Value* skipped = one.find("skipped"); skipped != nullptr && skipped->kind() == tal::json::Kind::boolean) step.skipped = skipped->boolean();

        if (const tal::json::Value* noted = one.find("noted"); noted != nullptr && noted->kind() == tal::json::Kind::boolean) step.noted = noted->boolean();

        if (const tal::json::Value* done = one.find("done"); done != nullptr && done->kind() == tal::json::Kind::boolean) step.done = done->boolean();

        if (step.deed == TidyStep::Deed::tag || step.deed == TidyStep::Deed::bind) {
            step.was = alteration_read(one.find("before"));
            step.as = alteration_read(one.find("after"));
        }

        made.steps.push_back(std::move(step));
    }

    return made;
}

// The file of the log of the tidying of the library at `root`, in its `.twa`.
tal::Path tidy_log(const tal::Path& root) { return root / den / "tidy.json"; }

// The file of the log of what came into the library at `root`, in its `.twa`.
tal::Path shelve_log(const tal::Path& root) { return root / den / "shelve.json"; }

// The log of a tidying of the library at `root` that did not end, else of a coming in that did
// not; none when both ended.
tal::Task<std::optional<TidyLog>> pending_tidy(tal::Port<tal::fs::Files> files, tal::Path root) {
    std::optional<TidyLog> made = co_await log_at(files, root, tidy_log(root));

    if (!made) made = co_await log_at(files, root, shelve_log(root));

    co_return made;
}

// Whether `step` of `log` under `root` turns out done already, and is noted so (the log written
// through `records`): a move begun whose result is there and whose source is gone, a folder there
// already, a thing to be thrown into the trash that is gone; tags of a log that does not keep them,
// written by a twa before this one, are passed as done.
tal::Task<bool> found_done(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step) {
    bool source = false;
    bool reached = false;

    if (!step.from.empty()) source = co_await there(files, step.from);

    if (step.deed != TidyStep::Deed::trash && !step.to.empty()) reached = co_await there(files, step.to);

    const bool moved_already = step.deed == TidyStep::Deed::move && !source;
    const bool made_already = step.deed == TidyStep::Deed::make;

    if ((step.doing && reached && (moved_already || made_already)) || (step.deed == TidyStep::Deed::trash && !source)) {
        step.done = true;
        step.doing = false;
        co_await write_log(records, root, log);

        co_return true;
    }

    if (step.deed == TidyStep::Deed::tag && step.as == Alteration{}) {
        step.done = true;
        step.doing = false;
        co_await write_log(records, root, log);

        co_return true;
    }

    if (step.deed == TidyStep::Deed::make && reached) {
        step.done = true;
        step.doing = true;
        co_await write_log(records, root, log);

        co_return true;
    }

    co_return false;
}

// Carries out `step` of `log` under `root`, the log written through `records` before and after it
// (a move into the library's trash noted in its ledger first, `note_aside`, through them too): a
// copy begun whose result is there is cut short and made anew. One that fails keeps why in the log
// and throws its trouble.
tal::Task<void> carry_out_step(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step) {
    const bool cut = step.doing && step.deed == TidyStep::Deed::copy && co_await there(files, step.to);

    step.doing = true;
    co_await write_log(records, root, log);

    std::optional<tal::Trouble> failed;

    try {
        if (cut) co_await files->remove(step.to, tal::fs::Removing{false, true});

        switch (step.deed) {
            case TidyStep::Deed::make: co_await files->make(step.to); break;
            case TidyStep::Deed::copy: co_await files->copy(step.from, step.to, tal::fs::Copying{tal::fs::Conflict::fail, nullptr}); break;
            case TidyStep::Deed::trash: {
                const tal::fs::Trashed thrown = co_await files->trash(step.from);

                step.to = thrown.kept;
                log.replanned = true;

                break;
            }
            case TidyStep::Deed::move:
                co_await note_aside(records, step.from, step.to);
                co_await files->move(step.from, step.to, tal::fs::Moving{tal::fs::Conflict::fail});

                break;
            case TidyStep::Deed::clear: co_await files->move(step.from, step.to, tal::fs::Moving{tal::fs::Conflict::fail}); break;
            case TidyStep::Deed::tag: co_await alter_entry(files, records, step.from, step.was, step.as); break;
            case TidyStep::Deed::bind: co_await bind_comic(files, records, step.from, step.to, step.as.comic ? *step.as.comic : ComicBinding{}); break;
        }
    } catch (const tal::Trouble& why) {
        failed = why;
    }

    if (failed) {
        step.doing = false;
        log.trouble = failed->what();
        log.replanned = true;
        co_await write_log(records, root, log);

        throw *failed;
    }

    step.doing = false;
    step.done = true;
    co_await write_log(records, root, log);
}

// Takes `step` back, when it was done or begun: what was moved goes back (into the library's trash
// noted in its ledger, through `records`), a copy goes (one cut short too), what was thrown into
// the trash comes back, a folder made goes when it is empty, a folder cleared comes back, an entry
// altered takes back what it had (an EPUB written anew also when neither it nor the file it was is
// in its place), and what a CBZ was made of comes back while the CBZ goes; the step is then neither
// done nor begun. One passed over did nothing, and what stands where it would have gone is not its
// own: nothing is taken back. A trouble is thrown, the step left as it was.
tal::Task<void> take_step_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, TidyStep& step) {
    if (step.skipped) {
        step.done = false;
        step.doing = false;
    }

    if (!step.done && !step.doing) co_return;

    const bool reached = co_await there(files, step.deed == TidyStep::Deed::tag ? step.from : step.to);

    if (step.deed == TidyStep::Deed::bind) co_await unbind_comic(files, records, step.from, step.to, step.as.comic ? *step.as.comic : ComicBinding{});

    if (step.deed == TidyStep::Deed::clear && !step.doing && !reached) {
        co_await files->make(step.to);
    } else if (step.deed == TidyStep::Deed::move && reached) {
        co_await note_aside(records, step.to, step.from);
        co_await files->move(step.to, step.from, tal::fs::Moving{tal::fs::Conflict::fail});
    } else if (step.deed == TidyStep::Deed::copy && reached) {
        co_await files->remove(step.to, tal::fs::Removing{false, true});
    } else if (step.deed == TidyStep::Deed::trash && step.done) {
        co_await files->restore(tal::fs::Trashed{step.from, step.to}, tal::fs::Conflict::fail);
    } else if (step.deed == TidyStep::Deed::make && !step.doing && reached) {
        co_await files->remove(step.to);
    } else if (step.deed == TidyStep::Deed::tag && step.as != Alteration{} && (reached || step.was.package)) {
        co_await restore_entry(files, records, step.from, step.was, step.as);
    }

    step.done = false;
    step.doing = false;
}

// Carries out the steps of `log` not done, in order (`found_done`, `carry_out_step`; a folder to
// clear, `clear_step`). Once all are done, the log goes and the traces of the whole come back, for
// the journal; a step that fails stops it, the log keeping why, and throws its trouble.
tal::Task<std::vector<Operation::Trace>> carried_out(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log) {
    for (TidyStep& step : log->steps) {
        if (step.done) continue;

        if (step.deed == TidyStep::Deed::clear) {
            co_await clear_step(files, files, root, *log, step);

            continue;
        }

        if (co_await found_done(files, files, root, *log, step)) continue;

        co_await carry_out_step(files, files, root, *log, step);
    }

    std::vector<Operation::Trace> made = traced(*log);

    co_await remove_log(files, root, *log);

    co_return made;
}

// Takes back the steps of `log` that were done, the last first (`take_step_back`; one that will not
// go back is passed), then the log goes.
tal::Task<void> take_back_steps(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log) {
    for (auto step = log->steps.rbegin(); step != log->steps.rend(); ++step) {
        try {
            co_await take_step_back(files, files, *step);
        } catch (const tal::Trouble&) {
            step->done = false;
            step->doing = false;
        }
    }

    co_await remove_log(files, root, *log);
}

}
