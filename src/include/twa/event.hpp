#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/child.hpp"
#include "talcite/event.hpp"
#include "twa/convention.hpp"
#include "twa/gesture.hpp"
#include "twa/history.hpp"
#include "twa/order.hpp"

namespace twa::ui {

class QuitEvent : public talcite::ui::Event {};

class SetupEvent : public talcite::ui::Event {};

class EditEvent : public talcite::ui::Event {
public:
    explicit EditEvent(std::filesystem::path where) : where_(std::move(where)) {}

    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

private:
    std::filesystem::path where_;
};

class ViewEvent : public talcite::ui::Event {
public:
    explicit ViewEvent(std::filesystem::path where, std::filesystem::path seen = {})
        : where_(std::move(where)), seen_(seen.empty() ? where_ : std::move(seen)) {}

    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

    [[nodiscard]] const std::filesystem::path& seen() const { return seen_; }

private:
    std::filesystem::path where_;
    std::filesystem::path seen_;
};

class OutputEvent : public talcite::ui::Event {
public:
    OutputEvent(std::string title, talcite::Bytes what) : title_(std::move(title)), what_(std::move(what)) {}

    [[nodiscard]] const std::string& title() const { return title_; }

    [[nodiscard]] const talcite::Bytes& what() const { return what_; }

private:
    std::string title_;
    talcite::Bytes what_;
};

class HandEvent : public talcite::ui::Event {
public:
    explicit HandEvent(talcite::Command command) : command_(std::move(command)) {}

    [[nodiscard]] const talcite::Command& command() const { return command_; }

private:
    talcite::Command command_;
};

class DoneEvent : public talcite::ui::Event {};

class StayEvent : public talcite::ui::Event {};

class SavedEvent : public talcite::ui::Event {
public:
    explicit SavedEvent(std::filesystem::path where) : where_(std::move(where)) {}

    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

private:
    std::filesystem::path where_;
};

class ChosenEvent : public talcite::ui::Event {};

class KeylessEvent : public talcite::ui::Event {};

class CarriedEvent : public talcite::ui::Event {
public:
    CarriedEvent(std::filesystem::path root, shelf::Entry entry) : root_(std::move(root)), entry_(std::move(entry)) {}

    [[nodiscard]] const std::filesystem::path& root() const { return root_; }

    [[nodiscard]] const shelf::Entry& entry() const { return entry_; }

private:
    std::filesystem::path root_;
    shelf::Entry entry_;
};

class PreferencesEvent : public talcite::ui::Event {};

class PlacedEvent : public talcite::ui::Event {};

class SettingEvent : public talcite::ui::Event {};

class RecordEvent : public talcite::ui::Event {};

class ProgramEvent : public talcite::ui::Event {
public:
    explicit ProgramEvent(std::string extension) : extension_(std::move(extension)) {}

    [[nodiscard]] const std::string& extension() const { return extension_; }

private:
    std::string extension_;
};

class PointedEvent : public talcite::ui::Event {};

enum class Work : std::uint8_t { queue, library, drop };

class CancelEvent : public talcite::ui::Event {
public:
    explicit CancelEvent(Work which) : which_(which) {}

    [[nodiscard]] Work which() const { return which_; }

private:
    Work which_;
};

class AbandonEvent : public talcite::ui::Event {};

class WithdrawEvent : public talcite::ui::Event {
public:
    explicit WithdrawEvent(std::filesystem::path where) : where_(std::move(where)) {}

    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

private:
    std::filesystem::path where_;
};

class FilterEvent : public talcite::ui::Event {
public:
    FilterEvent() = default;

    explicit FilterEvent(Filter before) : before_(std::move(before)) {}

    [[nodiscard]] const std::optional<Filter>& before() const { return before_; }

private:
    std::optional<Filter> before_;
};

class FilteredEvent : public talcite::ui::Event {};

class SiftEvent : public talcite::ui::Event {
public:
    explicit SiftEvent(Filter filter) : filter_(std::move(filter)) {}

    [[nodiscard]] const Filter& filter() const { return filter_; }

private:
    Filter filter_;
};

class SortEvent : public talcite::ui::Event {
public:
    explicit SortEvent(Sort sort) : sort_(sort) {}

    [[nodiscard]] const Sort& sort() const { return sort_; }

private:
    Sort sort_;
};

class GestureEvent : public talcite::ui::Event {
public:
    GestureEvent(Gesture gesture, std::size_t row) : gesture_(gesture), row_(row) {}

    [[nodiscard]] const Gesture& gesture() const { return gesture_; }

    [[nodiscard]] std::size_t row() const { return row_; }

private:
    Gesture gesture_;
    std::size_t row_ = 0;
};

}
