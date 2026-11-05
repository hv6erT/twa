#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/grid.hpp"
#include "talcite/node.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"

namespace twa::ui {

class Hint : public talcite::ui::Span {
public:
    explicit Hint(std::string text);
};

class HintStatus : public talcite::ui::Status {
public:
    explicit HintStatus(std::string text = {});
};

class Secret : public talcite::ui::Span {
public:
    explicit Secret(std::string text);

    [[nodiscard]] bool shown() const { return shown_; }

    void shown(bool on) {
        if (shown_ == on) return;

        shown_ = on;

        changed();
    }

protected:
    void paint(talcite::Canvas& onto) const override;

private:
    bool shown_ = false;
};

[[nodiscard]] std::shared_ptr<talcite::ui::GridRow> ranked(std::vector<std::shared_ptr<talcite::ui::Node>> cells);

[[nodiscard]] std::shared_ptr<talcite::ui::Across> spanning(std::shared_ptr<talcite::ui::Node> inside);

class Tray : public talcite::ui::Node {
public:
    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;
};

class Strip : public talcite::ui::Node {
public:
    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    void spare(int given) {
        if (spare_ == given) return;

        spare_ = given;

        changed();
    }

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

private:
    int spare_ = 0;
};

}
