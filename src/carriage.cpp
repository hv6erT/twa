#include "carriage.hpp"
#include "journal.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/event.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/places.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/sizes.hpp"
#include "den.hpp"
#include "dialogs.hpp"
#include "drafts.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "planrows.hpp"
#include "reviewrows.hpp"
#include "searches.hpp"

// The jobs of the queue that carry out plans: a plan chosen in its window or the certain items by
// themselves (`Carriage`), and a return in a library's history, which undoes the later entries one
// by one (`Return`). They wait their turn behind the file operations, as anything that writes to
// the disk does, and show their progress in the hint line with Cancel beside the bar; their result
// comes by itself when they end.
namespace twa::ui {

namespace {

// The word of a plan's job in the hint line, under `queue` in `Lang`. A change from outside and an
// operation from the panels, which no plan window carries out, count as tidying up.
const char* worded(shelf::Cause cause) {
    switch (cause) {
        case shelf::Cause::tidy: return "tidy";
        case shelf::Cause::drop: return "drop";
        case shelf::Cause::undo: return "undo";
        case shelf::Cause::redo: return "redo";
        case shelf::Cause::sync: return "mail";
        case shelf::Cause::restore: return "restore";
        case shelf::Cause::outside:
        case shelf::Cause::copy:
        case shelf::Cause::move:
        case shelf::Cause::info: return "tidy";
    }

    return "tidy";
}

// The sources of what a plan brings into the library (its `Brought` steps), or what an entry
// brought.
std::vector<std::filesystem::path> origins(const std::vector<shelf::Step>& steps, std::vector<std::filesystem::path> made = {}) {
    for (const shelf::Step& step : steps)
        if (const auto* one = std::get_if<shelf::Brought>(&step)) made.push_back(one->origin);

    return made;
}

// The sources a plan brings in, over all its items.
std::vector<std::filesystem::path> origins(const shelf::Plan& plan) {
    std::vector<std::filesystem::path> made;

    for (const shelf::Placement& one : plan.placements) made = origins(one.steps, std::move(made));

    return made;
}

// The meter of history entries undone one by one, newest first (a return, an undo): it counts the
// entries under `word`, each by `sizes` of what it undoes (at least one, `Meter::sums`), and the
// items of the entry under way by the tally.
void chained(Meter& meter, std::shared_ptr<shelf::Tally> tally, const char* word, const std::vector<std::size_t>& sizes) {
    meter.tally = std::move(tally);
    meter.word = word;
    meter.many = sizes.size();
    meter.at = 0;

    std::vector<Weight> each;

    for (const std::size_t one : sizes) each.push_back(Weight{0, std::max<std::uintmax_t>(one, 1)});

    meter.sums = summed(each);
}

// Whether something of `these` lies in the entry the person pointed at, or is it.
bool touches(const std::vector<std::filesystem::path>& these, const std::filesystem::path& pointed) {
    return std::any_of(these.begin(), these.end(), [&pointed](const std::filesystem::path& one) { return within(one, pointed); });
}

}

// Whether a reversal plan has anything to show: something to do, something to decide (a file that
// changed since the entry), a clash that must be reported, or, in the panels' history, a thing
// that stays as it is and why.
bool worth(const shelf::Plan& plan) {
    return std::any_of(plan.placements.begin(), plan.placements.end(), [](const shelf::Placement& one) {
        return one.standing == shelf::Standing::certain || one.standing == shelf::Standing::doubtful ||
               one.standing == shelf::Standing::clashing || one.staying.has_value();
    });
}

// The plan for an entry: the reversal of an undo entry is a redo, of any other an undo, by the
// rules of a library or, for the history of the panels (`panel`), by theirs (`shelf::unwound`).
// Nothing for an open entry that a living owner is still carrying out: its execution is still
// changing the disk the plan would be computed against.
talcite::Promise<std::optional<shelf::Plan>> reversal(const shelf::History& history, const shelf::Entry& one, bool panel) {
    const bool again = one.cause == shelf::Cause::undo;

    talcite::Promise<bool> busy = one.finished ? talcite::ready(false) : history.running(one.number);

    return std::move(busy).then([history, one, again, panel](bool running) -> talcite::Promise<std::optional<shelf::Plan>> {
        if (running) return talcite::ready(std::optional<shelf::Plan>{});

        return (panel ? shelf::unwound(history, one) : shelf::reversed(history, one)).then([again](shelf::Plan made) {
            if (again) made.cause = shelf::Cause::redo;

            return std::optional<shelf::Plan>{std::move(made)};
        });
    });
}

// A chosen plan as a job of the queue. `host` is the plan window it was chosen in, closed by now
// and held here, so it can come back with the result; a run without one (the certain items by
// themselves) ends with a message. `these` are what the person pointed at for a drop-in: only those
// the plan brings something of wait dimmed in the panels.
Panels::Carriage::Carriage(Panels& panels, shelf::Plan plan, std::size_t undecided, std::shared_ptr<ReviewDialog> host,
                           std::vector<std::filesystem::path> these)
    : panels_(panels), plan_(std::move(plan)), undecided_(undecided), host_(std::move(host)) {
    const std::vector<std::filesystem::path> brought = origins(plan_);

    for (std::filesystem::path& one : these)
        if (touches(brought, one)) these_.push_back(std::move(one));

    if (!readying()) prepared_->store(true);
}

// Whether descriptions and posters come before the moves: only when tidying up or dropping in, and
// only when some item writes an NFO or wants a poster. Also without sources, because a candidate
// may have come from the matching memory, and then the result says the NFO was written without
// details.
bool Panels::Carriage::readying() const {
    const shelf::Cause cause = plan_.cause;

    return (cause == shelf::Cause::tidy || cause == shelf::Cause::drop) &&
           std::any_of(plan_.placements.begin(), plan_.placements.end(), [](const shelf::Placement& one) {
               return one.pictured || std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                          return std::holds_alternative<shelf::Wrote>(step);
                      });
           });
}

