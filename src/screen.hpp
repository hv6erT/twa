#pragma once

#include <cstddef>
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
#include "tal/menu.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/settings.hpp"
#include "tal/task.hpp"
#include "tal/window.hpp"

#include "about.hpp"
#include "duplicates.hpp"
#include "history.hpp"
#include "prints.hpp"
#include "historycard.hpp"
#include "album.hpp"
#include "browse.hpp"
#include "commands.hpp"
#include "fileactions.hpp"
#include "console.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "going.hpp"
#include "tidying.hpp"
#include "gallery.hpp"
#include "info.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "librarydesk.hpp"
#include "lookups.hpp"
#include "properties.hpp"
#include "report.hpp"
#include "mainmenu.hpp"
#include "opening.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "sharelogins.hpp"
#include "skins.hpp"
#include "sources.hpp"
#include "translations.hpp"
#include "tree.hpp"
#include "topbar.hpp"
#include "workspace.hpp"

namespace twa {

class PropertiesCard;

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

    void begun();

    void opened_in();

    void opened_with();

    void filtered();

    void refreshed();

    void layouted(std::shared_ptr<Card> carried = nullptr);

    void opening(Pane& pane);

    void going(std::string start, bool adding);

    void keying();

    tal::Task<void> keyed(std::weak_ptr<KeyForm> form, std::optional<std::string> key, bool checked);

    [[nodiscard]] static std::string refusal_of(const tal::net::Response& answer);

    void optioned(OptionsPart part = OptionsPart::look);

    void contexted(tal::Spot at);

    void carded(Card& card, tal::Spot at);

    void columned(FolderCard& card, tal::Spot at);

    void moving(const std::weak_ptr<Card>& held);

    void travelled();

    void followed(std::string_view asked);

    [[nodiscard]] std::shared_ptr<Following> properties_for(const FolderCard& source);

    [[nodiscard]] tal::Task<void> refit(std::weak_ptr<Following> card);

    void retargeted();

    void relocated(const std::vector<Operation::Trace>& traces, bool undoing);

    void logs_held();

    [[nodiscard]] PropertiesCard* properties_card() const;

    [[nodiscard]] bool properties_copied();

    [[nodiscard]] Operations& operations() const { return *operations_; }

    [[nodiscard]] Journal& journal() const { return *journal_; }

    [[nodiscard]] Checks& checks() const { return *checks_; }

    [[nodiscard]] Releases& releases() const { return *releases_; }

    void destined(Operation::Kind kind);

    void undone();

    void redone();

    void queued();

    void quitting();

private:
    class Popup;

    void commanded();

    void keys_checked();

    void about();

    void licenced(Licence which);

    void reported(PropertiesCard& card, std::optional<tal::Spot> at);

    [[nodiscard]] tal::Task<void> report_copied(std::weak_ptr<PropertiesCard> card, std::string text);

    [[nodiscard]] tal::Task<void> report_saved(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, tal::Path where, std::string text);

    void side_shown(PropertiesCard& card, const tal::fs::Entry& entry);

    void catalogued();

    void applied();

    [[nodiscard]] tal::Task<void> kept_settings();

    void showed();

    [[nodiscard]] std::vector<std::shared_ptr<Source>> consulted(bool music) const;

    void skinned();

    [[nodiscard]] tal::Task<void> respoken();

    [[nodiscard]] tal::Task<void> translated(tal::Path folder, bool first);

    [[nodiscard]] tal::Task<void> reread(tal::Path folder);

    [[nodiscard]] tal::Task<void> sampled(tal::Path folder);

    [[nodiscard]] tal::Task<void> completed(tal::Path folder, std::string code);

    void said_back(std::string text);

    void reworded();

    void asked_option(const OptionAsked& what);

    void item_asked(const ItemAsked& what);

    [[nodiscard]] tal::Task<void> arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    void intaken(const std::shared_ptr<Intake>& intake);

    void intake_done(std::weak_ptr<Intake> intake);

    [[nodiscard]] tal::Task<void> intake_let_go(std::weak_ptr<Intake> intake);

    void intake_titling(std::weak_ptr<Intake> intake, std::size_t item, std::string typed);

    void postering();

    [[nodiscard]] tal::Task<void> postering_from(std::weak_ptr<FolderCard> card, tal::fs::Entry entry);

