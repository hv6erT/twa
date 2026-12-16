#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/event.hpp"
#include "tal/layout.hpp"
#include "tal/model.hpp"
#include "tal/node.hpp"
#include "tal/views.hpp"

#include "viewport.hpp"

namespace twa {

class OptionGroup : public tal::Column {
public:
    explicit OptionGroup(std::string title);

    tal::Property<std::string> title;

protected:
    void outline(tal::Canvas& box) const override;
};

struct OptionLine {
    enum class Kind { toggle, pick, choice, number, action, text };

    Kind kind = Kind::text;
    std::string name{};
    std::string value{};
    bool on = false;
    std::string tone{};

    friend bool operator==(const OptionLine&, const OptionLine&) = default;
};

struct LineChosen : tal::Event {
    explicit LineChosen(std::size_t at) : row(at) {}

    std::size_t row;
};

struct LineStepped : tal::Event {
    LineStepped(std::size_t at, int step) : row(at), by(step) {}

    std::size_t row;
    int by;
};

struct LineTyped : tal::Event {
    LineTyped(std::size_t at, long long given) : row(at), value(given) {}

    std::size_t row;
    long long value;
};

struct SheetLeft : tal::Event {
    explicit SheetLeft(bool upward) : up(upward) {}

    bool up;
};

class OptionSheet : public tal::Table {
public:
    OptionSheet();

    void set_lines(std::vector<OptionLine> made);

    [[nodiscard]] const std::vector<OptionLine>& lines() const { return lines_; }

    [[nodiscard]] const std::string& typing() const { return typed_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void click_row(std::size_t row, int x) override;

private:
    class Rows;

    explicit OptionSheet(std::shared_ptr<Rows> rows);

    [[nodiscard]] std::string valued(const OptionLine& one, bool here) const;

    void show();

    void take_key(tal::KeyEvent& what);

    std::vector<OptionLine> lines_;
    std::shared_ptr<Rows> rows_;
    std::string typed_;
    std::string glyphs_;
    tal::Hooks hooks_;
};

}
