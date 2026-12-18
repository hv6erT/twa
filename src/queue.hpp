#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/views.hpp"

#include "alternate.hpp"
#include "card.hpp"
#include "operations.hpp"
#include "view.hpp"

namespace twa {

class QueueCard : public Card {
public:
    explicit QueueCard(std::shared_ptr<Operations> queue = nullptr);

    [[nodiscard]] static std::shared_ptr<QueueCard> restored(const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "queue"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    void show(std::shared_ptr<Operations> queue);

    [[nodiscard]] const std::shared_ptr<Operations>& queue() const { return queue_; }

    [[nodiscard]] std::shared_ptr<Operation> current() const { return cursor_.lock(); }

    void point(const std::shared_ptr<Operation>& one);

    void ask(TaskAsked::What what, std::shared_ptr<Operation> one, std::optional<tal::Spot> at = std::nullopt) const;

private:
    std::shared_ptr<Operations> queue_;
    std::weak_ptr<Operation> cursor_;
};

[[nodiscard]] std::shared_ptr<Operation> featured(const Operations& queue);

[[nodiscard]] std::shared_ptr<Operation> barred(const Operations& queue);

class TaskBar : public tal::Row {
public:
    TaskBar();

    void show(const Operations& queue);

    [[nodiscard]] const std::shared_ptr<Operation>& shown() const { return shown_; }

    [[nodiscard]] std::string line() const;

    [[nodiscard]] std::string sign(Stage stage) const;

private:
    void hold(bool on);

    std::shared_ptr<Operation> shown_;
    std::shared_ptr<tal::Label> sign_ = std::make_shared<tal::Label>();
    std::shared_ptr<tal::Label> what_ = std::make_shared<tal::Label>();
    std::shared_ptr<tal::Gauge> gauge_ = std::make_shared<tal::Gauge>();
    std::shared_ptr<tal::Label> percent_ = std::make_shared<tal::Label>();
    std::shared_ptr<tal::Label> more_ = std::make_shared<tal::Label>();
    bool on_ = false;
    bool gauged_ = false;
};

[[nodiscard]] std::string lasting(std::chrono::seconds left);

class QueueView : public View {
public:
    explicit QueueView(std::shared_ptr<QueueCard> card);

    [[nodiscard]] QueueCard& queue() const;

    void focus_in() override;

    [[nodiscard]] tal::Table* table() const { return table_; }

    [[nodiscard]] const std::vector<std::shared_ptr<Operation>>& lines() const { return lines_; }

    [[nodiscard]] std::size_t line_of(const Operation& one) const;

    [[nodiscard]] std::string bar(double part, int cells) const;

    [[nodiscard]] std::string sign(Stage stage) const;

private:
    class Rows;

    void build();

    void refresh();

    void show_head(const std::shared_ptr<Operation>& one);

    void step_to(std::size_t row);

    void answer_key(tal::KeyEvent& what);

    void reorder(std::size_t from, std::size_t to);

    void move_to(const std::shared_ptr<Operation>& one, std::size_t place);

    void say(std::string text, bool warning);

    std::shared_ptr<Rows> rows_;
    std::vector<std::shared_ptr<Operation>> lines_;
    std::shared_ptr<Operation> shown_;
    std::size_t last_row_ = 0;
    tal::Column* column_ = nullptr;
    tal::Column* head_ = nullptr;
    std::shared_ptr<tal::Column> head_body_;
    tal::Label* title_ = nullptr;
    tal::Label* from_ = nullptr;
    tal::Gauge* gauge_ = nullptr;
    tal::Label* percent_ = nullptr;
    tal::Label* amount_ = nullptr;
    std::shared_ptr<tal::Action> pause_;
    std::shared_ptr<tal::Action> stop_;
    tal::Table* table_ = nullptr;
    tal::Label* keys_ = nullptr;
    tal::Label* counts_ = nullptr;
    tal::Label* ended_ = nullptr;
    Alternate* clearing_ = nullptr;
    tal::Button* clear_button_ = nullptr;
    tal::Label* nothing_ = nullptr;
    std::shared_ptr<tal::Action> clear_;
    bool warned_ = false;
    std::string glyphs_;
    tal::Hooks hooks_;
};

}
