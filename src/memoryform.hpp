#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/model.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "itempane.hpp"
#include "memoryintake.hpp"
#include "viewport.hpp"

namespace twa {

struct ShiftAsked : tal::Event {
    explicit ShiftAsked(Moment given) : real(given) {}

    Moment real;
};

class TimeShiftForm : public tal::Form {
public:
    TimeShiftForm(std::shared_ptr<MemoryIntake> intake, Gathered pick);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] std::string said() const { return *said_->text; }

    [[nodiscard]] std::string shifting() const { return *shifting_->text; }

    void focus_first();

private:
    void take_typed();

    std::shared_ptr<MemoryIntake> intake_;
    Gathered pick_;
    tal::Label* said_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* shifting_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct EventGiven : tal::Event {
    explicit EventGiven(std::string given) : text(std::move(given)) {}

    std::string text;
};

class DayPane : public tal::Row {
public:
    explicit DayPane(std::shared_ptr<MemoryIntake> intake);

    ~DayPane() override;

    DayPane(const DayPane&) = delete;
    DayPane& operator=(const DayPane&) = delete;

    [[nodiscard]] const PaneHead& head() const { return *head_; }

    [[nodiscard]] const std::vector<std::string>& files() const { return files_->lines(); }

    [[nodiscard]] tal::Field& event() const { return *event_; }

    [[nodiscard]] bool eventful() const { return events_->parent() != nullptr; }

    void show(std::optional<Gathered> one);

    void focus_name();

    void page(int pages);

private:
    void show_day(std::size_t day);

    void show_aside(Gathered::Lot lot);

    void show_others();

    void show_picture(std::optional<tal::Path> where);

    [[nodiscard]] tal::Task<void> read_picture(tal::Path where);

    std::shared_ptr<MemoryIntake> intake_;
    tal::Column* content_ = nullptr;
    Viewport* view_ = nullptr;
    PaneHead* head_ = nullptr;
    std::shared_ptr<Section> events_;
    tal::Field* event_ = nullptr;
    tal::Label* event_hint_ = nullptr;
    Section* files_ = nullptr;
    std::optional<Gathered> shown_;
    std::string picture_key_;
    std::map<std::string, tal::Bytes> pictures_;
    tal::Hooks heard_;
    tal::Scope fetches_;
};

class MemoryForm : public tal::Form {
public:
    explicit MemoryForm(std::shared_ptr<MemoryIntake> intake);

    [[nodiscard]] const std::shared_ptr<MemoryIntake>& intake() const { return intake_; }

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] const std::vector<std::optional<Gathered>>& rows() const { return picks_; }

    [[nodiscard]] std::optional<Gathered> picked() const;

    [[nodiscard]] DayPane& pane() const { return *pane_; }

    [[nodiscard]] std::string summary() const { return *summary_->text; }

    [[nodiscard]] std::string busy() const { return *busy_->text; }

    [[nodiscard]] std::string keys() const { return *keys_->text; }

    [[nodiscard]] const tal::Action& go() const { return *go_; }

    void focus_first();

    void open_time_shift();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    void show();

    void step(std::size_t row);

    void show_details();

    void keep_spinning();

    bool turn_spinners();

    void show_keys();

    std::shared_ptr<MemoryIntake> intake_;
    std::shared_ptr<Rows> rows_;
    std::vector<std::optional<Gathered>> picks_;
    std::size_t last_row_ = 0;
    bool gathered_ = false;
    tal::Label* from_ = nullptr;
    tal::Label* busy_ = nullptr;
    tal::Table* list_ = nullptr;
    DayPane* pane_ = nullptr;
    tal::Label* summary_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Label* keys_ = nullptr;
    tal::Hook standing_focus_;
    tal::Hook changed_;
    tal::Hooks heard_;
    tal::Timer spinner_;
};

}
