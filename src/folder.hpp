#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/archive.hpp"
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
#include "foldercomparison.hpp"
#include "folderreach.hpp"
#include "foldershelf.hpp"
#include "habits.hpp"
#include "item.hpp"
#include "kinds.hpp"
#include "naming.hpp"
#include "operations.hpp"
#include "recall.hpp"
#include "renaming.hpp"
#include "sending.hpp"
#include "shelving.hpp"
#include "contents.hpp"
#include "systemtrash.hpp"
#include "tidying.hpp"
#include "visits.hpp"
#include "weighing.hpp"

namespace twa {

struct PlaceForgetAsked : tal::Event {
    explicit PlaceForgetAsked(tal::fs::Share one) : share(std::move(one)) {}

    tal::fs::Share share;
};

struct PlaceAsked : tal::Event {
    explicit PlaceAsked(std::optional<tal::fs::Share> from = std::nullopt) : server(std::move(from)) {}

    std::optional<tal::fs::Share> server;
};

struct GoAsked : tal::Event {};

struct RestoreAsked : tal::Event {
    RestoreAsked(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Binned> chosen) : files(std::move(given)), binned(std::move(chosen)) {}

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Binned> binned;
};

struct UnpackAsked : tal::Event {
    UnpackAsked(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> chosen) : files(std::move(given)), entries(std::move(chosen)) {}

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
};

class FolderCard;

struct PasswordAsked : tal::Event {
    PasswordAsked(tal::Port<tal::fs::Files> through, tal::Path locked) : files(std::move(through)), archive(std::move(locked)) {}

    tal::Port<tal::fs::Files> files;
    tal::Path archive;
    tal::Pending<std::optional<tal::fs::Archives::Key>> key;
};

struct TargetBrowseAsked : tal::Event {
    TargetBrowseAsked(std::weak_ptr<FolderCard> asking, tal::Path from) : card(std::move(asking)), folder(std::move(from)) {}

    std::weak_ptr<FolderCard> card;
    tal::Path folder;
};

struct LockAsked : tal::Event {
    explicit LockAsked(std::weak_ptr<FolderCard> asking) : card(std::move(asking)) {}

    std::weak_ptr<FolderCard> card;
};

struct TrashEmptyAsked : tal::Event {
    explicit TrashEmptyAsked(tal::Port<tal::fs::Files> given, std::optional<std::vector<tal::fs::Binned>> own = std::nullopt) : files(std::move(given)), held(std::move(own)) {}

    tal::Port<tal::fs::Files> files;
    std::optional<std::vector<tal::fs::Binned>> held;
};

[[nodiscard]] tal::Path trash_place();

struct Delve {
    std::vector<tal::fs::Entry> found{};
    std::map<std::string, Hit> hits{};
    std::size_t folders = 0;
    std::size_t unreadable = 0;
    tal::Path at{};
    bool going = false;
};

struct EntriesCarried;

class FolderCard : public Card, public Nameable {
public:
    FolderCard(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting = {}, std::optional<std::string> cursor = std::nullopt);

    ~FolderCard() override;

    [[nodiscard]] static std::shared_ptr<FolderCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    void remember(std::shared_ptr<Habits> kept, std::shared_ptr<Places> places = nullptr, std::shared_ptr<Visits> visits = nullptr, std::shared_ptr<ListingRecall> recall = nullptr,
                  std::shared_ptr<SystemTrash> trash = nullptr);

    void set_favourites(std::vector<tal::Path> all);

    bool forget(std::size_t row);

