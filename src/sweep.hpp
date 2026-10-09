#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

// Skan przychodzących plików programem antywirusowym systemu (S2e): sam, po pytaniu albo wcale.
enum class Sweeping : std::uint8_t { automatic, asking, off };

[[nodiscard]] Sweeping sweeping_of(const Settings& settings);

// Wynik skanu plików pod korzeniami: które uznano za groźne i ile zostało bez odpowiedzi (nie ma
// programu antywirusowego albo nie umiał powiedzieć).
struct Swept {
    std::vector<std::filesystem::path> infected;
    std::size_t files = 0;
    std::size_t unanswered = 0;
};

[[nodiscard]] talcite::Promise<Swept> swept(std::vector<std::filesystem::path> roots, std::string source);

// Zdanie dla człowieka: które pliki program antywirusowy uznał za groźne.
[[nodiscard]] std::string flagged(const std::vector<std::filesystem::path>& infected);

// Korzeń, pod którym (albo którym) leży któryś z plików.
[[nodiscard]] bool holds(const std::filesystem::path& root, const std::vector<std::filesystem::path>& files);

}