    void posters_shown(tal::Port<tal::fs::Files> files, Item item, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> postered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, Form kind, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> thumbed(std::weak_ptr<PosterForm> form, std::size_t first);

    [[nodiscard]] tal::Task<void> poster_taken(std::weak_ptr<PosterForm> form, tal::Port<tal::fs::Files> files, Item item, std::string address);

    void covers_shown(AlbumCard& card);

    [[nodiscard]] tal::Task<void> covered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> cover_taken(std::weak_ptr<PosterForm> form, std::weak_ptr<AlbumCard> card, std::string address);

    void filling(PropertiesCard& info);

    void identifying(PropertiesCard& info);

    void album_searching(AlbumCard& album);

    [[nodiscard]] tal::Task<void> identified(std::weak_ptr<PropertiesCard> info, std::shared_ptr<Inquiry> inquiry, Recognized made);

    [[nodiscard]] tal::Task<void> filled(std::weak_ptr<FillForm> form, std::weak_ptr<PropertiesCard> info, std::shared_ptr<Inquiry> inquiry);

    void recording(const std::string& id);

    void valued(const ValuesAsked& what);

    void save_ended(PropertiesCard& card);

    [[nodiscard]] bool kept_unsaved();

    [[nodiscard]] tal::Task<void> reruled(std::string extension);

    [[nodiscard]] tal::json::Value recorded() const;

    void linked();

    [[nodiscard]] Pane* beside(const Pane& from);

    tal::Task<void> launched(tal::Path file);

    void ran(const tal::Command& command, const tal::Path& file);

    void consoled(const tal::Command& command, const tal::Path& file);

    void shelled();

    [[nodiscard]] tal::Path active_folder() const;

    void treed();

    void tree_opened(const tal::Path& folder);

    void pinned(const tal::Path& folder);

    tal::Task<void> spawned(tal::Command command, tal::Path file);

    tal::Task<void> opened(tal::Path file, tal::Task<tal::Opened> work);

    void refused(const tal::Path& file, const std::string& why);

    tal::Task<void> offered(tal::Path file);

    void held(Card& card);

    void popped(std::shared_ptr<Popup> popup, std::optional<tal::Spot> at);

    [[nodiscard]] tal::Layers* layers() const;

    [[nodiscard]] FolderCard* folder_card() const;

    [[nodiscard]] TreeCard* tree_card() const;

    [[nodiscard]] std::shared_ptr<Card> fresh(const Pane* pane = nullptr) const;

    void hinted();

    void parted();

    [[nodiscard]] std::vector<Offer> offered(const FolderCard& from) const;

    void delivered(const Delivered& what);

    std::shared_ptr<tal::Window> shown(std::shared_ptr<tal::Window> window);

    void footed(const tal::Window* by, std::string keys);

    tal::Task<void> aimed(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    void browsing(tal::Port<tal::fs::Files> files, const tal::Path& from, bool computer, std::function<void(tal::Path)> chosen, Browsing choosing = Browsing::folder);

    void pointed(DestinationForm& form, tal::Spot screen) const;

    [[nodiscard]] std::vector<PaneFolder> pane_folders() const;

    tal::Task<void> opened_at(std::weak_ptr<OpenForm> form, std::weak_ptr<tal::Node> pane, tal::Path folder);

    tal::Task<void> gone(std::weak_ptr<GoForm> form, std::string typed);

    tal::Port<tal::fs::Files> files_;
    tal::Port<tal::Clipboard> clipboard_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Desktop> desktop_;
    tal::Path home_;
    Commands commands_;
    std::vector<std::pair<std::string, std::function<std::string()>>> wording_;
    std::shared_ptr<Options> options_;
    std::vector<std::shared_ptr<Source>> every_source_;
    TopBar* top_ = nullptr;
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
    tal::Label* summary_ = nullptr;
    tal::Row* bar_ = nullptr;
    std::shared_ptr<tal::Label> told_keys_;
    std::vector<std::shared_ptr<tal::Node>> bar_kept_;
    std::vector<std::pair<const tal::Window*, std::string>> told_;
    std::shared_ptr<Operations> operations_ = std::make_shared<Operations>();
    std::shared_ptr<Journal> journal_ = std::make_shared<Journal>();
    std::shared_ptr<Checks> checks_ = std::make_shared<Checks>();
    std::shared_ptr<Releases> releases_ = std::make_shared<Releases>();
    std::unique_ptr<Chronicle> chronicle_;
    std::unique_ptr<Printer> printer_;
    std::shared_ptr<std::set<std::string>> spared_ = std::make_shared<std::set<std::string>>();
    std::shared_ptr<std::set<std::string>> held_ = std::make_shared<std::set<std::string>>();
    std::vector<std::string> targets_;
    bool quitting_ = false;
    bool quit_saved_ = false;
    std::vector<std::weak_ptr<PropertiesCard>> closing_;
    std::optional<tal::json::Value> properties_kept_;
    bool swallowing_ = false;
    std::unique_ptr<LibraryDesk> library_;
    std::unique_ptr<ShareLogins> logins_;
    std::unique_ptr<FileActions> actions_;
    std::unique_ptr<ReleaseLookups> lookups_;
    std::vector<std::shared_ptr<Intake>> intakes_;
    tal::Scope works_;
    std::string broken_;
    std::string first_;
    std::string skin_shown_;
    std::string spoken_;
    bool speaking_ = false;
    bool again_ = false;
    bool texts_watched_ = false;
    std::size_t starting_ = 1;
    tal::Hooks hooks_;
};

}
