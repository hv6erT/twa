#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "filter.hpp"
#include "item.hpp"
#include "shelving.hpp"
#include "tidying.hpp"
#include "view.hpp"

namespace twa {

enum class Order { name, size, modified };

struct Sorting {
    Order by = Order::name;
    bool down = false;

    friend bool operator==(const Sorting&, const Sorting&) = default;
};

struct Columns {
    bool size = true;
    bool modified = true;
    bool created = false;
    bool attributes = false;

    friend bool operator==(const Columns&, const Columns&) = default;
};

struct Listing {
    bool hidden = true;
    bool folders_first = true;
    Columns columns;
    bool bytes = false;

    friend bool operator==(const Listing&, const Listing&) = default;
};

class Habits {
public:
    [[nodiscard]] std::optional<Sorting> sorting(const tal::Path& folder) const;

    [[nodiscard]] std::optional<Columns> columns(const tal::Path& folder) const;

    void keep(const tal::Path& folder, Sorting how);

    void keep(const tal::Path& folder, std::optional<Columns> shown);

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

    [[nodiscard]] std::size_t count() const { return kept_.size(); }

    static constexpr std::size_t most = 200;

private:
    struct Habit {
        tal::Path folder;
        std::optional<Sorting> sorting{};
        std::optional<Columns> columns{};
    };

    Habit& taken(const tal::Path& folder);

    [[nodiscard]] const Habit* of(const tal::Path& folder) const;

    std::vector<Habit> kept_;
};

class Places {
public:
    [[nodiscard]] const std::vector<tal::fs::Share>& all() const { return kept_; }

    bool add(tal::fs::Share one);

    bool remove(const tal::fs::Share& one);

    [[nodiscard]] bool holds(const tal::fs::Share& one) const;

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

private:
    std::vector<tal::fs::Share> kept_;
};

struct Place {
    enum class Kind { heading, share, server, adding };

    Kind kind = Kind::heading;
    std::string text;
    tal::fs::Share share{};
    bool connected = false;
};

enum class Login { twa, system };

class FolderCard;

struct LoginAsked : tal::Event {
    LoginAsked(FolderCard& from, tal::fs::Share wanted, bool system_one) : card(from), share(std::move(wanted)), system(system_one) {}

    FolderCard& card;
    tal::fs::Share share;
    bool system;
};

struct Reaching {
    enum class Stage { none, asking, connecting, failed, offline };

    Stage stage = Stage::none;
    std::string address{};
    tal::fs::Share share{};
    tal::Kind kind = tal::Kind::other;
    std::string why{};
};

struct PlaceForgetAsked : tal::Event {
    explicit PlaceForgetAsked(tal::fs::Share one) : share(std::move(one)) {}

    tal::fs::Share share;
};

struct LoginAnswered : tal::Event {
    explicit LoginAnswered(std::string why = {}) : refused(std::move(why)) {}

    std::string refused;
};

struct PlaceAsked : tal::Event {
    explicit PlaceAsked(std::optional<tal::fs::Share> from = std::nullopt) : server(std::move(from)) {}

    std::optional<tal::fs::Share> server;
};

struct GoAsked : tal::Event {};

struct Tallied : tal::Event {};

class FolderCard : public Card {
public:
    FolderCard(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting = {}, std::optional<std::string> cursor = std::nullopt);

    ~FolderCard() override;

    [[nodiscard]] static std::shared_ptr<FolderCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    void remember(std::shared_ptr<Habits> kept, std::shared_ptr<Places> places = nullptr);

    [[nodiscard]] std::string kind() const override { return "folder"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    [[nodiscard]] bool computer() const { return folder_.empty(); }

    [[nodiscard]] const tal::Path& wanted() const { return wanted_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] Sorting sorting() const { return sorting_; }

    [[nodiscard]] const Listing& listing() const { return listing_; }

    void listing(Listing how);

    void consult(std::vector<std::shared_ptr<Source>> sources);

    void ask_again();

    [[nodiscard]] Columns columns() const;

    [[nodiscard]] bool columned() const;

    void columns(std::optional<Columns> own);

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] const Reaching& reaching() const { return reaching_; }

    [[nodiscard]] std::optional<Place> place(std::size_t row) const;

    void reach(tal::fs::Share one);

    void retry();

    void relogin();

    void log_in(std::string user, std::string password, bool remember);

    void unreached();

    [[nodiscard]] Login login() const { return login_; }

    void login(Login how) { login_ = how; }