    [[nodiscard]] std::string kind() const override { return "folder"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    [[nodiscard]] bool computer() const { return folder_.empty(); }

    [[nodiscard]] bool in_trash() const { return in_system_trash() || in_library_trash(); }

    [[nodiscard]] bool in_system_trash() const { return folder_ == trash_place(); }

    [[nodiscard]] bool in_library_trash() const;

    [[nodiscard]] std::size_t aged_count() const;

    [[nodiscard]] int aged_days() const { return aged_days_; }

    [[nodiscard]] bool in_archive() const { return archive_.has_value(); }

    [[nodiscard]] bool in_folder() const { return !computer() && !in_trash() && !in_archive(); }

    [[nodiscard]] bool archive_writable() const { return archive_.has_value() && archive_->writable(); }

    [[nodiscard]] bool changeable() const { return (in_folder() && !delve_ && comparison_ == nullptr) || archive_writable(); }

    [[nodiscard]] tal::Path archive_place() const { return archive_ ? archive_->where() : tal::Path{}; }

    void expect(std::string name) { expected_ = std::move(name); }

    [[nodiscard]] const tal::archive::Member* member_of(const tal::fs::Entry& one) const;

    [[nodiscard]] std::uint64_t unpacked_size() const;

    [[nodiscard]] std::uint64_t packed_size() const;

    [[nodiscard]] std::size_t refused_count() const;

    void ask_unpacking();

    void hold_key(tal::fs::Archives::Key key, tal::Path archive);

    [[nodiscard]] std::vector<tal::fs::Binned> binned_marked() const;

    [[nodiscard]] const tal::fs::Binned* binned_of(const tal::fs::Entry& one) const;

    [[nodiscard]] std::uint64_t binned_size() const;

    void restore_chosen();

    void ask_emptying();

    [[nodiscard]] std::optional<std::uint64_t> room() const { return room_; }

    [[nodiscard]] const tal::Path& wanted() const { return wanted_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] bool recalled() const { return recalled_.has_value(); }

    [[nodiscard]] std::optional<std::chrono::system_clock::time_point> recalled_taken() const;

    [[nodiscard]] const tal::Path& shown_folder() const { return recalled_ ? recalled_->folder : folder_; }

    [[nodiscard]] Sorting sorting() const { return sorting_; }

    [[nodiscard]] std::vector<Order> sortable() const;

    [[nodiscard]] Sorting usual() const { return in_trash() ? Sorting{Order::thrown, true} : usual_; }

    void set_usual(Sorting how);

    [[nodiscard]] const Listing& listing() const { return listing_; }

    void set_listing(Listing how);

    void consult(std::vector<std::shared_ptr<Source>> sources);

    void ask_again();

    [[nodiscard]] Columns columns() const;

    [[nodiscard]] bool columned() const;

    void set_columns(std::optional<Columns> own);

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] const Reaching& reaching() const { return reach_->reaching(); }

    [[nodiscard]] std::optional<Place> place(std::size_t row) const;

    void reach(tal::fs::Share one);

    void retry();

    void relogin();

    void log_in(std::string user, std::string password, bool remember);

    void give_up_reach();

    [[nodiscard]] Login login() const { return reach_->login(); }

    void set_login(Login how) { reach_->set_login(how); }

    void close();

    void ask_go_to();

    [[nodiscard]] const Recognition* recognition() const { return delve_ || renaming_ || (sending_ && !sending_->viewing) ? nullptr : shelf_.recognition(); }

    [[nodiscard]] bool music() const;

    [[nodiscard]] bool books() const;

    [[nodiscard]] bool comics() const;

    [[nodiscard]] Found shelf() const { return shelf_.found(); }

    [[nodiscard]] const Recognition* library_seen() const { return shelf_.recognition(); }

    [[nodiscard]] const TidyLog* interrupted() const { return shelf_.interrupted(); }

    void resume();

    void take_back();

    void postpone();

    [[nodiscard]] const std::optional<Aged>& aged() const { return shelf_.aged(); }

    [[nodiscard]] bool erasing() const { return shelf_.erasing(); }

    void erase_aged();

    void spare_aged();

    void spare(std::shared_ptr<std::set<std::string>> roots);

    void hold(std::shared_ptr<const std::set<std::string>> roots);

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const override { return files_; }

    [[nodiscard]] std::shared_ptr<tal::Model> rows() const;

