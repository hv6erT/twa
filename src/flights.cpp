#include "flights.hpp"

#include <optional>
#include <utility>

namespace twa::share {

std::uint64_t Flights::opened() {
    const std::lock_guard<std::mutex> kept{guard_};

    return ++numbered_;
}

void Flights::held(std::uint64_t which, talcite::Promise<void> chain) {
    {
        const std::lock_guard<std::mutex> kept{guard_};

        if (ended_.erase(which) == 0) {
            held_.emplace(which, std::move(chain));

            return;
        }
    }

    // Skończył, zanim go odłożono — obietnica ginie tu, poza zamkiem.
}

// Koniec ciągu, wołany z jego własnego ciągu dalszego. Obietnica ginie poza zamkiem: jej
// zniszczenie sięga do ogniw, a te mogą chcieć tego samego zamka.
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
