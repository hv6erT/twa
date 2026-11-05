#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

class Question;

enum class Sweeping : std::uint8_t { automatic, asking, off };

[[nodiscard]] Sweeping sweeping_of(const Settings& settings);

struct Swept {
    std::vector<std::filesystem::path> infected;
    std::size_t files = 0;
    std::size_t unanswered = 0;
};

[[nodiscard]] talcite::Promise<Swept> swept(std::vector<std::filesystem::path> roots, std::string source);

[[nodiscard]] std::string flagged(const std::vector<std::filesystem::path>& infected);

[[nodiscard]] std::string unanswered(const Swept& got);

[[nodiscard]] std::shared_ptr<Question> sweep_asked(std::size_t many);

[[nodiscard]] bool holds(const std::filesystem::path& root, const std::vector<std::filesystem::path>& files);

}
