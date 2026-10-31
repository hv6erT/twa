#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "twa/settings.hpp"

namespace twa {

struct Program {
    std::string extension;
    std::string id{};
    std::string name{};
    std::string program{};

    friend bool operator==(const Program&, const Program&) = default;
};

[[nodiscard]] std::string extension_of(const std::filesystem::path& file);

[[nodiscard]] std::string extension_typed(std::string_view typed);

[[nodiscard]] std::vector<Program> programs(const Settings& settings);

void set_programs(Settings& settings, const std::vector<Program>& these);

[[nodiscard]] std::optional<Program> program_for(const Settings& settings, const std::filesystem::path& file);

void placed(std::vector<Program>& into, Program one);

void remember_program(Settings& settings, Program one);

void forget_program(Settings& settings, const std::string& extension);

}