    void close();

    void going();

    [[nodiscard]] const Recognition* recognition() const { return recognition_.get(); }

    [[nodiscard]] Found shelf() const { return shelf_; }

    [[nodiscard]] std::optional<Standing> sifted() const { return sift_; }

    void sift(std::optional<Standing> one);

    void unrecognized();

    [[nodiscard]] const TidyLog* interrupted() const { return interrupted_.get(); }

    [[nodiscard]] bool resuming() const { return resuming_; }

    void resume();

    void take_back();

    void postpone();

    [[nodiscard]] const std::optional<Aged>& aged() const { return aged_; }

    [[nodiscard]] bool erasing() const { return erasing_; }

    void erase_aged();

    void spare_aged();

    void spare(std::shared_ptr<std::set<std::string>> roots);

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] std::shared_ptr<tal::Model> rows() const;

    [[nodiscard]] std::vector<std::string> names() const;

    [[nodiscard]] std::size_t cursor() const { return cursor_; }

    void cursor(std::size_t row);

    [[nodiscard]] std::optional<tal::fs::Entry> current() const;

    [[nodiscard]] bool marked(std::size_t row) const;

    [[nodiscard]] std::vector<std::size_t> marks() const;

    [[nodiscard]] std::vector<tal::fs::Entry> marked() const;

    [[nodiscard]] std::size_t count() const;

    [[nodiscard]] std::size_t total() const;

    [[nodiscard]] const Filter& filter() const { return filter_; }

    void filter(Filter one);

    void go(tal::Path to);

    void up();

    void back();

    void forward();

    void went(std::ptrdiff_t steps);

    [[nodiscard]] std::vector<tal::Path> behind() const;

    [[nodiscard]] std::vector<tal::Path> ahead() const;

    void refresh(std::optional<std::string> cursor = std::nullopt);

    void reread();

    void reading(Reads how);

    [[nodiscard]] const Reads& at_once() const { return at_once_; }

    [[nodiscard]] bool listing_more() const { return listing_more_; }

    void measure();

    void stop();

    void sort(Sorting how);

    void point(std::string_view name);

    void toggle();

    void stepped(bool upward);

    void select_all(bool on);

    void clicked(std::size_t row, tal::Mods mods, std::size_t anchor);

    [[nodiscard]] std::vector<tal::fs::Entry> lifted(std::size_t row) const;

    void picked(std::size_t row);

    void landed() const;

    void cut(const std::vector<tal::Path>& paths);

    [[nodiscard]] std::optional<tal::Path> destination(std::size_t row) const;

    void searched(std::string_view start);

private:
    class Rows;

    struct Visit {
        tal::Path folder;
        std::optional<std::string> cursor;
    };

    enum class Way { stay, go, travel };

    void started(tal::Path to, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps = 0);

    [[nodiscard]] tal::Task<bool> listed_rest(tal::fs::Listing listing, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps);

