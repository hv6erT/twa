#include "tallies.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <utility>

#include "talcite/root.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// A progress bar that refreshes itself every tenth of a second by reading a `Tally` written by the
// pool. The pool gives the loop no word of its progress, so the bar makes an appointment with the
// screen's schedule (`talcite::ui::Schedule::every`), as the animation in the preview does with its
// frames.
Tallied::Tallied(int wide, std::shared_ptr<shelf::Tally> tally) : talcite::ui::Gauge(wide), tally_(std::move(tally)) {}

// Reads the tally on every frame and sets the fraction done, counting the share of the placement
// being carried out now; an empty tally shows zero. The first frame starts the beat of a frame every
// 100 ms, which lasts as long as the bar.
talcite::View Tallied::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    if (!beat_.active())
        if (talcite::ui::Root* const top = root()) beat_ = top->schedule().every(std::chrono::milliseconds{100}, {});

    const std::size_t whole = tally_->whole.load();
    const double done = static_cast<double>(tally_->done.load()) + tally_->share();

    part(whole == 0 ? 0.0 : std::min(1.0, done / static_cast<double>(whole)));

    return talcite::ui::Gauge::paint(given, seen);
}

// The caption of the bar, such as "Matching 12 of 40..." or "Fetching descriptions and covers
// 3 of 8...", worked out from the `Tally` on every frame, like the bar itself: the pool writes, the
// loop reads. Its closing dots pulse (`dotted`), one, two, three, on a beat of their own. With
// `over`, the caption turns into `after` once the caller flips the stage; this lets the execution
// window speak first of descriptions and covers and then of moving files, on one bar. The text
// comes from the "plan" section unless the caller names another one (`section`).
Counted::Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over,
                 std::string after, const char* section)
    : talcite::ui::Span(std::string{}), tally_(std::move(tally)), key_(key), section_(section), over_(std::move(over)),
      after_(std::move(after)) {
    text(dotted(said(tally_->done.load()), 2));
}

// As wide as the widest caption it can show: the count done as long as the whole, and the caption
// after the stage too, so that the caption does not change its room as the run goes, and a bar
// beside it (`CaptionedBar`) does not jump to the next line and back.
talcite::ui::Size Counted::wants(talcite::ui::Size room) const {
    const std::size_t whole = tally_->whole.load();

    int wide = talcite::measured(dotted(said(whole), 2)).wide;

    if (over_) wide = std::max(wide, talcite::measured(dotted(after_, 2)).wide);

    return {std::min(wide, room.wide), std::min(1, room.high)};
}

// Refreshes the caption from the tally before painting it, its dots in the phase of the clock:
// a new dot every 400 ms. The first frame starts the beat that brings the next frames.
talcite::View Counted::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    constexpr std::chrono::milliseconds step{400};

    if (!beat_.active())
        if (talcite::ui::Root* const top = root()) beat_ = top->schedule().every(step, {});

    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch());

    text(dotted(said(tally_->done.load()), static_cast<int>((now / step) % 3)));

    return talcite::ui::Span::paint(given, seen);
}

// The current caption: `after` once the stage is over, otherwise the language entry filled with
// `done` and the whole count.
std::string Counted::said(std::size_t done) const {
    if (over_ && over_->load()) return after_;

    return filled(Lang::instance().get(section_, key_), {std::to_string(done), std::to_string(tally_->whole.load())});
}

// A caption whose closing "..." pulses: in phase 0 one dot, in 1 two, in 2 three, padded with spaces
// to the width of three, so that nothing after it moves. A caption without them stays as it is.
std::string dotted(const std::string& caption, int phase) {
    const std::string dots = "...";

    if (!caption.ends_with(dots)) return caption;

    const int many = std::clamp(phase, 0, 2) + 1;

    return caption.substr(0, caption.size() - dots.size()) + std::string(static_cast<std::size_t>(many), '.') +
           std::string(static_cast<std::size_t>(3 - many), ' ');
}

namespace {

// The width a bar asks for, and the least it gets beside its caption: below that the percentage
// and the run of blocks would say too little, and the bar goes under the caption.
constexpr int bar_wide = 50;
constexpr int bar_least = 30;

}

// A progress bar with its caption: on one line, the caption first and the bar in the rest of the
// row, when the row leaves the bar at least `bar_least` cells beside it; otherwise the bar under the
// caption, as wide as the row. The caption asks for its widest form (`Counted::wants`), so the
// choice holds for the whole run.
CaptionedBar::CaptionedBar(std::shared_ptr<Counted> caption, std::shared_ptr<shelf::Tally> tally)
    : caption_(std::move(caption)), bar_(std::make_shared<Tallied>(bar_wide, std::move(tally))) {
    children().add(caption_);
    children().add(bar_);
}

// The caption and the bar are its children, and nothing else.
int CaptionedBar::capacity() const { return 2; }

// Whether the bar stands beside the caption in a row of `wide` cells: the caption, a cell, and at
// least `bar_least` cells of bar.
bool CaptionedBar::beside(int wide) const {
    return caption_->wants({wide, 1}).wide + 1 + bar_least <= wide;
}

// One row with the caption and the whole bar beside it, or two rows, each as wide as the wider of
// the two, clamped to the room.
talcite::ui::Size CaptionedBar::wants(talcite::ui::Size room) const {
    const int words = caption_->wants({room.wide, 1}).wide;

    if (beside(room.wide)) return {std::min(words + 1 + bar_wide, room.wide), std::min(1, room.high)};

    return {std::min(std::max(words, bar_wide), room.wide), std::min(2, room.high)};
}

// Draws the caption and the bar, beside each other or one under the other (`beside`).
talcite::View CaptionedBar::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    const bool one_row = beside(given.wide);
    const int words = one_row ? caption_->wants({given.wide, 1}).wide : given.wide;

    const talcite::ui::Area said{{0, 0}, {words, std::min(1, given.high)}};
    const talcite::ui::Area bar = one_row ? talcite::ui::Area{{words + 1, 0}, {given.wide - words - 1, std::min(1, given.high)}}
                                          : talcite::ui::Area{{0, 1}, {given.wide, std::max(std::min(1, given.high - 1), 0)}};

    for (const auto& [one, where] : {std::pair<talcite::ui::Node*, talcite::ui::Area>{caption_.get(), said}, {bar_.get(), bar}}) {
        const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

        made.draw(one->render(where, part - where.at), part.at - seen.at);
    }

    return made;
}

}
