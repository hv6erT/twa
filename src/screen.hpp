#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/layouts.hpp"
#include "tal/menu.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/settings.hpp"
#include "tal/task.hpp"
#include "tal/window.hpp"

#include "about.hpp"
#include "history.hpp"
#include "prints.hpp"
#include "historycard.hpp"
#include "album.hpp"
#include "alternate.hpp"
#include "bin.hpp"
#include "browse.hpp"
#include "commands.hpp"
#include "fileactions.hpp"
#include "console.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "imdbsource.hpp"
#include "going.hpp"
#include "tidying.hpp"
#include "info.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
#include "memoryform.hpp"
#include "memoryintake.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "librarydesk.hpp"
#include "lookups.hpp"
#include "properties.hpp"
#include "report.hpp"
#include "archivelocks.hpp"
#include "backedfiles.hpp"
#include "mainmenu.hpp"
#include "opening.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "sharelogins.hpp"
#include "skins.hpp"
#include "sources.hpp"
#include "translations.hpp"
#include "tree.hpp"
#include "workspace.hpp"

namespace twa {

class PropertiesCard;
class Shortcut;

struct Quit : tal::Event {};

class Screen : public tal::Window {
public:
    Screen(tal::Port<tal::fs::Files> files, tal::Port<tal::Clipboard> clipboard, tal::Port<tal::Processes> processes, tal::Port<tal::Desktop> desktop, tal::Path home,
           std::optional<std::string> layout = std::nullopt, std::shared_ptr<tal::Settings> settings = nullptr, std::shared_ptr<const Skins> skins = nullptr,
           std::shared_ptr<const Translations> translations = nullptr);

    [[nodiscard]] Workspace& workspace() const { return *workspace_; }

    [[nodiscard]] Options& options() const { return *options_; }

    [[nodiscard]] bool speaking() const { return speaking_; }

    [[nodiscard]] const Commands& commands() const { return commands_; }

    [[nodiscard]] const std::string& broken() const { return broken_; }

    [[nodiscard]] std::optional<std::string> layout() const;

    [[nodiscard]] MainMenu& menu() const { return *menu_; }

    [[nodiscard]] tal::MenuBar& menubar() const { return *menubar_; }

    [[nodiscard]] const std::vector<std::string>& notices() const { return notices_; }

    void begin();

    void open_in();

    void open_with();

    void edit();

    void paste_link();

    void eject_chosen();

    void set_elevation(tal::Port<tal::fs::Elevation> one);

    [[nodiscard]] std::optional<tal::fs::Volume> volume_chosen() const;

    void show_filter();

    void refresh_commands();

    void show_layouts(std::shared_ptr<Card> carried = nullptr);

    void ask_card_folder(Pane& pane);

    void ask_go_to(std::string start, bool adding);

    void ask_key(std::string source);

    tal::Task<void> keep_key(std::weak_ptr<KeyForm> form, std::string source, std::optional<std::string> key, bool checked);

    void ask_imdb(bool adding = false);

    tal::Task<void> ask_imdb_sizes(std::weak_ptr<ImdbForm> form);

    tal::Task<void> remove_imdb();

    tal::Task<void> reread_imdb_date();

    void follow_imdb_fetch();

    [[nodiscard]] static std::string refusal_of(const tal::net::Response& answer);

    void show_options(OptionsPart part = OptionsPart::look);

    void show_removal(const tal::Path& root);

    void show_context_menu(FolderView& view, tal::Spot at);

    void show_card_menu(Card& card, tal::Spot at);

    void show_column_menu(FolderCard& card, tal::Spot at);

    void divide_pane(Side side);

    void move_card(const std::weak_ptr<Card>& held);

    void show_history_menu();

    void follow_with(std::string_view asked);

    [[nodiscard]] std::shared_ptr<Following> properties_for(const FolderCard& source) const;

    [[nodiscard]] tal::Task<void> refit(std::weak_ptr<Following> card);

    void retarget();

    void relocate(const std::vector<Operation::Trace>& traces, bool undoing);

    void follow_found(const std::vector<Operation::Trace>& traces, bool undoing);

    void hold_logs();

    void show_occupied();

    [[nodiscard]] PropertiesCard* properties_card() const;

    [[nodiscard]] bool copy_properties();

    [[nodiscard]] Operations& operations() const { return *operations_; }

    [[nodiscard]] ImdbSource& imdb() const { return *imdb_; }

    [[nodiscard]] Journal& journal() const { return *journal_; }

    [[nodiscard]] Checks& checks() const { return *checks_; }

    [[nodiscard]] Releases& releases() const { return *releases_; }

