#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "talcite/stream.hpp"
#include "twa/codecs.hpp"

namespace twa::share {

inline constexpr std::size_t widest_frame = std::size_t{1} << 20;

[[nodiscard]] talcite::Bytes framed(const talcite::Bytes& body);

[[nodiscard]] std::optional<talcite::Bytes> unframed(talcite::Bytes& pending);

class Talk {
public:
    struct Held;

    Talk() = default;

    Talk(talcite::net::Stream stream, codecs::Json json);

    [[nodiscard]] bool held() const { return held_ != nullptr; }

    [[nodiscard]] talcite::Promise<void> said(talcite::json::Value what) const;

    [[nodiscard]] talcite::Promise<void> said(talcite::json::Value what, const talcite::json::Value& instead, std::string kind = {}) const;

    [[nodiscard]] talcite::Promise<std::optional<talcite::json::Value>> heard() const;

    [[nodiscard]] std::optional<bool> kindred() const;

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
