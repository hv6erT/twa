#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/promise.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/convention.hpp"

namespace twa::shelf {

struct Placement;

inline constexpr std::size_t digests_kept = 4;

struct Sourced {
    std::vector<std::string> ids;
    std::optional<std::chrono::sys_seconds> checked{};
    std::map<std::string, std::vector<std::string>> written{};
    std::vector<std::string> posters{};
    std::map<std::string, std::string> addresses{};
};

struct Learnt {
    std::map<std::string, std::string> fields{};
    std::vector<std::string> posters{};
    std::map<std::string, std::string> addresses{};
};

[[nodiscard]] std::string scope_of(const Identity& one);

[[nodiscard]] std::string scope_of(std::optional<int> season);

class Sourcing {
public:
    [[nodiscard]] static Sourcing recalled(const std::filesystem::path& root, const codecs::Json& codec);

    [[nodiscard]] const Sourced* find(const std::vector<std::string>& ids) const;

    void checked(const std::vector<std::string>& ids, std::chrono::sys_seconds when);

    void learnt(const std::vector<std::string>& ids, const Learnt& what);

    [[nodiscard]] bool empty() const { return records_.empty(); }

    [[nodiscard]] talcite::Promise<void> kept(const std::filesystem::path& root, const codecs::Json& codec) const;

private:
    [[nodiscard]] Sourced& record(const std::vector<std::string>& ids);

    std::vector<Sourced> records_;
};

[[nodiscard]] bool fresh(const Sourced* one, std::chrono::days period, std::chrono::sys_seconds now);

[[nodiscard]] std::vector<std::string> keys_of(const Placement& one);

[[nodiscard]] std::string digest_of(const Value& one);

[[nodiscard]] std::string digest_of(const talcite::Bytes& one);

[[nodiscard]] std::map<std::string, std::string> sourced_in(const talcite::Bytes& nfo, const std::vector<Card>& cards, Layout layout,
                                                            const codecs::Xml& codec);

[[nodiscard]] bool ours(const Sourced* one, std::string_view scope, Trait trait, const Value& value);

[[nodiscard]] bool ours(const Sourced* one, const talcite::Bytes& poster);

struct Changed {
    bool adds = false;
    std::map<std::string, std::vector<Trait>> replaced{};
};

[[nodiscard]] Changed changed_in(const talcite::Bytes& nfo, const std::vector<Card>& cards, const Sourced* record, Layout layout,
                                 const codecs::Xml& codec);

}
