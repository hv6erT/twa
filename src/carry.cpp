#include "twa/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/nfo.hpp"
#include "twa/rewrite.hpp"

#include "clocks.hpp"
#include "den.hpp"
#include "serials.hpp"
#include "text.hpp"

// Carrying out a plan and undoing an entry. Execution goes through `talcite::fs` promises, because
// there a move never overwrites, atomically. It looks at the disk directly only after a refusal, to
// name its reason, and when undoing, which computes the plan against today's disk. Everything runs
// in the pool.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// The size and write time of the file at the path; nothing for a folder, a link, a missing file or
// a failed read.
std::optional<Trace> traced_at(const stdfs::path& where) {
    std::error_code why;

    if (!stdfs::is_regular_file(stdfs::symlink_status(where, why))) return std::nullopt;

    const std::uintmax_t size = stdfs::file_size(where, why);

    if (why) return std::nullopt;

    const stdfs::file_time_type written = stdfs::last_write_time(where, why);

    if (why) return std::nullopt;

    return Trace{size, clocked(written)};
}

// The step as the entry keeps it: a move, a bringing in and a write carry the trace of the file
// they left at `where`, so that undoing later can tell whether someone changed it since.
Step left(Step step, const stdfs::path& where) {
    std::visit(
        [&where](auto& one) {
            if constexpr (requires { one.trace; }) one.trace = traced_at(where);
        },
        step);

    return step;
}

// The state of one execution and its pump. There are as many steps as the plan has (a few thousand
// for a thousand films), so we do not build one promise chain out of them: a chain keeps its whole
// history until it ends. Instead there is a pump: each step is a separate promise, started by the
// continuation of the previous one. Only the current one is held (`flight`), since a dropped promise
// would cancel its step. The next one replaces it in the continuation, and the link that is running
// at the moment is kept alive by the wake-up itself. The pump's continuation holds the state, so the
// state lives while a step runs; the steps point to it weakly. Giving up the promise handed to the
// caller (`settle`) stops the pump after the current step, which still lands in the entry: a step
// cut in the middle would stand on disk but not in the history. Steps run one after another, so the
// state has one user at a time. Only the pump itself can overlap: a step starts at once and may end,
// on another thread, before the pump that started it has stored it, hence `pumping`.
struct Run {
    // Takes over everything one execution needs.
    Run(History given, Plan wanted, std::shared_ptr<Tally> counted, codecs::Xml xml)
        : history(std::move(given)), plan(std::move(wanted)), tally(std::move(counted)), codec(std::move(xml)) {}

    History history;
    Plan plan;
    std::shared_ptr<Tally> tally;
    codecs::Xml codec;
    Entry entry;

    std::size_t placement = 0;
    std::size_t step = 0;
    bool begun = false;
    bool opened = false;
    bool broken = false;
    bool swept = false;

    std::mutex pumping;
    std::optional<talcite::Promise<void>> flight;
    std::optional<talcite::Settle<void>> settle;

    // The absolute path of a path relative to the library.
    [[nodiscard]] stdfs::path at(const stdfs::path& relative) const { return history.root() / relative; }

    // Records a step that failed at `where`; the rest of the current placement is skipped.
    void missed(const stdfs::path& where, Amiss why) {
        entry.missed.push_back(Missed{where, why});
        broken = true;
    }
};

using Ran = std::shared_ptr<Run>;
using Weak = std::weak_ptr<Run>;

// Names the reason for a refusal after the fact: the source is missing gives `gone`, the target
// already stands gives `taken`, and otherwise the system refused for a reason of its own,
// `refused`.
Amiss why_not(const stdfs::path& from, const stdfs::path& to) {
    std::error_code why;

    if (!stdfs::exists(stdfs::symlink_status(from, why))) return Amiss::gone;

    if (stdfs::exists(stdfs::symlink_status(to, why))) return Amiss::taken;

    return Amiss::refused;
}

// A move as a step that never rejects: a successful one is recorded in the entry as `step`, a
// failed one as missed under `noted`, and the placement stops.
talcite::Promise<void> shifted(const Ran& run, const stdfs::path& from, const stdfs::path& to, const Step& step,
                               const stdfs::path& noted) {
    const Weak weak = run;
    const auto failed = std::make_shared<bool>(false);

    return talcite::fs::rename(run->at(from), to)
        .then([weak, step, to] {
            if (const Ran held = weak.lock()) held->entry.steps.push_back(left(step, to));
        })
        .recover([failed](const std::exception&) { *failed = true; })
        .then([weak, failed, from, to, noted] {
            return talcite::run(talcite::io(), [weak, failed, from, to, noted]() {
                if (const Ran held = weak.lock(); held && *failed) held->missed(noted, why_not(held->at(from), to));
            });
        });
}

