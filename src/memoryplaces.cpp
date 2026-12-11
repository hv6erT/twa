#include "memoryplaces.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

namespace twa {

// The places of memories in the library at `root` of `files`: the folders there listed once each,
// the places memories go to claimed, so that no two go to the same place.
MemoryPlaces::MemoryPlaces(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) {}

// `wanted`, a place by days with no event after the day ("2024/2024-07-14/…"), in the folder of that
// day with an event when its year has one ("2024/2024-07-14 Hel/…"), the first by name where it has
// several; else as it is.
tal::Task<std::string> MemoryPlaces::evented(std::string wanted) {
    const std::size_t name = wanted.rfind('/');
    const std::size_t day = name == std::string::npos || name == 0 ? std::string::npos : wanted.rfind('/', name - 1);

    if (day == std::string::npos || name - day - 1 != 10) co_return wanted;

    const std::string year = wanted.substr(0, day);
    const std::string own = tal::text::lowered(wanted.substr(day + 1, 10)) + " ";

    co_await folder_listed(year);

    const std::set<std::string>& names = occupied_.at(year);
    const auto found = names.lower_bound(own);

    if (found == names.end() || !found->starts_with(own)) co_return wanted;

    const std::vector<tal::fs::Entry>& listed = listed_.at(year);
    const auto named = std::find_if(listed.begin(), listed.end(), [&found](const tal::fs::Entry& one) { return tal::text::lowered(one.where.name()) == *found; });

    co_return year + "/" + std::string{named->where.name()} + wanted.substr(name);
}

// `wanted`, where a memory lying at `own` under the root (none, empty, for one coming from
// elsewhere; both parted by "/") is to go, made free: with "-2", "-3"… after its name where a file
// of that name lies in that folder already or another memory goes there (`claim`), case aside;
// itself where it lies there already. The place taken is claimed.
tal::Task<std::string> MemoryPlaces::unclashed(std::string own, std::string wanted) {
    const std::string lowered_own = tal::text::lowered(own);

    if (!own.empty() && tal::text::lowered(wanted) == lowered_own) {
        claimed_.insert(lowered_own);

        co_return wanted;
    }

    const std::size_t slash = wanted.rfind('/');
    const std::string folder = slash == std::string::npos ? std::string{} : wanted.substr(0, slash);

    co_await folder_listed(folder);

    const std::set<std::string>& names = occupied_.at(folder);
    const tal::Path named{wanted.substr(slash == std::string::npos ? 0 : slash + 1)};
    const std::string stem{named.stem()};
    const std::string ending = named.extension().empty() ? std::string{} : "." + std::string{named.extension()};
    std::string made = wanted;

    for (int number = 2;; ++number) {
        const std::string lowered = tal::text::lowered(made);
        const std::string name = lowered.substr(slash == std::string::npos ? 0 : slash + 1);

        if ((!own.empty() && lowered == lowered_own) || (!names.contains(name) && !claimed_.contains(lowered))) break;

        made = (folder.empty() ? std::string{} : folder + "/") + stem + "-" + std::to_string(number) + ending;
    }

    claimed_.insert(tal::text::lowered(made));

    co_return made;
}

// `place` claimed: no other memory goes there.
void MemoryPlaces::claim(const std::string& place) {
    if (!place.empty()) claimed_.insert(tal::text::lowered(place));
}

// `place` free again for other memories, but for a file lying there.
void MemoryPlaces::release(const std::string& place) { claimed_.erase(tal::text::lowered(place)); }

// Nothing claimed, every folder to be listed anew.
void MemoryPlaces::forget() {
    claimed_.clear();
    occupied_.clear();
    listed_.clear();
}

// The folder `folder` under the root (parted by "/") listed, the first time it is asked: its entries
// and their names, case aside; none where it cannot be listed.
tal::Task<void> MemoryPlaces::folder_listed(std::string folder) {
    if (occupied_.contains(folder)) co_return;

    std::set<std::string> names;
    std::vector<tal::fs::Entry> listed;

    try {
        tal::Path place = root_;
        std::size_t at = 0;

        while (at < folder.size()) {
            const std::size_t end = std::min(folder.find('/', at), folder.size());

            place = place / folder.substr(at, end - at);
            at = end + 1;
        }

        listed = co_await files_->list(place);
    } catch (const tal::Trouble&) {
    }

    for (const tal::fs::Entry& one : listed) names.insert(tal::text::lowered(one.where.name()));

    occupied_.try_emplace(folder, std::move(names));
    listed_.try_emplace(folder, std::move(listed));
}

}
