#pragma once

#include <exception>
#include <utility>

#include "talcite/promise.hpp"

namespace twa {

// A refusal as a promise, not as an exception from the call. Code outside twa (a data source, an
// adapter) may throw before it returns a promise. A caller that set something up before the call
// (a "searching" marker, a progress bar) would then wait for a promise that never comes, because
// the exception went past it. Here the exception becomes a rejection and takes the same path as
// any other trouble.
template <typename T, typename Ask>
[[nodiscard]] talcite::Promise<T> guarded(Ask&& ask) {
    try {
        return std::forward<Ask>(ask)();
    } catch (...) {
        return talcite::Promise<T>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }
}

}
