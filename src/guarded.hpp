#pragma once

#include <exception>
#include <utility>

#include "talcite/promise.hpp"

namespace twa {

// **Odmowa obietnicą, nie wyjątkiem z wołania.** Kod spoza twa — źródło danych, adapter — może rzucić,
// zanim odda obietnicę. Wołający, który przed wołaniem coś ustawił (znacznik „szukam", pasek), czeka
// wtedy na obietnicę, która nigdy nie przyjdzie, bo wyjątek poszedł obok niej. Tu wyjątek staje się
// odrzuceniem i idzie tą samą drogą co każdy kłopot.
template <typename T, typename Ask>
[[nodiscard]] talcite::Promise<T> guarded(Ask&& ask) {
    try {
        return std::forward<Ask>(ask)();
    } catch (...) {
        return talcite::Promise<T>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }
}

}
