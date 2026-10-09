#pragma once

#include <filesystem>

namespace twa::shelf {

// Czy ścieżka względna wobec korzenia biblioteki leży w katalogu twa — w koszu, w historii.
[[nodiscard]] bool inside_den(const std::filesystem::path& relative);

// Czy ścieżka względna leży w `.twa/incoming` — tam plakaty czekają na sprawdzenie przed biblioteką.
[[nodiscard]] bool inside_incoming(const std::filesystem::path& relative);

// Katalog `incoming` biblioteki, względnie wobec korzenia.
[[nodiscard]] std::filesystem::path incoming();

}
