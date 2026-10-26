#pragma once

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

namespace twa::share {

enum class Alphabet : std::uint8_t { mixed, letters, digits };

enum class State : std::uint8_t { active, paused, revoked, expired, exhausted, stalled };

enum class Verdict : std::uint8_t { granted, paused, revoked, expired, exhausted, stalled, crowded };

struct Key {
    std::string label;
    std::string word;

    friend bool operator==(const Key&, const Key&) = default;
};

struct Limits {
    std::optional<std::chrono::sys_seconds> until;
    std::optional<std::uint64_t> files;
    std::optional<std::uint64_t> bytes;
    std::optional<std::uint32_t> persons = 1;
    std::optional<std::uint64_t> speed;

    friend bool operator==(const Limits&, const Limits&) = default;
};

struct Begun {
    std::string who;
    std::string what;

    friend auto operator<=>(const Begun&, const Begun&) = default;
};

struct Use {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::vector<std::string> persons;
    std::uint32_t failures = 0;
    std::optional<std::chrono::sys_seconds> failed;
    std::set<Begun> begun;
    std::set<std::string> befriended;

    friend bool operator==(const Use&, const Use&) = default;
};

struct Note {
    std::chrono::sys_seconds when{};
    std::string who;
    std::string what;

    friend bool operator==(const Note&, const Note&) = default;
};

struct Proposal {
    std::string name;
    std::vector<std::filesystem::path> scope;
    std::vector<shelf::Media> media;
    Limits limits;
    Alphabet alphabet = Alphabet::mixed;
    bool friendship = false;

    friend bool operator==(const Proposal&, const Proposal&) = default;
};

struct Invitation {
    std::string id;
    std::string name;
    std::vector<std::filesystem::path> scope;
    std::vector<shelf::Media> media;
    std::chrono::sys_seconds made{};
    Limits limits;
    Use use;
    bool paused = false;
    bool revoked = false;
    Alphabet alphabet = Alphabet::mixed;
    Key key;
    std::vector<Note> log;
    bool friendship = false;

    friend bool operator==(const Invitation&, const Invitation&) = default;
};

[[nodiscard]] std::vector<shelf::Media> usual_media();

[[nodiscard]] std::string media_of(const std::vector<shelf::Media>& media);

[[nodiscard]] std::vector<shelf::Media> media_from(std::string_view media);

[[nodiscard]] Key coined(Alphabet alphabet, const std::set<std::string>& taken);

[[nodiscard]] std::string spelled(const Key& key);

[[nodiscard]] std::optional<Key> heard(std::string_view said);

[[nodiscard]] Invitation fresh(Proposal proposal, const std::vector<Invitation>& others, std::chrono::sys_seconds now);

[[nodiscard]] State state(const Invitation& one, std::chrono::sys_seconds now);

[[nodiscard]] Verdict admitted(const Invitation& one, std::string_view person, std::chrono::sys_seconds now);

[[nodiscard]] bool fits(const Invitation& one, const std::filesystem::path& file, std::uint64_t size);

void charged(Invitation& one, std::string_view person, std::uint64_t files, std::uint64_t bytes);

void started(Invitation& one, std::string_view person, const std::filesystem::path& file);

[[nodiscard]] bool resumed(const Invitation& one, std::string_view person, const std::filesystem::path& file);

void closed_out(Invitation& one, std::chrono::sys_seconds now);

[[nodiscard]] Verdict continued(const Invitation& one, std::string_view person, std::chrono::sys_seconds now,
                                const std::filesystem::path* file);

void failed(Invitation& one, std::chrono::sys_seconds now);

void noted(Invitation& one, std::chrono::sys_seconds when, std::string who, std::string what);

[[nodiscard]] talcite::json::Value described(const Invitation& one);

[[nodiscard]] talcite::json::Value summarized(const Invitation& one);

[[nodiscard]] talcite::json::Value logged(const Invitation& one, std::size_t from);

[[nodiscard]] std::optional<Invitation> understood(const talcite::json::Value& one);

[[nodiscard]] talcite::json::Value described(const Proposal& one);

[[nodiscard]] std::optional<Proposal> proposed(const talcite::json::Value& one);

[[nodiscard]] std::string_view named(State one);

[[nodiscard]] talcite::Promise<std::vector<Invitation>> recalled(std::filesystem::path folder, codecs::Json json);

[[nodiscard]] talcite::Promise<void> kept(std::filesystem::path folder, codecs::Json json,
                                          std::vector<Invitation> these);

[[nodiscard]] talcite::Promise<std::optional<std::uint16_t>> recalled_port(std::filesystem::path folder,
                                                                           codecs::Json json);

[[nodiscard]] talcite::Promise<void> kept_port(std::filesystem::path folder, codecs::Json json, std::uint16_t port);

}
