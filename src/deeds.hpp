#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>

#include "talcite/promise.hpp"
#include "twa/history.hpp"

namespace twa::shelf {

[[nodiscard]] talcite::Promise<Inventory> pieces_at(std::filesystem::path where);

[[nodiscard]] bool same_pieces(const Inventory& one, const Inventory& two);

class Logbook {
public:
    [[nodiscard]] static talcite::Promise<std::shared_ptr<Logbook>> opened(History history, Cause cause, std::size_t placements);

    [[nodiscard]] talcite::Promise<std::optional<Address>> intended(std::size_t placement, Step intent);

    [[nodiscard]] talcite::Promise<void> done(std::optional<Address> at, Step made);

    [[nodiscard]] talcite::Promise<void> missed(std::optional<Address> at, Missed why);

    [[nodiscard]] talcite::Promise<void> closed(Ended how);

private:
    std::optional<History::Writing> writing_;
    std::set<std::size_t> started_;
};

}
