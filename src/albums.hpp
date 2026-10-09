#pragma once

#include <filesystem>
#include <optional>
#include <vector>

#include "twa/codecs.hpp"
#include "twa/plan.hpp"

namespace twa::shelf {

// Plan półki z muzyką: album w korzeniu albo pod katalogiem wykonawcy jest pozycją, utwór luzem —
// pozycją nieznaną.
[[nodiscard]] std::vector<Placement> albums(const Library& on, const codecs::Readers& readers);

// Album wrzucany z zewnątrz: rozpoznanie, utwory i wątpliwości tak, jakby katalog leżał w korzeniu
// półki; pusto, gdy katalog albumem nie jest.
[[nodiscard]] std::optional<Placement> dropped_album(const std::filesystem::path& folder, const Library& on,
                                                     const codecs::Readers& readers);

// Album pod tożsamością `album`: miejsce z układu i kroki z utworów, które pozycja niesie — w półce
// przejazdy, spoza niej przyniesienia.
[[nodiscard]] Placement arranged(const Library& on, Placement given, const Identity& album);

}