// The title of the result: that of the plan window of the plan's kind, with the library's name.
std::string Panels::Carriage::titled() const {
    const shelf::Cause cause = plan_.cause;
    const char* section = cause == shelf::Cause::tidy ? "plan" : cause == shelf::Cause::drop ? "drop" : "history";

    return filled(Lang::instance().get(section, "title"), {talcite::fs::to_string(plan_.library.root.filename())});
}

// The job's turn has come: the meter counts the plan's items by its tally, under the word of the
// plan's kind and, while descriptions and posters come first, under theirs (with music the picture
// is a cover, not a poster). What the person pointed at waits no longer but is under way, dimmed
// until the job ends: the plan takes it all at once. A drop-in first checks that the library has
// room for what it brings, with shelf.least_room megabytes left free (`shelf::roomed`), now, not
// when it was chosen, since the copies before it in the queue have taken their room meanwhile: a
// disk filled to the last byte breaks the copy of a film halfway and leaves the system without
// room. Without room the result says how much is missing, and nothing starts.
void Panels::Carriage::begin(std::shared_ptr<Meter> meter) {
    released();

    underway_ = true;

    for (const std::filesystem::path& one : these_) panels_.underway(one, true);

    meter->tally = tally_;
    meter->word = worded(plan_.cause);

    if (readying()) {
        meter->prepared = prepared_;
        meter->preparing = plan_.library.realm == shelf::Realm::music ? "covering" : "readying";
    }

    if (plan_.cause != shelf::Cause::drop) {
        carrying();

        return;
    }

    const auto self = shared_from_this();
    const auto least = static_cast<std::uintmax_t>(std::max(panels_.settings_.get<int>("shelf", "least_room"), 0));

    panels_.tend(shelf::roomed(plan_, least << 20)
                     .here()
                     .then([self](const std::optional<shelf::Shortage>& shortage) {
                         if (!shortage) {
                             self->carrying();

                             return;
                         }

                         self->told(filled(Lang::instance().get("drop", "room"),
                                           {spoken(shortage->needed), spoken(shortage->free), spoken(shortage->kept)}),
                                    true);
                     })
                     .recover([self](const std::exception& why) { self->told(why.what(), true); }),
                 {});
}

// The run on the pool: descriptions and posters first when the plan wants them, then the moves,
// and the history entry tells what managed to happen. Cancel in the first stage carries out
// nothing; in the second it finishes after the current item. Meanwhile a beat of the screen's
// schedule looks at what has landed (`landed`).
void Panels::Carriage::carrying() {
    const auto self = shared_from_this();

    landing_ = panels_.schedule().every(std::chrono::milliseconds{250}, [this] { landed(); });
    const codecs::Json json = codecs::json();

    talcite::Promise<shelf::Plan> prepared =
        readying() ? shelf::readied(plan_, searched(panels_.settings_, panels_.sources_, plan_.library.realm), panels_.images_, tally_)
                   : talcite::ready(plan_);

    panels_.tend(paced(std::move(prepared)
                     .then([over = prepared_, ready = ready_, root = plan_.library.root, json, tally = tally_,
                            xml = panels_.readers_.xml, keep = trash_period(panels_.settings_)](shelf::Plan made) {
                         over->store(true);

                         *ready = made;

                         return shelf::carried(shelf::History{root, json}, std::move(made), tally, xml, keep);
                     })
                     .here()
                     .then([self](const std::optional<shelf::Entry>& entry) { self->ended(entry); })
                     .recover([self](const std::exception& why) { self->told(why.what(), true); })),
                 {});
}