// Creates a folder. A folder that already stands does not go into the entry, since undoing would
// then throw away a folder that is not ours. Something standing in that place that is not a folder
// occupies the target.
talcite::Promise<void> made(const Ran& run, const Made& step) {
    const Weak weak = run;
    const stdfs::path where = run->at(step.at);

    return talcite::run(talcite::io(), [where]() -> int {
               std::error_code why;

               const stdfs::file_status told = stdfs::symlink_status(where, why);

               return stdfs::exists(told) ? (stdfs::is_directory(told) ? 1 : 2) : 0;
           })
        .then([weak, step, where](int stood) -> talcite::Promise<void> {
            const Ran held = weak.lock();

            if (!held || stood == 1) return talcite::ready();

            if (stood == 2) {
                held->missed(step.at, Amiss::taken);

                return talcite::ready();
            }

            return talcite::fs::make_folder(where)
                .then([weak, step] {
                    if (const Ran again = weak.lock()) again->entry.steps.push_back(step);
                })
                .recover([weak, step](const std::exception&) {
                    if (const Ran again = weak.lock()) again->missed(step.at, Amiss::refused);
                });
        });
}

// Moves into the entry's trash, under the same relative path. A folder goes only when it is empty:
// a `Trashed` folder in a plan comes only from undoing `Made`, and a folder that has gained
// something is no longer the one twa created. A file (an NFO, a poster) always goes. An empty
// folder whose place in the trash is already taken, because the same entry put something from
// inside it there earlier, simply disappears: what was in it already lies in the trash under its
// name, and taking the folder out takes that out with it.
talcite::Promise<void> trashed(const Ran& run, const Trashed& step) {
    const Weak weak = run;
    const stdfs::path where = run->at(step.from);
    const stdfs::path to = run->history.trash(run->entry, step.from);

    enum class Found : std::uint8_t { crowded, merged, plain };

    return talcite::run(talcite::io(), [where, to]() -> Found {
               std::error_code why;

               const bool folder = stdfs::is_directory(where, why);

               if (folder && !stdfs::is_empty(where, why)) return Found::crowded;
               else if (folder && stdfs::is_directory(to, why)) return Found::merged;
               else return Found::plain;
           })
        .then([weak, step, to, where](Found found) -> talcite::Promise<void> {
            const Ran held = weak.lock();

            if (!held) return talcite::ready();

            if (found == Found::crowded) {
                held->missed(step.from, Amiss::taken);

                return talcite::ready();
            }

            if (found == Found::merged)
                return talcite::fs::erase(where)
                    .then([weak, step] {
                        if (const Ran again = weak.lock()) again->entry.steps.push_back(step);
                    })
                    .recover([weak, step](const std::exception&) {
                        if (const Ran again = weak.lock()) again->missed(step.from, Amiss::refused);
                    });

            return talcite::fs::make_folder(to.parent_path()).then([weak, step, to]() -> talcite::Promise<void> {
                const Ran again = weak.lock();

                if (!again) return talcite::ready();

                return shifted(again, step.from, to, step, step.from);
            });
        });
}

// What the card adds to the NFO; nothing when it adds nothing, and then the file stays untouched.
std::optional<Card> filled(const Card& card, const Nfo& was) {
    using Ids = std::map<std::string, std::string>;

    Card made;

    made.identity.kind = card.identity.kind;

    bool adds = false;

    if (was.title().empty()) {
        made.identity = card.identity;
        adds = true;
    }

    const Description there = was.description();

    // A trait that this kind does not carry in an NFO (an episode's original title) is not
    // "missing"; otherwise every tidy-up would write the file anew, although nothing would be added
    // to it.
    for (const auto& [trait, value] : card.description.all()) {
        if (!has(rule(trait).kinds, card.identity.kind)) continue;

        if (trait == Trait::ids) {
            Ids merged = std::get<Ids>(value);
            const Ids* old = there.get<Ids>(Trait::ids);

            if (old != nullptr)
                for (const auto& [kind, id] : *old) merged[kind] = id;

            adds = adds || old == nullptr || merged != *old;

            made.description.set(trait, std::move(merged));
        } else if (!there.has(trait)) {
            made.description.set(trait, value);
            adds = true;
        }
    }

    if (!adds) return std::nullopt;

    return made;
}

