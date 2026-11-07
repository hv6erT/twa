#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/child.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/clock.hpp"
#include "talcite/desktop.hpp"
#include "talcite/field.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybar.hpp"
#include "talcite/layer.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/submenu.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "talcite/modals.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "talcite/share.hpp"
#include "talcite/timer.hpp"
#include "twa/codecs.hpp"
#include "twa/directorytree.hpp"
#include "twa/event.hpp"
#include "twa/hooked.hpp"
#include "twa/infoview.hpp"
#include "twa/lang.hpp"
#include "twa/openwithdialog.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/panel.hpp"
#include "twa/plan.hpp"
#include "twa/programs.hpp"
#include "twa/recall.hpp"
#include "twa/quickview.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/shortcuts.hpp"
#include "twa/source.hpp"
#include "twa/stocks.hpp"
#include "twa/treedialog.hpp"
#include "twa/treeview.hpp"

namespace twa::ui {

struct Lookouts;

enum class Look : std::uint8_t { listing, quick, info, tree };

class Panels : public Hooked<talcite::ui::Root> {
public:
    explicit Panels(Settings& settings, codecs::Readers readers = {}, std::vector<talcite::Seam<shelf::Source>> sources = {},
                    talcite::Seam<talcite::ImageProvider> images = {}, talcite::Seam<talcite::Clipboard> clipboard = {},
                    talcite::Seam<talcite::Desktop> desktop = {}, talcite::Clock& time = talcite::Clock::real());

    ~Panels() override;

    Panels(const Panels&) = delete;
    Panels& operator=(const Panels&) = delete;
    Panels(Panels&&) = delete;
    Panels& operator=(Panels&&) = delete;

    [[nodiscard]] const std::shared_ptr<Panel>& left() const { return left_; }

    [[nodiscard]] const std::shared_ptr<Panel>& right() const { return right_; }