    void start_sending(Sent what);

    enum class Unpacking { here, named, chosen };

    void unpack_current(Unpacking how);

    void start_packing();

    void rename();

    [[nodiscard]] tal::Task<void> give_renaming(std::shared_ptr<FolderCard> card, Renaming given, std::vector<NewName> names);

    void undo();

    void redo();

    void show_queue();

    void quit();

private:
    class Popup;

    std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> fill_positions(Popup& popup, const std::vector<std::string>& ids);

    std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> fill_strip(Popup& popup, const std::vector<std::string>& ids);

    [[nodiscard]] std::shared_ptr<tal::Action> position_of(const std::string& id, std::optional<char32_t> letter) const;

    void run_command(tal::Action& one, const std::string& id);

    tal::Task<void> grey_paste(std::shared_ptr<tal::Action> paste);

    tal::Task<void> show_folder_properties(tal::Port<tal::fs::Files> files, tal::Path folder);

    void add_commands();

    void add_command(std::string id, std::function<std::string()> text, std::function<void()> what);

    void add_folder_command(std::string id, std::function<std::string()> text, std::function<void(FolderCard&)> what);

    void add_screen_commands();

    void add_folder_commands();

    void add_properties_commands();

    void add_file_commands();

    void add_sorting_commands();

    void check_keys();

    void show_about();

    void show_licence(Licence which);

    void show_settings_file(const tal::Path& file);

    void ask_report(PropertiesCard& card, std::optional<tal::Spot> at);

    [[nodiscard]] tal::Task<void> copy_report(std::weak_ptr<PropertiesCard> card, std::string text);

    [[nodiscard]] tal::Task<void> save_report(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, tal::Path where, std::string text);

    void show_side(PropertiesCard& card, const tal::fs::Entry& entry);

    void answer_task(const TaskAsked& what);

    void show_task_menu(const std::shared_ptr<Operation>& one, std::optional<tal::Spot> at);

    void list_commands();

    void apply_options();

    [[nodiscard]] tal::Task<void> keep_settings();

    void show_listing();

    [[nodiscard]] std::vector<std::shared_ptr<Source>> consulted(Subject subject) const;

    [[nodiscard]] std::vector<std::shared_ptr<Source>> asked_when_weighed(Holding holding) const;

    void apply_skin();

    [[nodiscard]] tal::Task<void> speak_chosen();

    [[nodiscard]] tal::Task<void> read_translations(tal::Path folder, bool first);

    [[nodiscard]] tal::Task<void> reread(tal::Path folder);

    [[nodiscard]] tal::Task<void> save_template(tal::Path folder);

    [[nodiscard]] tal::Task<void> fill_missing(tal::Path folder, std::string code);

    void say_back(std::string text);

    void reword();

    void change_option(const OptionAsked& what);

    struct Arriving {
        std::weak_ptr<tal::Window> window{};
        std::weak_ptr<Intake> intake{};
        std::weak_ptr<MemoryIntake> gathering{};

        [[nodiscard]] bool running() const;
    };

    [[nodiscard]] std::optional<std::pair<tal::Path, Shelf>> library_seen(const tal::Path& folder) const;

    Arriving bring_in(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, std::optional<Answer> clashing, tal::fs::Archives::Key key,
                      const std::optional<std::pair<tal::Path, Shelf>>& found);

    [[nodiscard]] tal::Task<void> take_arrival(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to,
                                               std::optional<Answer> clashing = std::nullopt);

    std::shared_ptr<IntakeForm> open_intake(const std::shared_ptr<Intake>& intake, std::shared_ptr<Suggestions> suggestions = nullptr);

    [[nodiscard]] tal::Task<void> copy_missing(std::string text);

    std::shared_ptr<MemoryForm> open_gathering(const std::shared_ptr<MemoryIntake>& intake);

    void let_go_gathering_later(std::weak_ptr<MemoryIntake> intake);

    [[nodiscard]] tal::Task<void> let_go_gathering(std::weak_ptr<MemoryIntake> intake);

    void let_go_intake_later(std::weak_ptr<Intake> intake);

    [[nodiscard]] tal::Task<void> let_go_intake(std::weak_ptr<Intake> intake);

    void listen_to_intake(const std::shared_ptr<Intake>& intake);

    void listen_to_gathering(const std::shared_ptr<MemoryIntake>& intake);

    void review_library();

    std::shared_ptr<Operation> begin_review(const tal::Path& root, const Library& library);

    std::shared_ptr<tal::Form> show_review(const std::shared_ptr<Operation>& one);

