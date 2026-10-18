#include "libraries.hpp"

#include <algorithm>

#include "twa/shelf.hpp"

namespace twa {

// The program's trash period (`shelf.trash_days`): how many days the trash and the kept versions of
// an entry stay before they go for good, for a history without a period of its own (a mailbox in an
// ordinary folder, or a library whose description predates its own period); zero keeps them for
// ever.
std::chrono::days trash_period(const Settings& settings) {
    return std::chrono::days{std::clamp(settings.get<int>("shelf", "trash_days"), 0, shelf::max_trash_days)};
}

}
