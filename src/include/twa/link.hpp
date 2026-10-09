#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "talcite/child.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"

namespace twa::share {

struct Answer {
    std::optional<talcite::json::Value> ok;
    std::string error;
};

class Link {
public:
    struct Held;

    Link() = default;

    [[nodiscard]] static talcite::Promise<std::optional<Link>> reached(std::filesystem::path runtime, codecs::Json json);

    [[nodiscard]] static talcite::Promise<Link> summoned(std::filesystem::path runtime, codecs::Json json,
                                                         talcite::Command daemon, std::chrono::milliseconds patience);

    [[nodiscard]] bool held() const { return held_ != nullptr; }

    [[nodiscard]] talcite::Promise<Answer> asked(std::string ask, talcite::json::Object with = {}) const;

    [[nodiscard]] talcite::Promise<talcite::json::Value> told() const;

    void close();

private:
    explicit Link(std::shared_ptr<Held> held) : held_(std::move(held)) {}

    std::shared_ptr<Held> held_;
};

}
