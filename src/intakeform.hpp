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

#include "chips.hpp"
#include "intake.hpp"
#include "itemforms.hpp"

namespace twa {

struct SearchAsked : tal::Event {
    explicit SearchAsked(std::size_t which) : item(which) {}

    std::size_t item;
};

[[nodiscard]] std::string titled_of(const Named& name);

[[nodiscard]] std::string bound_sign(const Intake::Item& item, Bound bound);

class IntakeForm : public tal::Form {
public:
    explicit IntakeForm(std::shared_ptr<Intake> intake);

    [[nodiscard]] const std::shared_ptr<Intake>& intake() const { return intake_; }

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] const std::vector<std::optional<std::size_t>>& rows() const { return items_of_; }

    [[nodiscard]] std::optional<std::size_t> item() const;

    [[nodiscard]] const std::string& heading() const { return heading_; }

    [[nodiscard]] const HeadPicture& picture() const { return *picture_; }

    [[nodiscard]] const std::vector<std::string>& detail() const { return detail_; }

    [[nodiscard]] std::string summary() const { return *summary_->text; }

    [[nodiscard]] std::string standing() const { return *standing_->text; }

    [[nodiscard]] const tal::Action& go() const { return *go_; }

    void point(std::size_t item);

    void focused();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    void shown();

    void detailed();

    void folders_listed(const Intake::Item& one, int widest);

    void redescribed(const Intake::Item& one);

    void added(const Intake::Item& one);

    void stepped(std::size_t row);

    void pictured(const Intake::Item& one);

    [[nodiscard]] tal::Task<void> picture_fetched(std::string key, bool disk);

    tal::Label& line(tal::Column& into, std::string text, std::string kind = {});

    void section(const std::string& name);

    void albums_listed(const Intake::Item& one, std::size_t item);

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<Rows> rows_;
    std::vector<std::optional<std::size_t>> items_of_;
    std::size_t last_row_ = 0;
    std::string heading_;
    std::vector<std::string> detail_;
    std::string picture_key_;
    std::map<std::string, tal::Bytes> pictures_;
    std::set<std::string> fetching_;
    tal::Label* from_ = nullptr;
    tal::Label* busy_ = nullptr;
    tal::Table* list_ = nullptr;
    tal::Column* detail_column_ = nullptr;
    HeadPicture* picture_ = nullptr;
    tal::Label* title_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* standing_ = nullptr;
    tal::Column* sections_ = nullptr;
    tal::Label* summary_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::vector<std::pair<Settling, std::shared_ptr<tal::Action>>> settles_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Hook standing_focus_;
    tal::Hook changed_;
    tal::Hooks heard_;
    tal::Hooks picks_;
    tal::Scope fetches_;
};

}
