#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "history.hpp"

namespace twa {

class HistoryCard;

struct RevertAsked : tal::Event {
    RevertAsked(HistoryCard& from, std::vector<std::uint64_t> which) : card(from), numbers(std::move(which)) {}

    HistoryCard& card;
    std::vector<std::uint64_t> numbers;
    tal::Pending<std::string> outcome;
};

class HistoryCard : public Card {
public:
    HistoryCard(tal::Port<tal::fs::Files> files, tal::Path root);

    ~HistoryCard() override;

    [[nodiscard]] static std::shared_ptr<HistoryCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "history"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] bool busy() const override { return reverting_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const std::vector<HistoryEntry>& entries() const { return entries_; }

    [[nodiscard]] const std::set<std::uint64_t>& undone() const { return undone_; }

    [[nodiscard]] const std::set<std::uint64_t>& open() const { return open_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] bool reverting() const { return reverting_; }

    [[nodiscard]] const std::string& note() const { return note_; }

    [[nodiscard]] const HistoryEntry* entry(std::uint64_t number) const;

    void toggle(std::uint64_t number);

    void revert(std::uint64_t number);

    void return_to(std::uint64_t number);

    void relook();

private:
    void tell_restated();

    void ask_reverted(std::vector<std::uint64_t> numbers);

    [[nodiscard]] tal::Task<void> take_reverted(tal::Pending<std::string> outcome);

    [[nodiscard]] tal::Task<void> read(std::uint64_t generation);

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::vector<HistoryEntry> entries_;
    std::set<std::uint64_t> undone_;
    std::set<std::uint64_t> open_;
    bool reading_ = false;
    bool reverting_ = false;
    std::string note_;
    std::uint64_t generation_ = 0;
    tal::Scope reads_;
    tal::Scope reverts_;
};

class HistoryView : public View {
public:
    explicit HistoryView(std::shared_ptr<HistoryCard> card);

    void focus_in() override;

    [[nodiscard]] HistoryCard& history() const;

    [[nodiscard]] tal::Table& table() const { return *table_; }

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] const std::vector<std::optional<std::uint64_t>>& numbers() const { return numbers_; }

private:
    class Lines;

    void show();

    [[nodiscard]] std::optional<std::uint64_t> current() const;

    std::shared_ptr<Lines> lines_;
    std::vector<std::optional<std::uint64_t>> numbers_;
    tal::Table* table_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Row* answers_ = nullptr;
    std::shared_ptr<tal::Action> revert_;
    std::shared_ptr<tal::Action> back_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Hooks hooks_;
};

}