    [[nodiscard]] std::optional<FileKind> kind_at(std::size_t row) const;

    [[nodiscard]] std::optional<std::string> sign_at(std::size_t row) const;

    [[nodiscard]] std::size_t placed(Place::Kind kind) const;

    [[nodiscard]] std::vector<std::string> names() const;

    [[nodiscard]] std::size_t cursor() const { return cursor_; }

    void set_cursor(std::size_t row);

    [[nodiscard]] std::optional<tal::fs::Entry> current() const;

    [[nodiscard]] const std::optional<Naming>& naming() const override { return naming_; }

    bool rename() override;

    bool make_folder() override;

    bool make_file();

    void take_typed(const std::string& text);

    void take_entered(const std::string& text, bool left);

    void abandon();

    [[nodiscard]] std::optional<tal::fs::Entry> subject() const;

    [[nodiscard]] bool marked(std::size_t row) const;

    [[nodiscard]] std::vector<std::size_t> marks() const;

    [[nodiscard]] std::vector<tal::fs::Entry> marked() const;

    void unmark(const tal::Path& where);

    [[nodiscard]] std::size_t count() const;

    [[nodiscard]] std::size_t total() const;

    [[nodiscard]] const Filter& filter() const { return filter_; }

    void filter(Filter one);

    void go(tal::Path to);

    void go_to(const tal::Path& entry);

    void up();

    void back();

    void forward();

    void travel(std::ptrdiff_t steps);

    [[nodiscard]] std::vector<tal::Path> behind() const;

    [[nodiscard]] std::vector<tal::Path> ahead() const;

    void refresh(std::optional<std::string> cursor = std::nullopt);

    void relocate(const tal::Path& from, const tal::Path& to);

    void reread();

    void set_reads(Reads how);

    [[nodiscard]] const Reads& at_once() const { return shelf_.at_once(); }

    [[nodiscard]] bool listing_more() const { return listing_more_; }

    [[nodiscard]] const std::optional<Delve>& delve() const { return delve_; }

    [[nodiscard]] bool working() const { return reading_ || listing_more_ || (delve_ && delve_->going) || (comparison_ != nullptr && comparison_->going()); }

    void forget_found(const tal::Path& gone);

    [[nodiscard]] std::uint64_t found_size() const;

    void measure();

    void stop();

    void sort(Sorting how);

    void point(std::string_view name);

    void toggle();

    void mark_and_step(bool upward);

    void select_all(bool on);

    void invert_marks();

    void weigh_folders();

    [[nodiscard]] std::vector<tal::Path> places_chosen() const;

    [[nodiscard]] std::optional<tal::fs::Volume> volume_chosen() const;

    bool leave(const tal::Path& volume);

    [[nodiscard]] std::optional<std::optional<std::uint64_t>> weight(const tal::fs::Entry& one) const;

    void set_weights(std::shared_ptr<Weights> kept);

    void click_row(std::size_t row, tal::Mods mods, std::size_t anchor);

    void mark_alone(std::size_t row);

    [[nodiscard]] std::vector<tal::fs::Entry> lift(std::size_t row);

    void pick(std::size_t row);

    void tell_landed();

    [[nodiscard]] Welcome welcome(const tal::Carried& load) const override;

    [[nodiscard]] bool takes(const EntriesCarried& load) const;

    void receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) override;

    void deliver(const EntriesCarried& load, tal::Path into, tal::Spot screen, tal::Mods mods);

    void cut(const std::vector<tal::Path>& paths);

    void set_occupied(std::vector<Occupied> taken);

    [[nodiscard]] std::optional<Stage> occupied_at(std::size_t row) const;

    [[nodiscard]] bool occupies(const tal::Path& one) const;

    [[nodiscard]] bool encloses(const tal::Path& one) const;

    [[nodiscard]] std::optional<tal::Path> destination(std::size_t row) const;

    void search(std::string_view start);

