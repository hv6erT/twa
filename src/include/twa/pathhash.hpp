#pragma once

#include <cstddef>
#include <filesystem>

namespace twa {

struct PathHash {
    std::size_t operator()(const std::filesystem::path& one) const { return std::filesystem::hash_value(one); }
};

struct PathPointerHash {
    std::size_t operator()(const std::filesystem::path* one) const { return std::filesystem::hash_value(*one); }
};

struct PathPointerEqual {
    bool operator()(const std::filesystem::path* one, const std::filesystem::path* two) const { return *one == *two; }
};

}
