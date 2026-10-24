#include "twa/listings.hpp"

#include <system_error>
#include <utility>

// The listings of the folders read during one visit of a library folder, shared by the visit's
// shelf scan and its lens: on a network share every reading of a folder is a round trip of its own,
// and the scan, the drawing of the plan, the recognition and the prints would otherwise each read
// the same folder anew. A listing is read once and kept for as long as the visit's work holds the
// object; the next visit (a refresh too) starts with a new one, so nothing older than the visit is
// ever answered. Two threads that ask for the same folder at once may both read it; the first
// listing kept is the one both get afterwards.
namespace twa::shelf {

namespace {

// The entries of the folder read now; an unreadable folder gives an empty listing.
Listing read(const std::filesystem::path& folder) {
    Listing made;

    std::error_code why;

    for (const std::filesystem::directory_entry& one : std::filesystem::directory_iterator{folder, why}) made.push_back(one);

    return made;
}

}

// The listing of the folder: the one kept, or read now and kept, by the folder's normal path. The
// reading happens outside the lock, so that folders on a slow share are read side by side.
std::shared_ptr<const Listing> Listings::of(const std::filesystem::path& folder) {
    std::filesystem::path key = folder.lexically_normal();

    // "Filmy/." is "Filmy/" once normal, and the same folder as "Filmy".
    if (key.has_relative_path() && key.filename().empty()) key = key.parent_path();

    {
        const std::lock_guard<std::mutex> held{guard_};

        if (const auto found = kept_.find(key); found != kept_.end()) return found->second;
    }

    auto made = std::make_shared<const Listing>(read(folder));

    const std::lock_guard<std::mutex> held{guard_};

    return kept_.try_emplace(key, std::move(made)).first->second;
}

// The entries of the folder through the listings when there are any, otherwise read now.
std::shared_ptr<const Listing> entries_of(const std::filesystem::path& folder, Listings* listings) {
    if (listings != nullptr) return listings->of(folder);

    return std::make_shared<const Listing>(read(folder));
}

}
