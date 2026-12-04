#pragma once

#include <memory>
#include <string>
#include <vector>

#include "tal/geometry.hpp"
#include "tal/node.hpp"

#include "sheet.hpp"

namespace twa {

class ChipFlow : public tal::Node {
public:
    ChipFlow();

    void set(const std::vector<SheetChip>& chips);

    [[nodiscard]] std::vector<std::string> texts() const;

    [[nodiscard]] std::vector<bool> lit() const;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

private:
    [[nodiscard]] std::vector<tal::Area> spread(int wide) const;

    std::vector<std::shared_ptr<tal::Node>> gone_;
};

}
