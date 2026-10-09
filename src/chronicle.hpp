#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "talcite/diff.hpp"
#include "twa/history.hpp"

namespace twa::ui {

// Zdanie o wpisie historii — w oknie historii i w tytule okna cofnięcia.
[[nodiscard]] std::string told(const shelf::Entry& one);

// Liczba pozycji wpisu: z granic pozycji, a we wpisie sprzed nich — z kroków.
[[nodiscard]] std::size_t counted(const shelf::Entry& one);

// Kroki wpisu jako kawałki widoku różnic, po jednym na pozycję.
[[nodiscard]] std::vector<talcite::ui::DiffHunk> hunked(const shelf::Entry& one);

}
