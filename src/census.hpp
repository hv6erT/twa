#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "talcite/meta.hpp"
#include "twa/card.hpp"
#include "twa/clash.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

struct Pictures {
    std::size_t looked = 0;
    std::size_t total = 0;
    std::map<std::string, std::size_t> rungs;
    std::size_t pq = 0;
    std::size_t hlg = 0;
    std::map<std::string, std::size_t> aspects;
    std::chrono::milliseconds lasting{};

    friend bool operator==(const Pictures&, const Pictures&) = default;
};

struct Census {
    std::map<shelf::Kind, std::size_t> kinds;
    std::size_t items = 0;
    std::size_t seasons = 0;
    std::size_t nfo = 0;
    std::size_t posters = 0;
    std::size_t identified = 0;
    std::map<int, std::size_t> decades;
    std::map<shelf::Kind, std::uintmax_t> bytes;
    std::map<shelf::Kind, std::size_t> sized;
    std::map<shelf::Verdict, std::size_t> verdicts;
    std::optional<std::size_t> entries;
    std::optional<std::chrono::sys_seconds> last;
    std::optional<shelf::Cause> last_cause;
    Pictures pictures;
    bool listed = false;

    friend bool operator==(const Census&, const Census&) = default;
};

[[nodiscard]] std::string aspect_of(std::uint32_t wide, std::uint32_t high);

void counted(Pictures& into, const shelf::Look& one);

void counted(Census& into, const shelf::Item& one);

void counted(Census& into, const std::vector<shelf::Episode>& series);

void counted(Census& into, const shelf::Look& one, shelf::Kind kind);

void counted(Census& into, const std::vector<shelf::Entry>& history);

}
