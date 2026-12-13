#include "gate.hpp"

#include <utility>

namespace twa {

// Closes the gate: work that comes to it (`passed`) waits there until it opens.
void Gate::close() { closed_ = true; }

// Opens the gate: the work waiting at it goes on, in the order it came.
void Gate::open() {
    closed_ = false;

    for (tal::Pending<void>& one : std::exchange(waiting_, {})) one.settle();
}

// Goes through the gate: at once while it is open, else once it opens.
tal::Task<void> Gate::passed() {
    if (!closed_) co_return;

    tal::Pending<void> waiting;

    waiting_.push_back(waiting);
    co_await waiting.task();
}

}
