#include "synctext.hpp"

#include <optional>
#include <utility>

#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The first column of the difference `one` on the side whose version is `side`: how many files a
// folder holds, else when the file `side` was changed: its day, or the time of the day when one of
// the versions is newer by hours alone.
std::string when_text(const Difference& one, const tal::fs::Entry& side) {
    if (side.type == tal::fs::Type::folder) return one.here && one.there ? said::folder::dir() : said::syncing::files(one.files, std::to_string(one.files));

    const std::string day = tal::text::date(side.modified, tal::text::Style::date);

    if (!one.here || !one.there || (one.found != Difference::Found::newer_here && one.found != Difference::Found::newer_there)) return day;

    const tal::fs::Entry& other = &side == &*one.here ? *one.there : *one.here;

    return tal::text::date(other.modified, tal::text::Style::date) == day ? tal::text::date(side.modified, tal::text::Style::time) : day;
}

// `pieces` one after another, `between` them.
std::string joined(const std::vector<std::string>& pieces, std::string_view between) {
    std::string made;

    for (const std::string& one : pieces) made += (made.empty() ? std::string{} : std::string{between}) + one;

    return made;
}

}

// The sign of where `one` goes: to the other side, here, to the trash, waiting for the person, or
// nowhere; "=" when both sides are alike.
std::string course_sign(const Difference& one) {
    if (one.found == Difference::Found::alike) return "=";

    switch (one.course) {
        case Course::there: return "→";
        case Course::here: return "←";
        case Course::erase: return "✕";
        case Course::undecided: return "≠";
        case Course::none: break;
    }

    return "·";
}

// The part of the table the sign of `one` and the version that wins are drawn in.
std::string_view course_part(const Difference& one) {
    switch (one.course) {
        case Course::there: return "fresh";
        case Course::here: return "coming";
        case Course::erase: return "warn";
        case Course::undecided: return "clash";
        case Course::none: break;
    }

    return "hint";
}

// The place of `one` in both folders as a row names it, " › " between the folders; with why it goes
// nowhere, when it may not.
std::string place_text(const Difference& one) {
    std::string made;

    for (const char each : one.place) made += each == '/' ? std::string{" › "} : std::string{each};

    if (one.found == Difference::Found::mixed) made += " · " + said::syncing::mixed();

    if (one.found == Difference::Found::unreadable) made += " · " + said::syncing::unreadable();

    return made;
}

// What `one` is on the side `side`: when it was changed and how big it is (a folder of one side
// only by what it holds), "—" where it is missing. The version that wins is in the part of its
// course, a newer one that is lost in the part "clash", others in the part "hint".
SideText side_text(const Difference& one, FolderSide side) {
    const std::optional<tal::fs::Entry>& entry = side == FolderSide::here ? one.here : one.there;

    if (!entry) return SideText{{}, "—", "hint"};

    const bool outdated = side == FolderSide::here ? one.course == Course::here && one.found == Difference::Found::newer_here : one.course == Course::there && one.found == Difference::Found::newer_there;
    const bool wins = one.course == Course::undecided || one.course == Course::erase || one.course == (side == FolderSide::here ? Course::there : Course::here);
    const bool folders = one.here && one.there && entry->type == tal::fs::Type::folder;

    return SideText{when_text(one, *entry), folders ? std::string{} : tal::text::size(entry->type == tal::fs::Type::folder ? one.bytes : entry->size), outdated ? "clash" : wins ? std::string{course_part(one)} : "hint"};
}

// What `one` is on the other side, said in words for a narrow card.
std::string there_text(const Difference& one) {
    const std::string sized = one.there ? tal::text::size(one.there->type == tal::fs::Type::folder ? one.bytes : one.there->size) : std::string{};

    switch (one.found) {
        case Difference::Found::alike: return said::syncing::same();
        case Difference::Found::only_here: return said::syncing::none_there();
        case Difference::Found::only_there: return said::syncing::only_there(sized);
        case Difference::Found::newer_here: return said::syncing::older(sized);
        case Difference::Found::newer_there: return said::syncing::newer(sized);
        case Difference::Found::unlike: return said::syncing::dated(sized);
        case Difference::Found::mixed: return said::syncing::mixed();
        case Difference::Found::unreadable: break;
    }

    return said::syncing::unreadable();
}

