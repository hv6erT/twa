#include "promises.hpp"

#include <exception>
#include <optional>

#include "talcite/promise.hpp"

namespace twa::ui {

// Obietnice pod opieką ekranów: odróżnienie przerwania od awarii i porzucenie z anulowaniem.
// Dawniej w talk.cpp razem z oknami rozmowy, choć z rozmową nie mają nic wspólnego.

// **Przerwana czynność nie jest awarią**: kto ją przerwał, ten już wie, więc okna o niej nie ma.
// Odróżnia się po typie wyjątku, bo tylko po tym da się ją odróżnić. Jedno miejsce dla wszystkich
// gałęzi `fail`, które pokazują komunikat — dawniej to samo rzutowanie stało w dwóch miejscach,
// a trzecie (F7) go nie miało. `cancel()` na ogonie wykonuje `fail` od razu, na wątku wołającego,
// więc każda porzucana obietnica przechodzi tędy.
bool cancelled(const std::exception& why) { return dynamic_cast<const talcite::Cancelled*>(&why) != nullptr; }

// **Porzucana obietnica jest anulowana, nie tylko puszczana.** Puszczona nie wróciłaby z wynikiem,
// ale jej praca w puli — wykaz katalogu, skan półki, czytanie dużego pliku — biegłaby do końca.
// Anulowanie wykonuje `fail` i `finally` od razu, na tym wątku: gałęzie z komunikatem pytają więc
// najpierw `cancelled`.
void dropped(std::optional<talcite::Promise<void>>& one) {
    if (one) one->cancel();

    one.reset();
}

}