    [[nodiscard]] const std::shared_ptr<Panel>& active() const { return active_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Field>& command() const { return command_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Menubar>& menubar() const { return menubar_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::KeyBar>& keybar() const {
        return keybar_;
    }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Modals>& modals() const { return modals_; }

    void visit(const std::shared_ptr<Panel>& one, std::filesystem::path where);

    void rescan(const std::shared_ptr<Panel>& one);

    void revisit(const std::filesystem::path& folder);

    void arrive(const std::shared_ptr<Panel>& one, std::filesystem::path where);

    void approach(const std::shared_ptr<Panel>& one, talcite::fs::Share share);

    [[nodiscard]] const std::vector<std::filesystem::path>& shares() const { return shares_; }

    void shares(std::vector<std::filesystem::path> given);

    [[nodiscard]] const std::vector<std::filesystem::path>& libraries() const { return libraries_; }

    void libraries(std::vector<std::filesystem::path> given);

    [[nodiscard]] const std::vector<std::filesystem::path>& went() const { return went_; }

    void went(std::vector<std::filesystem::path> given);

    [[nodiscard]] const std::vector<std::string>& commands() const { return commands_; }

    void commands(std::vector<std::string> given);

    [[nodiscard]] const std::shared_ptr<talcite::ui::Span>& hint() const { return hint_; }

    [[nodiscard]] Look look(std::size_t side) const { return looks_.at(side); }

    void look(std::size_t side, Look how);

    void fronted(const std::shared_ptr<Panel>& one);

    [[nodiscard]] const std::shared_ptr<QuickView>& quick() const { return quick_; }

    [[nodiscard]] const std::shared_ptr<InfoView>& info() const { return info_; }

    [[nodiscard]] const std::shared_ptr<TreeView>& tree() const { return tree_view_; }

    [[nodiscard]] const DirectoryTree& directories() const { return *tree_; }

    void tree_at(std::filesystem::path file);

    void recall_at(std::filesystem::path folder);

    [[nodiscard]] talcite::Promise<void> tree_kept();

    [[nodiscard]] bool prefixed() const { return prefixed_; }

    [[nodiscard]] bool hauling() const;

    [[nodiscard]] bool withholding() const;

    [[nodiscard]] const Shortcuts& shortcuts() const { return shortcuts_; }

    [[nodiscard]] const Settings& settings() const { return settings_; }

    void rekeyed();

    void revise();

    void sharing_at(std::filesystem::path runtime, std::optional<talcite::Command> daemon);

    void start_shell();

    [[nodiscard]] talcite::Promise<void> parted();

    [[nodiscard]] std::filesystem::path command_folder() const;

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

    bool handle(talcite::ui::PasteEvent& what) override;

    [[nodiscard]] bool foresee(talcite::ui::KeyEvent& what) override;

    void layout(talcite::ui::Size given) override;

private:
    class Job;

    class Batch;

    class Carriage;

    class Return;

    class Revert;

    class Delivery;

    class Queue;

    class Mailroom;

    class Shareroom;
    class Postroom;

    class Scales;

    class Subshell;

    struct Menus;

    struct UserMenu;

    struct Commands;

    void quit();

    void departed();

    void unbidden(const std::shared_ptr<talcite::ui::Modal>& one);

    [[nodiscard]] bool withheld();

    void halt();

    void cancel();

    void cancel(Work which);

    [[nodiscard]] bool look_out(Work which, std::filesystem::path root, std::string said);

    void keep_looking(Work which, talcite::Promise<void> work);

    void stop_looking(Work which);

    [[nodiscard]] bool engaged(const std::filesystem::path& root) const;

    [[nodiscard]] bool busy_with(const std::filesystem::path& root);

    [[nodiscard]] bool asks(shelf::Realm realm) const;

    void hauled();

    void queued(const std::filesystem::path& where, bool on);

    void underway(const std::filesystem::path& where, bool on);

    [[nodiscard]] std::vector<const talcite::fs::Entry*> targets() const;

    [[nodiscard]] bool held_back();

    void yielded();

    void looked();

    void learnt(const std::filesystem::path& where, const std::vector<talcite::fs::Entry>& entries);

    void rescanned(std::filesystem::path folder);

    [[nodiscard]] talcite::Promise<void> rescanning(std::filesystem::path folder);

    void forgotten(const std::filesystem::path& folder);

    void tree_arrived();

    void tree_saved();

    void treed(const TreeEvent& what);

    void open_tree();

    [[nodiscard]] talcite::Promise<std::optional<std::filesystem::path>> chosen_place(std::filesystem::path folder,
                                                                                     std::filesystem::path rest);

    [[nodiscard]] talcite::Promise<std::optional<std::string>> browsing(std::string typed, std::filesystem::path base, bool keeping);

    [[nodiscard]] talcite::Promise<std::optional<std::filesystem::path>> chosen_program(std::filesystem::path start);

    [[nodiscard]] talcite::Promise<std::optional<std::string>> browsing_program(std::string typed);

    [[nodiscard]] talcite::Promise<std::optional<std::filesystem::path>> choosing(std::shared_ptr<TreeView> view, std::filesystem::path rest);

    void listed_programs(const std::shared_ptr<TreeView>& view, std::filesystem::path folder);

    void browsed_with(const std::shared_ptr<OpenWithDialog>& window);

    [[nodiscard]] TreeView* tree_focused() const;

    [[nodiscard]] TreeDialog* tree_dialog(const TreeView* view) const;

    void treed(const Settings& from);

    [[nodiscard]] std::shared_ptr<TreeView> fresh_tree() const;

    [[nodiscard]] const std::shared_ptr<Panel>& beside_tree() const;

    [[nodiscard]] bool watched(const talcite::ui::Node& one) const;

    void restyle();

    void view(std::filesystem::path where, std::filesystem::path seen = {});

    void edit(std::filesystem::path where);

    void open_help();
    void open_computer(const std::shared_ptr<Panel>& one, std::filesystem::path focus = {});

    void visit_folder(const std::shared_ptr<Panel>& one, std::filesystem::path where);

    void open_archive(const std::shared_ptr<Panel>& one, std::filesystem::path file, std::filesystem::path inner);

    void descend_archive(const std::shared_ptr<Panel>& one, Inside level, std::filesystem::path rest);

    void arrived_archive(const std::shared_ptr<Panel>& one, std::uint64_t which, const std::filesystem::path& where, Inside got, talcite::fs::Watch watch);

    [[nodiscard]] talcite::Promise<Inside> descended(Inside level, std::filesystem::path rest);

    [[nodiscard]] talcite::Promise<std::filesystem::path> copied(talcite::archive::Archive archive, std::filesystem::path member);

    void walk_archive(const std::shared_ptr<Panel>& one, Inside level, std::filesystem::path inner);

    void seek_archive(const std::shared_ptr<Panel>& one, std::filesystem::path where);

    enum class Fetch : std::uint8_t { view, open, open_with };

    void fetch(const std::shared_ptr<Panel>& one, std::filesystem::path entry, Fetch then);

    [[nodiscard]] talcite::Promise<std::filesystem::path> fetched(talcite::archive::Archive archive, std::filesystem::path inner);

    [[nodiscard]] static bool unpacked(Act act);

    [[nodiscard]] static bool binnable(Act act);

    void open_bin();

    void binned(const std::shared_ptr<Panel>& one, const std::filesystem::path& where, const shelf::Library& on,
                std::vector<talcite::fs::Entry> entries, std::vector<shelf::Binned> bins);

    void leave_bin(const std::shared_ptr<Panel>& one);

    void restore_binned();

    void bared(const std::shared_ptr<Panel>& one);

    void open_unpack();

    void unpack_asked(std::size_t side, talcite::archive::Archive archive, std::filesystem::path to);

    [[nodiscard]] static std::filesystem::path folder_of(const Panel& one);

    void lens(const std::shared_ptr<Panel>& one, const std::optional<shelf::Library>& on, std::shared_ptr<shelf::Listings> listings);

    void scan(const std::shared_ptr<Panel>& one, const std::filesystem::path& where, const shelf::Library& on,
              std::vector<talcite::fs::Entry> listed, std::uint64_t which, std::shared_ptr<shelf::Listings> listings);

    [[nodiscard]] talcite::Promise<void> scanning(std::shared_ptr<Panel> one, std::filesystem::path where, shelf::Library on,
                                                  std::shared_ptr<const std::vector<talcite::fs::Entry>> listed, std::uint64_t which,
                                                  std::shared_ptr<shelf::Listings> listings);

    [[nodiscard]] std::map<std::filesystem::path, shelf::Identity> remembering(const shelf::Library& on, const std::filesystem::path& where,
                                                                               const std::vector<talcite::fs::Entry>& listed) const;

    void memorize(const shelf::Library& on, const std::filesystem::path& where, std::vector<shelf::Recalled> rows,
                  const std::map<std::filesystem::path, shelf::Noted>* notes, const std::vector<talcite::fs::Entry>* listed);

    void memorized(const std::filesystem::path& root);

    void propose(const std::shared_ptr<Panel>& one);

    void open_destination();

    void steer_to(std::string typed);

    void ask_login(const std::shared_ptr<Panel>& one, talcite::fs::Share share, std::string trouble);

    void pick_share(const std::shared_ptr<Panel>& one, talcite::fs::Share server, std::vector<std::string> names);

    void stranded(std::size_t side, std::uint64_t which, const std::exception& why);

    void tell(std::size_t side, std::string text);
    void announce(std::string text);
    void retell();
    void hint_said(const std::string& text);
    void tip(std::string text);
    void outlived();
    void prefixing(talcite::ui::Key key);
    void unprefixed();
    void relined();

    void went_to(std::filesystem::path where);
    void placed();

    void open_about();

    void open_user_menu();

    void open_founding(std::filesystem::path root = {}, bool tidying = false);

    void open_library(std::filesystem::path root = {});

    void open_removal(std::filesystem::path root = {});

    void open_card();

    void open_recognize();

    void open_tidy();

    void open_tidy(std::filesystem::path where, std::filesystem::path asked);

    void carry(shelf::Plan plan, std::size_t undecided = 0, std::shared_ptr<ReviewDialog> host = {},
               std::vector<std::filesystem::path> these = {});

    void delivered(std::vector<std::filesystem::path> these, std::filesystem::path to, bool moving);

    [[nodiscard]] talcite::Promise<std::string> forewarned(std::vector<std::filesystem::path> these, std::filesystem::path to);

    [[nodiscard]] static std::string ahead(const shelf::Library& on, const std::vector<std::filesystem::path>& these);

    void info_changed(Change what, const Pointed& pointed);

    void renamed(const std::filesystem::path& where, const std::string& name);

    void altered(talcite::Promise<void> work, const std::filesystem::path& where, const char* what);

    void renamed_shown(std::size_t side);

    void open_entry();

    void open_entry_with();

    void open_file(std::filesystem::path file);

    void open_file_with(std::filesystem::path file, std::string note, bool always = false);

    void open_chosen(std::filesystem::path file, Program chosen);

    void kept_program(const std::filesystem::path& file, const OpenWithDialog::Answer& answer);

    void opened(std::filesystem::path file, talcite::Started how, std::optional<talcite::Application> with);

    void run_file(std::filesystem::path file);

    void run_by(std::filesystem::path file, std::string named);

    void run_program(talcite::Command what);

    void unwindowed(std::filesystem::path file);

    [[nodiscard]] bool reachable(Act act) const;

    void rebuilt();

    void clip(talcite::Handing how);

    bool pasted(bool always);

    [[nodiscard]] bool open_drop(shelf::Library on, std::vector<std::filesystem::path> these, std::filesystem::path into, bool moving);


    void offered(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these = {},
                 std::optional<Resumed> resumed = {});

    [[nodiscard]] std::shared_ptr<ReviewDialog> windowed(shelf::Plan plan, std::string title,
                                                         std::vector<std::filesystem::path> these, std::optional<Resumed> resumed = {});

    void redrawn(const shelf::Plan& plan, std::set<std::filesystem::path> apart, std::optional<std::filesystem::path> checking,
                 Resumed resumed, std::string title, std::vector<std::filesystem::path> these);

    void furnished(ReviewDialog& dialog, std::vector<std::filesystem::path> these);

    void decided(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these);

    void remainder(std::filesystem::path root, std::filesystem::path scope);

    void recognized(shelf::Plan plan, shelf::Identity identity);

    void undo_library();

    void redo_library();

    void retraced(bool again);

    void undo_entry(std::filesystem::path root, std::uint64_t number);

    void open_history();

    void return_to(std::filesystem::path root, std::uint64_t number);

    void arrived(const shelf::Library& on, Dropping one);

    void due();

    void outside_watched(const std::filesystem::path& root);

    [[nodiscard]] talcite::Promise<void> outside_listened(std::filesystem::path root, std::filesystem::path folder);

    [[nodiscard]] talcite::Promise<std::set<std::filesystem::path>> outside_looked(std::vector<std::filesystem::path> these);

    void outside_checked(const std::filesystem::path& root);

    [[nodiscard]] talcite::Promise<void> rest_dropped(std::filesystem::path root, Rest rest);

    void recognize(const shelf::Library& on, const std::filesystem::path& where);

    void open_options(std::string section = {});

    void restock(const std::string& id);

    void tend(talcite::Promise<void> work, std::filesystem::path touched);

    void reread(const std::filesystem::path& root, std::vector<shelf::Step> steps);

    void landed(const std::filesystem::path& where, const shelf::Identity& identity);

    [[nodiscard]] talcite::Promise<void> after_library_writes() const;

    void library_written(talcite::SharedPromise<void> write);

    void visited(std::size_t side, std::uint64_t which);

    [[nodiscard]] std::size_t side_of(const std::shared_ptr<Panel>& one) const;

    [[nodiscard]] const std::shared_ptr<Panel>& panel_at(std::size_t side) const;

    [[nodiscard]] const std::shared_ptr<Panel>& opposite(const std::shared_ptr<Panel>& one) const;

    std::uint64_t entering(std::size_t side, const std::shared_ptr<Panel>& one, const std::filesystem::path& target);

    void succeeded(std::size_t side, std::uint64_t which, bool elsewhere);

    std::uint64_t awaiting(std::size_t side);

    bool awaited(std::size_t side, std::uint64_t which);

    void heading(std::size_t side, const std::filesystem::path& where);

    void waited_out(std::size_t side);

    bool abandoned(std::size_t side);

    [[nodiscard]] bool shelf_busy(std::size_t side) const;

    void remember(const std::filesystem::path& where, const shelf::Inspection& guess);

    [[nodiscard]] std::shared_ptr<shelf::Reckoning> reckoning_of(const std::filesystem::path& root);

    void rested(std::size_t side);

    void proposing();

    void relist(const std::shared_ptr<Panel>& one);

    void refresh_owed(std::size_t side);

    void relist_paced(std::size_t side);

    [[nodiscard]] bool haul_unseen(std::size_t side) const;

    void owe(std::size_t side);

    void listen(std::size_t side, talcite::fs::Watch watch);

    [[nodiscard]] talcite::Promise<void> listened(std::filesystem::path where, talcite::fs::Watch watch);

    void heard(const std::filesystem::path& where, const std::vector<talcite::fs::Change>& got);

    void founding(std::filesystem::path root, shelf::Inspection guess, bool tidying);

    void reread(const std::filesystem::path& root);

    [[nodiscard]] std::filesystem::path library_root() const;

    void known(const std::filesystem::path& root);

    void unknown(const std::filesystem::path& root);

    Settings& settings_;
    codecs::Readers readers_;
    std::vector<talcite::Seam<shelf::Source>> sources_;
    talcite::Seam<talcite::ImageProvider> images_;
    talcite::Seam<talcite::Clipboard> clipboard_;
    talcite::Seam<talcite::Desktop> desktop_;
    std::shared_ptr<talcite::ui::Modals> modals_;
    std::shared_ptr<talcite::ui::KeyBar> keybar_;
    std::shared_ptr<talcite::ui::Menubar> menubar_;
    std::shared_ptr<Panel> left_;
    std::shared_ptr<Panel> right_;
    std::shared_ptr<Panel> active_;
    std::shared_ptr<talcite::ui::Span> hint_;
    std::shared_ptr<talcite::ui::Field> command_;
    std::array<std::shared_ptr<talcite::ui::Box>, 2> sides_;
    std::array<Look, 2> looks_{Look::listing, Look::listing};
    std::shared_ptr<QuickView> quick_;
    std::shared_ptr<InfoView> info_;
    std::shared_ptr<DirectoryTree> tree_;
    std::shared_ptr<TreeView> tree_view_;
    std::weak_ptr<TreeDialog> tree_window_;
    std::weak_ptr<TreeDialog> place_window_;
    std::array<std::optional<std::filesystem::path>, 2> renaming_;
    std::filesystem::path tree_file_;
    std::optional<talcite::Promise<void>> tree_recalling_;
    std::uint64_t tree_written_ = 0;
    bool tree_recalled_ = false;
    bool tree_owed_ = false;
    bool tree_due_ = false;
    Twigs twigs_;
    Shortcuts shortcuts_;
    bool prefixed_ = false;
    talcite::ui::Key prefix_;
    std::string said_;
    std::optional<std::string> tip_;
    talcite::ui::Timer tipping_;
    bool tip_narrows_ = false;
    std::size_t messages_ = 0;
    std::array<std::optional<talcite::Promise<void>>, 2> visits_;
    std::array<std::optional<talcite::Promise<void>>, 2> lenses_;
    std::array<std::optional<talcite::Promise<void>>, 2> scans_;
    std::array<std::optional<talcite::Promise<void>>, 2> proposals_;
    std::map<std::filesystem::path, shelf::Inspection> inspections_;
    std::map<std::filesystem::path, std::shared_ptr<shelf::Reckoning>> reckonings_;
    std::filesystem::path recall_folder_;
    std::map<std::filesystem::path, std::shared_ptr<const shelf::Recall>> memories_;
    std::optional<talcite::Promise<void>> memorizing_;
    std::set<std::filesystem::path> memories_owed_;
    std::deque<std::filesystem::path> inspected_;
    std::array<std::optional<talcite::Promise<void>>, 2> arrivals_;
    std::array<std::optional<talcite::Promise<void>>, 2> approaches_;
    std::array<std::optional<talcite::Promise<void>>, 2> seekings_;
    std::array<std::optional<talcite::Promise<void>>, 2> fetchings_;
    std::filesystem::path scratch_;
    std::uint64_t fetches_ = 0;

    struct Copied {
        talcite::archive::Archive from;
        std::filesystem::path member;
        std::filesystem::path file;
    };

    std::vector<Copied> copies_;
    std::vector<std::filesystem::path> shares_;
    std::vector<std::filesystem::path> libraries_;
    std::vector<std::filesystem::path> went_;
    std::vector<std::string> commands_;
    std::vector<std::string> skinned_;
    std::vector<Spoken> voiced_;
    std::optional<std::size_t> recalled_;
    std::string draft_;
    std::array<std::shared_ptr<Scales>, 2> scales_;
    std::optional<talcite::Promise<void>> founding_;
    std::optional<talcite::Promise<void>> curating_;
    std::optional<talcite::Promise<void>> tidying_;
    std::optional<talcite::Promise<void>> dropping_;
    std::optional<talcite::Promise<void>> chronicling_;
    std::shared_ptr<Lookouts> lookouts_;
    talcite::SharedPromise<void> library_writes_;
    std::array<std::optional<shelf::Library>, 2> shelves_;
    std::array<std::uint64_t, 2> begun_{};
    std::array<std::uint64_t, 2> ended_{};
    std::array<std::uint64_t, 2> held_{};
    std::array<bool, 2> again_{};
    std::array<bool, 2> owed_{};
    std::array<std::uint64_t, 2> hauled_{};
    std::array<std::chrono::steady_clock::time_point, 2> relisted_{};
    std::array<std::optional<talcite::Promise<void>>, 2> relisting_;
    std::array<std::filesystem::path, 2> reading_;
    std::array<std::optional<talcite::Promise<void>>, 2> hearings_;
    std::array<std::filesystem::path, 2> heeded_;
    std::array<std::filesystem::path, 2> bin_back_;
    std::array<std::weak_ptr<talcite::ui::MenuItem>, 2> bares_;
    std::array<bool, 2> expected_{};
    std::array<talcite::ui::Timer, 2> heralds_;
    std::array<std::string, 2> hints_;
    bool announcing_ = false;

    struct Revisit {
        std::weak_ptr<int> alive;
        Panels* panels = nullptr;
        std::filesystem::path touched;

        void operator()() const;
    };

    std::vector<talcite::Promise<void>> chores_;
    std::shared_ptr<int> life_ = std::make_shared<int>(0);

    struct Guard {
        std::weak_ptr<talcite::ui::Modal> window;
        std::vector<std::weak_ptr<talcite::ui::Button>> dimmed;
        std::weak_ptr<talcite::ui::Node> focus;
        std::chrono::milliseconds lasting{0};
        std::optional<std::chrono::steady_clock::time_point> since;
        talcite::ui::Timer lifting;
    };

    void lifted(std::chrono::steady_clock::time_point now);

    std::vector<Guard> guards_;

    std::shared_ptr<Queue> queue_;

    struct Gathering {
        shelf::Library library;
        std::shared_ptr<OutcomeDialog> window;
        std::map<std::filesystem::path, talcite::Promise<void>> heard{};
    };

    std::map<std::filesystem::path, Gathering> gatherings_;
    std::weak_ptr<talcite::ui::MenuItem> halting_;
    bool leaving_ = false;
    std::weak_ptr<talcite::ui::Layer> ending_;

    struct Filed {
        std::weak_ptr<talcite::ui::MenuItem> item;
        std::optional<Act> act;
    };

    std::vector<Filed> filed_;

    struct Shelved {
        std::weak_ptr<talcite::ui::MenuItem> item;
        bool outside = false;
        bool inside = false;
        bool computer = false;
    };

    std::array<std::weak_ptr<talcite::ui::Submenu>, 2> shelf_menus_;
    std::array<std::vector<Shelved>, 2> shelved_;
    Hooks menu_hooks_;
    Hooks keybar_hooks_;

    std::shared_ptr<Mailroom> mailroom_;
    std::shared_ptr<Shareroom> shareroom_;
    std::shared_ptr<Postroom> postroom_;
    std::shared_ptr<Subshell> subshell_;

    std::shared_ptr<Restocks> restocks_ = std::make_shared<Restocks>();
};

}
