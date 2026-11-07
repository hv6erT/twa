#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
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
    std::filesystem::path home{};

    friend bool operator==(const Brought&, const Brought&) = default;
};

struct Returned {
    std::filesystem::path at;
    std::filesystem::path origin;
    std::filesystem::path home;
    std::optional<Trace> trace{};

    friend bool operator==(const Returned&, const Returned&) = default;
};

struct Piece {
    std::filesystem::path at;
    std::uintmax_t size = 0;
    std::chrono::sys_seconds changed{};
    bool folder = false;

    friend bool operator==(const Piece&, const Piece&) = default;
};

using Inventory = std::vector<Piece>;

struct Copied {
    std::filesystem::path origin;
    std::filesystem::path at;
    Inventory pieces{};
    bool replaced = false;

    friend bool operator==(const Copied&, const Copied&) = default;
};

struct Erased {
    std::filesystem::path at;
    std::filesystem::path origin;
    Inventory pieces{};
    bool replaced = false;

    friend bool operator==(const Erased&, const Erased&) = default;
};

enum class Facet : std::uint8_t { time, rights, attributes };

struct Altered {
    std::filesystem::path at;
    Facet facet = Facet::time;
    std::int64_t before = 0;
    std::int64_t after = 0;

    friend bool operator==(const Altered&, const Altered&) = default;
};

struct Approval {
    enum class Way : std::uint8_t { follows, stays, revoked };

    Way way = Way::follows;
    std::string source{};
    std::string id{};
    Card card{};
    bool pointed = false;

    friend bool operator==(const Approval&, const Approval&) = default;
};

struct Approved {
    std::string print;
    std::filesystem::path at;
    std::optional<Approval> before{};
    std::optional<Approval> after{};

    friend bool operator==(const Approved&, const Approved&) = default;
};

using Step = std::variant<Made, Moved, Wrote, Trashed, Seen, Brought, Approved, Returned, Copied, Erased, Altered>;

enum class Cause : std::uint8_t { tidy, undo, redo, drop, outside, sync, restore, copy, move, info };

enum class Amiss : std::uint8_t { taken, gone, refused };

struct Missed {
    std::filesystem::path at;
    Amiss why = Amiss::refused;
    std::string detail{};

    friend bool operator==(const Missed&, const Missed&) = default;
};

enum class Ended : std::uint8_t { done, aborted, cut };

struct Entry {
    std::uint64_t number = 0;
    std::chrono::sys_seconds when{};
    Cause cause = Cause::tidy;
    std::vector<Step> steps;
    std::vector<Missed> missed;
    std::optional<std::uint64_t> reverts;
    bool finished = false;
    std::vector<std::size_t> starts;
    Ended ended = Ended::done;

    friend bool operator==(const Entry&, const Entry&) = default;
};

struct Binned {
    std::uint64_t number = 0;
    std::chrono::sys_seconds when{};
    std::optional<Cause> cause{};

    friend bool operator==(const Binned&, const Binned&) = default;
};

struct Address {
    std::size_t placement = 0;
    std::size_t step = 0;

    friend auto operator<=>(const Address&, const Address&) = default;
};

enum class Often : std::uint8_t { always, daily };

[[nodiscard]] talcite::Promise<Inventory> surveyed(std::filesystem::path root);

class History {
public:
    class Writing;

    History(std::filesystem::path root, codecs::Json codec);

    [[nodiscard]] const std::filesystem::path& root() const;

    [[nodiscard]] const codecs::Json& codec() const;

    [[nodiscard]] talcite::Promise<std::vector<Entry>> entries() const;

    [[nodiscard]] talcite::Promise<std::optional<Entry>> entry(std::uint64_t number) const;

    [[nodiscard]] talcite::Promise<Writing> opened(Cause cause, std::optional<std::uint64_t> reverts,
                                                   std::vector<std::vector<Step>> planned);

    [[nodiscard]] talcite::Promise<std::vector<Entry>> recovered();

    [[nodiscard]] talcite::Promise<bool> running(std::uint64_t number) const;

    [[nodiscard]] talcite::Promise<std::optional<Entry>> noticed(Inventory now);

    [[nodiscard]] talcite::Promise<void> inventoried(Entry own);

    [[nodiscard]] std::filesystem::path kept(const Entry& entry, const std::filesystem::path& at) const;

    [[nodiscard]] std::filesystem::path trash(const Entry& entry, const std::filesystem::path& at) const;

    [[nodiscard]] talcite::Promise<std::vector<Binned>> binned() const;

    [[nodiscard]] talcite::Promise<std::size_t> swept(std::chrono::days keep, Often how = Often::always);

    [[nodiscard]] talcite::Promise<std::size_t> pruned(std::chrono::days keep);

private:
    struct Held;

    std::shared_ptr<Held> kept_;
};

class History::Writing {
public:
    struct Held;

    [[nodiscard]] const Entry& entry() const;

    [[nodiscard]] talcite::Promise<void> started(std::size_t placement);

    [[nodiscard]] talcite::Promise<void> done(Address step, Step made);

    [[nodiscard]] talcite::Promise<void> idle(Address step);

    [[nodiscard]] talcite::Promise<void> missed(Address step, Missed why);

    [[nodiscard]] talcite::Promise<Address> added(std::size_t placement, Step intent);

    [[nodiscard]] talcite::Promise<std::optional<Entry>> closed(Ended how);

private:
    friend class History;

    explicit Writing(std::shared_ptr<Held> held) : held_(std::move(held)) {}

    std::shared_ptr<Held> held_;
};

struct Den {
    enum class State : std::uint8_t { none, active, forgotten, unreadable };

    State state = State::none;
    std::optional<Library> library{};
    std::optional<std::chrono::sys_seconds> created{};
};

struct Hoard {
    std::size_t entries = 0;
    std::size_t trashed = 0;
    std::uintmax_t trash_bytes = 0;
    std::size_t kept = 0;
};

[[nodiscard]] talcite::Promise<std::optional<Library>> found(std::filesystem::path where, codecs::Json codec);

[[nodiscard]] talcite::Promise<Den> surveyed(std::filesystem::path root, codecs::Json codec);

[[nodiscard]] talcite::Promise<Hoard> hoarded(std::filesystem::path root);

[[nodiscard]] talcite::Promise<void> founded(Library made, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> forgotten(std::filesystem::path root, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> erased(std::filesystem::path root);

[[nodiscard]] talcite::Promise<std::filesystem::path> standing_after(std::filesystem::path where, std::filesystem::path root,
                                                                     std::vector<Step> steps);

}