// The items in order left to fill in, which a run of the certain items by themselves does not
// touch: filling in asks the sources, and that run asks nobody. A plan from the window carries out
// the ticked ones as certain and leaves the unticked out, so there it is none.
std::size_t Panels::Carriage::unfilled() const {
    return static_cast<std::size_t>(std::count_if(plan_.placements.begin(), plan_.placements.end(), [](const shelf::Placement& one) {
        return one.lacking && one.standing != shelf::Standing::certain;
    }));
}

// What the result says: how many items went of how many, or where the run stopped, how many were
// skipped, what the sources did not give (details for the NFO, which was then written from the
// search card, or a poster), how many things an undo could not send back where they came from, and
// with the certain items by themselves how many still wait for a decision and how many could be
// filled in.
std::string Panels::Carriage::reported(const std::optional<shelf::Entry>& entry) const {
    const Lang& said = Lang::instance();

    const std::string done = std::to_string(tally_->done.load());
    const std::string whole = std::to_string(tally_->whole.load());

    const std::size_t all = tally_->whole.load();
    const bool halted = tally_->halted.load();

    std::string text = halted ? filled(said.counted(all, "plan", "halted"), {done, whole})
                              : filled(said.counted(all, branch(plan_.cause), "done"), {done, whole});

    // Without an entry nothing moved: there is nothing missed and nothing to undo.
    if (entry && !entry->missed.empty()) text += "\n" + filled(said.get("plan", "missed"), {std::to_string(entry->missed.size())});

    if (readying() && !halted) {
        std::size_t undescribed = 0;
        std::size_t unpostered = 0;

        for (const shelf::Placement& one : ready_->placements) {
            const bool noting = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                return std::holds_alternative<shelf::Wrote>(step);
            });
            const bool postered = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                const auto* moved = std::get_if<shelf::Moved>(&step);

                return moved != nullptr && shelf::inside_incoming(moved->from);
            });

            if (noting && !one.described) ++undescribed;
            if (one.pictured && !postered) ++unpostered;
        }

        const bool covered = plan_.library.realm == shelf::Realm::music;

        if (undescribed > 0) text += "\n" + filled(said.get("plan", "undescribed"), {std::to_string(undescribed)});
        if (unpostered > 0) text += "\n" + filled(said.get("plan", covered ? "uncovered" : "unpostered"), {std::to_string(unpostered)});
    }

    // An undo that sent things taken with F6 to the library's trash, since they could not go back
    // where they came from, says how many; each item of the plan says why.
    if (entry) {
        const std::map<std::size_t, shelf::Tally::Ending> endings = tally_->endings();

        const auto strays = std::count_if(endings.begin(), endings.end(), [this](const auto& one) {
            return one.first < plan_.placements.size() && !plan_.placements[one.first].stranded.empty() && !one.second.missed;
        });

        if (strays > 0) text += "\n" + filled(said.get("outcome", "strays"), {std::to_string(strays)});
    }

    if (undecided_ > 0 && !halted) text += "\n" + filled(said.get("rest", "waiting"), {std::to_string(undecided_)});

    if (const std::size_t lacking = unfilled(); lacking > 0 && !halted) text += "\n" + filled(said.get("rest", "filling"), {std::to_string(lacking)});

    return text;
}

