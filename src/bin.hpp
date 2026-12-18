#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/node.hpp"
#include "tal/port.hpp"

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

class Bin : public tal::Node {
public:
    enum class Takes { entries, reviewed };

    explicit Bin(Takes taking = Takes::entries);

    [[nodiscard]] bool throwable(const tal::Carried* load) const;

    void show_drop(const std::shared_ptr<tal::Carried>& load);

    [[nodiscard]] std::shared_ptr<tal::Carried> carried() const { return load_.lock(); }

    [[nodiscard]] std::string words() const;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    Takes takes_;
    std::weak_ptr<tal::Carried> load_;
    tal::Hooks hooks_;
};

}
