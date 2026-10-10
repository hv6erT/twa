#include "flights.hpp"

#include <optional>
#include <utility>

namespace twa::share {

// Promise chains in flight, kept until they end. The observers in a promise's ticket are weak, so a
// chain nobody holds never runs to completion; yet a chain over a network operation starts at once
// and can finish on another thread before the caller gets to store it. Hence the number: a chain
// gets one before it is built, ends with `closed`, and `held` does not store a chain that has
// already finished.
//
// Hands out the number for the next chain.
std::uint64_t Flights::opened() {
    const std::lock_guard<std::mutex> kept{guard_};

    return ++numbered_;
}

// Keeps the chain numbered `which` until it closes, unless it has already closed.
void Flights::held(std::uint64_t which, talcite::Promise<void> chain) {
    {
        const std::lock_guard<std::mutex> kept{guard_};

        if (ended_.erase(which) == 0) {
            held_.emplace(which, std::move(chain));

            return;
        }
    }

    // It finished before it was stored, so the promise dies here, outside the lock.
}

// Ends a chain; called from the chain's own continuation. The promise dies outside the lock,
// because destroying it reaches into the links, and they may want the same lock.
void Flights::closed(std::uint64_t which) {
    std::optional<talcite::Promise<void>> gone;

    {
        const std::lock_guard<std::mutex> kept{guard_};

        const auto found = held_.find(which);

        if (found == held_.end()) {
            ended_.insert(which);

            return;
        }

        gone.emplace(std::move(found->second));
        held_.erase(found);
    }
}

}