// The end of the run. A drop-in hands its result to the result window of its library
// (`Panels::arrived`), which comes when no other drop-in into the library is under way or waiting
// (`Panels::due`), so a chain of them ends in one window. Any other result comes by itself
// (`unbidden`): in the plan window that chose, opened again in the phase of the result, or in a
// message. Both offer what follows from it: Show the rest after the certain items by themselves
// (what waits for a decision or could be filled in), which opens the plan window with what waits,
// planned again without the network from the memory matching has just written; and Undo entry
// after tidying up, by the same road as Ctrl+Z, through the plan window, only without looking for
// the entry. A run cut short by Cancel ends the same way, since a part of an entry can be undone
// too. Then the panels on the library read again, whoever waited for this plan (a mailbox that
// dropped into the library with it) learns of it from the entry (`CarriedEvent`), and the panels
// the person dropped from read again too.
void Panels::Carriage::ended(const std::optional<shelf::Entry>& entry) {
    landed();

    const std::filesystem::path root = plan_.library.root;
    const std::filesystem::path scope = plan_.scope;
    const shelf::Cause cause = plan_.cause;

    if (cause == shelf::Cause::drop) {
        panels_.arrived(plan_.library, dropping(entry));
    } else {
        const bool rest = (undecided_ > 0 || unfilled() > 0) && !tally_->halted.load();
        const bool undoable = cause == shelf::Cause::tidy && entry && !entry->steps.empty();
        const std::uint64_t number = entry ? entry->number : 0;

        Panels& panels = panels_;

        const auto followed = [&panels, rest, undoable, root, scope, number](auto& window) {
            const std::weak_ptr<talcite::ui::Node> held = window.shared_from_this();

            Hooks heard;

            if (rest) {
                const auto more = buttoned_as(window, "rest", "show");

                heard.push_back(more->template on<talcite::ui::PickEvent>([&panels, held, root, scope](talcite::ui::PickEvent&) {
                    if (const auto kept = std::dynamic_pointer_cast<talcite::ui::Modal>(held.lock())) kept->close();

                    panels.remainder(root, scope);

                    return true;
                }));
            }

            if (undoable) {
                const auto undo = buttoned_as(window, "history", "revert");

                heard.push_back(undo->template on<talcite::ui::PickEvent>([&panels, held, root, number](talcite::ui::PickEvent&) {
                    if (const auto kept = std::dynamic_pointer_cast<talcite::ui::Modal>(held.lock())) kept->close();

                    panels.undo_entry(root, number);

                    return true;
                }));
            }

            return heard;
        };

        const std::string text = reported(entry);

        if (host_) {
            host_->finished(text);

            for (talcite::ui::Hook& one : followed(*host_)) host_->keep_in_phase(std::move(one));

            panels_.unbidden(host_);
        } else {
            const auto told = note(titled(), text, nullptr);

            told->keep(followed(*told));

            panels_.unbidden(told);
        }
    }

    panels_.reread(root, entry ? entry->steps : std::vector<shelf::Step>{});

    // The history of the panels lies outside every library: the panels in the folders its steps
    // touched read them again.
    if (plan_.panel && entry)
        for (const std::filesystem::path& one : shelf::touched_by(*entry)) panels_.revisit(one.parent_path());

    if (entry) {
        CarriedEvent what{root, *entry};

        (void)panels_.trigger(what);
    }

    revisited();

    done_with();

    host_.reset();

    panels_.queue_->ended();
}

// What a drop-in did, item by item, for its result window. Each item of the run (the plan readied,
// when descriptions and posters came first) by how it ended (`Tally::endings`): one without an
// ending was never reached; one with a missed step was skipped, or stopped when Cancel cut it
// short; the rest came, with gaps when its NFO has no details from a source or its poster did not
// come, as the result counts them. What came of an item is its place in the entry (`part`): the
// entry holds, in order, every item any step of which came about. An entry that holds another
// number of them (one closed after a crash) gives no item a part, and its items are undone through
// the history. The items of the plan window the run did not take, left unticked or withdrawn from
// the queue, stayed outside; one the library already holds (an identical copy, or the same thing
// at its place) had nothing to bring.
Dropping Panels::Carriage::dropping(const std::optional<shelf::Entry>& entry) const {
    Dropping made;

    made.entry = entry ? entry->number : 0;
    made.when = entry ? entry->when : std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    made.into = plan_.library.root / plan_.into;
    made.moving = plan_.moving;
    made.halted = tally_->halted.load();
    made.covered = plan_.library.realm == shelf::Realm::music;

    const bool readied = readying() && ready_->placements.size() == plan_.placements.size();
    const shelf::Plan& ran = readied ? *ready_ : plan_;
    const std::map<std::size_t, shelf::Tally::Ending> endings = tally_->endings();

    std::set<std::filesystem::path> taken;
    std::size_t part = 0;

    for (std::size_t at = 0; at < ran.placements.size(); ++at) {
        const shelf::Placement& one = ran.placements[at];

        taken.insert(one.from);

        Arrival item;

        item.from = one.from;
        item.what = talcite::fs::to_string(one.from.filename());

        const auto found = endings.find(at);

        if (found == endings.end()) {
            item.fate = Fate::stopped;
            made.arrivals.push_back(std::move(item));

            continue;
        }

        if (found->second.stepped) item.part = part++;

        if (found->second.missed) {
            item.fate = made.halted ? Fate::stopped : Fate::skipped;
            item.missed = *found->second.missed;
            item.detail = found->second.detail;
            made.arrivals.push_back(std::move(item));

            continue;
        }

        if (!one.as_is) {
            if (const shelf::Candidate* followed = shelf::candidate_of(one)) item.what = entitled(followed->card.identity);
            else if (one.recognition) item.what = entitled(one.recognition->identity);
        }

        item.where = landing(one, rowed(one, plan_.cause, false));

        const std::filesystem::path at_path = talcite::fs::from_string(item.where).lexically_normal();

        item.at = at_path.has_filename() ? at_path : at_path.parent_path();

        if (readied) {
            const bool noting = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                return std::holds_alternative<shelf::Wrote>(step);
            });
            const bool postered = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                const auto* moved = std::get_if<shelf::Moved>(&step);

                return moved != nullptr && shelf::inside_incoming(moved->from);
            });

            item.undescribed = noting && !one.described;
            item.unpictured = one.pictured && !postered;
        }

        item.fate = item.undescribed || item.unpictured ? Fate::lacking : Fate::brought;
        made.arrivals.push_back(std::move(item));
    }

    if (!entry || entry->starts.size() != part)
        for (Arrival& item : made.arrivals) item.part.reset();

    if (host_)
        for (const shelf::Placement& one : host_->plan().placements) {
            if (taken.contains(one.from)) continue;

            Arrival item;

            item.from = one.from;
            item.what = talcite::fs::to_string(one.from.filename());
            item.fate = one.twin || one.present ? Fate::present : Fate::outside;
            made.arrivals.push_back(std::move(item));
        }

    return made;
}

