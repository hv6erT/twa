#include "promises.hpp"

#include <exception>
#include <optional>

#include "talcite/promise.hpp"

namespace twa::ui {

// Promises in the care of screens: telling a cancellation from a failure, and dropping a promise
// with cancellation.

// Whether a failure is a cancellation. A cancelled action is not a failure: whoever cancelled it
// already knows, so no dialog reports it. The exception type is the only way to tell the two apart.
// This is the one place for every `fail` branch that shows a message. `cancel()` on the tail runs
// `fail` at once, on the calling thread, so every dropped promise passes through here.
bool cancelled(const std::exception& why) { return dynamic_cast<const talcite::Cancelled*>(&why) != nullptr; }

// Drops a promise by cancelling it, not just releasing it. A released promise would never come back
// with a result, but its work on the pool (a directory listing, a shelf scan, reading a large file)
// would run to the end. Cancelling runs `fail` and `finally` at once, on this thread, so branches
// that show a message ask `cancelled` first.
void dropped(std::optional<talcite::Promise<void>>& one) {
    if (one) one->cancel();

    one.reset();
}

}