// The foot of the comparison `one`: how many go there and here, wait for the person, are thrown
// away or go nowhere, each under its sign, and how many are the same; before them, that the folders
// are the same, or that the comparison was stopped.
std::string sum_text(const FolderComparison& one) {
    const SyncSum sum = summed_up(one.differences());
    const std::size_t still = one.differences().size() - sum.steps() - sum.undecided;
    std::vector<std::string> pieces;

    if (one.stopped()) pieces.push_back(said::syncing::stopped());

    if (!one.going() && !one.stopped() && one.differences().empty()) pieces.push_back(said::syncing::equal());

    for (const auto& [sign, many] : {std::pair{"→ ", sum.there}, std::pair{"← ", sum.here}, std::pair{"✕ ", sum.erased()}, std::pair{"≠ ", sum.undecided}, std::pair{"· ", still}})
        if (many > 0) pieces.push_back(sign + std::to_string(many));

    if (!one.alike().empty()) pieces.push_back(said::syncing::alike_count(std::to_string(one.alike().size())));

    return joined(pieces, " · ");
}

// What a synchronization that comes to `sum` will do, for the person to agree to: how many it
// copies there and here, how many versions it replaces and how many of them are newer, how many it
// throws away and how much they hold, how many stay undecided; and that what is replaced cannot be
// brought back where there is no trash (`trashless`).
std::string question_text(const SyncSum& sum, bool trashless) {
    std::vector<std::string> lines;
    std::vector<std::string> copied;
    std::vector<std::string> gone;

    if (sum.there > 0) copied.push_back(said::syncing::to_there(std::to_string(sum.there)));

    if (sum.here > 0) copied.push_back(said::syncing::to_here(std::to_string(sum.here)));

    if (sum.replaced > 0) copied.push_back(said::syncing::replaces(std::to_string(sum.replaced)));

    if (sum.outdated > 0) copied.push_back(said::syncing::outdated(sum.outdated, std::to_string(sum.outdated)));

    if (!copied.empty()) lines.push_back(said::syncing::copies(joined(copied, ", ")) + ".");

    if (sum.erased_there > 0) gone.push_back(said::syncing::from_there(std::to_string(sum.erased_there)));

    if (sum.erased_here > 0) gone.push_back(said::syncing::from_here(std::to_string(sum.erased_here)));

    if (!gone.empty()) lines.push_back(said::syncing::erases(joined(gone, ", "), tal::text::size(sum.erased_bytes)) + ".");

    if (sum.undecided > 0) lines.push_back(said::syncing::undecided(std::to_string(sum.undecided)) + ".");

    if (trashless) lines.push_back(said::syncing::trashless());

    return joined(lines, "\n");
}

// Why the folder pointed at cannot be compared, as `there` says it stands; nothing when it can be,
// or is not known yet.
std::string unfit_text(Sending::There there) {
    switch (there) {
        case Sending::There::missing: return said::syncing::missing();
        case Sending::There::file: return said::syncing::file();
        case Sending::There::unreadable: return said::syncing::unreadable_folder();
        case Sending::There::itself: return said::syncing::itself();
        case Sending::There::nested: return said::syncing::nested();
        case Sending::There::unfit: return said::syncing::unfit();
        case Sending::There::reading:
        case Sending::There::folder: break;
    }

    return {};
}

// The choices of the direction, in the order of `Direction`.
std::vector<std::string> directions_said() { return {said::syncing::both(), said::syncing::there(), said::syncing::mirror()}; }

// The choices of what is compared, in the order of `Likeness`.
std::vector<std::string> likenesses_said() { return {said::syncing::stamp(), said::syncing::content()}; }

// The course `one` as a menu offers it.
std::string course_said(Course one) {
    switch (one) {
        case Course::there: return said::syncing::course_there();
        case Course::here: return said::syncing::course_here();
        case Course::erase: return said::syncing::course_erase();
        case Course::none:
        case Course::undecided: break;
    }

    return said::syncing::course_none();
}

}