// After a drop-in the folders the person dropped from read again: after F6 what was moved is no
// longer there. The rest of a drop-in decided on later may come from several folders. The marks of
// what was pointed at went when the job took it (`Panels::queued`).
void Panels::Carriage::revisited() {
    if (plan_.cause != shelf::Cause::drop) return;

    std::set<std::filesystem::path> folders;

    for (const shelf::Placement& one : plan_.placements) folders.insert(one.from.parent_path());

    for (const std::filesystem::path& one : folders) panels_.revisit(one);
}

// A result without a run, or a run broken by an error: the plan window that chose tells it, opened
// again, or a message does (an error one when `failing`). The job ends with it.
void Panels::Carriage::told(const std::string& text, bool failing) {
    if (host_) {
        host_->finished(text);

        panels_.unbidden(host_);
    } else {
        panels_.unbidden(failing ? failure(text) : note(titled(), text, nullptr));
    }

    done_with();

    host_.reset();

    panels_.queue_->ended();
}

// A drop-in brings what the person pointed at into the library while it is in the queue; with F6 it
// also takes it away from here.
bool Panels::Carriage::bringing() const { return plan_.cause == shelf::Cause::drop; }

// A drop-in with F6 takes what it brings away from here.
bool Panels::Carriage::taking() const { return plan_.moving && bringing(); }

// The plan in a sentence of the question before quitting: its kind, by the word of the hint line,
// and the library.
std::string Panels::Carriage::described() const {
    return filled(Lang::instance().get("leave", worded(plan_.cause)), {talcite::fs::to_string(plan_.library.root.filename())});
}

// What the person pointed at is under way no longer: the job is over, with or without a run.
void Panels::Carriage::done_with() {
    landing_.stop();

    if (std::exchange(underway_, false))
        for (const std::filesystem::path& one : these_) panels_.underway(one, false);
}

// The items that have landed since the last look: the tally knows each item the run has finished
// (`Tally::endings`), and one carried out whole, nothing amiss, stands in its folder with the
// identity the plan gave it. The panels on the folder above it show that identity at once
// (`Panels::landed`), since the scan that gives the item comes only after the whole run: on a
// network share a folder with the whole film in it would otherwise stand without its title and
// year until the last film of the drop-in is in. Only an item whose place is its own folder (a
// film, a show, a season, an album, a cycle) is told: an episode, a track or a book lands in the
// folder of the work it belongs to, which has an identity of its own. The plan read here is the
// one this job holds, not the one the run fills in on the pool.
void Panels::Carriage::landed() {
    const std::map<std::size_t, shelf::Tally::Ending> endings = tally_->endings();

    for (const auto& [at, how] : endings) {
        if (!landed_.insert(at).second || !how.stepped || how.missed || at >= plan_.placements.size()) continue;

        const shelf::Placement& one = plan_.placements[at];
        const std::optional<shelf::Identity> identity = shelf::identity_of(one);

        if (!identity || identity->kind == shelf::Kind::episode || identity->kind == shelf::Kind::track || identity->kind == shelf::Kind::book) continue;

        panels_.landed(plan_.library.root / one.to, *identity);
    }
}

// Cancel beside the bar, or Stop: the run stops after the current item, and in the stage of
// descriptions and posters carries out nothing.
void Panels::Carriage::aborted() { tally_->halt(); }

// Takes an entry the person pointed at out of a drop-in waiting for its turn: the items that bring
// something of it leave the plan, and so does the dimming of whatever no item left brings anything
// of. A job left with no item leaves the queue. Once the job has begun, the plan is on its way and
// stays whole.
void Panels::Carriage::withdrawn(const std::filesystem::path& one) {
    if (!waiting_ || std::find(these_.begin(), these_.end(), one) == these_.end()) return;

    std::erase_if(plan_.placements, [&one](const shelf::Placement& each) { return touches(origins(each.steps), one); });

    const std::vector<std::filesystem::path> brought = origins(plan_);

    std::erase_if(these_, [this, &brought](const std::filesystem::path& each) {
        if (touches(brought, each)) return false;

        panels_.queued(each, false);

        return true;
    });
}

// What the person pointed at waits no longer: the job has begun, or it left the queue before its
// turn. The list stays, for the marks at the end.
void Panels::Carriage::released() {
    if (!waiting_) return;

    waiting_ = false;

    for (const std::filesystem::path& one : these_) panels_.queued(one, false);
}

