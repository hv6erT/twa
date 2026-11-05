#pragma once

#include "talcite/node.hpp"
#include "talcite/snapshot.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

[[nodiscard]] int docked(const Store& settings, int screen);

class Dock : public talcite::ui::Node {
public:
    explicit Dock(const Store& settings);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

private:
    const Store& settings_;
};

}
