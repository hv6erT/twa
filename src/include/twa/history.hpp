#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

namespace twa::shelf {

enum class Noticed : std::uint8_t { appeared, vanished, altered };

struct Made {
    std::filesystem::path at;

    friend bool operator==(const Made&, const Made&) = default;
};

struct Trace {
    std::uintmax_t size = 0;
    std::chrono::sys_seconds changed{};

    friend bool operator==(const Trace&, const Trace&) = default;
};

struct Moved {
    std::filesystem::path from;
    std::filesystem::path to;
    std::optional<Trace> trace{};

    friend bool operator==(const Moved&, const Moved&) = default;
};

struct Wrote {
    std::filesystem::path at;
    bool fresh = true;
    std::optional<Trace> trace{};

    friend bool operator==(const Wrote&, const Wrote&) = default;
};

struct Trashed {
    std::filesystem::path from;

    friend bool operator==(const Trashed&, const Trashed&) = default;
};

struct Seen {
    Noticed how = Noticed::appeared;
    std::filesystem::path at;

    friend bool operator==(const Seen&, const Seen&) = default;
};

struct Brought {
    std::filesystem::path origin;
    std::filesystem::path at;
    bool moved = false;
    std::optional<Trace> trace{};

    friend bool operator==(const Brought&, const Brought&) = default;
};

using Step = std::variant<Made, Moved, Wrote, Trashed, Seen, Brought>;

enum class Cause : std::uint8_t { tidy, undo, redo, drop, outside, sync };

enum class Amiss : std::uint8_t { taken, gone, refused };

struct Missed {
    std::filesystem::path at;
    Amiss why = Amiss::refused;

    friend bool operator==(const Missed&, const Missed&) = default;
};

struct Entry {
    std::uint64_t number = 0;
    std::chrono::sys_seconds when{};
    Cause cause = Cause::tidy;
    std::vector<Step> steps;
    std::vector<Missed> missed;
    std::optional<std::uint64_t> reverts;
    bool finished = false;
    std::vector<std::size_t> starts;

    friend bool operator==(const Entry&, const Entry&) = default;
};

struct Piece {
    std::filesystem::path at;
    std::uintmax_t size = 0;
    std::chrono::sys_seconds changed{};
    bool folder = false;

    friend bool operator==(const Piece&, const Piece&) = default;
};

using Inventory = std::vector<Piece>;

class History {
public:
    History(std::filesystem::path root, codecs::Json codec);

    [[nodiscard]] const std::filesystem::path& root() const;

    [[nodiscard]] talcite::Promise<std::vector<Entry>> entries() const;

    [[nodiscard]] talcite::Promise<Entry> begun(Cause cause);

    [[nodiscard]] talcite::Promise<void> noted(Entry entry);

    [[nodiscard]] talcite::Promise<std::optional<Entry>> noticed();

    [[nodiscard]] talcite::Promise<void> inventoried();

    [[nodiscard]] std::filesystem::path kept(const Entry& entry, const std::filesystem::path& at) const;

    [[nodiscard]] std::filesystem::path trash(const Entry& entry, const std::filesystem::path& at) const;

    [[nodiscard]] talcite::Promise<std::size_t> swept(std::chrono::days keep);

private:
    struct Held;

    std::shared_ptr<Held> kept_;
};

[[nodiscard]] talcite::Promise<std::optional<Library>> found(std::filesystem::path where, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> founded(Library made, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> forgotten(std::filesystem::path root, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> migrated(std::vector<Library> known, codecs::Json codec);

}