// Writes the description from a source into the NFO. The card comes from `readied` (the details),
// and without it, the candidate's card from the search. An NFO that already exists is only
// completed: traits that stand in it stay, so do the title and the year, and the ids merge with
// ours. Only the card window overwrites, and explicitly. The previous version goes to the entry's
// `kept/` before the write, and undoing returns to it. The file is written through `Rewrite`, as
// from the card, so an interrupted write never leaves half a file. An NFO that cannot be read stays
// untouched and the placement stops; an NFO without changes is not a failure, just a missing step.
// Without the XML seam the document cannot be turned into bytes, so the step fails the same way as
// with a bad file.
talcite::Promise<void> wrote(const Ran& run, const Wrote& step) {
    const Placement& placement = run->plan.placements[run->placement];

    std::optional<Card> card = placement.described;

    if (!card && placement.chosen && *placement.chosen < placement.candidates.size())
        card = placement.candidates[*placement.chosen].candidate.card;

    if (!card) {
        run->missed(step.at, Amiss::refused);

        return talcite::ready();
    }

    // A series has many NFO files: the series', the seasons' and the episodes'. The cards for a
    // file are found by the same path from which the plan set up the step, so a file holding
    // several episodes gets a card for each.
    std::vector<Card> cards{*card};

    if (episodic(placement) && placement.chosen && *placement.chosen < placement.candidates.size()) {
        const Identity show = adopted(placement.candidates[*placement.chosen].candidate);

        cards.clear();

        for (Caption& one : captions(run->plan.library, placement, show, *card))
            if (one.at == step.at) cards = std::move(one.cards);
    }

    const Weak weak = run;
    const stdfs::path where = run->at(step.at);
    const stdfs::path aside = run->history.kept(run->entry, step.at);
    const codecs::Xml codec = run->codec;
    const Layout layout = run->plan.library.layout;
    const Rewrite rewrite{where, Rewrite::Way::automatic};
    const auto fresh = std::make_shared<bool>(true);

    return talcite::fs::exists(where)
            .then([where, fresh](bool there) -> talcite::Promise<talcite::Bytes> {
                *fresh = !there;

                if (there) return talcite::fs::read(where);

                return talcite::ready(talcite::Bytes{});
            })
            .then([codec, layout, cards](talcite::Bytes got) {
                Nfo one{codec};

                if (!got.empty()) one.bytes(got);

                bool added = false;

                for (const Card& each : cards) {
                    if (each.identity.kind == Kind::episode && each.identity.number) one.aim(*each.identity.number);

                    if (const std::optional<Card> adding = filled(each, one)) {
                        one.describe(*adding, layout);

                        added = true;
                    }
                }

                if (!added) return std::pair{got, talcite::Bytes{}};

                return std::pair{got, one.bytes()};
            })
            .then([aside, rewrite, fresh](std::pair<talcite::Bytes, talcite::Bytes> made) -> talcite::Promise<bool> {
                if (made.second.empty()) return talcite::ready(false);

                talcite::Promise<void> kept = *fresh ? talcite::ready()
                                                     : talcite::fs::make_folder(aside.parent_path()).then([aside, was = made.first] {
                                                           return talcite::fs::write(aside, was);
                                                       });

                return std::move(kept)
                    .then([rewrite] { return rewrite.open(); })
                    .then([rewrite, bytes = made.second] { return rewrite.write(bytes); })
                    .then([rewrite] { return rewrite.seal(); })
                    .then([] { return true; });
            })
            .then([weak, step, fresh, where](bool written) {
                if (const Ran held = weak.lock(); held && written) held->entry.steps.push_back(left(Wrote{step.at, *fresh}, where));
            })
            .recover([weak, step](const std::exception&) {
                if (const Ran held = weak.lock()) held->missed(step.at, Amiss::refused);
            })
            .finally([rewrite] { rewrite.drop(); });
}

// Brought in from outside the library: a copy (F5) or a move (F6) to the place from the plan,
// without overwriting. In talcite a move between volumes is a copy followed by removing the source,
// and a copy interrupted halfway leaves no target, so a failure loses nothing. The tally watches
// the copy while it runs, so the bar of the window moves with its bytes, not only after the whole
// placement: one film is one placement, and without this it would stand at zero until the end.
talcite::Promise<void> brought(const Ran& run, const Brought& step) {
    const Weak weak = run;
    const stdfs::path to = run->at(step.at);
    const auto failed = std::make_shared<bool>(false);
    const std::shared_ptr<Tally> tally = run->tally;

    return tally
        ->watched(step.moved ? talcite::fs::move(step.origin, to, talcite::fs::Conflict::fail)
                             : talcite::fs::copy(step.origin, to, talcite::fs::Conflict::fail))
        .then([weak, step, to] {
            if (const Ran held = weak.lock()) held->entry.steps.push_back(left(step, to));
        })
        .recover([failed](const std::exception&) { *failed = true; })
        .then([weak, failed, step, to, tally] {
            tally->unwatched();

            if (const Ran held = weak.lock(); held && *failed) held->missed(step.at, why_not(step.origin, to));
        });
}

// Carries out one step of any kind. A `Seen` step has nothing to carry out and counts as refused.
talcite::Promise<void> performed(const Ran& run, const Step& step) {
    if (const auto* one = std::get_if<Made>(&step)) return made(run, *one);

    if (const auto* one = std::get_if<Moved>(&step)) return shifted(run, one->from, run->at(one->to), step, one->from);

    if (const auto* one = std::get_if<Trashed>(&step)) return trashed(run, *one);

    if (const auto* one = std::get_if<Wrote>(&step)) return wrote(run, *one);

    if (const auto* one = std::get_if<Brought>(&step)) return brought(run, *one);

    run->missed(std::get<Seen>(step).at, Amiss::refused);

    return talcite::ready();
}