    void begin_sending(Sending one);

    [[nodiscard]] const std::optional<Sending>& sending() const { return sending_; }

    [[nodiscard]] const std::vector<Outcome>& outcomes() const { return outcomes_; }

    [[nodiscard]] std::optional<std::uint64_t> target_room() const { return target_room_; }

    void send_to(std::string target, bool typed = false);

    void name_archive(std::string typed);

    void choose_format(tal::archive::Format format);

    void set_clashing(Clashing how);

    void open_sending_options(bool open);

    void view_target(bool on);

    [[nodiscard]] const FolderComparison* comparison() const { return comparison_.get(); }

    [[nodiscard]] const Difference* difference() const;

    [[nodiscard]] std::vector<Course> courses(std::size_t row) const;

    void set_course(std::size_t row, Course one);

    void turn_course(std::size_t row);

    void set_direction(Direction one);

    void set_likeness(Likeness one);

    void show_alike(bool on);

    void compare_again();

    void begin_renaming(Renaming one);

    [[nodiscard]] const std::optional<Renaming>& renaming() const { return renaming_; }

    [[nodiscard]] const std::vector<NewName>& new_names() const { return new_names_; }

    void set_rename_rules(RenameRules rules);

    void open_rename_rules(bool open);

    void give_renaming();

    void end_renaming();

    void take_renamed(const std::vector<RenameStep>& names, const tal::Path& cursor_was);

    [[nodiscard]] bool givable() const;

    void give_sending(std::optional<tal::archive::Lock> lock = std::nullopt);

    void ask_lock();

    void end_sending();

    void browse_target();

    void set_narrow(bool on);

    [[nodiscard]] bool narrow() const { return narrow_; }

private:
    class Rows;

    struct Visit {
        tal::Path folder;
        std::optional<std::string> cursor;
    };

    enum class Way { stay, go, travel };

    struct Recalling {
        tal::Path folder;
        std::vector<tal::fs::Entry> entries;
        std::chrono::system_clock::time_point taken;
        std::optional<std::string> before_cursor;
    };

    void start_reading(tal::Path to, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps = 0);

    [[nodiscard]] tal::Task<bool> list_rest(tal::fs::Listing listing, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps);

    void list_places(const std::vector<tal::fs::Connection>& connections);

    void keep_history(Way way, bool moved_away, Visit left, std::ptrdiff_t steps);

    [[nodiscard]] tal::Task<void> situate(tal::Path to, std::uint64_t generation);

