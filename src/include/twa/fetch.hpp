#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/wire.hpp"

namespace twa::share {

enum class Stage : std::uint8_t { waiting, paused, done, failed, cancelled };

struct Wanted {
    Shared shared;
    std::uint64_t verified = 0;

    friend bool operator==(const Wanted&, const Wanted&) = default;
};

struct Fetch {
    std::string id;
    Key key;
    std::vector<std::string> reaches;
    std::filesystem::path library;
    std::chrono::sys_seconds made{};
    std::optional<std::chrono::sys_seconds> met{};
    std::vector<Wanted> files;
    bool listed = false;
    bool paused = false;
    bool cancelled = false;
    bool done = false;
    std::string refusal;
    std::string trouble;
    std::string kin;
    std::string box;
    std::vector<std::filesystem::path> only;

    friend bool operator==(const Fetch&, const Fetch&) = default;
};

struct Glance {
    Fetch fetch;
    bool running = false;
    std::uint64_t fetched = 0;
    std::uint64_t wanted = 0;
    std::size_t files = 0;
    std::size_t got = 0;
    std::string top;
    std::size_t tops = 0;

    friend bool operator==(const Glance&, const Glance&) = default;
};

struct Fetches {
    std::string person;
    std::vector<Fetch> all;

    friend bool operator==(const Fetches&, const Fetches&) = default;
};

struct Handed {
    std::optional<Key> key;
    std::vector<std::string> reaches;

    friend bool operator==(const Handed&, const Handed&) = default;
};

[[nodiscard]] std::optional<std::vector<std::string>> reaches_of(std::string_view said);

[[nodiscard]] Handed handed(std::string_view message);

[[nodiscard]] Fetch ordered(Key key, std::vector<std::string> reaches, std::filesystem::path library,
                            std::chrono::sys_seconds now);

[[nodiscard]] Fetch pulled(std::string kin, std::string box, std::vector<std::string> reaches, std::filesystem::path here,
                          std::vector<std::filesystem::path> only, std::chrono::sys_seconds now);

[[nodiscard]] Stage stage(const Fetch& one);

[[nodiscard]] std::string_view named(Stage one);

[[nodiscard]] bool lasting(std::string_view refusal);

[[nodiscard]] std::uint64_t fetched_bytes(const Fetch& one);

[[nodiscard]] std::uint64_t wanted_bytes(const Fetch& one);

[[nodiscard]] std::filesystem::path fetching_in(const Fetch& one);

void relisted(Fetch& one, const std::vector<Shared>& forest);

void finished(Fetch& one);

[[nodiscard]] talcite::json::Value described(const Fetch& one);

[[nodiscard]] std::optional<Fetch> fetch_of(const talcite::json::Value& one);

[[nodiscard]] Glance glance(const Fetch& one, bool running);

[[nodiscard]] talcite::json::Value described(const Glance& one);

[[nodiscard]] std::optional<Glance> glance_of(const talcite::json::Value& one);

[[nodiscard]] talcite::Promise<Fetches> recalled_fetches(std::filesystem::path folder, codecs::Json json);

[[nodiscard]] talcite::Promise<void> kept_fetches(std::filesystem::path folder, codecs::Json json, Fetches these);

}
