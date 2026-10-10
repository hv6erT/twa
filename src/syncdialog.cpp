#include "twa/syncdialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/span.hpp"
#include "talcite/time.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "dialogs.hpp"

// The mailbox consent dialog. Everything that waits is shown in one diff view: the mailbox's "here"
// end on the left, "there" on the right, one item per file, in sections: new, changed, removed,
// conflicts, and files that run on their own. The highlighted side is the one the file flows from,
// and × stands before the version that will go to the bin. At first, what would pass on its own is
// ticked (`mail::offered`); removals, conflicts and runnable files are ticked by the user.
//
// A conflict is two items of which only one may be ticked: "here wins" and "there wins". Ticking the
// second unticks the first. A one-way mailbox shows only its source's side, since a sending mailbox
// does not overwrite itself. The dialog carries nothing out: it returns the choice (`chosen`), and
// the screen does the delivery. Closing without a choice (Not now, or Esc) gives nothing.
namespace twa::ui {

namespace {

constexpr int sync_least = 8;

constexpr std::size_t heading = static_cast<std::size_t>(-1);

enum class Group : std::uint8_t { fresh, altered, removed, clash, risky };

struct Section {
    Group group;
    const char* key;
    const char* role;
};

constexpr std::array<Section, 5> sections{{
    {Group::fresh, "fresh", ""},
    {Group::altered, "altered", ""},
    {Group::removed, "removed", "twa.plan.unknown"},
    {Group::clash, "clash", "twa.plan.clash"},
    {Group::risky, "risky", "twa.plan.clash"},
}};

// The section a difference belongs to. A conflict or a removal goes to its own section even when
// the file is runnable; only new and changed runnable files are set apart.
Group group_of(const mail::Difference& one) {
    if (one.change == mail::Change::clash) return Group::clash;

    if (one.change == mail::Change::removed) return Group::removed;

    if (one.risky) return Group::risky;

    return one.change == mail::Change::fresh ? Group::fresh : Group::altered;
}

// A path as text, with the system's preferred separators.
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

// The last part of a path, or the whole path when it has none (a root).
std::string ended(const std::filesystem::path& one) {
    const std::filesystem::path name = one.filename();

    return name.empty() ? spelled(one) : talcite::fs::to_string(name);
}

// One side of a row: path, size and time of change; nothing when the file is absent on that side.
// The side the file flows from is highlighted, and the version that gives way and goes to the bin
// has × before it, as in the plan report. The two items of a conflict thus differ by the side the
// cross is on, not by color alone.
std::optional<talcite::ui::DiffSide> side(const std::filesystem::path& at, const std::optional<mail::Stamp>& stamp,
                                         bool source, std::chrono::sys_seconds now) {
    if (!stamp) return std::nullopt;

    talcite::ui::DiffSide made;

    made.text = std::string{source ? "" : "× "} + spelled(at) + "  " + cells::grouped(stamp->size) + "  " +
                cells::stamped(stamp->changed, now);

    if (source) made.marked.push_back(talcite::ui::DiffSpan{0, made.text.size()});

    return made;
}
}

// The mailbox name for people: both ends and the direction, such as "Downloads → Films".
std::string addressed(const mail::Mailbox& box) {
    const char* arrow = box.kind == mail::Kind::sending ? "→" : box.kind == mail::Kind::receiving ? "←" : "⇄";

    // For a friend's mailbox the other end is the friend, not the staging folder.
    return ended(box.here) + " " + arrow + " " + (box.far.empty() ? ended(box.there) : box.far);
}

struct SyncDialog::Held {
    mail::Survey survey;

    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<std::vector<talcite::ui::DiffHunk>> hunks = std::make_shared<std::vector<talcite::ui::DiffHunk>>();

    // For each hunk: the choice it carries, or nothing for a heading.
    std::vector<std::optional<mail::Choice>> placed;
    std::vector<std::size_t> differences;

    // The conflict pairs, and the ticks from before the last change, which tell which of a pair to
    // untick.
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    std::vector<bool> was;

    std::optional<std::vector<mail::Choice>> chosen;