    void keep_watch(bool unwatched, bool offline, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> watch(tal::Path folder, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> restate_entries(std::vector<tal::Path> touched, std::uint64_t generation);

    void read_again_later();

    [[nodiscard]] tal::Task<void> take_freed(std::vector<tal::Path> freed, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> show_recalled(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor);

    [[nodiscard]] tal::Task<void> remember_folder(tal::Path folder, std::uint64_t generation);

    [[nodiscard]] const std::vector<tal::fs::Entry>& listed() const { return recalled_ ? recalled_->entries : delve_ ? delve_->found : entries_; }

    void start_delving(std::chrono::milliseconds pause);

    void stop_delving();

    [[nodiscard]] tal::Task<void> delved(Filter by, tal::Path from, std::uint64_t generation, std::chrono::milliseconds pause);

    [[nodiscard]] std::optional<std::string> cursor_name() const;

    [[nodiscard]] tal::Task<void> measure_volumes(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read_room(tal::Path folder, std::uint64_t generation);

    void show(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep);

    void hear_parts();

    void hear_weights();

    [[nodiscard]] tal::Task<void> weigh_each(std::vector<tal::Path> folders);

    void reweigh_rows();

    void drop_recall();

    void tell_restated() const;

    void tell_remarked() const;

    void tell_moved() const;

    [[nodiscard]] std::optional<std::size_t> row_of(std::string_view name) const;

    [[nodiscard]] bool markable(std::size_t row) const;

    [[nodiscard]] bool seen(const tal::fs::Entry& one) const;

    [[nodiscard]] std::vector<std::string> taken() const;

    [[nodiscard]] tal::Task<std::vector<Place>> known_read() const;

    [[nodiscard]] std::vector<Place> computed() const;

    [[nodiscard]] std::vector<tal::fs::Entry> in_order(std::vector<tal::fs::Entry> entries) const;

    void lay_rows(std::vector<tal::fs::Entry> entries);

    void lay_differences();

    [[nodiscard]] bool gap(std::size_t row) const;

    [[nodiscard]] bool shows_gaps() const;

    tal::Task<void> enter_aside(tal::Path one);

    [[nodiscard]] tal::Task<bool> keep_key(tal::Pending<std::optional<tal::fs::Archives::Key>> given, tal::Path archive);

    [[nodiscard]] tal::Task<void> enter_unlocked(tal::Pending<std::optional<tal::fs::Archives::Key>> given, tal::Path archive, tal::Path to);

    [[nodiscard]] std::vector<const tal::archive::Member*> members_below() const;

    void take_trash();

    [[nodiscard]] std::optional<std::size_t> row_near(const std::vector<std::string>& below, const std::vector<std::string>& above) const;

    [[nodiscard]] tal::Task<void> take_named(tal::Pending<NameOutcome> outcome);

    void end_naming(bool back);

    [[nodiscard]] tal::Task<void> read_compared(tal::Path to, std::uint64_t generation, bool typed);

    [[nodiscard]] tal::Task<void> read_target(tal::Path to, std::uint64_t generation, bool typed);

    void foresee();

    void come_home();

    void hear_comparison();

    void drop_comparison();

    void aim(std::string target, bool typed);

    void rename_anew();

    void read_facts();

    [[nodiscard]] tal::Task<void> read_facts_of(std::shared_ptr<std::deque<std::size_t>> waiting, std::shared_ptr<SeriesRead> series, bool pictures);

    [[nodiscard]] tal::Task<void> read_neighbours(std::vector<tal::Path> folders, std::uint64_t generation);

    void tell_renaming() const;

    void tell_sending() const;

    bool begin_making(bool file);

    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    tal::Path wanted_;
    Sorting sorting_;
    std::shared_ptr<Habits> habits_;
    std::shared_ptr<Visits> visits_;
    std::shared_ptr<ListingRecall> recall_;
    std::shared_ptr<SystemTrash> trash_;
    tal::Hook trash_heard_;
    std::shared_ptr<Weights> weights_ = std::make_shared<Weights>();
    std::set<std::string> queued_;
    tal::Hook weights_heard_;
    std::vector<tal::fs::Binned> binned_;
    int aged_days_ = 0;
    std::optional<tal::archive::Archive> archive_;
    tal::fs::Archives::Key key_;
    tal::Path key_place_;
    std::optional<std::string> expected_;
    std::map<std::string, std::size_t> binned_at_;
    std::optional<Recalling> recalled_;
    std::optional<std::string> wanted_cursor_;
    std::uint64_t recall_tried_ = 0;
    Visit leaving_;
    std::vector<tal::Path> favourites_;
    std::vector<Place> known_;
    bool fresh_ = true;
    Listing listing_;
    Sorting usual_;
    bool listing_more_ = false;
    Filter filter_;
    std::vector<tal::fs::Entry> entries_;
    std::optional<tal::fs::Entry> here_;
    std::vector<tal::fs::Volume> volumes_;
    std::optional<std::uint64_t> room_;
    std::optional<tal::fs::Volume> volume_;
    std::vector<Place> places_;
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
    bool reread_ = false;
    std::vector<tal::Path> restating_;
    tal::Scope reads_;
    tal::Scope names_;
    tal::Scope measures_;
    tal::Scope rooms_;
    tal::Scope watches_;
    tal::Scope recalls_;
    tal::Scope remembers_;
    tal::Scope asides_;
    tal::Scope weighs_;
    tal::Scope delves_;
    std::optional<Delve> delve_;
    std::uint64_t delving_ = 0;
    std::shared_ptr<FolderReach> reach_;
    FolderShelf shelf_;
    std::optional<Naming> naming_;
    std::optional<Sending> sending_;
    std::vector<Outcome> outcomes_;
    std::unique_ptr<FolderComparison> comparison_;
    tal::Hook comparison_heard_;
    std::optional<Renaming> renaming_;
    std::vector<NewName> new_names_;
    std::vector<std::string> coming_marks_;
    bool facts_begun_ = false;
    bool facts_pictured_ = false;
    std::chrono::steady_clock::time_point facts_shown_{};
    std::optional<std::uint64_t> target_room_;
    std::uint64_t targeting_ = 0;
    std::vector<std::string> home_marks_;
    std::optional<tal::Path> returning_;
    bool narrow_ = false;
    tal::Scope targets_;
    tal::Scope facts_;
    bool stale_ = false;
    std::optional<std::string> stale_cursor_;
    tal::Hooks parts_;
};

[[nodiscard]] std::vector<Order> column_orders(std::optional<Holding> library, const Columns& shown);

[[nodiscard]] Order order_after(const std::vector<Order>& orders, Order now);

[[nodiscard]] std::string order_title(Order by, std::optional<Holding> library);

[[nodiscard]] std::string shelf_text(const Recognized& known, Holding holding, Order by);

[[nodiscard]] std::string shown_key(std::string_view shown, const tal::text::Collation& collation);

using FilterKeys = std::array<std::optional<tal::Key>, 8>;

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

class RenameLine;

class FolderView : public View {
public:
    explicit FolderView(std::shared_ptr<FolderCard> card);

    [[nodiscard]] FolderCard& folder() const;

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] bool signed_kinds() const;

    [[nodiscard]] const std::string& status() const;

    [[nodiscard]] std::optional<std::size_t> row_at(tal::Spot screen) const;

    [[nodiscard]] bool headed_at(tal::Spot screen) const;

    [[nodiscard]] Welcome welcome(const tal::Carried& load, tal::Spot screen) const override;

    void receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) override;

    void aim(std::optional<std::size_t> row) override;

    [[nodiscard]] std::optional<std::size_t> aimed() const override;

    [[nodiscard]] std::optional<bool> leaning_at(tal::Spot screen) const override;

    void set_spring(double done) override;

    void open(std::size_t row) override;

    [[nodiscard]] tal::List* scroller() const override;

    [[nodiscard]] std::optional<tal::Area> scrolled_rows() const override;

    void open_filter(Filtering how, FilterKeys keys);

    [[nodiscard]] tal::Field* filter_field() const { return field_; }

    [[nodiscard]] const std::vector<FilterSwitch*>& switches() const { return switches_; }

    [[nodiscard]] tal::Label* filter_count() const { return count_; }

    [[nodiscard]] const std::array<tal::Field*, 5>& condition_fields() const { return terms_; }

    [[nodiscard]] tal::Field* target_field() const { return target_; }

    [[nodiscard]] tal::Select* clashing_choice() const { return clashing_; }

    [[nodiscard]] tal::Select* format_choice() const { return format_; }

    [[nodiscard]] tal::Select* direction_choice() const { return direction_; }

    [[nodiscard]] tal::Select* likeness_choice() const { return likeness_; }

    [[nodiscard]] tal::Select* alike_choice() const { return alike_; }

    [[nodiscard]] RenameLine* rename_line() const { return renaming_; }

    [[nodiscard]] bool typing_target() const;

    [[nodiscard]] tal::Column* notice() const { return noticing_ ? notice_.get() : nullptr; }

private:
    class Grid;

    class Signed;

    class Crumbs;

    struct Landing {
        std::size_t row = 0;
        tal::Path folder;
        bool fits = false;
    };

    [[nodiscard]] std::optional<Landing> landing(const EntriesCarried& load, tal::Spot screen) const;


    void apply_filter();

    void close_filter(bool keep);

    void toggle_option(std::size_t which);

    void take_line_key(tal::KeyEvent& what);

    void open_conditions();

    void close_conditions();

    [[nodiscard]] Conditions conditions_given() const;

    void light_switches();

    void sync_sending();

    void sync_renaming();

    void open_sending();

    void add_drop();

    void add_format(const Packing& one);

    void close_sending();

    void take_send_key(tal::KeyEvent& what);

    void take_viewing_key(tal::KeyEvent& what);

    void take_renaming_key(tal::KeyEvent& what);

    void take_comparing_key(tal::KeyEvent& what);

    void show_comparing();

    void add_comparing_options(const Sending& one);

    [[nodiscard]] std::vector<tal::Node*> sending_stops() const;

    void show_sending();

    void drop_offers();

    [[nodiscard]] tal::Task<void> list_folders(tal::Path folder);

    [[nodiscard]] std::size_t before_bar() const;

    void lift(std::size_t row);

    void jump_to_typed(char32_t letter);

    void sync_cursor();

    void sync_marks();

    void show_state();

    void show_notice();

    void show_banner();

    template <typename L>
    void show_aged_banner(const L& line);

    void retire(std::vector<std::shared_ptr<tal::Action>> answers, std::vector<std::shared_ptr<tal::Node>> nodes);

    void turn_spinner();

    void show_count();

    void show_trash_buttons();

    void show_unpack_button();

    void show_headings();

    void begin_naming(const NamingBegun& what);

    void show_flaw();

    void show_order();

    Grid* table_ = nullptr;
    Crumbs* crumbs_ = nullptr;
    tal::Column* banner_ = nullptr;
    std::vector<std::shared_ptr<tal::Action>> offers_;
    Retired retired_;
    tal::Hooks banner_hooks_;
    tal::Column* column_ = nullptr;
    tal::Row* line_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* count_ = nullptr;
    std::vector<FilterSwitch*> switches_;
    tal::Column* conditions_ = nullptr;
    std::array<tal::Field*, 5> terms_{};
    FilterKeys keys_;
    Filtering how_;
    bool focusing_ = false;
    tal::Hooks line_hooks_;
    tal::Row* sending_ = nullptr;
    tal::Row* sending_options_ = nullptr;
    tal::Field* target_ = nullptr;
    FilterSwitch* more_ = nullptr;
    tal::Select* clashing_ = nullptr;
    tal::Select* format_ = nullptr;
    tal::Select* direction_ = nullptr;
    tal::Select* likeness_ = nullptr;
    tal::Select* alike_ = nullptr;
    bool compared_shown_ = false;
    RenameLine* renaming_ = nullptr;
    std::shared_ptr<tal::Action> giving_;
    std::shared_ptr<tal::Action> locking_;
    bool filter_hidden_ = false;
    bool viewing_ = false;
    bool choosing_ = false;
    std::map<std::string, std::vector<std::string>> folders_;
    tal::Scope lists_;
    tal::Hooks sending_hooks_;
    tal::Hook typing_;
    tal::Label* status_ = nullptr;
    tal::Label* ordered_ = nullptr;
    tal::Row* bar_ = nullptr;
    std::shared_ptr<tal::Action> stopping_;
    tal::Button* stop_ = nullptr;
    std::shared_ptr<tal::Action> restoring_;
    std::shared_ptr<tal::Action> emptying_;
    tal::Button* restore_ = nullptr;
    tal::Button* empty_ = nullptr;
    std::shared_ptr<tal::Action> unpacking_;
    tal::Button* unpack_ = nullptr;
    std::string typed_;
    std::chrono::steady_clock::time_point typed_at_{};
    std::size_t spin_ = 0;
    std::chrono::steady_clock::time_point spun_since_{};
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
