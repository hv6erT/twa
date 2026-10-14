#pragma once

#include <cstddef>
#include <vector>

#include "talcite/diff.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

[[nodiscard]] std::vector<std::size_t> bounds(const shelf::Entry& one);

class Recorded {
public:
    explicit Recorded(const shelf::Entry& entry);

    [[nodiscard]] std::size_t size() const;

    [[nodiscard]] const shelf::Seen* seen(std::size_t item) const;

    [[nodiscard]] shelf::Placement placement(std::size_t item) const;

    [[nodiscard]] std::vector<talcite::ui::DiffRow> files(std::size_t item) const;

private:
    const shelf::Entry* entry_;
    std::vector<std::size_t> starts_;
};

}
