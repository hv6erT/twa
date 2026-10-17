#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/http.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/source.hpp"

namespace twa::sources::kit {

struct Pace {
    std::size_t together = 4;
    int attempts = 6;
    std::chrono::milliseconds pause{1000};
    std::chrono::milliseconds spacing{0};
};

class Queue {
public:
    Queue(talcite::Seam<shelf::Fetcher> fetcher, Pace pace);

    [[nodiscard]] talcite::Promise<talcite::net::Response> pulled(talcite::net::Request request);

private:
    struct Held;

    std::shared_ptr<Held> kept_;
};

[[nodiscard]] shelf::SourceTrouble broken(const std::string& said);

[[nodiscard]] shelf::SourceTrouble answered(std::string_view source, int status);

[[nodiscard]] talcite::net::Request requested(std::string_view host, std::string target);

[[nodiscard]] talcite::net::Request posted(std::string_view host, std::string target, talcite::Bytes body);

[[nodiscard]] std::string encoded(std::string_view text);

[[nodiscard]] const std::string* text_of(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] std::optional<std::int64_t> number_of(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] std::vector<std::string> texts(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] std::string unmarked(std::string_view given);

[[nodiscard]] std::optional<std::chrono::year_month_day> dated(const std::string* text);

[[nodiscard]] const std::string* known_as(const shelf::Card& one, std::string_view key);

[[nodiscard]] std::optional<std::string> numeral(std::string_view text);

}