    [[nodiscard]] tal::Task<void> watched(tal::fs::Watch watch, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> joined(tal::fs::Share one, bool again, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> logging_in(tal::fs::Share one, std::string user, std::string password, bool remember, std::uint64_t generation);

    void asked_login(bool again);

    [[nodiscard]] std::vector<Place> networked(const std::vector<tal::fs::Connection>& connections) const;

    [[nodiscard]] tal::Task<void> shelved(tal::Path folder, std::uint64_t generation);

    void recognized();

    void tallied() const;

    [[nodiscard]] tal::Task<void> resumed(bool forward);

    [[nodiscard]] tal::Task<void> erased_aged(Aged aged);

    [[nodiscard]] tal::Task<void> measured(std::uint64_t generation);

    void shown(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep);

    void restated() const;

    void remarked() const;

    void moved() const;

    [[nodiscard]] std::optional<std::size_t> row_of(std::string_view name) const;

    [[nodiscard]] bool markable(std::size_t row) const;

    [[nodiscard]] bool seen(const tal::fs::Entry& one) const;

    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    tal::Path wanted_;
    Sorting sorting_;
    std::shared_ptr<Habits> habits_;
    bool fresh_ = true;
    Listing listing_;
    std::vector<std::shared_ptr<Source>> sources_;
    Reads at_once_;
    bool again_ = false;
    bool listing_more_ = false;
    Filter filter_;
    std::vector<tal::fs::Entry> entries_;
    std::vector<tal::fs::Volume> volumes_;
    std::vector<Place> places_;
    std::shared_ptr<Places> kept_places_;
    Reaching reaching_;
    Login login_ = Login::twa;
    std::shared_ptr<Rows> rows_;
    std::size_t cursor_ = 0;
    std::set<std::size_t> marks_;
    bool settling_ = false;
    std::vector<Visit> back_;
    std::vector<Visit> forward_;
    std::string trouble_;
    std::uint64_t generation_ = 0;
    std::uint64_t watching_ = 0;
    bool reading_ = false;
    Found shelf_ = Found::none;
    std::shared_ptr<Recognition> recognition_;
    std::shared_ptr<TidyLog> interrupted_;
    bool resuming_ = false;
    bool postponed_ = false;
    std::optional<Aged> aged_;
    bool erasing_ = false;
    std::shared_ptr<std::set<std::string>> spared_ = std::make_shared<std::set<std::string>>();
    std::optional<Standing> sift_;
    tal::Hook recognizing_;
    tal::Scope reads_;
    tal::Scope measures_;
    tal::Scope reaches_;
    tal::Scope shelves_;
    tal::Scope resumes_;
    tal::Scope watches_;
};

using FilterKeys = std::array<std::optional<tal::Key>, 6>;

class FilterSwitch : public tal::Node {
public:
    explicit FilterSwitch(std::string sign);

    [[nodiscard]] const std::string& sign() const { return sign_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    std::string sign_;
    tal::Hooks hooks_;
};

struct Switched : tal::Event {};

struct Retired {
    std::vector<std::shared_ptr<tal::Action>> answers;
    std::vector<std::shared_ptr<tal::Node>> nodes;
};

class FolderView : public View {
public:
    explicit FolderView(std::shared_ptr<FolderCard> card);

    [[nodiscard]] FolderCard& folder() const;

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] const std::string& status() const;

    [[nodiscard]] std::optional<std::size_t> row_at(tal::Spot screen) const;

    [[nodiscard]] bool headed_at(tal::Spot screen) const;

    void aim(std::optional<std::size_t> row);

    [[nodiscard]] std::optional<std::size_t> aimed() const;

    void filtering(Filtering how, FilterKeys keys);

    [[nodiscard]] tal::Field* filter_field() const { return field_; }

    [[nodiscard]] const std::vector<FilterSwitch*>& switches() const { return switches_; }

    [[nodiscard]] tal::Label* filter_count() const { return count_; }

    [[nodiscard]] tal::Column* notice() const { return noticing_ ? notice_.get() : nullptr; }

private:
    class Grid;

    class Crumbs;

    class Tally;

    void applied();

    void closed(bool keep);

    void toggled(std::size_t which);

    void switched();

    void lifted(std::size_t row);

    void searched(char32_t letter);

    void synced();

    void marked();

    void stated();

    void noticed();

    void bannered();

    template <typename L>
    void aged_bannered(const L& line);

    void retired(std::vector<std::shared_ptr<tal::Action>> answers, std::vector<std::shared_ptr<tal::Node>> nodes);

    void spun();

    void told();

    void headed();

    [[nodiscard]] std::vector<Order> sortable() const;

    Grid* table_ = nullptr;
    Crumbs* crumbs_ = nullptr;
    Tally* tally_ = nullptr;
    tal::Column* banner_ = nullptr;
    std::vector<std::shared_ptr<tal::Action>> offers_;
    Retired retired_;
    tal::Hooks banner_hooks_;
    tal::Column* column_ = nullptr;
    tal::Row* line_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* count_ = nullptr;
    std::vector<FilterSwitch*> switches_;
    FilterKeys keys_;
    Filtering how_;
    bool focusing_ = false;
    tal::Hooks line_hooks_;
    tal::Label* status_ = nullptr;
    tal::Row* bar_ = nullptr;
    std::shared_ptr<tal::Action> stopping_;
    tal::Button* stop_ = nullptr;
    std::string typed_;
    std::chrono::steady_clock::time_point typed_at_{};
    std::size_t spin_ = 0;
    tal::Timer spinner_;
    std::shared_ptr<tal::Column> notice_;
    std::shared_ptr<tal::Node> parked_;
    std::optional<Reaching::Stage> noticing_;
    bool refocus_ = false;
    std::vector<std::shared_ptr<tal::Action>> answers_;
    tal::Hooks notice_hooks_;
    tal::Timer retrying_;
    tal::Timer measuring_;
    tal::Hooks hooks_;
};

}
