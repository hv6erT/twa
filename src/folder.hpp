#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"

#include "view.hpp"

namespace twa {

enum class Order { name, size, modified };

struct Sorting {
    Order by = Order::name;
    bool down = false;

    friend bool operator==(const Sorting&, const Sorting&) = default;
};

class FolderView : public View {
public:
    FolderView(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting = {}, std::optional<std::string> cursor = std::nullopt);

    ~FolderView() override;

    [[nodiscard]] static std::shared_ptr<FolderView> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "folder"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> twin() const override;

    void focus_in() override;

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] Sorting sorting() const { return sorting_; }

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] std::vector<std::string> names() const;

    [[nodiscard]] std::optional<tal::fs::Entry> current() const;

    [[nodiscard]] std::vector<tal::fs::Entry> marked() const;

    void go(tal::Path to);

    void up();

    void back();

    void forward();

    void refresh();

    void stop();

    void sort(Sorting how);

    void point(std::string_view name);

    void toggle();

    void stepped(bool upward);

    void select_all(bool on);

private:
    class Rows;
    class Grid;

    struct Visit {
        tal::Path folder;
        std::optional<std::string> cursor;
    };

    enum class Way { stay, go, back, forward };

    void started(tal::Path to, std::optional<std::string> cursor, Way way, bool keep);

    [[nodiscard]] tal::Task<void> read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep);

    [[nodiscard]] tal::Task<void> watched(tal::fs::Watch watch, std::uint64_t generation);

    void shown(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep);

    void clicked(std::size_t row, tal::Mods mods, std::size_t anchor);

    void picked(std::size_t row);

    void searched(char32_t letter);

    void spun();

    void told();

    void headed();

    [[nodiscard]] std::optional<std::size_t> row_of(std::string_view name) const;

    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    tal::Path wanted_;
    Sorting sorting_;
    std::vector<tal::fs::Entry> entries_;
    std::shared_ptr<Rows> rows_;
    Grid* table_ = nullptr;
    tal::Label* status_ = nullptr;
    tal::Row* bar_ = nullptr;
    std::shared_ptr<tal::Action> stopping_;
    tal::Button* stop_ = nullptr;
    std::vector<Visit> back_;
    std::vector<Visit> forward_;
    std::string trouble_;
    std::string typed_;
    std::chrono::steady_clock::time_point typed_at_{};
    std::uint64_t generation_ = 0;
    std::uint64_t watching_ = 0;
    bool reading_ = false;
    std::size_t spin_ = 0;
    tal::Timer spinner_;
    tal::Hooks hooks_;
    tal::Scope reads_;
    tal::Scope watches_;
};

}
