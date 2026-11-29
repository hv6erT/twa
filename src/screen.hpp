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
#include "console.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "going.hpp"
#include "tidying.hpp"
#include "gallery.hpp"
#include "info.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "mainmenu.hpp"
#include "opening.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "skins.hpp"
#include "sources.hpp"
#include "translations.hpp"
#include "tree.hpp"
#include "topbar.hpp"
#include "workspace.hpp"

namespace twa {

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

    void tidying();

    void historied();

    void duplicated();

    void printing_whole();

    [[nodiscard]] tal::Task<void> printed_whole(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::Path> films);

    [[nodiscard]] tal::Task<void> reverting(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers);

    [[nodiscard]] bool shelved() const;

    [[nodiscard]] bool tidiable() const;

    void keying();

    tal::Task<void> keyed(std::weak_ptr<KeyForm> form, std::optional<std::string> key, bool checked);

    [[nodiscard]] static std::string refusal_of(const tal::net::Response& answer);

    void titling(const std::string& item);

    void optioned(OptionsPart part = OptionsPart::look);

    void contexted(tal::Spot at);

    void carded(Card& card, tal::Spot at);

    void columned(FolderCard& card, tal::Spot at);

    void moving(const std::weak_ptr<Card>& held);

    void travelled();

    void followed(bool info);

    [[nodiscard]] Operations& operations() const { return *operations_; }

    [[nodiscard]] Journal& journal() const { return *journal_; }

    void destined(Operation::Kind kind);

    void discarded(bool erase);

    void handed(tal::Handing how);

    void pasted();

    void undone();

    void redone();

    void journaled();

    void renamed();

    void created();

    void queued();

    void quitting();

private:
    class Popup;

    void commanded();

    void keys_checked();

    void about();

    void licenced(Licence which);

    void catalogued();

    void applied();

    [[nodiscard]] tal::Task<void> kept_settings();

    void showed();

    void forgetting(const FolderCard& card);

    void forgetting(const tal::fs::Share& share);

    void logging_in(FolderCard& card, const tal::fs::Share& share, bool system);

    void gio_login(FolderCard& card, const tal::fs::Share& share);

    [[nodiscard]] tal::Task<void> gio_ended(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderCard> asking, tal::fs::Share share);

    void placed_anew();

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

    void clashing(TidyCard& card, std::size_t item);

    void plainly(TidyCard& card);

    [[nodiscard]] tal::Task<void> plainly_later(std::weak_ptr<TidyCard> card);

    void postering();

    [[nodiscard]] tal::Task<void> postering_from(std::weak_ptr<FolderCard> card, tal::fs::Entry entry);

    void posters_shown(tal::Port<tal::fs::Files> files, Item item, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> postered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, Form kind, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> thumbed(std::weak_ptr<PosterForm> form, std::size_t first);

    [[nodiscard]] tal::Task<void> poster_taken(std::weak_ptr<PosterForm> form, tal::Port<tal::fs::Files> files, Item item, std::string address);

    void covers_shown(AlbumCard& card);

    [[nodiscard]] tal::Task<void> covered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> cover_taken(std::weak_ptr<PosterForm> form, std::weak_ptr<AlbumCard> card, std::string address);

    void filling(InfoCard& info);

    [[nodiscard]] tal::Task<void> filled(std::weak_ptr<FillForm> form, std::weak_ptr<InfoCard> info, std::shared_ptr<Inquiry> inquiry);

    void propertied(const PropertyAsked& what);

    void carried_over();

    void carried_none();

    [[nodiscard]] tal::Task<void> carrying(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<Field> fields, std::size_t pane);

    [[nodiscard]] tal::Task<void> altered(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, Alteration>> changes);

    void recording(const std::string& id);

    [[nodiscard]] tal::Task<void> reruled(std::string extension);

    [[nodiscard]] tal::json::Value recorded() const;

    void linked();

    [[nodiscard]] Pane* beside(const Pane& from);

    tal::Task<void> launched(tal::Path file);

    void ran(const tal::Command& command, const tal::Path& file);

    void consoled(const tal::Command& command, const tal::Path& file);

    void shelled();

    void founding();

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

    [[nodiscard]] std::vector<tal::fs::Entry> chosen() const;

    [[nodiscard]] std::vector<Offer> offered(const FolderCard& from) const;

    void asked(std::shared_ptr<Operation> one = nullptr);

    void summed();

    void clipped();

    tal::Task<void> pasting(tal::Port<tal::fs::Files> files, tal::Path to);

    void delivered(const Delivered& what);

    template <typename W>
    std::shared_ptr<W> shown(std::shared_ptr<W> window);

    tal::Task<void> aimed(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    void browsing(tal::Port<tal::fs::Files> files, const tal::Path& from, bool computer, std::function<void(tal::Path)> chosen, Browsing choosing = Browsing::folder);

    void pointed(DestinationForm& form, tal::Spot screen) const;

    [[nodiscard]] std::vector<PaneFolder> pane_folders() const;

    tal::Task<void> opened_at(std::weak_ptr<OpenForm> form, std::weak_ptr<tal::Node> pane, tal::Path folder);

    tal::Task<void> gone(std::weak_ptr<GoForm> form, std::string typed);

    tal::Task<void> named(std::weak_ptr<NameForm> form, tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to);

    [[nodiscard]] tal::Task<std::string> renaming(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to);

    tal::Port<tal::fs::Files> files_;
    tal::Port<tal::Clipboard> clipboard_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Desktop> desktop_;
    std::optional<tal::Handed> handed_;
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
    std::shared_ptr<Operations> operations_ = std::make_shared<Operations>();
    std::shared_ptr<Journal> journal_ = std::make_shared<Journal>();
    std::unique_ptr<Chronicle> chronicle_;
    std::unique_ptr<Printer> printer_;
    std::shared_ptr<std::set<std::string>> spared_ = std::make_shared<std::set<std::string>>();
    std::weak_ptr<QuestionForm> asking_;
    std::weak_ptr<Operation> waived_;
    std::vector<std::string> targets_;
    bool quitting_ = false;
    bool swallowing_ = false;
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
