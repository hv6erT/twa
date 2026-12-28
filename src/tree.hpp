#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "browse.hpp"
#include "card.hpp"
#include "folder.hpp"
#include "weighing.hpp"

namespace twa {

class PlacesTree : public tal::TreeModel {
public:
    PlacesTree(std::shared_ptr<FolderTree> folders, std::vector<tal::Path> favourites);

    [[nodiscard]] std::size_t rows() const override;

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

    [[nodiscard]] int depth(std::size_t row) const override;

    [[nodiscard]] tal::Branch branch(std::size_t row) const override;

    void open(std::size_t row, bool on) override;

    [[nodiscard]] FolderTree& folders() const { return *folders_; }

    [[nodiscard]] std::size_t first() const;

    [[nodiscard]] std::optional<tal::Path> place(std::size_t row) const;

    [[nodiscard]] const std::vector<tal::Path>& favourites() const { return favourites_; }

    void set_favourites(std::vector<tal::Path> given);

    void hold_known(std::vector<std::pair<tal::Path, std::string>> given);

    [[nodiscard]] bool knows(const tal::Path& folder) const;

    [[nodiscard]] std::optional<std::size_t> jumped(std::size_t from, std::string_view typed) const;

private:
    void list_favourites();

    std::shared_ptr<FolderTree> folders_;
    std::vector<tal::Path> favourites_;
    std::vector<std::pair<tal::Path, std::string>> known_;
    std::vector<std::pair<tal::Path, std::string>> listed_;
    tal::Hook heard_;
};

struct TreeOpened : tal::Event {
    explicit TreeOpened(tal::Path at) : where(std::move(at)) {}

    tal::Path where;
};

struct TreePinned : tal::Event {
    explicit TreePinned(tal::Path at) : where(std::move(at)) {}

    tal::Path where;
};

struct EntriesCarried;

class TreeCard : public Card, public Nameable {
public:
    TreeCard(tal::Port<tal::fs::Files> files, std::vector<tal::Path> favourites, bool hidden = false);

    ~TreeCard() override;

    [[nodiscard]] static std::shared_ptr<TreeCard> restored(tal::Port<tal::fs::Files> files, std::vector<tal::Path> favourites, bool hidden, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "tree"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] const Card* pointed() const override { return follower(); }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const override { return files_; }

    [[nodiscard]] PlacesTree& places() const { return *places_; }

    [[nodiscard]] const std::shared_ptr<PlacesTree>& places_held() const { return places_; }

    [[nodiscard]] std::size_t current() const { return current_; }

    void set_current(std::size_t row);

    [[nodiscard]] std::optional<tal::Path> place() const;

    [[nodiscard]] std::optional<Place> network_place() const;

    [[nodiscard]] std::optional<tal::fs::Volume> volume() const;

    void leave(const tal::Path& volume);

    void reread();

    void set_places(std::shared_ptr<Places> kept) { folders_->set_places(std::move(kept)); }

    void set_weights(std::shared_ptr<Weights> kept);

    void refresh_network() { folders_->reread_network(); }

    [[nodiscard]] std::optional<tal::fs::Entry> entry() const { return entry_; }

    void set_favourites(std::vector<tal::Path> given);

    void deliver(const EntriesCarried& load, tal::Path into, tal::Spot screen, tal::Mods mods);

    void lead(FolderCard& follower);

    [[nodiscard]] FolderCard* follower() const;

    [[nodiscard]] const std::string& follower_id() const { return follower_id_; }

    void reveal(tal::Path folder);

    [[nodiscard]] const std::optional<Naming>& naming() const override { return naming_; }

    bool rename() override;

    bool make_folder() override;

    void take_typed(const std::string& text);

    void take_entered(const std::string& text, bool left);

    void abandon();

    void open();

    void pin();

    void hide(bool shown);

    void weigh();

    [[nodiscard]] std::optional<std::optional<std::uint64_t>> weight(const tal::Path& folder) const;

private:
    void keep_cursor(const std::optional<tal::Path>& was, bool among);

    [[nodiscard]] tal::Task<void> look_up_known();

    [[nodiscard]] tal::Task<void> open_down_to(tal::Path folder);

    [[nodiscard]] tal::Task<void> look_up(tal::Path folder, std::size_t generation);

    [[nodiscard]] tal::Task<void> weigh_each(std::vector<tal::Path> folders);

    [[nodiscard]] std::vector<std::string> taken() const;

    [[nodiscard]] tal::Task<void> take_named(tal::Pending<NameOutcome> outcome);

    void end_naming(bool back);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<FolderTree> folders_;
    std::shared_ptr<PlacesTree> places_;
    std::size_t current_ = 0;
    std::size_t generation_ = 0;
    std::optional<tal::fs::Entry> entry_;
    std::weak_ptr<Card> follower_;
    std::string follower_id_;
    std::shared_ptr<Weights> weights_ = std::make_shared<Weights>();
    std::set<std::string> queued_;
    std::optional<Naming> naming_;
    tal::Path naming_in_;
    tal::Scope reads_;
    tal::Scope names_;
    tal::Scope looks_;
    tal::Scope weighs_;
    tal::Hook asking_;
    tal::Hook weights_heard_;
};

class PlacesView : public tal::Tree {
public:
    explicit PlacesView(std::shared_ptr<TreeCard> card);

    void aim(std::optional<std::size_t> row);

    [[nodiscard]] std::optional<std::size_t> aimed() const { return aim_; }

    void show_weights();

protected:
    void draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const override;

private:
    std::weak_ptr<TreeCard> card_;
    std::optional<std::size_t> aim_;
};

class TreeView : public View {
public:
    explicit TreeView(std::shared_ptr<TreeCard> card);

    [[nodiscard]] TreeCard& tree_card() const;

    void focus_in() override;

    [[nodiscard]] PlacesView& list() const { return *list_; }

    [[nodiscard]] tal::Label& jump() const { return *jump_; }

    [[nodiscard]] std::optional<std::size_t> row_at(tal::Spot screen) const { return list_->row_at(screen); }

    [[nodiscard]] Welcome welcome(const tal::Carried& load, tal::Spot screen) const override;

    void receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) override;

    void aim(std::optional<std::size_t> row) override { list_->aim(row); }

    [[nodiscard]] std::optional<std::size_t> aimed() const override { return list_->aimed(); }

private:
    [[nodiscard]] std::optional<tal::Path> under(const EntriesCarried& load, tal::Spot screen) const;

    void answer_key(tal::KeyEvent& what);

    void begin_naming(const NamingBegun& what);

    void show_flaw();

    PlacesView* list_ = nullptr;
    tal::Label* jump_ = nullptr;
    std::string typed_;
    tal::Hook typing_;
    tal::Hooks hooks_;
};

}
