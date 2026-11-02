#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "talcite/pool.hpp"
#include "talcite/promise.hpp"
#include "unwanted.hpp"

// Work over many independent things in several lanes on the io pool at once: for a network share,
// where every thing costs a few round trips to the server and the server answers several requests
// in the time of one. On a local disk the lanes cost next to nothing.
namespace twa {

// How many lanes a spread runs in.
inline constexpr std::size_t lanes = 6;

// What `spread` gives each lane to share: the work for one index, owned here and not by the caller
// (a caller that is cancelled leaves while a lane still finishes its thing), the results by index,
// and the next index not yet taken.
template <typename T, typename F>
struct Spreading {
    // The work, taken over from the caller.
    explicit Spreading(F given) : each(std::move(given)) {}

    F each;
    std::vector<std::optional<T>> done;
    std::atomic<std::size_t> next{0};
};

// `each(at)` for every `at` below `many`, in up to `lanes` jobs on the io pool, each taking the
// next index not yet taken, while the caller waits; the results come back in the order of the
// indices. `each` must own what it uses (copies, shared pointers). A cancelled caller throws
// `talcite::Cancelled` and lets go of the lanes, which stop at their next index; an error in one
// thing is thrown to the caller.
template <typename T, typename F>
[[nodiscard]] std::vector<T> spread(std::size_t many, F each) {
    const auto work = std::make_shared<Spreading<T, F>>(std::move(each));

    work->done.resize(many);

    std::vector<talcite::Promise<void>> running;

    for (std::size_t at = 0; at < std::min(lanes, many); ++at)
        running.push_back(talcite::run(talcite::io(), [work] {
            for (;;) {
                const std::size_t which = work->next.fetch_add(1);

                if (which >= work->done.size() || unwanted()) return;

                work->done[which] = work->each(which);
            }
        }));

    talcite::all(std::move(running)).get();

    if (unwanted()) throw talcite::Cancelled{};

    std::vector<T> made;

    made.reserve(many);

    for (std::optional<T>& one : work->done) {
        if (!one) throw talcite::Cancelled{};

        made.push_back(std::move(*one));
    }

    return made;
}

}
