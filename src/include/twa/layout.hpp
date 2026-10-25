#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/grid.hpp"
#include "talcite/node.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"
#include "talcite/view.hpp"

namespace twa::ui {

class Hint : public talcite::ui::Span {
public:
    explicit Hint(std::string text);
};

class HintStatus : public talcite::ui::Status {
public:
    explicit HintStatus(std::string text = {});
};

[[nodiscard]] std::shared_ptr<talcite::ui::GridRow> ranked(std::vector<std::shared_ptr<talcite::ui::Node>> cells);

[[nodiscard]] std::shared_ptr<talcite::ui::Across> spanning(std::shared_ptr<talcite::ui::Node> inside);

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
