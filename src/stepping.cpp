#include "stepping.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"
#include "moments.hpp"
#include "trashledger.hpp"

// The steps of a tidying or of a coming in, carried out through a log in the library: written
// before each step and after it, so that one cut short (a power cut, a share gone) is known, can be
// finished or taken back.

namespace twa {

namespace {

constexpr std::array<std::string_view, 6> deed_names{"make", "move", "clear", "copy", "trash", "tag"};

// Whether `where` is there on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(where);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// The log at `file` of `files`, or none when it is not there or not a log.
tal::Task<std::optional<TidyLog>> log_at(tal::Port<tal::fs::Files> files, tal::Path file) {
    std::string text;

    try {
        const std::optional<tal::Bytes> bytes = co_await files->read(file);

        if (!bytes) co_return std::nullopt;

        text = tal::text::of(*bytes);
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    try {
        co_return TidyLog::read(tal::json::parsed(text));
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

}

// The file of `log` under `root`: that of a coming in (`shelve_log`), else of a tidying.
tal::Path log_file(const tal::Path& root, const TidyLog& log) { return log.shelving ? shelve_log(root) : tidy_log(root); }

// Writes `log` to its file under `root`. A log that cannot be written is passed: the work goes on,
// only no longer to be finished after a cut.
tal::Task<void> write_log(tal::Port<tal::fs::Files> files, tal::Path root, const TidyLog& log) {
    try {
        co_await files->write(log_file(root, log), tal::bytes(tal::json::written(log.saved(), true)));
    } catch (const tal::Trouble&) {
    }
}

// The trace of `step`, done, as the journal keeps it (a thing thrown into the trash with where the
// trash keeps it); none for a folder cleared, a move taken back making its folder again, or tags
// written (the log does not keep them).
std::optional<Operation::Trace> trace_of(const TidyStep& step) {
    switch (step.deed) {
        case TidyStep::Deed::clear:
        case TidyStep::Deed::tag: break;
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
        if (!one.done || one.doing) continue;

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
        list.push(std::move(step));
    }

    made.put("kind", std::string{shelving ? "shelve" : "tidy"});
    made.put("when", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count()));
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
    std::optional<TidyLog> made = co_await log_at(files, tidy_log(root));

    if (!made) made = co_await log_at(files, shelve_log(root));

    co_return made;
}

// Whether `step` of `log` under `root` turns out done already, and is noted so (the log written
// through `records`): a move begun whose result is there and whose source is gone, a folder there
// already, a thing to be thrown into the trash that is gone; tags written, which the log cannot
// write again (it does not keep them), are passed as done.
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

    if (step.deed == TidyStep::Deed::tag) {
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

                break;
            }
            case TidyStep::Deed::move:
                co_await note_aside(records, step.from, step.to);
                co_await files->move(step.from, step.to, tal::fs::Moving{tal::fs::Conflict::fail});

                break;
            case TidyStep::Deed::clear: co_await files->move(step.from, step.to, tal::fs::Moving{tal::fs::Conflict::fail}); break;
            case TidyStep::Deed::tag: break;
        }
    } catch (const tal::Trouble& why) {
        failed = why;
    }

    if (failed) {
        step.doing = false;
        log.trouble = failed->what();
        co_await write_log(records, root, log);

        throw *failed;
    }

    step.doing = false;
    step.done = true;
    co_await write_log(records, root, log);
}

// Takes `step` back, when it was done or begun: what was moved goes back (into the library's trash
// noted in its ledger, through `records`), a copy goes (one cut short too), what was thrown into
// the trash comes back, a folder made goes when it is empty, a folder cleared comes back; the step
// is then neither done nor begun. A trouble is thrown, the step left as it was.
tal::Task<void> take_step_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, TidyStep& step) {
    if (!step.done && !step.doing) co_return;

    const bool reached = co_await there(files, step.to);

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
    }

    step.done = false;
    step.doing = false;
}

// Carries out the steps of `log` not done, in order (`found_done`, `carry_out_step`; a folder to clear,
// `clear_step`). Once all are done, the log goes and the traces of the whole come back, for the
// journal; a step that fails stops it, the log keeping why, and throws its trouble.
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

    try {
        co_await files->remove(log_file(root, *log));
    } catch (const tal::Trouble&) {
    }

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

    try {
        co_await files->remove(log_file(root, *log));
    } catch (const tal::Trouble&) {
    }
}

}