// System clutter that does not make a folder non-empty: Windows thumbnails and the view settings of
// Explorer and Finder, the thumbnails of a Synology NAS (@eaDir), and what macOS leaves on a share
// (.AppleDouble, "._" shadows of files that have moved away). It goes to the trash together with the
// folder.
bool litter(const std::string& low) {
    return low == "thumbs.db" || low == "desktop.ini" || low == ".ds_store" || low == "@eadir" || low == ".appledouble" ||
           low.starts_with("._");
}

// The contents of a clutter folder (@eaDir holds a folder of thumbnails per file), deepest first and
// each folder after what it held, so that every trash step takes a file or an empty folder, which
// undo can bring back one by one. `relative` is the folder's path relative to the library.
void swept(const stdfs::path& where, const stdfs::path& relative, std::vector<stdfs::path>& into) {
    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
        const stdfs::path inner = relative / one.path().filename();

        if (one.is_directory(why) && !one.is_symlink(why)) swept(one.path(), inner, into);
        else into.push_back(inner);
    }

    into.push_back(relative);
}

// One folder after a placement: into the trash when nothing but clutter is left in it, first the
// clutter, then the folder.
talcite::Promise<void> cleared(const Ran& run, const stdfs::path& folder) {
    const Weak weak = run;
    const stdfs::path where = run->at(folder);

    return talcite::run(talcite::io(), [where, folder]() -> std::optional<std::vector<stdfs::path>> {
               // A folder that no longer exists (it moved away, or went to the trash with the
               // previous one) cannot be read, and it is not a folder to trash either.
               std::error_code why;
               std::vector<stdfs::path> junk;

               for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
                   if (!litter(lowered(talcite::fs::to_string(one.path().filename())))) {
                       return std::nullopt;
                   }

                   if (one.is_directory(why) && !one.is_symlink(why)) swept(one.path(), folder / one.path().filename(), junk);
                   else junk.push_back(folder / one.path().filename());
               }

               return why ? std::nullopt : std::optional{std::move(junk)};
           })
        .then([weak, folder](const std::optional<std::vector<stdfs::path>>& junk) -> talcite::Promise<void> {
            if (!junk) return talcite::ready();

            talcite::Promise<void> made = talcite::ready();

            for (const stdfs::path& one : *junk)
                made = std::move(made).then([weak, one] {
                    const Ran held = weak.lock();

                    return held ? trashed(held, Trashed{one}) : talcite::ready();
                });

            return std::move(made).then([weak, folder] {
                const Ran held = weak.lock();

                return held ? trashed(held, Trashed{folder}) : talcite::ready();
            });
        });
}

// Folders that have emptied: after a tidy-up placement, every folder something moved out of goes to
// the trash when nothing but clutter (`litter`) is left in it. The execution decides, not the plan:
// the plan does not know which placements the user will tick, so an artist folder whose last ticked
// album moved out shows up only on disk. The steps go to that placement's entry, so undoing takes
// the folder out of the trash before what moved out of it comes back.
talcite::Promise<void> emptied(const Ran& run) {
    std::set<stdfs::path> folders;

    const std::vector<Step>& steps = run->entry.steps;

    for (std::size_t at = run->entry.starts.back(); at < steps.size(); ++at)
        if (const auto* moved = std::get_if<Moved>(&steps[at]); moved != nullptr && !inside_den(moved->from))
            if (const stdfs::path up = moved->from.parent_path(); !up.empty()) folders.insert(up);

    const Weak weak = run;

    talcite::Promise<void> made = talcite::ready();

    for (const stdfs::path& one : folders)
        made = std::move(made).then([weak, one] {
            const Ran held = weak.lock();

            return held ? cleared(held, one) : talcite::ready();
        });

    return made;
}

// Opens the current placement: its steps start from the first, and the entry marks where it begins.
void opening(Run& run) {
    run.opened = true;
    run.step = 0;
    run.broken = false;
    run.swept = false;
    run.entry.starts.push_back(run.entry.steps.size());
}

// The entry is created at the first placement that starts, still before anything happens on disk,
// but not in advance: an Abort before the start and a plan without certain placements leave no
// empty entry. The same pump unit opens the first placement, so an Abort while the entry is being
// created leaves no entry without a placement. The number of the entry being undone goes to disk at
// once: an undo entry interrupted in its first placement has to say in the history which entry it
// was undoing.
talcite::Promise<void> entered(const Ran& run) {
    const Weak weak = run;

    run->begun = true;

    return run->history.begun(run->plan.cause).then([weak](Entry made) -> talcite::Promise<void> {
        const Ran held = weak.lock();

        if (!held) return talcite::ready();

        held->entry = std::move(made);
        held->entry.reverts = held->plan.reverts;

        opening(*held);

        return held->entry.reverts ? held->history.noted(held->entry) : talcite::ready();
    });
}

