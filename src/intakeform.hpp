#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/model.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "intake.hpp"
#include "itempane.hpp"

namespace twa {

struct SearchAsked : tal::Event {
    explicit SearchAsked(std::size_t which) : item(which) {}

    std::size_t item;
};

struct TitlingAsked : tal::Event {
    TitlingAsked(std::size_t which, std::string given) : item(which), typed(std::move(given)) {}

    std::size_t item;
    std::string typed;
};

struct EpisodesAsked : tal::Event {
    EpisodesAsked(std::size_t which, Recognized series) : item(which), known(std::move(series)) {}

    std::size_t item;
    Recognized known;
};

[[nodiscard]] std::string bound_sign(const Intake& intake, std::size_t item);

class IntakeForm : public tal::Form {
public:
    explicit IntakeForm(std::shared_ptr<Intake> intake);

    [[nodiscard]] const std::shared_ptr<Intake>& intake() const { return intake_; }

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] const std::vector<std::optional<std::size_t>>& rows() const { return items_of_; }

    [[nodiscard]] std::optional<std::size_t> item() const;

    [[nodiscard]] const ItemPane& pane() const { return *pane_; }

    [[nodiscard]] const std::string& heading() const { return pane_->heading(); }

    [[nodiscard]] const HeadPicture& picture() const { return pane_->head().picture(); }

    [[nodiscard]] const std::vector<std::string>& detail() const { return pane_->detail(); }

    [[nodiscard]] std::string summary() const { return *summary_->text; }

    [[nodiscard]] std::string busy() const { return *busy_->text; }

    [[nodiscard]] std::string keys() const { return *keys_->text; }

    [[nodiscard]] const tal::Action& go() const { return *go_; }

    void point(std::size_t item);

    void sought(std::size_t item, std::string typed);

    void focused();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    void shown();

    void detailed();

    void stepped(std::size_t row);

    void keyed();

    void asked(std::size_t item);

    void chosen(Recognized made, bool next);

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<Rows> rows_;
    std::vector<std::optional<std::size_t>> items_of_;
    std::size_t last_row_ = 0;
    tal::Label* from_ = nullptr;
    tal::Label* busy_ = nullptr;
    tal::Table* list_ = nullptr;
    ItemPane* pane_ = nullptr;
    tal::Label* summary_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::shared_ptr<tal::Action> manual_;
    tal::Label* keys_ = nullptr;
    tal::Hook standing_focus_;
    tal::Hook changed_;
    tal::Hooks heard_;
};

}
