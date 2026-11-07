#include "steps.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/nfo.hpp"
#include "twa/rewrite.hpp"
#include "twa/places.hpp"

#include "deeds.hpp"
#include "den.hpp"
#include "facets.hpp"
#include "pathtree.hpp"
#include "serials.hpp"
#include "sourced.hpp"
#include "text.hpp"

// Each kind of step of a plan as the execution carries it out. A step never fails: whatever goes
// wrong inside it becomes a missed step with a reason, in one place for every kind (`performed`).
// Only cancellation goes through, since giving up the execution is not a failure of the step.
// Execution goes through `talcite::fs` promises, because there a move never overwrites,
// atomically; the disk is looked at directly only to tell what stands in a place, and after a
// refusal, to name its reason.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// A step that came about, in its final form.
Outcome came(Step made) { return Outcome{Result::done, std::move(made), {}}; }

// A step that needed nothing.
Outcome needless() { return Outcome{Result::idle, {}, {}}; }

// A step missed at a place, for a reason.
Outcome amiss(stdfs::path at, Amiss why) { return Outcome{Result::missed, {}, Missed{std::move(at), why}}; }

// Whether anything stands at the path, without following a link.
bool stands(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// Names the reason for a refusal after the fact: the source is missing gives `gone`, the target
// already stands gives `taken`, and otherwise the system refused for a reason of its own,
// `refused`.
Amiss why_not(const stdfs::path& from, const stdfs::path& to) {
    if (!stands(from)) return Amiss::gone;

    if (stands(to)) return Amiss::taken;

    return Amiss::refused;
}

// Whether the path is a folder with something inside.
bool crowded(const stdfs::path& where) {
    std::error_code why;

    return stdfs::is_directory(stdfs::symlink_status(where, why)) && !stdfs::is_empty(where, why);
}

// The missed item for a step that failed, with the reason read from the disk.
Missed failed_at(const Context& on, const Step& step) {
    const stdfs::path& root = on.history.root();

    if (const auto* one = std::get_if<Moved>(&step)) return Missed{one->from, why_not(root / one->from, root / one->to)};

    if (const auto* one = std::get_if<Trashed>(&step)) {
        if (crowded(root / one->from)) return Missed{one->from, Amiss::taken};

        return Missed{one->from, why_not(root / one->from, on.history.trash(on.entry, one->from))};
    }

    if (const auto* one = std::get_if<Brought>(&step)) return Missed{one->at, why_not(one->origin, root / one->at)};

    if (const auto* one = std::get_if<Returned>(&step)) return Missed{one->at, why_not(root / one->at, one->origin)};

    if (const auto* one = std::get_if<Made>(&step)) return Missed{one->at, Amiss::refused};

    if (const auto* one = std::get_if<Wrote>(&step)) return Missed{one->at, Amiss::refused};

    if (const auto* one = std::get_if<Copied>(&step)) return Missed{one->at, why_not(one->origin, one->at)};

    if (const auto* one = std::get_if<Erased>(&step)) return Missed{one->at, stands(one->at) ? Amiss::refused : Amiss::gone};

    if (const auto* one = std::get_if<Altered>(&step)) return Missed{one->at, stands(one->at) ? Amiss::refused : Amiss::gone};

    return Missed{std::get<Seen>(step).at, Amiss::refused};
}

// Lets go of the tally's watch when a step that copies ends, also when it is cancelled.
class Watching {
public:
    explicit Watching(std::shared_ptr<Tally> tally) : tally_(std::move(tally)) {}

    // The step is over: nothing runs for the bar any more.
    ~Watching() { tally_->unwatched(); }

    Watching(const Watching&) = delete;
    Watching& operator=(const Watching&) = delete;
    Watching(Watching&&) = delete;
    Watching& operator=(Watching&&) = delete;

private:
    std::shared_ptr<Tally> tally_;
};

// Drops what a rewrite left beside its file when the step that wrote ends, however it ends.
class Dropping {
public:
    explicit Dropping(Rewrite rewrite) : rewrite_(std::move(rewrite)) {}

    // The step is over: whatever the rewrite left beside the file goes.
    ~Dropping() { rewrite_.drop(); }

    Dropping(const Dropping&) = delete;
    Dropping& operator=(const Dropping&) = delete;
    Dropping(Dropping&&) = delete;
    Dropping& operator=(Dropping&&) = delete;

private:
    Rewrite rewrite_;
};

// Creates a folder. A folder that already stands needs nothing and does not go into the entry,
// since undoing would then throw away a folder that is not ours. Something standing in that place
// that is not a folder occupies the target.
talcite::Promise<Outcome> made(Context on, Made step) {
    const stdfs::path where = on.history.root() / step.at;

    const talcite::fs::Kind there = co_await talcite::fs::kind(where);

    if (there == talcite::fs::Kind::folder) co_return needless();

    if (there != talcite::fs::Kind::none) co_return amiss(step.at, Amiss::taken);

    co_await talcite::fs::make_folder(where);

    co_return came(std::move(step));
}

// A move or rename inside the library, never over something that stands. A move into twa's own
// folder (an undo sending a thing back to the trash) first makes the folders on its way there,
// which the trash may have lost since; a move out of the trash removes the folders it leaves empty
// there, up to the trash itself, so that the trash holds only what is still in it.
talcite::Promise<Outcome> shifted(Context on, Moved step) {
    const stdfs::path root = on.history.root();
    const stdfs::path to = root / step.to;

    if (inside_den(step.to)) co_await talcite::fs::make_folder(to.parent_path());

    co_await talcite::fs::rename(root / step.from, to);

    if (twa::beneath(step.from, den_of({}) / "trash"))
        co_await talcite::run(talcite::io(), [bin = den_of(root) / "trash", up = (root / step.from).parent_path()] {
            std::error_code why;

            for (stdfs::path at = up; at != bin && twa::within(at, bin); at = at.parent_path())
                if (!stdfs::remove(at, why)) break;
        });

    co_return came(left(std::move(step), to));
}

// Moves into the entry's trash, under the same relative path. A folder goes only when it is empty:
// a `Trashed` folder in a plan comes only from undoing `Made` or from clutter, and a folder that has
// gained something is no longer the one twa created or emptied. A file (an NFO, a poster) always
// goes. An empty folder whose place in the trash is already taken, because the same entry put
// something from inside it there earlier, is only removed: what was in it already lies in the
// trash under its name. The removal takes the folder only while it is empty, so whatever lands in
// it at the last moment stays, and the step is missed as taken.
talcite::Promise<Outcome> trashed(Context on, Trashed step) {
    const stdfs::path where = on.history.root() / step.from;
    const stdfs::path to = on.history.trash(on.entry, step.from);

    enum class Found : std::uint8_t { crowded, merged, plain };

    const Found found = co_await talcite::run(talcite::io(), [where, to] {
        std::error_code why;

        if (crowded(where)) return Found::crowded;

        if (stdfs::is_directory(stdfs::symlink_status(where, why)) && stdfs::is_directory(to, why)) return Found::merged;

        return Found::plain;
    });

    if (found == Found::crowded) co_return amiss(step.from, Amiss::taken);

    if (found == Found::merged) {
        co_await talcite::fs::unmade(where);

        co_return came(std::move(step));
    }

    co_await talcite::fs::make_folder(to.parent_path());
    co_await talcite::fs::rename(where, to);

    co_return came(std::move(step));
}

// What the card adds to the NFO, and what it puts in place of the fields `replaced` (those the
// source changed since twa wrote them); nothing when it changes nothing, and then the file stays
// untouched.
std::optional<Card> filled(const Card& card, const Nfo& was, const std::vector<Trait>& replaced) {
    using Ids = std::map<std::string, std::string>;

    Card made;

    made.identity.kind = card.identity.kind;

    bool adds = false;

    // The identity goes in where the NFO has no title: when the card brings one, when the episode
    // has no root of its own yet or one without its number, and when the title there is only the
    // tags of a release, which it takes away (`mistitled`). An episode that no one has named keeps
    // an NFO without a title; writing its numbers again would add nothing.
    if (was.title().empty() && (!card.identity.title.empty() || !was.present() || was.unnumbered() || was.mistitled())) {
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
        } else if (!there.has(trait) || std::find(replaced.begin(), replaced.end(), trait) != replaced.end()) {
            made.description.set(trait, value);
            adds = true;
        }
    }

    if (!adds) return std::nullopt;

    return made;
}