    [[nodiscard]] std::shared_ptr<Operation> review_of(const tal::Path& root) const;

    void hand_over_review(const tal::Path& root);

    void prune_reviews();

    [[nodiscard]] tal::Task<void> seek_link(tal::Path where, std::string typed);

    void record_key(const std::string& id);

    void ask_values(const ValuesAsked& what);

    void finish_saving(PropertiesCard& card);

    [[nodiscard]] bool ask_unsaved();

    [[nodiscard]] tal::Task<void> ask_rule(std::string extension);

    [[nodiscard]] tal::json::Value recorded() const;

    void link_cards();

    [[nodiscard]] Pane* open_pane_beside(const Pane& from);

    tal::Task<void> launch(tal::Path file);

    void preview();

    tal::Task<void> preview_unlocked(tal::Port<tal::fs::Files> files, tal::fs::Entry entry);

    void run_program(const tal::Command& command, const tal::Path& file);

    void open_console(const tal::Command& command, const tal::Path& file);

    void open_shell();

    [[nodiscard]] tal::Path active_folder() const;

    void show_tree();

    void open_from_tree(const tal::Path& folder);

    void pin(const tal::Path& folder);

    tal::Task<void> spawn(tal::Command command, tal::Path file);

    tal::Task<void> await_opening(tal::Path file, tal::Task<tal::Opened> work);

    void say_refused(const tal::Path& file, const std::string& why);

    tal::Task<void> offer_programs(tal::Path file);

    tal::Task<void> edit_files(std::vector<tal::Path> files);

    void begin_sending(FolderCard& card, Sent what, std::vector<tal::fs::Entry> entries, std::vector<tal::fs::Entry> inside = {});

    [[nodiscard]] tal::Task<void> give_sending(Sending given);

    void start_comparing();

    [[nodiscard]] tal::Task<void> ask_synchronizing(std::shared_ptr<FolderCard> card);

    [[nodiscard]] tal::Task<void> synchronize(std::shared_ptr<FolderCard> card, std::vector<SyncStep> steps);

    void show_versions();

    void offer_courses(Popup& popup, FolderCard& card, std::size_t row, std::vector<std::string> texts);

    [[nodiscard]] tal::Task<void> give_packing(Sending given, std::optional<tal::archive::Lock> lock);

    [[nodiscard]] tal::Task<std::shared_ptr<Operation>> rewrite(tal::Port<tal::fs::Files> files, Rewrite job);

    [[nodiscard]] tal::Task<void> rewrite_asked(tal::Port<tal::fs::Files> files, Rewrite job);

    void browse_target(const TargetBrowseAsked& asked);

    void show_sending();

    [[nodiscard]] bool point_target(const tal::MouseEvent& what);

    [[nodiscard]] tal::Task<void> paste_link_into(tal::Port<tal::fs::Files> files, tal::Path to);

    tal::Task<void> make_links(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, LinkKind kind, bool named);

    void offer_shortcuts(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, bool named);

    void say_unlinked(const std::string& why);

    tal::Task<void> eject_volume(tal::fs::Volume volume);

    void offer_eject_again(tal::fs::Volume volume, std::string why);

    void say_uneject(const std::string& why);

    void heed_elevation();

    tal::Task<void> await_elevation_end();

    void show_lifted_mark();

    void run_editor(const Editor& editor, const std::vector<tal::Path>& files);

    void ask_editor(std::vector<tal::Path> files);

    void choose_editor(std::vector<tal::Path> then);

    void ask_closing(Card& card);

    void pop(std::shared_ptr<Popup> popup, std::optional<tal::Spot> at);

    void show_naming(const NamingShown& what);

    [[nodiscard]] tal::Layers* layers() const;

    [[nodiscard]] FolderCard* folder_card() const;

    [[nodiscard]] TreeCard* tree_card() const;

    [[nodiscard]] std::shared_ptr<Card> fresh(const Pane* pane = nullptr) const;

    void show_hint();

    void make_parts();

    [[nodiscard]] std::vector<Offer> offered(const FolderCard& from) const;

    void hint_panes();

    void show_bar_again();

    void offer_delivery(const Delivered& what);

    void reread_tags(const std::vector<Operation::Trace>& traces);

    void follow_trash(const std::vector<Operation::Trace>& traces);

    void show_trash();

    std::shared_ptr<tal::Window> open_window(std::shared_ptr<tal::Window> window);

    void show_keys(const tal::Window* by, std::string keys);

    void carry_out(const PaneChosen& what);

    void queue(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, const tal::Path& to, std::optional<Answer> clashing = std::nullopt);

