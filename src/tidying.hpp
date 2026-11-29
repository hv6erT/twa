#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "card.hpp"
#include "incoming.hpp"
#include "itemforms.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "shelving.hpp"
#include "view.hpp"

namespace twa {

struct TidyStep {
    enum class Deed { make, move };

    Deed deed = Deed::move;
    tal::Path from{};
    tal::Path to{};
    bool doing = false;
    bool done = false;

    friend bool operator==(const TidyStep&, const TidyStep&) = default;
};

struct TidyLog {
    std::chrono::system_clock::time_point when{};
    std::vector<TidyStep> steps{};
    std::string trouble{};

    [[nodiscard]] std::size_t done() const;

    [[nodiscard]] tal::json::Value saved() const;

    [[nodiscard]] static std::optional<TidyLog> read(const tal::json::Value& record);

    friend bool operator==(const TidyLog&, const TidyLog&) = default;
};

struct Tidied : tal::Event {
    explicit Tidied(std::vector<Operation::Trace> made) : traces(std::move(made)) {}

    std::vector<Operation::Trace> traces;
};

struct TitleAsked : tal::Event {
    explicit TitleAsked(std::string given) : name(std::move(given)) {}

    std::string name;
};

[[nodiscard]] tal::Path tidy_log(const tal::Path& root);

[[nodiscard]] std::vector<TidyStep> planned(const tal::Path& root, const tal::Path& where, bool foldered, const Recognized& known);

[[nodiscard]] std::vector<std::size_t> ranked(const Consulted& said);

[[nodiscard]] std::string evidence_said(const Clues& clues, const Candidate& candidate, const Weighing& weighing);

[[nodiscard]] tal::Task<std::optional<TidyLog>> pending_tidy(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<std::vector<Operation::Trace>> carried_out(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

[[nodiscard]] tal::Task<void> taken_back(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

class TidyCard;

struct ShelveAsked : tal::Event {
    ShelveAsked(Operation::Kind how, tal::Port<tal::fs::Files> through, Operation::Shelving made) : kind(how), files(std::move(through)), shelving(std::move(made)) {}

    Operation::Kind kind;
    tal::Port<tal::fs::Files> files;
    Operation::Shelving shelving;
};

struct ClashAsked : tal::Event {
    ClashAsked(TidyCard& from, std::size_t which) : card(from), item(which) {}

    TidyCard& card;
    std::size_t item;
};

struct PlainAsked : tal::Event {
    explicit PlainAsked(TidyCard& from) : card(from) {}

    TidyCard& card;
};

class TidyCard : public Card {
public:
    enum class Stage { planning, running, done, broken, queued };

    struct Item {
        std::string name;
        tal::Path where;
        bool foldered = false;
        Recognized known;
        bool chosen = false;
        tal::fs::Entry entry{};
        std::optional<Clash> clash{};
    };

    struct Incoming {
        Operation::Kind kind = Operation::Kind::copy;
        tal::Path from{};
        tal::Path to{};
        std::vector<tal::fs::Entry> entries{};
    };

    TidyCard(tal::Port<tal::fs::Files> files, tal::Path root, Library library, std::vector<Item> items, std::shared_ptr<Inquiry> inquiry = nullptr);

    TidyCard(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Incoming incoming, std::shared_ptr<Recognition> recognition);

    [[nodiscard]] const std::optional<Incoming>& incoming() const { return incoming_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] bool recognizing() const;

    void settle(std::size_t item, Settling how);

    void plain();

    [[nodiscard]] std::string kind() const override { return "tidy"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] bool busy() const override { return stage_ == Stage::running || asking_ || recognizing(); }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::vector<Item>& items() const { return items_; }

    [[nodiscard]] Stage stage() const { return stage_; }

    [[nodiscard]] const std::shared_ptr<TidyLog>& log() const { return log_; }

    [[nodiscard]] std::size_t chosen() const;

    void toggle(std::size_t item);

    void ask(std::size_t item);

    void name(const std::string& item, const std::string& given);

    void pick(std::size_t item, std::size_t candidate);

    [[nodiscard]] bool askable() const { return inquiry_ != nullptr && stage_ == Stage::planning && !asking_; }

    [[nodiscard]] bool asking() const { return asking_; }

    void ask_again();

    void run();

    void undo();

private:
    [[nodiscard]] tal::Task<void> running();

    [[nodiscard]] tal::Task<void> undoing();

    [[nodiscard]] tal::Task<void> asking_again();

    [[nodiscard]] tal::Task<void> clashed(std::vector<std::size_t> which);

    [[nodiscard]] tal::Task<void> shelved();

    void arrived();

    void reclashed(std::size_t item);

    void restated();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Library library_;
    std::vector<Item> items_;
    std::shared_ptr<Inquiry> inquiry_;
    bool asking_ = false;
    Stage stage_ = Stage::planning;
    std::shared_ptr<TidyLog> log_;
    std::optional<Incoming> incoming_;
    std::shared_ptr<Recognition> recognition_;
    std::set<std::string> touched_;
    std::size_t clashing_ = 0;
    bool clashes_asked_ = false;
    tal::Hook heard_;
    tal::Scope works_;
};

class TidyView : public View {
public:
    explicit TidyView(std::shared_ptr<TidyCard> card);

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const { return *table_; }

    [[nodiscard]] const std::vector<std::optional<std::size_t>>& lines() const { return items_of_; }

private:
    class Lines;

    [[nodiscard]] TidyCard& tidy() const;

    void shown();

    void shown_incoming();

    void pictured();

    [[nodiscard]] tal::Task<void> thumbnail_fetched(std::string address);

    std::shared_ptr<Lines> lines_;
    std::vector<std::optional<std::size_t>> items_of_;
    std::vector<std::string> thumbnails_of_;
    std::map<std::string, tal::Bytes> thumbnails_;
    std::string showing_;
    tal::Table* table_ = nullptr;
    tal::Image* picture_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Row* answers_ = nullptr;
    std::shared_ptr<tal::Action> run_;
    std::shared_ptr<tal::Action> undo_;
    std::shared_ptr<tal::Action> again_;
    std::shared_ptr<tal::Action> plain_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Scope fetches_;
    tal::Hooks hooks_;
};

struct ClashSettled : tal::Event {
    explicit ClashSettled(Settling chosen) : how(chosen) {}

    Settling how;
};

class ClashForm : public tal::Form {
public:
    ClashForm(std::string name, const Clash& clash, bool moving);

    [[nodiscard]] const std::vector<Settling>& offered() const { return offered_; }

private:
    std::vector<Settling> offered_;
    std::vector<std::shared_ptr<tal::Action>> answers_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hooks heard_;
};

[[nodiscard]] std::string clash_said(const Clash& clash);

[[nodiscard]] std::string settling_said(Settling how, bool series);

struct TitleGiven : tal::Event {
    explicit TitleGiven(std::string typed) : text(std::move(typed)) {}

    std::string text;
};

class TitleForm : public tal::Form {
public:
    explicit TitleForm(std::string name);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::string& name() const { return name_; }

    void refused(std::string why);

    void focused();

private:
    std::string name_;
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