// Writes the description from a source into the NFO. An NFO that already exists is only completed:
// traits that stand in it stay, so do the title and the year, and the ids merge with ours; only the
// fields `replaced`, each card those of its scope (`scope_of`), take the source's newer values,
// since they stood as twa once wrote them from it (`changed_in`). Only the card window overwrites
// otherwise, and explicitly. A title that is only the tags of a release ("720p]") stands for no
// title and goes (`Nfo::mistitled`). The previous version goes to the entry's `kept/` before the
// write, and undoing returns to it. The file is written through `Rewrite`, as from the card, so an
// interrupted write never leaves half a file. An NFO that cannot be read stays untouched and the
// step is missed; an NFO that would gain nothing needs nothing. Without the XML seam the document
// cannot be turned into bytes, so the step is missed the same way as with a bad file.
talcite::Promise<Outcome> wrote(Context on, Wrote step, std::vector<Card> cards, std::map<std::string, std::vector<Trait>> replaced) {
    const stdfs::path where = on.history.root() / step.at;
    const stdfs::path aside = on.history.kept(on.entry, step.at);
    const Rewrite rewrite{where, Rewrite::Way::automatic};
    const Dropping dropping{rewrite};

    const bool fresh = !co_await talcite::fs::exists(where);

    const talcite::Bytes was = fresh ? talcite::Bytes{} : co_await talcite::fs::read(where);

    Nfo one{on.codec};

    if (!was.empty()) one.bytes(was);

    bool added = false;

    for (const Card& each : cards) {
        if (each.identity.kind == Kind::episode && each.identity.number) one.aim(*each.identity.number);

        const auto scoped = replaced.find(scope_of(each.identity));
        const std::vector<Trait> mine = scoped != replaced.end() ? scoped->second : std::vector<Trait>{};

        if (const std::optional<Card> adding = filled(each, one, mine)) {
            one.describe(*adding, on.layout);

            added = true;
        }
    }

    if (!added) co_return needless();

    const talcite::Bytes bytes = one.bytes();

    if (!fresh) {
        co_await talcite::fs::make_folder(aside.parent_path());
        co_await talcite::fs::write(aside, was);
    }

    co_await rewrite.open();
    co_await rewrite.write(bytes);
    co_await rewrite.seal();

    co_return came(left(Wrote{step.at, fresh}, where));
}

