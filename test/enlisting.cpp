#include "twa/listings.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>

#include "tal/testing.hpp"
#include "stage.hpp"

using namespace twa::shelf;

// The listings of one visit: each folder is read once, and what changes on the disk afterwards is
// seen by the next visit's store, not by this one; without a store a folder is read every time.

namespace {

namespace stdfs = std::filesystem;

// Whether the listing holds an entry with this name.
bool holds(const Listing& listed, const char* name) {
    return std::any_of(listed.begin(), listed.end(), [name](const stdfs::directory_entry& one) { return one.path().filename() == name; });
}

}

TRIAL("Listings: a folder is read once per store, and a new store reads it anew") {
    const stdfs::path folder = nooked("listings");

    std::ofstream{folder / "one.mkv"} << "x";

    Listings visit;

    const std::shared_ptr<const Listing> first = visit.of(folder);

    OUGHT(holds(*first, "one.mkv"));

    std::ofstream{folder / "two.mkv"} << "x";

    OUGHT(visit.of(folder) == first);
    OUGHT(visit.of(folder / ".") == first);
    OUGHT(!holds(*visit.of(folder), "two.mkv"));
    OUGHT(holds(*entries_of(folder, &visit), "one.mkv"));
    OUGHT(!holds(*entries_of(folder, &visit), "two.mkv"));

    Listings next;

    OUGHT(holds(*next.of(folder), "two.mkv"));
    OUGHT(holds(*entries_of(folder, nullptr), "two.mkv"));
    OUGHT(entries_of(folder, nullptr) != entries_of(folder, nullptr));
}

// A folder that cannot be read is an empty listing, as a scan reads it.
TRIAL("Listings: a folder that is not there gives an empty listing") {
    Listings visit;

    OUGHT(visit.of(nooked("listings-gone") / "nothing")->empty());
    OUGHT(entries_of(nooked("listings-gone") / "nothing", nullptr)->empty());
}
