#include "turns.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "tal/testing.hpp"

// The queue of mailbox surveys, shared by the local mailboxes and those of friends: one survey at a
// time, each box waiting once with the strongest reason it was queued for.

namespace {

enum class Why : std::uint8_t { news, forced };

using Turn = std::optional<std::pair<std::string, Why>>;

// The turn of the box `key` for the reason `why`.
Turn turn(const char* key, Why why) { return std::pair<std::string, Why>{key, why}; }

}

TRIAL("Turns: one at a time, in order, the next after the running one ends") {
    twa::ui::Turns<Why> turns;

    turns.queued("a", Why::news);
    turns.queued("b", Why::news);

    OUGHT(turns.next() == turn("a", Why::news));

    // While "a" runs nothing else starts.
    OUGHT(!turns.next().has_value());

    turns.finished();

    OUGHT(turns.next() == turn("b", Why::news));

    turns.finished();

    OUGHT(!turns.next().has_value());
}

// "Synchronize now" while another survey runs is not lost: it waits, and a box already waiting
// keeps its place and becomes a forced turn.
TRIAL("Turns: a forced turn while another runs waits, and a waiting box takes the stronger reason") {
    twa::ui::Turns<Why> turns;

    turns.queued("a", Why::news);
    turns.queued("b", Why::news);

    OUGHT(turns.next().has_value());

    turns.queued("b", Why::forced);
    turns.queued("c", Why::forced);
    turns.queued("b", Why::news);

    turns.finished();

    OUGHT(turns.next() == turn("b", Why::forced));

    turns.finished();

    OUGHT(turns.next() == turn("c", Why::forced));
}

TRIAL("Turns: first puts a box at the front") {
    twa::ui::Turns<Why> turns;

    turns.queued("a", Why::news);
    turns.queued("b", Why::news, true);

    OUGHT(turns.next() == turn("b", Why::news));
}
