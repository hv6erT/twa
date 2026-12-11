#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "tal/meta.hpp"

namespace twa {

enum class MemoryLayout { days, months, events, kept };

struct Moment {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    bool timed = false;
    std::optional<int> offset{};

    friend bool operator==(const Moment&, const Moment&) = default;

    friend auto operator<=>(const Moment&, const Moment&) = default;
};

enum class Whence { metadata, sidecar, recording, takeout, name, file, given };

struct Witnesses {
    std::optional<Moment> metadata{};
    std::optional<Moment> sidecar{};
    std::optional<Moment> recorded{};
    std::optional<Moment> takeout{};
    std::optional<Moment> named{};
    std::optional<Moment> modified{};

    friend bool operator==(const Witnesses&, const Witnesses&) = default;
};

struct Taken {
    Moment at{};
    Whence whence = Whence::name;

    friend bool operator==(const Taken&, const Taken&) = default;
};

[[nodiscard]] bool photo(std::string_view name);

[[nodiscard]] bool recording(std::string_view name);

[[nodiscard]] std::optional<Moment> moment_named(std::string_view stem);

[[nodiscard]] std::optional<Moment> moment_written(std::string_view text);

[[nodiscard]] Moment moment_at(std::chrono::system_clock::time_point at, int offset);

[[nodiscard]] std::optional<std::int64_t> takeout_taken(std::string_view text);

[[nodiscard]] std::string moment_text(const Moment& at);

[[nodiscard]] std::string memory_named(std::string_view stem, std::string_view extension, const Moment& at);

[[nodiscard]] std::string memory_folder(const Moment& at, MemoryLayout layout, std::string_view event);

[[nodiscard]] bool companion_of(std::string_view companion, std::string_view memory);

[[nodiscard]] std::string companion_named(std::string_view companion, std::string_view was, std::string_view now);

[[nodiscard]] int system_offset(std::chrono::system_clock::time_point at);

[[nodiscard]] Moment moment_local(std::chrono::system_clock::time_point at);

[[nodiscard]] Witnesses witnesses_local(const tal::meta::Description& told, std::string_view stem);

[[nodiscard]] std::optional<Taken> taken_from(const Witnesses& said);

[[nodiscard]] bool dates_differ(const Witnesses& said, const Taken& taken);

[[nodiscard]] std::int64_t seconds_between(const Moment& from, const Moment& to);

[[nodiscard]] Moment moment_shifted(const Moment& at, std::int64_t seconds);

[[nodiscard]] std::optional<Moment> moment_typed(std::string_view text);

[[nodiscard]] std::string memory_placed(std::string_view now, const Moment& at, MemoryLayout layout, bool dated_names, const std::optional<std::string>& event = std::nullopt);

}