// Going back to the state after an entry: the later entries are undone one by one, newest first,
// each with an entry of its own. The meter counts the entries (`Meter::at` of `Meter::many`), the
// tally the items of the one being undone.
struct Panels::Return::Walk {
    shelf::History history;
    std::vector<shelf::Entry> later;
    std::size_t at = 0;
    std::shared_ptr<shelf::Tally> tally;
    std::shared_ptr<Meter> meter;
    std::optional<std::pair<std::uint64_t, std::filesystem::path>> stopped;
    bool altered = false;
    std::chrono::days keep{0};
    std::optional<std::uint64_t> running{};
    std::size_t strays = 0;
};

// A return to the state after entry `number` of the history, by undoing the `later` entries.
Panels::Return::Return(Panels& panels, shelf::History history, std::vector<shelf::Entry> later, std::uint64_t number,
                       std::chrono::days keep)
    : panels_(panels),
      walk_(std::make_shared<Walk>(Walk{std::move(history), std::move(later), 0, std::make_shared<shelf::Tally>(), {}, std::nullopt,
                                        false, keep})),
      number_(number) {}

// The library the return goes back in.
std::filesystem::path Panels::Return::library() const { return walk_->history.root(); }

// The return in a sentence of the question before quitting, by the library.
std::string Panels::Return::described() const {
    return filled(Lang::instance().get("leave", "return"), {talcite::fs::to_string(library().filename())});
}

// Panels standing in the library are read again where they stand, once a plan or a return changed
// it: where the folder stands now (`shelf::standing_after`, on the pool), since the entry may have
// moved or emptied it. A panel the person took elsewhere meanwhile stays where it went.
void Panels::reread(const std::filesystem::path& root, std::vector<shelf::Step> steps) {
    for (const std::shared_ptr<Panel>& one : {left_, right_}) {
        const std::filesystem::path where = one->where();

        if (!twa::within(where, root)) continue;

        tend(shelf::standing_after(where, root, steps)
                 .here()
                 .then([this, one, where, alive = std::weak_ptr<int>{life_}](std::filesystem::path at) {
                     if (!alive.expired() && one->where() == where) visit(one, at);
                 }),
             {});
    }
}

// An item a job has just put in its place, its own folder `where`, with the identity its plan gave
// it: the panels standing in the folder above it show it at once (`Panel::remember`), while the
// scan that brings its item waits for the end of the job.
void Panels::landed(const std::filesystem::path& where, const shelf::Identity& identity) {
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        if (!one->computer() && one->where() == where.parent_path()) one->remember(where.filename(), identity);
}

// The job's turn has come: the meter counts the entries under the word of the return, each by the
// count of its steps (`Meter::sums`), which its undoing mirrors, and the walk begins.
void Panels::Return::begin(std::shared_ptr<Meter> meter) {
    std::vector<std::size_t> sizes;

    for (const shelf::Entry& one : walk_->later) sizes.push_back(one.steps.size());

    chained(*meter, walk_->tally, "return", sizes);

    walk_->meter = std::move(meter);

    const auto self = shared_from_this();

    panels_.tend(paced(walked(walk_).here().then([self] { self->ended(); }).recover([self](const std::exception& why) {
        self->panels_.unbidden(failure(why.what()));
        self->panels_.queue_->ended();
    })),
                 {});
}

// Undoes the next later entry and goes on with the rest, until all are done, the run is halted, or
// a clash or a file changed since the entry stops it (`stopped`, with `altered` for the latter), or
// an entry still being carried out (`running`).
talcite::Promise<void> Panels::Return::walked(std::shared_ptr<Walk> walk) {
    if (walk->at >= walk->later.size() || walk->tally->halted.load()) return talcite::ready();

    const shelf::Entry one = walk->later[walk->at];

    walk->meter->at = walk->at;

    return reversal(walk->history, one).here().then([walk, one](std::optional<shelf::Plan> got) -> talcite::Promise<void> {
        if (!got) {
            walk->running = one.number;

            return talcite::ready();
        }

        shelf::Plan plan = std::move(*got);

        // A clash stops the chain before running: further undos would stand on uncertain ground.
        // So does a file changed since the entry: the chain has no window in which to ask about it.
        for (const shelf::Placement& placement : plan.placements)
            if (placement.standing == shelf::Standing::clashing || placement.standing == shelf::Standing::doubtful) {
                walk->stopped = std::pair{one.number, placement.standing == shelf::Standing::clashing ? placement.to : placement.from};
                walk->altered = placement.standing == shelf::Standing::doubtful;

                return talcite::ready();
            }

        if (!worth(plan)) {
            ++walk->at;

            return walked(walk);
        }

        // The next entry is computed on the loop: `here` in `walked` needs its thread. An entry
        // interrupted midway does not count as undone. What had to go to the trash instead of back
        // where it came from is counted for the end.
        std::vector<bool> stray;

        for (const shelf::Placement& placement : plan.placements) stray.push_back(!placement.stranded.empty());

        return shelf::carried(walk->history, std::move(plan), walk->tally, {}, walk->keep)
            .here()
            .then([walk, stray](const std::optional<shelf::Entry>&) {
                for (const auto& [at, ending] : walk->tally->endings())
                    if (at < stray.size() && stray[at] && !ending.missed) ++walk->strays;

                if (!walk->tally->halted.load()) ++walk->at;

                return walked(walk);
            });
    });
}

