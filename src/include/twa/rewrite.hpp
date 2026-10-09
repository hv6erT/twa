#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include "talcite/bytes.hpp"
#include "talcite/promise.hpp"

namespace twa {

class Rewrite {
public:
    enum class Way : std::uint8_t { safe, automatic, direct };

    [[nodiscard]] static Way way_of(std::string_view said);

    Rewrite(std::filesystem::path where, Way way, std::optional<std::filesystem::perms> rights = {});

    [[nodiscard]] talcite::Promise<void> open() const;

    [[nodiscard]] talcite::Promise<void> write(talcite::Bytes what) const;

    [[nodiscard]] talcite::Promise<void> seal() const;

    void drop() const;

    [[nodiscard]] bool direct() const;

private:
    struct Held;

    std::shared_ptr<Held> kept_;
};

}
