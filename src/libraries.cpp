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

// The program's period of checking the sources again (`shelf.recheck_days`): how many days what a
// source said about an item stays fresh, before tidying up asks it again by itself; zero asks again
// only on request. New libraries start with it.
std::chrono::days recheck_period(const Settings& settings) {
    return std::chrono::days{std::clamp(settings.get<int>("shelf", "recheck_days"), 0, shelf::max_recheck_days)};
}

// The period of the library: its own, or the program's (`program`, read from the settings on the
// loop) for a library whose description predates it.
std::chrono::days recheck_period(std::chrono::days program, const shelf::Library& library) {
    if (library.recheck_days) return std::chrono::days{std::clamp(*library.recheck_days, 0, shelf::max_recheck_days)};

    return program;
}

}