// Cancel beside the bar, or Stop: the entry being undone stops after its current item, and the
// return goes no further.
void Panels::Return::aborted() { walk_->tally->halt(); }

// The end of the return: a message by itself says where it got to, and how many things it sent to
// the library's trash since they could not go back where they came from; the panels on the library
// read again.
void Panels::Return::ended() {
    const Lang& said = Lang::instance();
    const Walk& walk = *walk_;
    const std::filesystem::path root = walk.history.root();

    const std::string title = filled(said.get("history", "title"), {talcite::fs::to_string(root.filename())});

    const std::string text = walk.running ? filled(said.get("history", "running"), {std::to_string(*walk.running)})
                             : walk.stopped
                                 ? filled(said.get("history", walk.altered ? "altered" : "stopped"),
                                          {std::to_string(walk.stopped->first), talcite::fs::to_string(walk.stopped->second)})
                             : walk.tally->halted.load()
                                 ? filled(said.counted(walk.later.size(), "history", "halted"),
                                          {std::to_string(walk.at), std::to_string(walk.later.size())})
                                 : filled(said.get("history", "returned"), {std::to_string(number_)});

    const std::string told = walk.strays == 0 ? text : text + "\n" + filled(said.get("outcome", "strays"), {std::to_string(walk.strays)});

    panels_.unbidden(note(title, told, nullptr));

    panels_.reread(root, {});

    panels_.queue_->ended();
}

// Undoing ticked items of the result window of dropping in: entry by entry, the newest first, the
// reversal of each (`reversal`) narrowed to the ticked items, so the rest of the entry stays. The
// meter counts the entries, the tally the items of the one being undone. What happened to each
// item (`Undid`) goes back to the window, by entry and by the item's place in it.
struct Panels::Revert::Walk {
    shelf::History history;
    std::vector<Reverting> chosen;
    std::size_t at = 0;
    std::shared_ptr<shelf::Tally> tally;
    std::shared_ptr<Meter> meter;
    std::weak_ptr<OutcomeDialog> window;
    std::chrono::days keep{0};
    std::map<std::uint64_t, std::map<std::size_t, Reverted>> told{};
};

// An undo of the items `chosen`, for the result window `window`, which may close meanwhile.
Panels::Revert::Revert(Panels& panels, shelf::History history, std::vector<Reverting> chosen, std::weak_ptr<OutcomeDialog> window,
                       std::chrono::days keep)
    : panels_(panels),
      walk_(std::make_shared<Walk>(Walk{std::move(history), std::move(chosen), 0, std::make_shared<shelf::Tally>(), {}, std::move(window), keep})) {
}

// The library the undo works in.
std::filesystem::path Panels::Revert::library() const { return walk_->history.root(); }

// The undo in a sentence of the question before quitting, by the library.
std::string Panels::Revert::described() const {
    return filled(Lang::instance().get("leave", "undo"), {talcite::fs::to_string(library().filename())});
}

// The job's turn has come: the window dims its buttons, the meter counts the entries under the
// word of undoing, each by the number of its ticked items, and the walk begins.
void Panels::Revert::begin(std::shared_ptr<Meter> meter) {
    if (const auto window = walk_->window.lock()) window->reverting(true);

    std::vector<std::size_t> sizes;

    for (const Reverting& one : walk_->chosen) sizes.push_back(one.parts.size());

    chained(*meter, walk_->tally, "undo", sizes);

    walk_->meter = std::move(meter);

    const auto self = shared_from_this();

    panels_.tend(paced(walked(walk_).here().then([self] { self->ended(); }).recover([self](const std::exception& why) {
        if (const auto window = self->walk_->window.lock()) window->reverting(false);

        self->panels_.unbidden(failure(why.what()));
        self->panels_.queue_->ended();
    })),
                 {});
}

