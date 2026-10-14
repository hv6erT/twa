#include "twa/trail.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace twa::ui {

namespace stdfs = std::filesystem;

namespace {

// How many places a trail keeps while the program runs (`went`).
constexpr std::size_t remembered = 100;

}

// The trail of wandering: a collection with the vocabulary of `Children` and `Options` from talcite,
// except that its number is not "the selected item" but a cursor moving through the past, which is
// why it stands beside that family rather than in it.
//
// Whether the place is anywhere on the trail.
bool Trail::contains(const stdfs::path& one) const {
    return std::find(inside_.begin(), inside_.end(), one) != inside_.end();
}

// The place at `which`; throws std::out_of_range when there is no such place.
const stdfs::path& Trail::operator[](std::size_t which) const {
    if (which >= inside_.size()) throw std::out_of_range{"twa::ui::Trail: no such place"};

    return inside_[which];
}

// The oldest place on the trail; throws std::out_of_range when the trail is empty.
const stdfs::path& Trail::front() const {
    if (inside_.empty()) throw std::out_of_range{"twa::ui::Trail: no places"};

    return inside_.front();
}

// The newest place on the trail; throws std::out_of_range when the trail is empty.
const stdfs::path& Trail::back() const {
    if (inside_.empty()) throw std::out_of_range{"twa::ui::Trail: no places"};

    return inside_.back();
}

// The cursor as in talcite: the item's number, or nothing when the trail is empty. There is no
// conventional zero that, on an empty trail, would point at a place that does not exist.
std::optional<std::size_t> Trail::which() const {
    if (inside_.empty()) return std::nullopt;

    return at_;
}

// The place under the cursor, or null when the trail is empty.
const stdfs::path* Trail::current() const { return inside_.empty() ? nullptr : &inside_[at_]; }

// Forgets the whole trail.
void Trail::clear() {
    inside_.clear();
    at_ = 0;
}

// One word for a cursor, as in talcite: `step` means "move the cursor over the collection you are
// standing on", the same in a table, a curtain and a page. Returns whether there was anywhere to go.
//
// It moves the cursor before it is known whether entering will succeed, and that is load-bearing:
// `went` recognizes walking along the trail by the cursor already standing there, and so it does
// not cut off the "forward" branch. A folder that no longer exists leaves the cursor moved; the
// trail is a record of the wandering, not a promise that everything still stands.
bool Trail::step(int much) {
    if (inside_.empty()) return false;

    const auto last = static_cast<std::ptrdiff_t>(inside_.size()) - 1;
    const auto made =
        std::clamp(static_cast<std::ptrdiff_t>(at_) + much, std::ptrdiff_t{0}, last);

    if (made == static_cast<std::ptrdiff_t>(at_)) return false;

    at_ = static_cast<std::size_t>(made);

    return true;
}

// Appends a place, cutting off whatever lay "forward": going somewhere else after stepping back
// closes that branch, as in a browser. Entering the place where we already stand is not wandering,
// and that is exactly what refreshing a panel and walking along the trail itself look like.
void Trail::went(stdfs::path where) {
    if (!inside_.empty() && inside_[at_] == where) return;

    if (!inside_.empty()) inside_.erase(inside_.begin() + static_cast<std::ptrdiff_t>(at_) + 1,
                                        inside_.end());

    inside_.push_back(std::move(where));

    // The oldest places go once the trail is long: the session keeps far fewer anyway, and
    // walking between two folders all day would otherwise grow it without end.
    if (inside_.size() > remembered) inside_.erase(inside_.begin(), inside_.end() - static_cast<std::ptrdiff_t>(remembered));

    at_ = inside_.size() - 1;
}

// A trail read back from the previous run (`Session`): the cursor on the last place, because that is
// where the panel stands. Empty places stand for This computer, which is also a place to wander to.
void Trail::laid(std::vector<stdfs::path> given) {
    if (given.size() > remembered) given.erase(given.begin(), given.end() - static_cast<std::ptrdiff_t>(remembered));

    inside_ = std::move(given);
    at_ = inside_.empty() ? 0 : inside_.size() - 1;
}

}
