#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "talcite/loop.hpp"
#include "talcite/pool.hpp"
#include "talcite/promise.hpp"

#include "lanes.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Trials of the lanes (`spread`): the results come in the order of the indices whichever lane
// made them, nothing to do is nothing, an error in one thing reaches the caller, and a cancelled
// caller stops the lanes at their next index.

// Every index once, its result in its place, from several lanes at once.
TRIAL("Lanes: every index once, in its place, from several lanes") {
    auto lanes_seen = std::make_shared<std::atomic<int>>(0);
    auto at_once = std::make_shared<std::atomic<int>>(0);

    const std::vector<std::size_t> made = talcite::run(talcite::io(), [lanes_seen, at_once] {
                                              return twa::spread<std::size_t>(60, [lanes_seen, at_once](std::size_t at) {
                                                  const int now = ++*at_once;

                                                  if (now > *lanes_seen) *lanes_seen = now;

                                                  std::this_thread::sleep_for(std::chrono::milliseconds{2});

                                                  --*at_once;

                                                  return at * 3;
                                              });
                                          }).get();

    OUGHT(made.size() == 60);

    for (std::size_t at = 0; at < made.size(); ++at) OUGHT(made[at] == at * 3);

    OUGHT(*lanes_seen > 1);
    OUGHT(*lanes_seen <= static_cast<int>(twa::lanes));

    const std::vector<int> none = talcite::run(talcite::io(), [] { return twa::spread<int>(0, [](std::size_t) { return 1; }); }).get();

    OUGHT(none.empty());
}

// An error in one thing is the caller's error.
TRIAL("Lanes: an error in one thing reaches the caller") {
    bool thrown = false;

    try {
        (void)talcite::run(talcite::io(), [] {
            return twa::spread<int>(20, [](std::size_t at) -> int {
                if (at == 7) throw std::runtime_error{"siedem"};

                return static_cast<int>(at);
            });
        }).get();
    } catch (const std::runtime_error& why) {
        thrown = std::string{why.what()} == "siedem";
    }

    OUGHT(thrown);
}

// A caller cancelled while its lanes work lets go of them: they stop soon after, long before the
// end, and the work they hold outlives the caller.
TRIAL("Lanes: a cancelled caller stops the lanes at their next index") {
    auto done = std::make_shared<std::atomic<int>>(0);

    {
        talcite::Promise<std::vector<int>> running = talcite::run(talcite::io(), [done] {
            return twa::spread<int>(2000, [done](std::size_t) {
                std::this_thread::sleep_for(std::chrono::milliseconds{2});

                return ++*done;
            });
        });

        std::this_thread::sleep_for(std::chrono::milliseconds{30});
    }

    // Unstopped, the lanes would take about 700 ms for all; stopped, nothing more comes after a
    // while.
    std::this_thread::sleep_for(std::chrono::milliseconds{100});

    const int stopped = *done;

    std::this_thread::sleep_for(std::chrono::milliseconds{100});

    OUGHT(*done == stopped);
    OUGHT(stopped < 2000);
}
