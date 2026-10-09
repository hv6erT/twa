#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <set>

#include "talcite/promise.hpp"

namespace twa::share {

// Ciągi obietnic w locie, trzymane do swojego końca. Obserwatorzy w bilecie obietnicy są słabi,
// więc ciąg, którego nikt nie trzyma, nie dobiegnie — a ciąg nad operacją sieci rusza od razu
// i potrafi skończyć się na innym wątku, **zanim** wołający go odłoży. Stąd numer: ciąg dostaje go
// przed powstaniem, kończy się `closed`, a `held` nie odkłada ciągu, który już skończył.
class Flights {
public:
    [[nodiscard]] std::uint64_t opened();

    void held(std::uint64_t which, talcite::Promise<void> chain);

    void closed(std::uint64_t which);

private:
    std::mutex guard_;
    std::uint64_t numbered_ = 0;
    std::map<std::uint64_t, talcite::Promise<void>> held_;
    std::set<std::uint64_t> ended_;
};

}
