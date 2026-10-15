#include "tallies.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <utility>

#include "talcite/root.hpp"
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

// The caption above the bar, such as "Matching 12 of 40..." or "Fetching descriptions and covers
// 3 of 8...", worked out from the `Tally` on every frame, like the bar itself: the pool writes, the
// loop reads. The bar below it orders a frame every tenth of a second. With `over`, the caption
// turns into `after` once the caller flips the stage; this lets the execution window speak first of
// descriptions and covers and then of moving files, on one bar. The text comes from the "plan"
// section unless the caller names another one (`section`).
Counted::Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over,
                 std::string after, const char* section)
    : talcite::ui::Span(std::string{}), tally_(std::move(tally)), key_(key), section_(section), over_(std::move(over)),
      after_(std::move(after)) {
    text(said());
}

// Refreshes the caption from the tally before painting it.
talcite::View Counted::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    text(said());

    return talcite::ui::Span::paint(given, seen);
}

// The current caption: `after` once the stage is over, otherwise the language entry filled with the
// done and whole counts.
std::string Counted::said() const {
    if (over_ && over_->load()) return after_;

    return filled(Lang::instance().get(section_, key_),
                  {std::to_string(tally_->done.load()), std::to_string(tally_->whole.load())});
}

}
