#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/port.hpp"
#include "tal/workspace.hpp"

namespace twa {

struct EntriesThrown : tal::Event {
    EntriesThrown(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> chosen) : files(std::move(given)), entries(std::move(chosen)) {}

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
};

struct ReviewedThrown : tal::Event {
    explicit ReviewedThrown(std::size_t given) : item(given) {}

    std::size_t item;
};

class Bin : public tal::workspace::Bin {
public:
    enum class Takes { entries, reviewed };

    explicit Bin(Takes taking = Takes::entries);

protected:
    [[nodiscard]] std::optional<tal::workspace::Throwing> throwing(const tal::Carried& load) const override;

    void throw_away(const tal::Carried& load) override;

private:
    Takes takes_;
};

}
