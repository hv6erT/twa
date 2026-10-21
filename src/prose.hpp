#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include "talcite/promise.hpp"

namespace twa::ui {

enum class Coding : std::uint8_t { ascii, utf8, utf16le, utf16be, eight };

inline constexpr std::size_t most_length = 4096;

struct Measure {
    std::uint64_t longest = 0;
    std::uint64_t longest_at = 0;
    std::vector<std::uint64_t> lengths = std::vector<std::uint64_t>(most_length + 1, 0);

    friend bool operator==(const Measure&, const Measure&) = default;
};

struct Prose {
    Coding coding = Coding::ascii;
    bool marked = false;
    std::uint64_t bytes = 0;
    std::uint64_t lines = 0;
    std::uint64_t empty = 0;
    std::uint64_t words = 0;
    std::uint64_t characters = 0;
    std::uint64_t foreign = 0;
    std::uint64_t tabs = 0;
    std::uint64_t crlf = 0;
    std::uint64_t lf = 0;
    std::uint64_t cr = 0;
    std::optional<std::uint64_t> switched;
    bool ended = true;
    Measure measure;
    std::vector<char32_t> letters;
    bool cut = false;

    friend bool operator==(const Prose&, const Prose&) = default;
};

class Reading {
public:
    [[nodiscard]] bool fed(std::span<const std::byte> piece);

    void cut() { cut_ = true; }

    [[nodiscard]] Prose ended();

private:
    enum class Ending : std::uint8_t { none, crlf, lf, cr };

    void took(char32_t one, std::size_t size);

    void broke(Ending how);

    void counted();

    [[nodiscard]] bool unit(std::uint32_t value);

    Prose made_;
    Measure bytes_;
    bool begun_ = false;
    bool binary_ = false;
    bool invalid_ = false;
    bool pending_cr_ = false;
    bool spaced_ = true;
    bool open_ = false;
    bool cut_ = false;
    Ending first_ = Ending::none;
    std::uint64_t chars_in_line_ = 0;
    std::uint64_t bytes_in_line_ = 0;
    std::uint64_t high_bytes_ = 0;
    std::array<std::uint8_t, 4> pending_{};
    std::size_t pended_ = 0;
    std::size_t needed_ = 0;
    std::uint32_t high_unit_ = 0;
    std::optional<std::uint8_t> half_;
};

inline constexpr std::uint64_t most_read = std::uint64_t{256} << 20;

[[nodiscard]] talcite::Promise<std::optional<Prose>> prose_of(std::filesystem::path where);

}
