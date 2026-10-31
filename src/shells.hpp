#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "talcite/child.hpp"
#include "talcite/promise.hpp"

namespace twa::ui {

enum class Dialect : std::uint8_t { bash, zsh, fish, powershell, cmd, other };

struct Shell {
    Dialect dialect = Dialect::other;
    talcite::Command command;
    std::filesystem::path den;
    std::filesystem::path going;
};

[[nodiscard]] Dialect dialect_of(const std::filesystem::path& program);

[[nodiscard]] std::filesystem::path searched(const std::string& name);

[[nodiscard]] std::filesystem::path programs_folder();

[[nodiscard]] talcite::Promise<Shell> prepared(std::string chosen, std::filesystem::path where);

[[nodiscard]] bool integrated(Dialect dialect);

[[nodiscard]] std::string stepping(Dialect dialect);

[[nodiscard]] std::string changing(Dialect dialect, const std::filesystem::path& where);

[[nodiscard]] bool invokable(const talcite::Command& what);

[[nodiscard]] std::string invoked(Dialect dialect, const talcite::Command& what);

[[nodiscard]] bool steerable(const std::filesystem::path& where);

[[nodiscard]] talcite::Promise<void> aimed(std::filesystem::path going, std::filesystem::path where);

[[nodiscard]] talcite::Promise<void> dismissed(std::filesystem::path den);

}