// The pump's next unit: creating the entry, a step of a placement, saving the entry after a
// placement, or nothing when everything is done. A placement opens with a check of `halted`; a
// failure in it skips the rest of its steps.
std::optional<talcite::Promise<void>> next(const Ran& run) {
    const std::vector<Placement>& places = run->plan.placements;

    while (run->placement < places.size() && places[run->placement].standing != Standing::certain) ++run->placement;

    if (run->placement == places.size()) return std::nullopt;

    if (!run->opened) {
        if (run->tally->halted.load()) return std::nullopt;

        if (!run->begun) return entered(run);

        opening(*run);
    }

    const Placement& one = places[run->placement];

    while (run->step < one.steps.size()) {
        const Step& step = one.steps[run->step++];

        if (!run->broken) return performed(run, step);
    }

    if (!run->swept) {
        run->swept = true;

        if (run->plan.cause == Cause::tidy) return emptied(run);
    }

    run->opened = false;
    ++run->placement;

    // A placement in which nothing succeeded is not a placement of the entry: there is nothing to
    // undo or count.
    if (run->entry.starts.back() == run->entry.steps.size()) run->entry.starts.pop_back();

    const std::shared_ptr<Tally> tally = run->tally;

    return run->history.noted(run->entry).then([tally] { tally->done.fetch_add(1); });
}

// Starts the next unit and holds it in `flight`; its continuation pumps again, a failure rejects
// the whole execution, and with nothing left the execution resolves. An execution nobody wants any
// more starts no further unit. The pump holds `pumping` until the new unit is stored, so the
// continuation of a unit that ends at once waits for it; the unit replaced is let go of after the
// lock, since it is the one whose continuation runs now.
void pumped(const Ran& run) {
    std::optional<talcite::Promise<void>> gone;

    const std::lock_guard<std::mutex> held{run->pumping};

    gone = std::move(run->flight);
    run->flight.reset();

    if (run->settle->stop().stopped()) return;

    std::optional<talcite::Promise<void>> unit = next(run);

    if (!unit) {
        (void)run->settle->value();

        return;
    }

    run->flight = std::move(*unit)
                      .then([run] { pumped(run); })
                      .recover([run](const std::exception& why) {
                          const std::lock_guard<std::mutex> held{run->pumping};

                          (void)run->settle->fail(why.what());
                      });
}

// The promise of the whole execution: it resolves when the pump runs out of units.
talcite::Promise<void> pumping(const Ran& run) {
    auto [made, settle] = talcite::promised<void>();

    run->settle.emplace(std::move(settle));

    pumped(run);

    return std::move(made);
}

// Whether two paths name the same place once normalized.
bool alike(const stdfs::path& one, const stdfs::path& two) { return one.lexically_normal() == two.lexically_normal(); }

// After F6 the source folder disappears when it is empty, as in Midnight Commander. The files moved
// one at a time, so empty folders remain after them; we remove only empty ones, deepest first, and
// only folders, so a file that did not go across stays. Whatever cannot be removed, or still holds
// something, stays: that is no longer the entry's business.
void pruned(const stdfs::path& folder) {
    std::error_code why;

    if (!stdfs::is_directory(stdfs::symlink_status(folder, why))) return;

    std::vector<stdfs::path> inner;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why})
        if (one.is_directory(why) && !one.is_symlink(why)) inner.push_back(one.path());

    for (const stdfs::path& one : inner) pruned(one);

    // Removing a folder does not descend: a non-empty one stays by itself.
    stdfs::remove(folder, why);
}

// Where the thing that will be under `relative` at the moment of its step lies today. Moves planned
// earlier have not happened yet, so a path under the target of each of them is turned back to its
// source, from the last planned one. This matters when redoing a folder rename: the steps of the
// files inside name the new folder, while the disk still holds the old one.
stdfs::path located(stdfs::path relative, const std::vector<Moved>& planned) {
    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        const stdfs::path inner = relative.lexically_normal().lexically_relative(one->to.lexically_normal());

        if (inner.empty() || *inner.begin() == "..") continue;

        relative = inner == "." ? one->from : one->from / inner;
    }

    return relative;
}

// Whether what lies under `relative` today will move away before the step, because a move planned
// earlier has it as its source. We go from the last one, as `located` does: a move that brought
// something to this path shifts the question to its source, and one that takes it away from here
// decides. This matters when redoing an undone NFO: its place is still taken by the version that
// the plan itself moves back to `kept/` first.
bool vacated(stdfs::path relative, const std::vector<Moved>& planned) {
    const auto under = [](const stdfs::path& one, const stdfs::path& folder) {
        const stdfs::path inner = one.lexically_normal().lexically_relative(folder.lexically_normal());

        return !inner.empty() && *inner.begin() != "..";
    };

    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        if (under(relative, one->to)) {
            relative = located(relative, {*one});

            continue;
        }

        if (under(relative, one->from)) return true;
    }

    return false;
}

