#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"

namespace twa::share {

enum class Bond : std::uint8_t { asking, agreed, refused };

enum class Span : std::uint8_t { none, near, far };

struct Friend {
    std::string id;
    std::string name;
    bool mine = false;
    Key key;
    std::vector<std::string> reaches;
    std::string person;
    std::chrono::sys_seconds made{};
    std::optional<std::chrono::sys_seconds> seen;
    talcite::Bytes secret;
    std::string refusal;
    std::string trouble;

    friend bool operator==(const Friend&, const Friend&) = default;
};

inline constexpr std::size_t friend_secret_size = 32;

inline constexpr std::size_t most_friend_reaches = 8;

[[nodiscard]] Bond bond(const Friend& one);

[[nodiscard]] std::string_view named(Bond one);

[[nodiscard]] std::string friend_id();

[[nodiscard]] bool decent_friend_id(std::string_view id);

[[nodiscard]] std::string friend_label(const std::string& id);

[[nodiscard]] talcite::Bytes friend_secret(const std::string& id, const talcite::Bytes& calling, const talcite::Bytes& answering);

[[nodiscard]] std::string fingerprint(const talcite::Bytes& key);

[[nodiscard]] Span span_of(const talcite::net::Address& given);

[[nodiscard]] std::vector<std::string> heeded(const talcite::net::Address& met, const std::vector<std::string>& said);

[[nodiscard]] std::vector<std::string> remembered(const std::vector<std::string>& before, const std::vector<std::string>& told);

[[nodiscard]] Friend asked_for(Key key, std::vector<std::string> reaches, std::string name, std::chrono::sys_seconds now);

[[nodiscard]] talcite::json::Value described(const Friend& one);

[[nodiscard]] std::optional<Friend> friend_of(const talcite::json::Value& one);

[[nodiscard]] talcite::Promise<std::vector<Friend>> recalled_friends(std::filesystem::path folder, codecs::Json json);

[[nodiscard]] talcite::Promise<void> kept_friends(std::filesystem::path folder, codecs::Json json, std::vector<Friend> these);

}
