#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/promise.hpp"

namespace twa::archives {

struct Way {
    std::filesystem::path file;
    std::filesystem::path inner;
};

[[nodiscard]] std::string named(talcite::archive::Format format);

[[nodiscard]] std::string refused(talcite::archive::Refusal why);

[[nodiscard]] std::size_t files(const talcite::archive::Archive& archive);

[[nodiscard]] std::string stated(const talcite::archive::Archive& archive);

[[nodiscard]] std::filesystem::path apart(const std::filesystem::path& file);

[[nodiscard]] std::vector<std::filesystem::path> through(const std::filesystem::path& where);

[[nodiscard]] talcite::Promise<std::optional<Way>> way_to(std::filesystem::path where);

[[nodiscard]] std::filesystem::path inner_of(const std::filesystem::path& file, const std::filesystem::path& where);

[[nodiscard]] std::optional<std::filesystem::path> packed_in(const talcite::archive::Archive& archive, const std::filesystem::path& inner);

[[nodiscard]] std::filesystem::path nearest(const talcite::archive::Archive& archive, std::filesystem::path inner);

}
