#include "unwanted.hpp"

#include "talcite/bell.hpp"
#include "talcite/pool.hpp"

namespace twa {

// Whether the pool job running this code is no longer wanted: cancelling its promise rings the
// worker's bell, and talcite's own loops (copying, walking a tree) stop on it, but the long loops
// of twa on the pool (a plan, a shelf scan, comparing two films) have to ask for themselves. They
// ask once per item, so the question reads the bell's flag and does not wait on its descriptor,
// which would cost a system call for every item. Whoever is not running on the pool hears nothing
// and goes on.
bool unwanted() {
    const talcite::Bell* bell = talcite::ringing();

    return bell != nullptr && bell->rang();
}

}
