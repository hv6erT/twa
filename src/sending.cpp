#include "sending.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <utility>

#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// The name `one` of `sending` arrives by: the one it had, for an entry of a trash.
std::string arriving_name(const Sending& sending, std::size_t one) { return one < sending.names.size() ? sending.names[one] : std::string{sending.entries[one].where.name()}; }

// What an entry `source` meets in `there` of the same name: a folder as it is (merged), a file
// older or newer than it, of its day but another size, or the same, or another kind.
std::string met(const tal::fs::Entry& source, const tal::fs::Entry& there) {
    const bool folders = foldered(source);

    if (folders != foldered(there)) return said::sending::other_kind();

    if (folders) return said::sending::merges();

    if (there.modified < source.modified) return said::sending::older(tal::text::size(there.size));

    if (source.modified < there.modified) return said::sending::newer(tal::text::size(there.size));

    return there.size == source.size ? said::sending::alike() : said::sending::sized(tal::text::size(there.size));
}

// What becomes of `source` meeting `there` as `how` says: said wholly and in a word, in its tone.
// Folders merge where a file would be replaced; an entry of another kind is always asked about.
Outcome clash(const tal::fs::Entry& source, const tal::fs::Entry& there, Clashing how) {
    const std::string detail = met(source, there);
    const bool mixed = foldered(source) != foldered(there);

    switch (how) {
        case Clashing::ask: return Outcome{said::sending::exists() + " · " + detail, said::sending::brief_exists(), Tone::warn};
        case Clashing::replace:
            if (mixed) return Outcome{said::sending::asks() + " · " + detail, said::sending::brief_exists(), Tone::warn};

            if (foldered(source)) return Outcome{said::sending::exists() + " · " + detail, said::sending::brief_exists(), Tone::warn};

            return Outcome{said::sending::replaces() + " · " + detail, said::sending::brief_replaces(), Tone::warn};
        case Clashing::skip: return Outcome{said::sending::skips() + " · " + detail, said::sending::brief_skips(), Tone::pending};
        case Clashing::both: return Outcome{said::sending::keeps_both(), said::sending::brief_both(), Tone::plain};
    }

    return Outcome{};
}

// The entry of `held` (the target's entries) that stands at `where`, or none.
const tal::fs::Entry* found_in(const std::vector<tal::fs::Entry>& held, const tal::Path& where) {
    const auto found = std::find_if(held.begin(), held.end(), [&where](const tal::fs::Entry& one) { return one.where.same(where); });

    return found == held.end() ? nullptr : &*found;
}

}