    tal::Task<void> make_then_queue(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, std::optional<Answer> clashing = std::nullopt);

    void give_back(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned);

    tal::Task<void> unpack(tal::Port<tal::fs::Files> files, tal::fs::Entry archive, tal::Path folder, Unpacking how);

    std::shared_ptr<BrowseForm> open_browsing(tal::Port<tal::fs::Files> files, const tal::Path& from, bool computer, Browsing choosing = Browsing::folder);

    [[nodiscard]] std::vector<PaneFolder> pane_folders() const;

    tal::Task<void> open_card_at(std::weak_ptr<OpenForm> form, std::weak_ptr<tal::Node> pane, tal::Path folder);

    tal::Task<void> go_to(std::weak_ptr<GoForm> form, std::string typed);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<SystemTrash> trash_;
    tal::Port<tal::Clipboard> clipboard_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Desktop> desktop_;
    tal::Path home_;
    Commands commands_;
    std::vector<std::pair<std::string, std::function<std::string()>>> wording_;
    std::shared_ptr<Options> options_;
    std::vector<std::shared_ptr<Source>> every_source_;
    std::shared_ptr<ImdbSource> imdb_;
    std::optional<std::vector<std::uint64_t>> imdb_sizes_;
    std::optional<std::uint64_t> crew_size_;
    std::optional<std::uint64_t> names_size_;
    std::weak_ptr<Operation> imdb_fetch_;
    LayoutsBar* top_ = nullptr;
    tal::MenuBar* menubar_ = nullptr;
    tal::Label* menu_key_ = nullptr;
    std::unique_ptr<MainMenu> menu_;
    FilterKeys switch_keys_;
    std::vector<std::string> notices_;
    bool layout_newer_ = false;
    Workspace* workspace_ = nullptr;
    std::shared_ptr<tal::Palette> palette_;
    std::string choosing_;
    tal::Label* hint_ = nullptr;
    TaskBar* tasks_ = nullptr;
    tal::Label* summary_ = nullptr;
    Alternate* foot_ = nullptr;
    tal::Row* bar_ = nullptr;
    Bin* bin_ = nullptr;
    tal::Row* naming_ = nullptr;
    tal::Label* naming_title_ = nullptr;
    tal::Label* naming_said_ = nullptr;
    std::shared_ptr<tal::Label> told_keys_;
    std::vector<std::shared_ptr<tal::Node>> bar_kept_;
    std::vector<std::pair<const tal::Window*, std::string>> told_;
    std::shared_ptr<Operations> operations_ = std::make_shared<Operations>();
    std::shared_ptr<Journal> journal_ = std::make_shared<Journal>();
    std::shared_ptr<Checks> checks_ = std::make_shared<Checks>();
    std::shared_ptr<Releases> releases_ = std::make_shared<Releases>();
    std::shared_ptr<BackedFiles> backed_;
    std::unique_ptr<Chronicle> chronicle_;
    std::unique_ptr<Printer> printer_;
    std::shared_ptr<std::set<std::string>> spared_ = std::make_shared<std::set<std::string>>();
    std::shared_ptr<std::set<std::string>> held_ = std::make_shared<std::set<std::string>>();
    std::vector<Occupied> occupied_;
    std::vector<std::string> targets_;
    bool quitting_ = false;
    bool quit_saved_ = false;
    std::vector<std::weak_ptr<PropertiesCard>> closing_;
    std::optional<tal::json::Value> properties_kept_;
    bool swallowing_ = false;
    bool sending_shown_ = false;
    std::vector<std::string> masks_;
    std::unique_ptr<LibraryDesk> library_;
    std::unique_ptr<ShareLogins> logins_;
    std::unique_ptr<ArchiveLocks> locks_;
    std::unique_ptr<FileActions> actions_;
    std::unique_ptr<ReleaseLookups> lookups_;
    std::vector<std::shared_ptr<Intake>> intakes_;
    std::vector<std::shared_ptr<MemoryIntake>> gatherings_;
    std::vector<std::pair<std::weak_ptr<Operation>, std::weak_ptr<tal::Form>>> review_windows_;
    tal::Scope works_;
    std::string broken_;
    std::string first_;
    std::string skin_shown_;
    std::string spoken_;
    bool heeding_elevation_ = false;
    std::shared_ptr<Shortcut> lifted_mark_;
    Shortcut* queue_mark_ = nullptr;
    bool speaking_ = false;
    bool again_ = false;
    bool texts_watched_ = false;
    std::size_t starting_ = 1;
    tal::Hooks hooks_;
    tal::Hooks linking_;
};

}
