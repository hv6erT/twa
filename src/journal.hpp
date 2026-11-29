#pragma once

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "operations.hpp"
#include "view.hpp"

namespace twa {

struct PlaceTurned : tal::Event {
    PlaceTurned(std::string where, bool back) : address(std::move(where)), kept(back) {}

    std::string address;
    bool kept;
};

class Journal : public tal::Model {
public:
    enum class Act { copy, move, trash, erase, rename, make, alter, place, rewrite, shelve };

    struct Step {
        Operation::Trace trace;
        bool undone = false;

        friend bool operator==(const Step&, const Step&) = default;
    };

    struct Record {
        std::uint64_t id = 0;
        std::chrono::system_clock::time_point when;
        Act act = Act::copy;
        std::vector<Step> steps;
        bool dropped = false;
        std::string place{};
        bool restored = false;

        [[nodiscard]] bool undone_any() const;
    };

    explicit Journal(std::size_t most = 500);

    ~Journal() override;

    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;

    void follow(std::shared_ptr<Operations> queue);

    void noted(Act act, std::vector<Operation::Trace> traces);

    void forgot(std::string address);

    using tal::Model::on;

    template <typename E>
        requires(!std::same_as<E, tal::Changes>)
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

    std::shared_ptr<Operation> undo(tal::Port<tal::fs::Files> files);

    std::shared_ptr<Operation> redo(tal::Port<tal::fs::Files> files);

    [[nodiscard]] const std::vector<Record>& records() const { return records_; }

    bool read(std::string_view text);

    [[nodiscard]] bool newer() const { return newer_; }

    [[nodiscard]] std::string written() const;

    void keep(tal::Port<tal::fs::Files> files, tal::Path file);

    [[nodiscard]] std::size_t most() const { return most_; }

    void most(std::size_t many);

    [[nodiscard]] std::size_t rows() const override;

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

private:
    struct Running {
        std::weak_ptr<Operation> operation;
        std::uint64_t id = 0;
        std::vector<std::size_t> at;
    };

    void heard();

    void settled(const Operation& one, const Running& running);

    void added(Record made);

    void changed();

    [[nodiscard]] tal::Task<void> saved();

    [[nodiscard]] Record* found(std::uint64_t id);

    [[nodiscard]] bool running(std::uint64_t id) const;

    std::size_t most_;
    std::uint64_t next_ = 1;
    std::vector<Record> records_;
    bool newer_ = false;
    std::shared_ptr<Operations> queue_;
    std::vector<std::weak_ptr<Operation>> seen_;
    std::vector<Running> running_;
    std::optional<tal::Port<tal::fs::Files>> files_;
    tal::Path file_;
    bool saving_ = false;
    bool again_ = false;
    tal::Hook heard_;
    tal::Bell bell_;
    tal::Scope scope_;
};

[[nodiscard]] std::string described(const Journal::Record& one);

[[nodiscard]] std::string_view act_name(Journal::Act act);

[[nodiscard]] std::optional<Journal::Act> act_named(std::string_view name);

[[nodiscard]] std::string_view deed_name(Operation::Deed deed);

[[nodiscard]] std::optional<Operation::Deed> deed_named(std::string_view name);

[[nodiscard]] tal::json::Value alteration_saved(const Alteration& one);

[[nodiscard]] Alteration alteration_read(const tal::json::Value* one);

struct Noted : tal::Event {
    explicit Noted(const Journal::Record& made) : record(made) {}

    const Journal::Record& record;
};

struct Replayed : tal::Event {
    Replayed(const Journal::Record& of, bool back, std::vector<Operation::Trace> made) : record(of), undoing(back), traces(std::move(made)) {}

    const Journal::Record& record;
    bool undoing;
    std::vector<Operation::Trace> traces;
};

class JournalCard : public Card {
public:
    explicit JournalCard(std::shared_ptr<Journal> journal = nullptr);

    [[nodiscard]] static std::shared_ptr<JournalCard> restored(const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "journal"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    void show(std::shared_ptr<Journal> journal);

    [[nodiscard]] const std::shared_ptr<Journal>& journal() const { return journal_; }

private:
    std::shared_ptr<Journal> journal_;
};

class JournalView : public View {
public:
    explicit JournalView(std::shared_ptr<JournalCard> card);

    [[nodiscard]] JournalCard& journal() const;

    void focus_in() override;

    [[nodiscard]] tal::Table* table() const { return table_; }

private:
    void built();

    tal::Table* table_ = nullptr;
    tal::Hooks hooks_;
};

}