    // Builds the hunks: a heading per non-empty section, then one item per side that flows (both
    // sides for a conflict), with the offered choices ticked.
    void drawn() {
        const Lang& said = Lang::instance();
        const std::chrono::sys_seconds now = talcite::Time::stamp();
        const std::vector<mail::Choice> offered = mail::offered(survey);

        std::vector<std::size_t> marks;

        for (const Section& section : sections) {
            std::vector<std::size_t> these;

            for (std::size_t at = 0; at < survey.differences.size(); ++at)
                if (group_of(survey.differences[at]) == section.group) these.push_back(at);

            if (these.empty()) continue;

            hunks->push_back(talcite::ui::DiffHunk{filled(said.get("mail", section.key), {std::to_string(these.size())}),
                                                   {},
                                                   false,
                                                   {}});
            placed.emplace_back();
            differences.push_back(heading);

            for (const std::size_t at : these) {
                const mail::Difference& one = survey.differences[at];

                std::vector<mail::Side> sides;

                if (one.change == mail::Change::clash) {
                    for (const mail::Side each : {mail::Side::here, mail::Side::there})
                        if (mail::flows(survey.box.kind, each)) sides.push_back(each);
                } else {
                    sides.push_back(one.from);
                }

                const std::size_t first = hunks->size();

                for (const mail::Side from : sides) {
                    const bool lit_here = from == mail::Side::here;

                    const mail::Choice choice{one.at, from};

                    if (std::find(offered.begin(), offered.end(), choice) != offered.end()) marks.push_back(hunks->size());

                    hunks->push_back(talcite::ui::DiffHunk{
                        {},
                        {talcite::ui::DiffRow{side(one.at, one.here, lit_here, now), side(one.at, one.there, !lit_here, now)}},
                        true,
                        section.role});
                    placed.emplace_back(choice);
                    differences.push_back(at);
                }

                if (sides.size() == 2) pairs.emplace_back(first, first + 1);
            }
        }

        const std::shared_ptr<const std::vector<talcite::ui::DiffHunk>> all = hunks;

        viewer->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::DiffHunk> made;

                for (std::size_t one = from; one < all->size() && made.size() < most; ++one) made.push_back((*all)[one]);

                return std::optional{made};
            },
            all->size());

        viewer->chosen().clear();

        for (const std::size_t one : marks) viewer->chosen().add(one);

        was.assign(hunks->size(), false);

        for (const std::size_t one : marks) was[one] = true;
    }

    // Of a conflict pair, the freshly ticked item stays and the one ticked before is unticked.
    void paired() {
        for (const auto& [one, two] : pairs) {
            if (!viewer->chosen().contains(one) || !viewer->chosen().contains(two)) continue;

            viewer->chosen().remove(was[one] ? one : two);
        }

        for (std::size_t at = 0; at < was.size(); ++at) was[at] = viewer->chosen().contains(at);
    }

    // Puts the number of ticked items on the Sync button, which is enabled only when there are some.
    void counted() {
        const std::size_t many = viewer->chosen().many();

        carry->text(filled(Lang::instance().get("mailsync", "carry", "text"), {std::to_string(many)}));
        carry->enabled(many > 0);
    }

    // The line under the view: the full path of the item under the cursor, and a warning when the
    // file runs on its own.
    void told() {
        const std::optional<std::size_t> at = viewer->which();

        if (!at || *at >= differences.size() || differences[*at] == heading) {
            status->text(" ");

            return;
        }

        const mail::Difference& one = survey.differences[differences[*at]];

        std::string made = spelled(one.at);

        if (one.risky) made += " — " + Lang::instance().get("mail", "runnable");

        status->text(std::move(made));
    }
};

// Builds the dialog over what a survey of the mailbox found waiting.
SyncDialog::SyncDialog(mail::Survey survey)
    : talcite::ui::Form(filled(Lang::instance().get("mail", "title"), {addressed(survey.box)})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.survey = std::move(survey);

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(spelled(kept.survey.box.here), spelled(kept.survey.box.there));

    const Held* mine = &kept;

    // The window is as tall as what waits, but no taller than the room, like the plan dialog.
    const auto box = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        int rows = 1;

        for (std::size_t at = 0; at < mine->hunks->size(); ++at) {
            const talcite::ui::DiffHunk& one = (*mine->hunks)[at];

            rows += one.rows.empty() || !mine->viewer->opened(at) ? 1 : static_cast<int>(one.rows.size());
        }

        return talcite::ui::Size{room.wide, std::min(std::max(rows, sync_least), std::max(room.high - 1, 0))};
    });

    box->children().add(kept.viewer);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(box);
    body()->children().add(kept.status);

    spare(*this);
    helpful(*this, "mail");

    kept.carry = buttoned_as(*this, "mailsync", "carry");

    const auto later = buttoned_as(*this, "mailsync", "later");

    kept.carry->primary(true);

    kept.drawn();
    kept.counted();
    kept.told();

    (void)kept.viewer->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->paired();
        kept_->counted();

        return true;
    });

    (void)kept.viewer->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->told();

        return true;
    });

    (void)kept.carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        std::vector<mail::Choice> made;

        for (const std::size_t hunk : mine.viewer->chosen().all())
            if (hunk < mine.placed.size() && mine.placed[hunk]) made.push_back(*mine.placed[hunk]);

        mine.chosen = std::move(made);

        close();

        return true;
    });

    (void)later->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    escapable(*this);
}

SyncDialog::~SyncDialog() = default;

// The survey the dialog shows.
const mail::Survey& SyncDialog::survey() const { return kept_->survey; }

// The ticked choices after Sync; nothing when the dialog was closed without syncing.
std::optional<std::vector<mail::Choice>> SyncDialog::chosen() const { return kept_->chosen; }

}
