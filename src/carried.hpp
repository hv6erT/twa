#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "card.hpp"

namespace twa {

using tal::workspace::Carriage;
using tal::workspace::CardCarried;
using tal::workspace::CardLanded;

class FolderCard;
class IntakeForm;

struct EntriesCarried : Carriage {
    EntriesCarried(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> chosen, std::weak_ptr<FolderCard> taken_from)
        : files(std::move(given)), entries(std::move(chosen)), from(std::move(taken_from)) {}

    void land(bool taken) override;

    [[nodiscard]] std::string what() const override;

    [[nodiscard]] bool fit(const tal::Path& folder) const;

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    std::weak_ptr<FolderCard> from;
};

struct EntriesLanded : tal::Event {};

struct Delivered : tal::Event {
    Delivered(const EntriesCarried& load, tal::Path into, tal::Spot screen, bool linked) : files(load.files), entries(load.entries), folder(std::move(into)), at(screen), linking(linked) {}

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    tal::Path folder;
    tal::Spot at;
    bool linking;
};

[[nodiscard]] Welcome welcome_into(const tal::Path& folder);

struct ReviewedCarried : Carriage {
    ReviewedCarried(std::size_t given, std::string named, std::uint64_t sized, std::weak_ptr<IntakeForm> lifted_by)
        : item(given), name(std::move(named)), bytes(sized), by(std::move(lifted_by)) {}

    void land(bool taken) override;

    [[nodiscard]] std::string what() const override;

    std::size_t item;
    std::string name;
    std::uint64_t bytes;
    std::weak_ptr<IntakeForm> by;
};

}
