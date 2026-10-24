#include "twa/listings.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>

#include "proving.hpp"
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

    ought(holds(*first, "one.mkv"));

    std::ofstream{folder / "two.mkv"} << "x";

    ought(visit.of(folder) == first);
    ought(visit.of(folder / ".") == first);
    ought(!holds(*visit.of(folder), "two.mkv"));
    ought(holds(*entries_of(folder, &visit), "one.mkv"));
    ought(!holds(*entries_of(folder, &visit), "two.mkv"));

    Listings next;

    ought(holds(*next.of(folder), "two.mkv"));
    ought(holds(*entries_of(folder, nullptr), "two.mkv"));
    ought(entries_of(folder, nullptr) != entries_of(folder, nullptr));
}

// A folder that cannot be read is an empty listing, as a scan reads it.
TRIAL("Listings: a folder that is not there gives an empty listing") {
    Listings visit;

    ought(visit.of(nooked("listings-gone") / "nothing")->empty());
    ought(entries_of(nooked("listings-gone") / "nothing", nullptr)->empty());
}
