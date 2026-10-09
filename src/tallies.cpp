#include "tallies.hpp"

#include <cstddef>
#include <utility>

#include "twa/lang.hpp"

namespace twa::ui {

Tallied::Tallied(int wide, std::shared_ptr<shelf::Tally> tally) : talcite::ui::Gauge(wide), tally_(std::move(tally)) {}

std::optional<std::chrono::milliseconds> Tallied::due() const { return std::chrono::milliseconds{100}; }

talcite::View Tallied::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    const std::size_t whole = tally_->whole.load();

    part(whole == 0 ? 0.0 : static_cast<double>(tally_->done.load()) / static_cast<double>(whole));

    return talcite::ui::Gauge::paint(given, seen);
}

Counted::Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over,
                 std::string after, const char* section)
    : talcite::ui::Span(std::string{}), tally_(std::move(tally)), key_(key), section_(section), over_(std::move(over)),
      after_(std::move(after)) {
    text(said());
}

talcite::View Counted::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    text(said());

    return talcite::ui::Span::paint(given, seen);
}

std::string Counted::said() const {
    if (over_ && over_->load()) return after_;

    return filled(Lang::instance().get(section_, key_),
                  {std::to_string(tally_->done.load()), std::to_string(tally_->whole.load())});
}

}