// What becomes of each entry of `one` sent to its target, as far as is known now: into itself or
// its own inside, or moved where it is already, it cannot go; a member of an archive that cannot be
// unpacked is passed over, with why; into a file nothing can go; while the target is read,
// "checking…"; into a folder that is not there, every entry is new (an archive unpacked whole says
// how much it holds); else new, or already there as the choice of `Clashing` settles it. A name
// that comes twice is said to repeat. An empty target foresees nothing.
std::vector<Outcome> foreseen(const Sending& one) {
    std::vector<Outcome> made(one.entries.size());
    const tal::Path to{one.target};
    std::set<std::string> named;

    if (one.target.empty()) return made;

    for (std::size_t at = 0; at < one.entries.size(); ++at) {
        const tal::fs::Entry& source = one.entries[at];
        const std::string name = arriving_name(one, at);
        const tal::Path arriving = to / name;
        Outcome& outcome = made[at];
        const bool trashed = one.what == Sent::restore || !one.names.empty();

        if (!trashed && one.what != Sent::unpack && to.same(source.where)) {
            outcome = Outcome{said::sending::itself(), said::sending::brief_bad(), Tone::bad};
        } else if (!trashed && one.what != Sent::unpack && foldered(source) && to.within(source.where)) {
            outcome = Outcome{said::sending::inside(), said::sending::brief_bad(), Tone::bad};
        } else if (!trashed && one.what == Sent::move && source.where.parent().same(to)) {
            outcome = Outcome{said::sending::here(), said::sending::brief_bad(), Tone::bad};
        } else if (at < one.refused.size() && !one.refused[at].empty()) {
            outcome = Outcome{said::sending::skips() + " · " + one.refused[at], said::sending::brief_skips(), Tone::pending};
        } else if (one.there == Sending::There::file) {
            outcome = Outcome{said::sending::file_target(), said::sending::brief_bad(), Tone::bad};
        } else if (one.there == Sending::There::reading) {
            outcome = Outcome{said::sending::checking(), said::sending::brief_checking(), Tone::pending};
        } else if (one.there == Sending::There::unreadable) {
            outcome = Outcome{said::sending::unreadable(), said::sending::brief_checking(), Tone::pending};
        } else if (one.whole) {
            std::size_t clashing = 0;

            if (one.there == Sending::There::folder)
                for (const tal::fs::Entry& inner : one.inside)
                    if (found_in(one.held, to / std::string{inner.where.name()}) != nullptr) ++clashing;

            const std::string holds = said::sending::holds(one.inside.size(), std::to_string(one.inside.size()));

            outcome = clashing == 0 ? Outcome{holds, said::sending::brief_new(), Tone::plain}
                                    : Outcome{holds + " · " + said::sending::clashes(clashing, std::to_string(clashing)), said::sending::brief_exists(), Tone::warn};
        } else if (const tal::fs::Entry* there = one.there == Sending::There::folder ? found_in(one.held, arriving) : nullptr; there != nullptr) {
            outcome = clash(source, *there, one.clashing);
        } else {
            outcome = Outcome{said::sending::fresh(), said::sending::brief_new(), Tone::plain};
        }

        const std::string key = tal::text::folded(name);

        if (!named.insert(key).second && outcome.tone != Tone::bad) outcome = Outcome{said::sending::repeated(), said::sending::brief_exists(), Tone::warn};
    }

    return made;
}

// Whether something foreseen keeps the sending from going: an entry that cannot go, or no target.
bool blocked(const std::vector<Outcome>& outcomes) {
    return outcomes.empty() || std::any_of(outcomes.begin(), outcomes.end(), [](const Outcome& one) { return one.tone == Tone::bad || one.said.empty(); });
}

// The foot of the card while sending: how many go and how much they weigh, how many are already
// there, how many cannot go, and that Enter makes a folder that is not there.
std::string summed(const Sending& one, const std::vector<Outcome>& outcomes) {
    std::uint64_t bytes = 0;

    for (const tal::fs::Entry& entry : one.entries)
        if (!foldered(entry)) bytes += entry.size;

    std::string made = std::to_string(one.entries.size()) + " · " + tal::text::size(bytes);
    std::size_t there = 0;
    std::size_t cannot = 0;

    for (const Outcome& outcome : outcomes) {
        if (outcome.tone == Tone::bad) ++cannot;
        else if (outcome.tone == Tone::warn) ++there;
    }

    if (there > 0) made += " · " + said::sending::clashes(there, std::to_string(there));

    if (cannot > 0) made += " · " + said::sending::cannot(cannot, std::to_string(cannot));

    if (one.there == Sending::There::missing && !one.target.empty()) made += " · " + said::sending::creates();

    return made;
}

// The sign of the line of `what`.
std::string sending_sign(Sent what) {
    switch (what) {
        case Sent::copy: return said::sending::sign_copy();
        case Sent::move: return said::sending::sign_move();
        case Sent::unpack: return said::sending::sign_unpack();
        case Sent::restore: return said::sending::sign_restore();
    }

    return {};
}

// The word of the button that does `what`.
std::string sending_verb(Sent what) {
    switch (what) {
        case Sent::copy: return said::sending::copy();
        case Sent::move: return said::sending::move();
        case Sent::unpack: return said::sending::unpack();
        case Sent::restore: return said::sending::restore();
    }

    return {};
}

// The choices of "When already there", in the order of `Clashing`.
std::vector<std::string> clashing_said() { return {said::sending::ask(), said::sending::replace(), said::sending::skip(), said::sending::both()}; }

}
