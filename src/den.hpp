#pragma once

#include <filesystem>

namespace twa::shelf {

[[nodiscard]] bool inside_den(const std::filesystem::path& relative);

[[nodiscard]] bool inside_incoming(const std::filesystem::path& relative);

[[nodiscard]] std::filesystem::path incoming();

}
