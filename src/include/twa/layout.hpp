#pragma once

#include "talcite/node.hpp"
#include "talcite/view.hpp"

namespace twa::ui {

class BottomColumn : public talcite::ui::Node {
public:
    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;
};

class Tray : public talcite::ui::Node {
public:
    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;
};

class Strip : public talcite::ui::Node {
public:
    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;
};

}