// Undoes the ticked items of the next entry and goes on with the rest. The reversal holds one item
// per item of the entry, from the last back (`shelf::reversed`), so the item at `part` of the
// entry is the reversal's item counted from the end. A ticked item that changed since the drop-in,
// stands in the way of something or is no longer there is told so and left; the others go, and
// how each ended says whether it was undone. Cancel leaves the items not reached as they are.
talcite::Promise<void> Panels::Revert::walked(std::shared_ptr<Walk> walk) {
    if (walk->at >= walk->chosen.size()) return talcite::ready();

    const Reverting one = walk->chosen[walk->at];
    std::map<std::size_t, Reverted>& told = walk->told[one.entry];

    if (walk->tally->halted.load()) {
        for (const std::size_t part : one.parts) told.emplace(part, Reverted{Undid::stopped});

        ++walk->at;

        return walked(walk);
    }

    walk->meter->at = walk->at;

    return walk->history.entry(one.entry)
        .here()
        .then([walk](std::optional<shelf::Entry> found) -> talcite::Promise<std::optional<shelf::Plan>> {
            if (found) return reversal(walk->history, *found);

            return talcite::ready(std::optional<shelf::Plan>{});
        })
        .here()
        .then([walk, one](std::optional<shelf::Plan> got) -> talcite::Promise<void> {
            std::map<std::size_t, Reverted>& told = walk->told[one.entry];

            const std::set<std::size_t> wanted(one.parts.begin(), one.parts.end());
            const std::size_t many = got ? got->placements.size() : 0;

            if (!got || std::any_of(wanted.begin(), wanted.end(), [many](std::size_t part) { return part >= many; })) {
                for (const std::size_t part : wanted) told.emplace(part, Reverted{Undid::gone});

                ++walk->at;

                return walked(walk);
            }

            shelf::Plan plan = std::move(*got);
            std::map<std::size_t, std::size_t> carried;
            std::map<std::size_t, shelf::Stranded> strays;

            for (std::size_t at = 0; at < plan.placements.size(); ++at) {
                shelf::Placement& placement = plan.placements[at];
                const std::size_t part = many - 1 - at;

                if (!wanted.contains(part)) {
                    placement.standing = shelf::Standing::tidy;

                    continue;
                }

                switch (placement.standing) {
                    case shelf::Standing::certain: carried.emplace(at, part); break;
                    case shelf::Standing::doubtful: told.emplace(part, Reverted{Undid::altered}); break;
                    case shelf::Standing::clashing: told.emplace(part, Reverted{Undid::taken}); break;
                    case shelf::Standing::tidy: told.emplace(part, Reverted{Undid::undone}); break;
                    default: told.emplace(part, Reverted{Undid::gone}); break;
                }

                if (!placement.stranded.empty()) strays.emplace(part, placement.stranded.front());

                if (placement.standing != shelf::Standing::certain) placement.standing = shelf::Standing::tidy;
            }

            if (carried.empty()) {
                ++walk->at;

                return walked(walk);
            }

            return shelf::carried(walk->history, std::move(plan), walk->tally, {}, walk->keep)
                .here()
                .then([walk, entry = one.entry, carried, strays](const std::optional<shelf::Entry>&) {
                    std::map<std::size_t, Reverted>& said = walk->told[entry];
                    const std::map<std::size_t, shelf::Tally::Ending> endings = walk->tally->endings();

                    for (const auto& [at, part] : carried) {
                        const auto found = endings.find(at);
                        const Undid how = found == endings.end() ? Undid::stopped : found->second.missed ? Undid::refused : Undid::undone;
                        const auto stray = strays.find(part);

                        said.emplace(part, Reverted{how, how == Undid::undone && stray != strays.end() ? std::optional{stray->second} : std::nullopt});
                    }

                    ++walk->at;

                    return walked(walk);
                });
        });
}

// Cancel beside the bar, or Stop: the entry being undone stops after its current item, and the
// entries after it stay as they are.
void Panels::Revert::aborted() { walk_->tally->halt(); }

// The end of the undo: the result window learns what became of each ticked item and takes its
// buttons back; a window closed meanwhile has a message instead, with how many came undone and how
// many of them could not go back where they came from. The panels on the library read again.
void Panels::Revert::ended() {
    const Walk& walk = *walk_;
    const std::filesystem::path root = walk.history.root();

    if (const auto window = walk.window.lock(); window && window->root() != nullptr) {
        for (const auto& [entry, how] : walk.told) window->reverted(entry, how);

        window->reverting(false);
    } else {
        const Lang& said = Lang::instance();

        std::size_t undone = 0;
        std::size_t strays = 0;

        for (const auto& [entry, how] : walk.told)
            for (const auto& [part, one] : how) {
                if (one.how == Undid::undone) ++undone;
                if (one.stranded) ++strays;
            }

        std::string text = filled(said.get("outcome", "reverted"), {std::to_string(undone)});

        if (strays > 0) text += "\n" + filled(said.get("outcome", "strays"), {std::to_string(strays)});

        panels_.unbidden(note(filled(said.get("outcome", "title"), {talcite::fs::to_string(root.filename())}), text, nullptr));
    }

    panels_.reread(root, {});

    panels_.queue_->ended();
}

}