// The undoing of one step, against today's disk and the moves planned before it. `altered` marks
// a step whose file is no longer what the step left there.
struct Undone {
    Placement placement;
    std::optional<Clash> clash;
    bool altered = false;
};

// Undoes one step: the placement that reverses it and its standing, plus the clash if there is one;
// nothing for a step that has no reverse (`Seen`). A step that would be undone, while its file has
// another size or write time than the step left (rewritten by a media server, swapped by hand, or
// a history copied from another library), is marked altered; a step without a trace never is.
std::optional<Undone> undone(const History& history, const Entry& entry, const Step& step,
                             const std::vector<Moved>& planned) {
    std::error_code why;

    const auto stands = [&history, &why, &planned](const stdfs::path& relative) {
        return !vacated(relative, planned) &&
               stdfs::exists(stdfs::symlink_status(history.root() / located(relative, planned), why));
    };

    const auto checked = [&history, &planned](Undone made, const stdfs::path& relative, const std::optional<Trace>& trace) {
        if (!trace || made.placement.standing != Standing::certain) return made;

        const std::optional<Trace> now = traced_at(history.root() / located(relative, planned));

        made.altered = now && (now->size != trace->size || !simultaneous(now->changed, trace->changed));

        return made;
    };

    // The thing goes back from `now` to `then`.
    const auto back = [&](const stdfs::path& now, const stdfs::path& then) {
        Undone made;
        made.placement.from = now;
        made.placement.to = then;

        if (!stands(now)) {
            made.placement.standing = stands(then) ? Standing::tidy : Standing::unknown;

            return made;
        }

        made.placement.steps.push_back(Moved{now, then});

        if (!stands(then) || stdfs::equivalent(history.root() / located(now, planned),
                                               history.root() / located(then, planned), why)) {
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::clashing;
            made.clash = Clash{then, {now}};
        }

        return made;
    };

    // A poster came from `incoming`; undoing does not put it back there but into the trash, like
    // anything twa added.
    const auto dropped = [&](const stdfs::path& at) {
        Undone made;
        made.placement.from = at;
        made.placement.to = at;

        if (stands(at)) {
            made.placement.steps.push_back(Trashed{at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    };

    if (const auto* one = std::get_if<Moved>(&step); one != nullptr && inside_incoming(one->from))
        return checked(dropped(one->to), one->to, one->trace);

    if (const auto* one = std::get_if<Moved>(&step)) return checked(back(one->to, one->from), one->to, one->trace);

    // Things brought in from outside the library go to the trash, also after F6: the history
    // travels with the disk, so the place a thing came from means nothing on another computer. The
    // trash keeps it for as many days as the library's trash setting says.
    if (const auto* one = std::get_if<Brought>(&step)) return checked(dropped(one->at), one->at, one->trace);

    // An NFO that twa created goes to the trash; a completed one goes to the trash too, and the
    // version from that entry's `kept/` comes back in its place. Without that version there is
    // nothing to go back to.
    if (const auto* one = std::get_if<Wrote>(&step)) {
        if (one->fresh) return checked(dropped(one->at), one->at, one->trace);

        const stdfs::path was = history.kept(entry, one->at).lexically_relative(history.root());

        if (!stands(was)) {
            Undone made;
            made.placement.from = one->at;
            made.placement.to = one->at;
            made.placement.standing = Standing::unknown;

            return made;
        }

        Undone made = dropped(one->at);

        made.placement.steps.push_back(Moved{was, one->at});
        made.placement.standing = Standing::certain;

        return checked(std::move(made), one->at, one->trace);
    }

    if (const auto* one = std::get_if<Trashed>(&step))
        return back(history.trash(entry, one->from).lexically_relative(history.root()), one->from);

    if (const auto* one = std::get_if<Made>(&step)) {
        Undone made;
        made.placement.from = one->at;

        if (stands(one->at)) {
            made.placement.steps.push_back(Trashed{one->at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    }

    return std::nullopt;
}

// The failure of an operation cut short by Abort.
std::exception_ptr aborted() { return std::make_exception_ptr(talcite::Rejected{"Aborted."}); }

}

// The operation of the placement being carried out now: the bar reads its share from it, and Abort
// cuts it short. The step waits for the promise returned here, which ends as the operation does,
// or fails at once on Abort. It fails rather than ending cancelled, so the step still counts as
// missed and the pump goes on to close the entry. After an Abort the next operation is let go of at
// once. The pool sets it and the loop reads it, hence the lock; `halted` is read under it, so an
// Abort either finds the operation here or is seen before the operation is kept.
talcite::Promise<void> Tally::watched(talcite::Promise<void> now) {
    {
        const std::lock_guard<std::mutex> held{guard_};

        if (!halted.load()) {
            talcite::SharedPromise<void> running = std::move(now).share();

            auto [stopped, stopping] = talcite::promised<void>();

            std::vector<talcite::Promise<void>> either;

            either.push_back(running.view());
            either.push_back(std::move(stopped));

            now_ = std::move(running);
            stopping_.emplace(std::move(stopping));

            return talcite::race(std::move(either));
        }
    }

    return talcite::failed<void>(aborted());
}

// The step is over: nothing runs for the bar any more. What the tally held is let go of outside the
// lock.
void Tally::unwatched() {
    talcite::SharedPromise<void> running;
    std::optional<talcite::Settle<void>> stopping;

    {
        const std::lock_guard<std::mutex> held{guard_};

        running = std::move(now_);
        stopping = std::move(stopping_);

        stopping_.reset();
    }
}

// Abort: no further item starts, and the operation running now (a film being copied in) is
// cancelled, so the window does not wait for the rest of a copy of several gigabytes. talcite leaves
// no half-written target; the step counts as missed. The operation is let go of outside the lock:
// it was the last to want it, and dropping it cancels it.
void Tally::halt() {
    halted.store(true);

    talcite::SharedPromise<void> running;
    std::optional<talcite::Settle<void>> stopping;

    {
        const std::lock_guard<std::mutex> held{guard_};

        running = std::move(now_);
        stopping = std::move(stopping_);

        stopping_.reset();
    }

    if (stopping) (void)stopping->fail(aborted());
}

// The done share of the placement being carried out now, between 0 and 1, or 0 when none runs.
double Tally::share() const {
    const std::lock_guard<std::mutex> held{guard_};

    return now_ ? now_.progress().fraction() : 0.0;
}

// Execution. First the changes made outside twa (`noticed`), so that they enter the history before
// ours; then the certain placements one by one, by the pump, with an unfinished entry (`begun`) at
// the first of them. The first failure stops the placement, because the steps inside a folder
// already refer to its new place; what succeeded stays in the entry and can be undone. The entry is
// saved after every placement; `halted` stops before the next one. At the end the entry is closed
// and a new inventory taken, so that our own changes do not come back as someone else's. When no
// placement started, there is no entry, as with `noticed` and no changes.
talcite::Promise<std::optional<Entry>> carried(History history, Plan plan, std::shared_ptr<Tally> tally,
                                               codecs::Xml codec) {
    if (!alike(history.root(), plan.library.root))
        throw std::invalid_argument("The history and the plan belong to different libraries.");

    if (!tally) tally = std::make_shared<Tally>();

    std::size_t whole = 0;

    for (const Placement& one : plan.placements)
        if (one.standing == Standing::certain) ++whole;

    tally->done.store(0);
    tally->whole.store(whole);

    const auto run = std::make_shared<Run>(std::move(history), std::move(plan), std::move(tally), std::move(codec));

    // A run aborted before it began (during the fetching of descriptions) carries out nothing, so it
    // does not walk the whole library for changes from outside either.
    talcite::Promise<std::optional<Entry>> seen =
        run->tally->halted.load() ? talcite::ready(std::optional<Entry>(std::nullopt))
                                  : run->history.noticed();

    return std::move(seen)
        .then([run](const std::optional<Entry>&) { return pumping(run); })
        .then([run]() -> talcite::Promise<std::optional<Entry>> {
            if (run->plan.moving)
                for (const Placement& one : run->plan.placements) pruned(one.from);

            if (!run->begun)
                return talcite::ready(std::optional<Entry>(std::nullopt));

            run->entry.finished = true;

            return run->history.noted(run->entry)
                .then([run] { return run->history.inventoried(); })
                .then([run] { return std::optional<Entry>{run->entry}; });
        });
}

// Undoing is a plan computed against today's disk, from the end of the entry, with one plan
// placement per placement of the entry (`starts`): a film comes back whole, together with its
// subtitles and poster, so the tick box in the window undoes or keeps all of it. The order of
// placements and of the steps in them is the reverse of the execution, and the disk is judged as it
// will be at the moment of the step, after the moves planned before it (`located`). `Moved` goes
// back when the thing still lies where it went and its old place is free; otherwise it is a clash.
// A thing that is missing has nothing to undo: when it already lies in its place, the placement is
// tidy; when it is nowhere, it is unknown. `Made` goes to the trash (execution takes it only when
// empty, and it comes after moving out what was in it), and `Trashed` comes back from that entry's
// trash. `Wrote` drops the NFO twa created, or brings back the version kept before completing it;
// `Seen` has no reverse at all. An entry without placement boundaries, such as one from outside
// twa, gets one placement per step. An unfinished entry is undone the same way.
//
// A placement of several steps: its "from" and "to" are the move of the placement itself (the
// film's folder or the video alone; in an undo entry the last of the moves, in any other the
// first), its steps are the reversals of all its steps from the end, and its standing is clashing
// when any step clashes, certain when there is something to undo, doubtful (with the `altered`
// doubt) when there is something to undo but a file changed since the entry, so that the user
// decides and nothing is undone by default, unknown when something is nowhere, and tidy when
// everything has already come back.
talcite::Promise<Plan> reversed(History history, Entry entry) {
    return talcite::run(talcite::io(), [history = std::move(history), entry = std::move(entry)]() -> Plan {
        Plan made;
        made.library.root = history.root();
        made.cause = Cause::undo;
        made.reverts = entry.number;

        std::vector<std::size_t> starts = entry.starts;

        if (starts.empty())
            for (std::size_t at = 0; at < entry.steps.size(); ++at) starts.push_back(at);

        std::vector<Moved> planned;

        for (std::size_t group = starts.size(); group > 0; --group) {
            const std::size_t from = starts[group - 1];
            const std::size_t upto = group < starts.size() ? starts[group] : entry.steps.size();

            Placement placement;
            std::optional<Placement> main;
            bool clashing = false;
            bool certain = false;
            bool unknown = false;
            bool altered = false;
            bool any = false;

            for (std::size_t at = upto; at > from; --at) {
                std::optional<Undone> one = undone(history, entry, entry.steps[at - 1], planned);

                if (!one) continue;

                any = true;

                // The placement's move: in a tidy-up or redo entry it is the first of its moves
                // (the film's folder, or the video without one), in an undo entry the last, because
                // undoing first moves out what is in the folder and the folder itself at the end.
                // Taking out of the trash or putting into it is not the placement's move, only its
                // folder's.
                if (const auto* move = std::get_if<Moved>(&entry.steps[at - 1]);
                    move != nullptr && !inside_den(move->from) && !inside_den(move->to) &&
                    (entry.cause != Cause::undo || !main))
                    main = one->placement;

                // In a drop-in or sync entry the placement is its first step: the folder from the
                // layout or the only file.
                if ((entry.cause == Cause::drop || entry.cause == Cause::sync) && at - 1 == from) main = one->placement;

                clashing = clashing || one->placement.standing == Standing::clashing;
                certain = certain || one->placement.standing == Standing::certain;
                unknown = unknown || one->placement.standing == Standing::unknown;
                altered = altered || one->altered;

                for (Step& step : one->placement.steps) {
                    if (const auto* move = std::get_if<Moved>(&step)) planned.push_back(*move);

                    // The trash empties a place too: a mailbox drop-in puts the new version where
                    // it moved the old one to the trash from, so undoing first moves the new one
                    // out, and only then does the old one come back to the place, now free.
                    // Otherwise the two would clash.
                    if (const auto* thrown = std::get_if<Trashed>(&step))
                        planned.push_back(Moved{thrown->from, stdfs::path{".twa"} / "trash" / thrown->from});

                    placement.steps.push_back(std::move(step));
                }

                if (one->clash) made.clashes.push_back(std::move(*one->clash));

                if (placement.from.empty()) {
                    placement.from = one->placement.from;
                    placement.to = one->placement.to;
                }
            }

            if (!any) continue;

            if (main) {
                placement.from = main->from;
                placement.to = main->to;
            }

            placement.standing = clashing  ? Standing::clashing
                                 : certain ? (altered ? Standing::doubtful : Standing::certain)
                                 : unknown ? Standing::unknown
                                           : Standing::tidy;

            if (placement.standing == Standing::doubtful) placement.doubts.push_back(Doubt::altered);

            made.placements.push_back(std::move(placement));
        }

        return made;
    });
}

// Whether the library has room for what the plan brings in: the certain items' files that are
// copied, or moved from another volume (a move within one volume is a rename and takes no room),
// against the free space of the library's volume less `kept` bytes, which must stay free
// (shelf.least_room in the options). Nothing when there is room or nothing to bring; a size or a
// volume that cannot be read counts as nothing, so a doubt never stops a plan by itself.
talcite::Promise<std::optional<Shortage>> roomed(Plan plan, std::uintmax_t kept) {
    return talcite::run(talcite::io(), [plan = std::move(plan), kept]() -> std::optional<Shortage> {
        const stdfs::path target = talcite::fs::mounted(plan.library.root).get();
        const talcite::fs::Space space = talcite::fs::space(plan.library.root).get();

        std::map<stdfs::path, stdfs::path> roots;
        std::uintmax_t needed = 0;

        for (const Placement& one : plan.placements) {
            if (one.standing != Standing::certain) continue;

            for (const Step& step : one.steps) {
                const auto* brought = std::get_if<Brought>(&step);

                if (brought == nullptr) continue;

                std::error_code why;

                const std::uintmax_t size = stdfs::is_regular_file(brought->origin, why) ? stdfs::file_size(brought->origin, why) : 0;

                if (why || size == 0) continue;

                if (brought->moved) {
                    const stdfs::path folder = brought->origin.parent_path();

                    auto found = roots.find(folder);

                    if (found == roots.end()) found = roots.emplace(folder, talcite::fs::mounted(folder).get()).first;

                    if (found->second == target) continue;
                }

                needed += size;
            }
        }

        const std::uintmax_t free = space.free;

        if (needed == 0 || space.total == 0 || needed + kept <= free) {
            return std::nullopt;
        }

        return Shortage{needed, free, kept};
    });
}
}
