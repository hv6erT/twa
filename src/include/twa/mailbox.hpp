#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

namespace twa::mail {

enum class Kind : std::uint8_t { sending, receiving, both };

enum class Mode : std::uint8_t { own, asking, manual };

enum class Side : std::uint8_t { here, there };

enum class Change : std::uint8_t { fresh, altered, removed, clash };

struct Mailbox {
    std::string name;
    std::filesystem::path here;
    std::filesystem::path there;
    Kind kind = Kind::sending;
    Mode mode = Mode::asking;
    std::vector<shelf::Media> media{};
    bool moving = false;
    std::string far{};

    friend bool operator==(const Mailbox&, const Mailbox&) = default;
};

struct Stamp {
    std::uintmax_t size = 0;
    std::chrono::sys_seconds changed{};

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

struct Record {
    std::filesystem::path at;
    std::optional<Stamp> here;
    std::optional<Stamp> there;

    friend bool operator==(const Record&, const Record&) = default;
};

struct Ledger {
    std::filesystem::path here;
    std::filesystem::path there;
    std::vector<Record> records;

    friend bool operator==(const Ledger&, const Ledger&) = default;
};

struct Found {
    Stamp stamp;
    bool runnable = false;

    friend bool operator==(const Found&, const Found&) = default;
};

using Listing = std::map<std::filesystem::path, Found>;

struct Difference {
    std::filesystem::path at;
    Change change = Change::fresh;
    Side from = Side::here;
    std::optional<Stamp> here;
    std::optional<Stamp> there;
    bool risky = false;

    friend bool operator==(const Difference&, const Difference&) = default;
};

struct Survey {
    Mailbox box;
    std::optional<shelf::Library> library;
    Ledger ledger;
    Listing here;
    Listing there;
    std::vector<Difference> differences;
};

struct Choice {
    std::filesystem::path at;
    Side from = Side::here;

    friend bool operator==(const Choice&, const Choice&) = default;
};

struct Post {
    std::filesystem::path folder;
    std::vector<shelf::Library> shelves;
    codecs::Json json;
    std::chrono::days keep{0};
};

struct Delivery {
    std::vector<shelf::Entry> entries;
    Ledger ledger;
    std::size_t missed = 0;
};

[[nodiscard]] std::string_view word(Kind one);

[[nodiscard]] std::optional<Kind> kind_named(std::string_view said);

[[nodiscard]] std::string_view word(Mode one);

[[nodiscard]] std::vector<Mailbox> mailboxes(const Settings& settings);

[[nodiscard]] Post post_of(const Settings& settings);

void set_mailboxes(Settings& settings, const std::vector<Mailbox>& these);

[[nodiscard]] Mailbox fresh(std::filesystem::path here, std::filesystem::path there, Kind kind);

[[nodiscard]] std::vector<Mailbox> touching(std::span<const Mailbox> boxes, const std::filesystem::path& where);

[[nodiscard]] bool flows(Kind kind, Side from);

[[nodiscard]] bool risky(const std::filesystem::path& file, bool executable);

[[nodiscard]] Survey compared(const Mailbox& box, Ledger ledger, Listing here, Listing there);

[[nodiscard]] std::vector<Choice> unasked(const Survey& survey);

[[nodiscard]] std::vector<Choice> offered(const Survey& survey);

[[nodiscard]] std::vector<std::filesystem::path> items(const Survey& survey);

[[nodiscard]] std::vector<shelf::Plan> planned(const Survey& survey, std::span<const Choice> choices,
                                               std::span<const shelf::Library> shelves);

[[nodiscard]] Ledger advanced(const Survey& survey, std::span<const Choice> choices, const Listing& here,
                              const Listing& there);

[[nodiscard]] Ledger received(const Survey& survey, const shelf::Entry& entry);

[[nodiscard]] talcite::Promise<Listing> listed(std::filesystem::path root, std::vector<shelf::Media> media);

[[nodiscard]] talcite::Promise<Ledger> recalled(Post post, Mailbox box);

[[nodiscard]] talcite::Promise<void> kept(Post post, Mailbox box, Ledger ledger);

[[nodiscard]] talcite::Promise<void> forgotten(Post post, Mailbox box);

[[nodiscard]] talcite::Promise<Post> shelved(Post post, Mailbox box);

[[nodiscard]] talcite::Promise<Survey> surveyed(Post post, Mailbox box);

[[nodiscard]] talcite::Promise<Delivery> delivered(Post post, Survey survey, std::vector<Choice> choices,
                                                   std::shared_ptr<shelf::Tally> tally = {}, std::optional<Listing> remote = {});

}
