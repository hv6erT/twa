#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/promise.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"

namespace twa::shelf {

struct Recalled {
    std::string name;
    std::chrono::sys_seconds modified{};
    std::uintmax_t size = 0;
    Identity identity;

    friend bool operator==(const Recalled&, const Recalled&) = default;
};

struct Noted {
    std::filesystem::path folder;
    std::uintmax_t size = 0;
    std::int64_t written = 0;
    talcite::Bytes bytes;

    friend bool operator==(const Noted&, const Noted&) = default;
};

struct Recall {
    std::map<std::filesystem::path, std::vector<Recalled>> rows;
    std::map<std::filesystem::path, Noted> notes;

    friend bool operator==(const Recall&, const Recall&) = default;
};

[[nodiscard]] std::filesystem::path recall_file(const std::filesystem::path& folder, const std::filesystem::path& root);

[[nodiscard]] Recall read_recall(const std::filesystem::path& file, const codecs::Json& codec);

[[nodiscard]] talcite::Promise<void> written_recall(std::filesystem::path file, std::shared_ptr<const Recall> kept, codecs::Json codec);

[[nodiscard]] std::optional<talcite::Bytes> recalled_bytes(const std::filesystem::path& file, const std::filesystem::path& root,
                                                          const Recall* kept);

[[nodiscard]] const Noted* noted_in(const Recall& kept, const std::filesystem::path& file, std::uintmax_t size, std::int64_t written);

}
