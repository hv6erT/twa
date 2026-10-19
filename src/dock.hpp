#pragma once

#include "talcite/node.hpp"
#include "talcite/view.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

[[nodiscard]] int docked(const Store& settings, int screen);

class Dock : public talcite::ui::Node {
public:
    explicit Dock(const Store& settings);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    const Store& settings_;
};

}
