#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "computer.hpp"
#include "folderreach.hpp"

namespace twa {

enum class Browsing { folder, program };

struct BrowseChosen : tal::Event {
    explicit BrowseChosen(tal::Path given) : path(std::move(given)) {}

    tal::Path path;
};

struct PaneFolder {
    tal::Path folder;
    std::size_t number = 0;
};

class FolderTree : public tal::TreeModel {
public:
    struct Line {
        tal::Path where;
        int depth = 0;
        tal::Branch branch = tal::Branch::closed;
        bool filled = false;
        std::optional<tal::fs::Volume> volume;
        bool file = false;
        std::optional<Place> place{};
        std::string note{};
        bool pending = false;
    };

    FolderTree(tal::Port<tal::fs::Files> files, std::vector<PaneFolder> panes, Browsing choosing = Browsing::folder, bool hidden = false);

    [[nodiscard]] std::size_t rows() const override { return lines_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

    [[nodiscard]] int depth(std::size_t row) const override;

    [[nodiscard]] tal::Branch branch(std::size_t row) const override;

    void open(std::size_t row, bool on) override;

    [[nodiscard]] const Line& line(std::size_t row) const { return lines_.at(row); }

    [[nodiscard]] std::vector<std::size_t> panes_at(std::size_t row) const;

    tal::Task<void> rebuild();

    tal::Task<void> reread();

    tal::Task<std::optional<std::size_t>> reveal(tal::Path folder);

    tal::Task<tal::Path> create_folder(tal::Path folder);

    std::optional<std::size_t> pend(std::optional<std::size_t> under);

    [[nodiscard]] std::vector<std::string> names_under(std::size_t row) const;

    [[nodiscard]] std::optional<std::size_t> row_of(const tal::Path& folder) const;

    [[nodiscard]] std::optional<std::size_t> row_of(const Place& one) const;

    [[nodiscard]] const std::shared_ptr<FolderReach>& reach() const { return reach_; }

    void set_places(std::shared_ptr<Places> kept);

    void reread_network();

    [[nodiscard]] bool hidden() const { return hidden_; }

    void show_hidden(bool shown);

    [[nodiscard]] std::optional<std::size_t> jumped(std::size_t from, std::string_view typed) const;

private:
    tal::Task<void> list_under(tal::Path folder);

    tal::Task<void> list_network(Place under);

    void fill(std::size_t row, std::vector<Line> found);

    void reach_share(std::size_t row);

    [[nodiscard]] std::optional<std::size_t> reaching_row() const;

    void show_reach();

    void take_reached(const tal::Path& path);

    [[nodiscard]] tal::Task<std::vector<Line>> children(tal::Path folder) const;

    void watch(const tal::Path& folder);

    tal::Task<void> watch_folder(tal::Path folder);

    tal::Task<void> refresh(tal::Path folder);

    void remove_rows(std::size_t from, std::size_t end);

    tal::Port<tal::fs::Files> files_;
    std::vector<PaneFolder> panes_;
    Browsing choosing_;
    bool hidden_ = false;
    std::vector<Line> lines_;
    std::map<std::string, std::unique_ptr<tal::Scope>> watches_;
    std::shared_ptr<FolderReach> reach_;
    std::shared_ptr<const Places> kept_;
    std::optional<tal::fs::Share> reaching_;
    tal::Scope reads_;
    tal::Hooks heard_;
};

class FolderTreeView : public tal::Tree {
public:
    explicit FolderTreeView(std::shared_ptr<FolderTree> model);

protected:
    void draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const override;

private:
    std::shared_ptr<FolderTree> folders_;
    tal::Hooks heard_;
};

class BrowseForm : public tal::Form {
public:
    BrowseForm(tal::Port<tal::fs::Files> files, tal::Path start, std::vector<PaneFolder> panes, bool computer, Browsing choosing = Browsing::folder, bool hidden = false);

    [[nodiscard]] FolderTree& folders() const { return *folders_; }

    [[nodiscard]] FolderTreeView& tree() const { return *tree_; }

    [[nodiscard]] tal::Label& note() const { return *note_; }

    [[nodiscard]] tal::Label& jump() const { return *jump_; }

    void focus_first();

    void set_places(std::shared_ptr<Places> kept) { folders_->set_places(std::move(kept)); }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    tal::Task<void> open_down_to(tal::Path start);

    tal::Task<void> make_folder(tal::Path folder);

    tal::Task<void> reread_tree(tal::Path at);

    void choose();

    void show_path();

    void take_key(tal::KeyEvent& what);

    std::shared_ptr<FolderTree> folders_;
    bool computer_ = false;
    Browsing choosing_;
    bool settled_ = false;
    FolderTreeView* tree_ = nullptr;
    tal::Label* where_ = nullptr;
    tal::Label* note_ = nullptr;
    tal::Label* jump_ = nullptr;
    std::string typed_;
    std::shared_ptr<tal::Action> making_;
    std::shared_ptr<tal::Action> pick_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Scope reads_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
