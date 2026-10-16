#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/gauge.hpp"
#include "talcite/node.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "talcite/view.hpp"
#include "twa/setting.hpp"
#include "twa/stocks.hpp"

namespace twa::ui {

class StockEvent : public talcite::ui::Event {
public:
    explicit StockEvent(std::string id) : id_(std::move(id)) {}

    [[nodiscard]] const std::string& id() const { return id_; }

private:
    std::string id_;
};

class Stocks : public Knob {
public:
    Stocks(std::vector<Stocked> stocked, std::shared_ptr<const Restocks> restocks);

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

    void stated(const std::string& id, shelf::Stock stock);

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    struct Line {
        Stocked stocked;
        std::shared_ptr<talcite::ui::Span> state;
        std::shared_ptr<talcite::ui::Span> advice;
        std::shared_ptr<talcite::ui::Span> note;
        std::shared_ptr<talcite::ui::Button> button;
    };

    void refreshed();

    void beating();

    std::vector<Line> lines_;
    std::shared_ptr<const Restocks> restocks_;
    std::shared_ptr<talcite::ui::Column> rows_;
    talcite::ui::Timer beat_;
};

class Restocking : public talcite::ui::Node {
public:
    explicit Restocking(std::shared_ptr<const Restocks> restocks);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    void beating();

    std::shared_ptr<const Restocks> restocks_;
    std::shared_ptr<talcite::ui::Span> text_;
    std::shared_ptr<talcite::ui::Gauge> bar_;
    talcite::ui::Timer beat_;
};

[[nodiscard]] std::string underway(const Restock& one);

}
