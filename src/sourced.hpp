#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"

namespace twa::shelf {

struct Placement;

struct Sourced {
    std::vector<std::string> ids;
    std::optional<std::chrono::sys_seconds> checked{};
};

class Sourcing {
public:
    [[nodiscard]] static Sourcing recalled(const std::filesystem::path& root, const codecs::Json& codec);

    [[nodiscard]] const Sourced* find(const std::vector<std::string>& ids) const;

    void checked(const std::vector<std::string>& ids, std::chrono::sys_seconds when);

    [[nodiscard]] bool empty() const { return records_.empty(); }

    [[nodiscard]] talcite::Promise<void> kept(const std::filesystem::path& root, const codecs::Json& codec) const;

private:
    std::vector<Sourced> records_;
};

[[nodiscard]] bool fresh(const Sourced* one, std::chrono::days period, std::chrono::sys_seconds now);

[[nodiscard]] std::vector<std::string> keys_of(const Placement& one);

}
