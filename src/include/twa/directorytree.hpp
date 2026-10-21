#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <utility>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"

namespace twa {

class DirectoryTree {
public:
    struct Child {
        std::filesystem::path where;
        bool hidden = false;
    };

    [[nodiscard]] static DirectoryTree recalled(const std::filesystem::path& file, const codecs::Json& codec);

    [[nodiscard]] talcite::Promise<void> kept(const std::filesystem::path& file, const codecs::Json& codec) const;

    void known(const std::filesystem::path& folder);

    void learnt(const std::filesystem::path& folder, const std::vector<Child>& children);

    void forgot(const std::filesystem::path& folder);

    void merged(const DirectoryTree& older);

    [[nodiscard]] bool knows(const std::filesystem::path& folder) const;

    [[nodiscard]] bool scanned(const std::filesystem::path& folder) const;

    [[nodiscard]] bool hidden(const std::filesystem::path& folder) const;

    [[nodiscard]] std::vector<std::filesystem::path> children(const std::filesystem::path& folder) const;

    [[nodiscard]] std::vector<std::filesystem::path> roots() const;

    [[nodiscard]] std::size_t size() const { return folders_.size(); }

    [[nodiscard]] std::uint64_t version() const { return version_; }

private:
    struct Folder {
        bool scanned = false;
        bool hidden = false;
    };

    void put(const std::filesystem::path& folder, Folder what);

    std::map<std::filesystem::path, Folder> folders_;
    std::uint64_t version_ = 0;
};

[[nodiscard]] bool rooted(const std::filesystem::path& folder);

}
