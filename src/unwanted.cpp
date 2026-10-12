#include "unwanted.hpp"

#include "talcite/promise.hpp"

namespace twa {

// Whether the work running this code is no longer wanted: giving up its promise stops it, and
// talcite's own loops (copying, walking a tree) end on that, but the long loops of twa on the pool
// (a plan, a shelf scan, comparing two films) have to ask for themselves. They ask once per item,
// and the question only reads a flag. Whoever runs outside a work hears nothing and goes on.
bool unwanted() {
    const talcite::Stop* stop = talcite::Stop::current();

    return stop != nullptr && stop->stopped();
}

}