// Brought in from outside the library: a copy (F5) or a move (F6) to the place from the plan,
// without overwriting. In talcite a move between volumes is a copy followed by removing the source,
// and a copy interrupted halfway leaves no target, so a failure loses nothing. The tally watches
// the copy while it runs, so the bar of the window moves with its bytes, not only after the whole
// placement: one film is one placement, and without this it would stand at zero until the end.
talcite::Promise<Outcome> brought(Context on, Brought step) {
    const stdfs::path to = on.history.root() / step.at;

    std::exception_ptr failed;

    {
        const Watching watching{on.tally};

        try {
            co_await on.tally->watched(step.moved ? talcite::fs::move(step.origin, to, talcite::fs::Conflict::fail)
                                                  : talcite::fs::copy(step.origin, to, talcite::fs::Conflict::fail));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (...) {
            failed = std::current_exception();
        }
    }

    // A copy cut short by Abort ends the step at once, but removes what it wrote only a moment
    // later; the reason for the miss is read from the disk after that.
    if (failed) {
        co_await on.tally->quiet();

        std::rethrow_exception(failed);
    }

    co_return came(left(std::move(step), to));
}

// A thing a drop-in took with F6 goes back where it came from, without overwriting. The folders F6
// emptied and removed are made again, only under the folder it was dropped from (`home`), which
// must stand: without it the place is out of reach (a drive or a share not connected), and the step
// is missed as gone. A thing whose place lies outside that folder needs its own folder standing.
// Between volumes the move is a copy and a removal, watched by the tally like a copy brought in.
talcite::Promise<Outcome> returned(Context on, Returned step) {
    const stdfs::path from = on.history.root() / step.at;

    const bool ready = co_await talcite::run(talcite::io(), [home = step.home, up = step.origin.parent_path()] {
        std::error_code why;

        if (!stdfs::is_directory(home, why)) return false;

        if (!twa::within(up, home)) return stdfs::is_directory(up, why);

        stdfs::create_directories(up, why);

        return stdfs::is_directory(up, why);
    });

    if (!ready) co_return amiss(step.at, Amiss::gone);

    std::exception_ptr failed;

    {
        const Watching watching{on.tally};

        try {
            co_await on.tally->watched(talcite::fs::move(from, step.origin, talcite::fs::Conflict::fail));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (...) {
            failed = std::current_exception();
        }
    }

    if (failed) {
        co_await on.tally->quiet();

        std::rethrow_exception(failed);
    }

    const stdfs::path to = step.origin;

    co_return came(left(std::move(step), to));
}

// A copy of the panels taken away by an undo, folder and all, while it is still exactly what was
// copied: the plan found it so, and it is looked at once more right before, since the person may
// have changed it while the plan window stood. A copy that changed meanwhile stays, as taken.
talcite::Promise<Outcome> erased(Context on, Erased step) {
    (void)on;

    if (!same_pieces(co_await pieces_at(step.at), step.pieces)) co_return amiss(step.at, Amiss::taken);

    co_await talcite::fs::erase(step.at);

    co_return came(std::move(step));
}

// A copy of the panels made again by a redo, from its original, without overwriting. The tally
// watches it, as a copy brought into a library, and a copy cut short reads its reason from the
// disk once it has removed what it wrote.
talcite::Promise<Outcome> copied(Context on, Copied step) {
    std::exception_ptr failed;

    {
        const Watching watching{on.tally};

        try {
            co_await on.tally->watched(talcite::fs::copy(step.origin, step.at, talcite::fs::Conflict::fail));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (...) {
            failed = std::current_exception();
        }
    }

    if (failed) {
        co_await on.tally->quiet();

        std::rethrow_exception(failed);
    }

    step.pieces = co_await pieces_at(step.at);

    co_return came(std::move(step));
}

// A time, the permissions or the attributes set back (an undo) or again (a redo).
talcite::Promise<Outcome> altered(Context on, Altered step) {
    (void)on;

    co_await refaceted(step.at, step.facet, step.after);

    co_return came(std::move(step));
}

// The kind-specific work of one step; a `Seen` step has nothing to carry out and is missed as
// refused, as is an NFO without a card to write from; an NFO takes the source's newer values of the
// fields `replaced`. An approval changes nothing on the disk: the step in the entry is the
// approval, so it comes about as it is.
talcite::Promise<Outcome> carried_out(const Context& on, const Step& step, std::optional<std::vector<Card>> cards,
                                      std::map<std::string, std::vector<Trait>> replaced) {
    if (const auto* one = std::get_if<Made>(&step)) return made(on, *one);

    if (const auto* one = std::get_if<Moved>(&step)) return shifted(on, *one);

    if (const auto* one = std::get_if<Trashed>(&step)) return trashed(on, *one);

    if (const auto* one = std::get_if<Wrote>(&step)) {
        if (!cards) return talcite::ready(amiss(one->at, Amiss::refused));

        return wrote(on, *one, std::move(*cards), std::move(replaced));
    }

    if (const auto* one = std::get_if<Brought>(&step)) return brought(on, *one);

    if (const auto* one = std::get_if<Returned>(&step)) return returned(on, *one);

    if (const auto* one = std::get_if<Approved>(&step)) return talcite::ready(came(*one));

    if (const auto* one = std::get_if<Erased>(&step)) return erased(on, *one);

    if (const auto* one = std::get_if<Copied>(&step)) return copied(on, *one);

    if (const auto* one = std::get_if<Altered>(&step)) return altered(on, *one);

    return talcite::ready(amiss(std::get<Seen>(step).at, Amiss::refused));
}

}

// The cards for the NFO files of one placement, worked out once. The card comes from `readied`
// (the details), and without it, the candidate's card from the search. A series has many NFO files:
// the series', the seasons' and the episodes'. The cards for a file are found by the same path from
// which the plan set up the step, so a file holding several episodes gets a card for each; for an
// item to fill in that is the series it stands in its place as (`Lacking::identity`), whatever the
// source calls it now.
Cards::Cards(const Plan& plan, const Placement& placement) : card_(placement.described) {
    const Candidate* picked = candidate_of(placement);

    if (!card_ && picked != nullptr) card_ = picked->card;

    if (!card_ || (picked == nullptr && !placement.lacking) || !episodic(placement)) return;

    const Identity show = placement.lacking ? placement.lacking->identity : adopted(*picked);

    captions_.emplace();

    for (Caption& one : captions(plan.library, placement, show, *card_)) (*captions_)[one.at] = std::move(one.cards);
}

// The cards for the NFO at a path: nothing when the placement has no card at all, and none when a
// series has no caption for that file.
std::optional<std::vector<Card>> Cards::of(const stdfs::path& at) const {
    if (!card_) return std::nullopt;

    if (!captions_) return std::vector<Card>{*card_};

    const auto found = captions_->find(at);

    return found == captions_->end() ? std::vector<Card>{} : found->second;
}

// Carries out one step of any kind and always ends with its outcome: whatever fails inside the
// step becomes a missed step, with the reason read from the disk afterwards. A refusal, which the
// disk cannot explain, keeps the system's own words beside it (`Missed::detail`); a taken target
// and a vanished source say enough by themselves. The fields `replaced` go to an NFO step
// (`wrote`).
talcite::Promise<Outcome> performed(Context on, Step step, std::optional<std::vector<Card>> cards, std::map<std::string, std::vector<Trait>> replaced) {
    std::string detail;

    try {
        co_return co_await carried_out(on, step, std::move(cards), std::move(replaced));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception& why) {
        detail = why.what();
    }

    co_return co_await talcite::run(talcite::io(), [on, step, detail] {
        Missed made = failed_at(on, step);

        if (made.why == Amiss::refused) made.detail = detail;

        return Outcome{Result::missed, {}, std::move(made)};
    });
}

// The steps that take back a step just done in this entry, when the placement it belongs to cannot
// be finished: the placement comes in whole or not at all, so a failed replacement never leaves the
// old file in the trash and the new one outside. They are the reverses that undoing the entry would
// plan (undo.cpp), without its look at a disk that has moved on since: the step has only just
// happened. `Moved` moves back, and a poster from `incoming` goes to the trash; `Trashed` comes
// back from the entry's trash, a folder by being made again (only an empty folder goes to the
// trash, and one whose place in the trash was taken was only removed); `Made` goes to the trash,
// which takes a folder only while it is empty; `Wrote` drops a fresh NFO or brings back the version
// kept before completing it; `Brought` goes back where it came from after F6 (`Returned`) and to
// the trash after F5; `Returned` comes in again; `Approved` gives back the approval it replaced.
// In the panels' history a copy goes away again, a copy taken away comes again, and a time, the
// permissions or the attributes get their other value back. `Seen` has no reverse. Looks at the
// disk, so it runs on the pool.
std::vector<Step> reversal(const History& history, const Entry& entry, const Step& done) {
    const stdfs::path& root = history.root();

    if (const auto* one = std::get_if<Moved>(&done)) {
        if (inside_incoming(one->from)) return {Trashed{one->to}};

        return {Moved{one->to, one->from}};
    }

    if (const auto* one = std::get_if<Trashed>(&done)) {
        const stdfs::path binned = history.trash(entry, one->from);

        std::error_code why;

        if (stdfs::is_directory(stdfs::symlink_status(binned, why))) return {Made{one->from}};

        return {Moved{binned.lexically_relative(root), one->from}};
    }

    // The panels' history has absolute places and no trash: a folder it made again goes away.
    if (const auto* one = std::get_if<Made>(&done); one != nullptr && one->at.is_absolute())
        return {Erased{one->at, {}, {Piece{{}, 0, {}, true}}, false}};

    if (const auto* one = std::get_if<Made>(&done)) return {Trashed{one->at}};

    if (const auto* one = std::get_if<Wrote>(&done)) {
        if (one->fresh) return {Trashed{one->at}};

        return {Trashed{one->at}, Moved{history.kept(entry, one->at).lexically_relative(root), one->at}};
    }

    if (const auto* one = std::get_if<Brought>(&done)) {
        if (!one->moved) return {Trashed{one->at}};

        return {Returned{one->at, one->origin, one->home.empty() ? one->origin.parent_path() : one->home}};
    }

    if (const auto* one = std::get_if<Returned>(&done)) return {Brought{one->origin, one->at, true, std::nullopt, one->home}};

    if (const auto* one = std::get_if<Approved>(&done)) return {Approved{one->print, one->at, one->after, one->before}};

    if (const auto* one = std::get_if<Copied>(&done)) return {Erased{one->at, one->origin, one->pieces, one->replaced}};

    if (const auto* one = std::get_if<Erased>(&done)) return {Copied{one->origin, one->at, one->pieces, false}};

    if (const auto* one = std::get_if<Altered>(&done)) return {Altered{one->at, one->facet, one->after, one->before}};

    return {};
}

namespace {

// System clutter that does not make a folder non-empty: Windows thumbnails and the view settings of
// Explorer and Finder, the thumbnails of a Synology NAS (@eaDir), and what macOS leaves on a share
// (.AppleDouble, "._" shadows of files that have moved away).
bool litter(const std::string& low) {
    return low == "thumbs.db" || low == "desktop.ini" || low == ".ds_store" || low == "@eadir" || low == ".appledouble" ||
           low.starts_with("._");
}

// The contents of a clutter folder (@eaDir holds a folder of thumbnails per file), deepest first and
// each folder after what it held, so that every trash step takes a file or an empty folder, which
// undo can bring back one by one. `relative` is the folder's path relative to the library.
void gathered(const stdfs::path& where, const stdfs::path& relative, std::vector<stdfs::path>& into) {
    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
        const stdfs::path inner = relative / one.path().filename();

        if (one.is_directory(why) && !one.is_symlink(why)) gathered(one.path(), inner, into);
        else into.push_back(inner);
    }

    into.push_back(relative);
}

}

// What has to go to the trash for a folder to go there too, when nothing but clutter is left in it:
// the clutter, deepest first, and the folder itself at the end. Nothing when something else stands
// in it, or when the folder no longer exists (it moved away, or went to the trash with the previous
// one). Reads the disk directly, so it runs on the pool.
std::optional<std::vector<stdfs::path>> clutter(const stdfs::path& root, const stdfs::path& folder) {
    const stdfs::path where = root / folder;

    std::error_code why;
    std::vector<stdfs::path> made;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
        if (!litter(lowered(talcite::fs::to_string(one.path().filename())))) return std::nullopt;

        if (one.is_directory(why) && !one.is_symlink(why)) gathered(one.path(), folder / one.path().filename(), made);
        else made.push_back(folder / one.path().filename());
    }

    if (why) return std::nullopt;

    made.push_back(folder);

    return made;
}

}
