#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/views.hpp"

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

    [[nodiscard]] std::size_t cursor() const { return cursor_; }

    void cursor(std::size_t row);

    [[nodiscard]] std::shared_ptr<Operation> current() const;

private:
    std::shared_ptr<Operations> queue_;
    std::size_t cursor_ = 0;
};

class QueueView : public View {
public:
    explicit QueueView(std::shared_ptr<QueueCard> card);

    [[nodiscard]] QueueCard& queue() const;

    void focus_in() override;

    [[nodiscard]] tal::Table* table() const { return table_; }

private:
    void built();

    tal::Table* table_ = nullptr;
    tal::Hooks hooks_;
};

}
