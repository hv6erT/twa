#include "screen.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/layouts.hpp"
#include "tal/menu.hpp"
#include "tal/share.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "arrangement.hpp"
#include "bookcard.hpp"
#include "booksources.hpp"
#include "comiccard.hpp"
#include "comicsources.hpp"
#include "carried.hpp"
#include "console.hpp"
#include "library.hpp"
#include "following.hpp"
#include "opening.hpp"
#include "info.hpp"
#include "panewords.hpp"
#include "preview.hpp"
#include "properties.hpp"
#include "queue.hpp"
#include "reviewreading.hpp"
#include "said.hpp"
#include "shortcut.hpp"
#include "synctext.hpp"
#include "trashledger.hpp"

namespace twa {

namespace {

// A volume as the windows of ejecting name it: its label and its place, or its place alone.
std::string volume_named(const tal::fs::Volume& one) { return one.label.empty() ? one.where.text() : one.label + " (" + one.where.text() + ")"; }

#ifdef _WIN32
constexpr bool windows = true;
#else
constexpr bool windows = false;
#endif

// How many masks of renaming are offered again.
constexpr std::size_t masks_kept = 8;

// What the name of a link of `kind` ends with: ".lnk" for a shortcut, nothing for a symbolic link.
[[nodiscard]] std::string ending_of(LinkKind kind) { return kind == LinkKind::shortcut ? ".lnk" : std::string{}; }

}

// A menu in a modal window, in the class "popup" (as tal's menus stand in: no frame but the menu's,
// so the title does not show): each choice runs what it was given and then closes the window; its
// keys and letters run it too. Esc, or a press outside it, closes it with nothing run.
class Screen::Popup : public tal::Window {
public:
    // A popup titled `named`.
    explicit Popup(std::string named) : Window(std::move(named), tal::Modal::yes) {
        add_class("popup");
        menu_ = &children().add<tal::Menu>();

        heard_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
            if (what.press != tal::Press::down || &what.target() != this) return;

            const std::optional<tal::Spot> here = local(what.screen);

            if (here && here->x >= 0 && here->y >= 0 && here->x < area().size.wide && here->y < area().size.high) return;

            what.take();
            close();
        }));
    }

    // Adds the choice `one`, which does `effect` (a hook on its `Run`) and then closes the popup.
    // Its letter shows on the right, as its key; a key it had besides (Enter, an arrow) still runs
    // it.
    void add(std::shared_ptr<tal::Action> one, tal::Hook effect) {
        if (const std::optional<char32_t> letter = one->letter()) {
            if (const std::optional<tal::Key> besides = one->key()) {
                auto alias = std::make_shared<tal::Action>(one->text(), std::nullopt, besides);

                heard_.add(alias->on<tal::Run>([one](tal::Run&) { one->run(); }));
                bind(alias);
                aliases_.push_back(std::move(alias));
            }

            one->set_letter(std::nullopt);
            one->set_key(tal::Key{*letter});
        }

        menu_->add(one);
        bind(one);
        heard_.add(std::move(effect));
        heard_.add(one->on<tal::Run>([this](tal::Run&) { close(); }));
    }

    // Adds `one` as it is, its letter marked in its text and its key on the right, as in the menus
    // of the bar; run, it closes the popup.
    void offer(std::shared_ptr<tal::Action> one) {
        menu_->add(one);
        bind(one);
        heard_.add(one->on<tal::Run>([this](tal::Run&) { close(); }));
    }

    // A line between choices.
    void add_separator() { menu_->add_separator(); }

    // The buttons of `actions` at the foot of the menu, their icons alone (`tal::Menu::strip`),
    // their keys bound to the popup; run, each closes it.
    void strip(std::vector<std::shared_ptr<tal::Action>> actions) {
        for (const std::shared_ptr<tal::Action>& one : actions) {
            bind(one);
            heard_.add(one->on<tal::Run>([this](tal::Run&) { close(); }));
        }

        menu_->set_strip(std::move(actions));
    }

private:
    tal::Menu* menu_ = nullptr;
    std::vector<std::shared_ptr<tal::Action>> aliases_;
    tal::Hooks heard_;
};

// The screen of twa, in the class "screen", filling the terminal: the bar over the panes
// (`LayoutsBar`), whose "⊞ Layout" opens the window of the layouts; the workspace, an empty pane of
// which opens the window of a new card's folder (`ask_card_folder`); and the foot of the screen
// (class "bar"): the commonest commands with their keys (`Shortcut`), a hint, the summary of the
// operations, a click on which shows their view (or, while none goes on, what twa gave the
// clipboard), and the queue, Options and the system's trash (`SystemTrash`, which the screen
// follows and gives the folder cards) at the right end. While folder entries or a card are carried,
// the foot is the bin (`Bin`): entries dropped there go to the trash as by Del, a card dropped
// there closes. Copy, Cut and Paste go through `clipboard`, the system's. The options come from
// `settings`, the text of the saved settings, when it reads (else they stand as at first); the
// skins they offer from `skins` (twa's own when none), those that did not read said at the start;
// the languages from `translations` the same way (read from the folder "texts" beside the settings
// when none come), that folder watched and a change in it read and spoken at once. The language the
// options choose is the one spoken (main speaks it first); another chosen later is spoken at once,
// every text of the screen with it, and a skin chosen or tried shows at once. The panes and their
// cards come from `layout`, the text of a saved layout, when it reads and the options bring it back
// (only its folder cards, when they say so); else, or when it does not (`broken` then knows why,
// and nothing is said of it), one pane shows `home`. Files open through `desktop`, programs run
// through `processes` (`launch`); a card whose program still runs asks before it closes
// (`ask_closing`). Keys run the commands bound to them once nothing inside takes them, and F1–F20
// before anything inside, so a program in a console never gets them; while panes are being chosen a
// digit chooses that pane, Enter the active one, the letter of a new card (to open an entry) a new
// card in the active one, Esc gives up, and other keys do nothing; a press of the mouse chooses the
// pane under it ("+" on its strip a new card there), or else gives up, and the rest of that click
// goes no further. A click of the right button on a folder view opens the menu of the entry under
// it (on the titles of its columns, the menu of the columns, `show_column_menu`), one on a card on
// a pane's strip the menu of that card (`show_card_menu`). Something carried says where it goes
// only as what lies under the pointer now says (`Carriage::clear_aim` first), and over anything
// besides the workspace it leaves its panes neither taking nor aiming, whatever takes it (the
// screen hears it before the rest). The cards of the layout that follow others follow them again.
Screen::Screen(tal::Port<tal::fs::Files> files, tal::Port<tal::Clipboard> clipboard, tal::Port<tal::Processes> processes, tal::Port<tal::Desktop> desktop,
               tal::Path home, std::optional<std::string> layout, std::shared_ptr<tal::Settings> settings, std::shared_ptr<const Skins> skins,
               std::shared_ptr<const Translations> translations)
    : files_(std::move(files)), clipboard_(std::move(clipboard)), processes_(std::move(processes)), desktop_(std::move(desktop)), home_(std::move(home)),
      options_(settings != nullptr ? std::make_shared<Options>(std::move(settings)) : std::make_shared<Options>()),
      every_source_{std::make_shared<TmdbSource>(), std::make_shared<WikidataSource>(), std::make_shared<TvmazeSource>(), std::make_shared<AnilistSource>(), std::make_shared<MusicBrainzSource>(), std::make_shared<AcoustidSource>(), std::make_shared<CoverArtSource>(),
                    std::make_shared<NationalLibrarySource>(), std::make_shared<OpenLibrarySource>(), std::make_shared<NationalComicsSource>(), std::make_shared<AnilistMangaSource>(), std::make_shared<ComicVineSource>()} {
    add_class("screen");
    full = true;
    operations_->set_desktop(desktop_);

    if (options_->settings().newer()) notices_.push_back(said::settings::newer());

    if (skins != nullptr) {
        for (const SkinTrouble& one : skins->troubles()) notices_.push_back(said::skins::broken(one.file, one.why));

        options_->set_skins(std::move(skins));
    }

    if (translations != nullptr) {
        for (const TranslationTrouble& one : translations->troubles()) notices_.push_back(said::translations::broken(one.file, one.why));

        options_->set_translations(translations);
    }

    if (const tal::Path folder = texts_folder(*options_); !folder.empty()) works_.run(read_translations(folder, translations == nullptr));

    spoken_ = options_->language();
    imdb_ = std::make_shared<ImdbSource>(files_);
    imdb_->place(imdb_folder(options_->settings().where()));
    every_source_.push_back(imdb_);
    works_.run(reread_imdb_date());

    tal::Column& column = children().add<tal::Column>();
    tal::Row& over = column.children().add<tal::Row>();

    over.add_class("top");

    menu_key_ = &over.children().add<tal::Label>();
    menu_key_->add_class("menukey");
    menubar_ = &over.children().add<tal::MenuBar>();
    menubar_->folded = said::top::menu();
    menubar_->set_share(tal::Share{1, 0});
    top_ = &over.children().add<LayoutsBar>(pane_words());
    over.set_share(tal::Share{0, 0, 2});
    workspace_ = &column.children().add<Workspace>();

    foot_ = &column.children().add<Alternate>();
    foot_->set_share(tal::Share{0, 0, 1});

    tal::Row& bar = foot_->children().add<tal::Row>(2);

    bar_ = &bar;
    bar.add_class("bar");
    bin_ = &foot_->children().add<Bin>();
    naming_ = &foot_->children().add<tal::Row>(1);
    naming_->add_class("bar");
    naming_title_ = &naming_->children().add<tal::Label>();
    naming_title_->add_class("naming-title");
    naming_said_ = &naming_->children().add<tal::Label>();
    naming_said_->add_class("naming");
    naming_said_->elide = tal::Elide::end;
    naming_said_->set_share(tal::Share{1, 0});
    foot_->choose(bar);
    add_commands();
    check_keys();
    menu_ = std::make_unique<MainMenu>(*menubar_, commands_);
    list_commands();
    journal_->set_most(static_cast<std::size_t>(options_->journal_most()));
    hooks_.add(options_->on<OptionsAltered>([this](OptionsAltered&) {
        apply_options();
        works_.run(keep_settings());
    }));
    hooks_.add(options_->on<SkinTried>([this](SkinTried&) { apply_skin(); }));
    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press != tal::Press::down) return;

            refresh_commands();

            if (bin_->carried() != nullptr && (document() == nullptr || document()->carried() == nullptr)) show_bar_again();
        },
        tal::Phase::capture));
    palette_ = std::make_shared<tal::Palette>(commands_.all(), said::palette());
    top_->show_shortcut(commands_.find("layouts")->key());

    if (const std::optional<tal::Key> key = commands_.find("menu")->key()) menu_key_->text = " " + tal::to_string(*key);

    for (const char* id : {"palette", "folder-go"}) (void)bar.children().add<Shortcut>(commands_.find(id));

    hint_ = &bar.children().add<tal::Label>();
    hint_->set_share(tal::Share{0, 0});
    tasks_ = &bar.children().add<TaskBar>();
    summary_ = &bar.children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    summary_->justify = tal::Edge::end;
    summary_->set_share(tal::Share{1, 0});
    told_keys_ = std::make_shared<tal::Label>();
    told_keys_->elide = tal::Elide::end;
    told_keys_->set_share(tal::Share{1, 0});
    make_parts();

    // While the helper with the rights of an administrator runs, its mark stands before these
    // (`heed_elevation`); a click ends it.
    lifted_mark_ = std::make_shared<Shortcut>(commands_.find("elevation-end"));
    lifted_mark_->add_class("elevated");
    queue_mark_ = &bar.children().add<Shortcut>(commands_.find("queue"));
    (void)bar.children().add<Shortcut>(commands_.find("options"));

    const Restored restoring = options_->restored();
    bool laid = false;

    if (layout) {
        try {
            const tal::json::Value record = tal::json::parsed(*layout);

            if (const tal::json::Value* kept = record.kind() == tal::json::Kind::object ? record.find("folders") : nullptr) workspace_->habits().read(*kept);

            if (const tal::json::Value* kept = record.kind() == tal::json::Kind::object ? record.find("places") : nullptr) workspace_->places().read(*kept);

            if (const tal::json::Value* kept = record.kind() == tal::json::Kind::object ? record.find("visits") : nullptr) workspace_->visits().read(*kept);

            Arrangement made = arranged(record, files_, options_);

            if (restoring == Restored::folders) keep_folder_cards(made, files_, home_, options_->sorting());

            if (restoring != Restored::none) {
                workspace_->hold(std::move(made.decks), made.shape);
                starting_ = made.active;
                laid = true;
            }

            layout_newer_ = made.newer;

            if (made.newer) notices_.push_back(said::layout::newer());
        } catch (const std::exception& one) {
            broken_ = one.what();
        }
    }

    if (!laid) workspace_->hold({Deck{{std::make_shared<FolderCard>(files_, home_, options_->sorting())}, 0}}, tal::workspace::Shape{});

    workspace_->set_favourites(options_->favourites());
    trash_ = std::make_shared<SystemTrash>(files_);
    workspace_->set_trash(trash_);
    trash_->follow();

    hint_panes();

    first_ = tal::json::written(recorded(), true);

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            if (!workspace_->choosing()) return;

            what.take();

            const std::optional<Choice::Kind> kind = workspace_->chosen_kind();
            const char32_t letter = what.key.letter();
            const std::vector<Pane*> panes = workspace_->panes();

            if (what.key == tal::Key{tal::Code::escape}) {
                workspace_->give_up_choice();
            } else if (kind == Choice::Kind::card || workspace_->active() == nullptr) {
                return;
            } else if (what.key == tal::Key{tal::Code::enter}) {
                (void)workspace_->choose_pane(*workspace_->active());
            } else if (letter >= U'1' && letter <= U'9' && static_cast<std::size_t>(letter - U'0') <= panes.size()) {
                (void)workspace_->choose_pane(*panes[static_cast<std::size_t>(letter - U'1')]);
            } else if (letter != 0 && kind == Choice::Kind::open) {
                std::string typed;

                tal::text::append_utf8(typed, letter);

                if (tal::text::folded(typed) == tal::text::folded(said::choose::key())) (void)workspace_->choose_pane(*workspace_->active(), true);
            }
        },
        tal::Phase::capture));

    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (swallowing_) {
                if (what.press != tal::Press::down) {
                    if (what.press != tal::Press::move) what.take();

                    if (what.press == tal::Press::click || what.press == tal::Press::double_click) swallowing_ = false;

                    return;
                }

                swallowing_ = false;
            }

            if (point_target(what)) {
                what.take();
                swallowing_ = true;

                return;
            }

            if (!workspace_->choosing() || what.press != tal::Press::down) return;

            what.take();
            swallowing_ = true;

            for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
                if (auto* pane = dynamic_cast<Pane*>(at)) {
                    (void)workspace_->choose_pane(*pane, pane->adding_at(what.screen));

                    return;
                }

            workspace_->give_up_choice();
        },
        tal::Phase::capture));

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            const tal::Code code = what.key.code();

            refresh_commands();

            if (code < tal::Code::f1 || code > tal::Code::f20) return;

            // F3 in the line of a sending asks for the window of the folders, not the preview.
            for (const tal::Node* at = &what.target(); at != nullptr && at != this && code == tal::Code::f3; at = at->parent())
                if (const auto* view = dynamic_cast<const FolderView*>(at); view != nullptr && view->typing_target()) return;

            what.take();
            (void)commands_.run(what.key);
        },
        tal::Phase::capture));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (commands_.run(what.key)) what.take();
    }));

    // A plain letter bound to a command (as +, - and * mark) runs it before the table of a folder
    // takes the letter as the start of a name; in a field it stays a letter.
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();

        if (letter == 0 || letter == U' ' || what.key.mods().ctrl || what.key.mods().alt || dynamic_cast<tal::Field*>(&what.target()) != nullptr) return;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if (dynamic_cast<FolderView*>(at) != nullptr) {
                if (commands_.run(what.key)) what.take();

                return;
            }
    }));

    hooks_.add(otherwise<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::right) return;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if (auto* view = dynamic_cast<FolderView*>(at)) {
                what.take();

                if (view->headed_at(what.screen)) show_column_menu(view->folder(), what.screen);
                else show_context_menu(*view, what.screen);

                return;
            }
    }));

    hooks_.add(operations_->on<tal::Changes>([this](tal::Changes&) {
        heed_elevation();
        actions_->ask();
        actions_->show_sum();
        hold_logs();
        show_occupied();
        follow_imdb_fetch();

        if (quitting_ && !operations_->busy()) {
            quitting_ = false;

            Quit told;

            notify(told);
        }
    }));

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::enter}) return;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if (auto* queue = dynamic_cast<QueueView*>(at)) {
                const std::shared_ptr<Operation> under = queue->queue().current();

                if (under == nullptr || under->stage() != Stage::asking) return;

                what.take();
                actions_->ask_again(under);

                return;
            }
    }));

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        bool panes = false;
        bool top = false;

        for (const tal::Node* at = &what.target(); at != nullptr; at = at->parent()) {
            panes = panes || at == workspace_;
            top = top || at == top_;
        }

        if (auto* load = dynamic_cast<Carriage*>(what.carried.get())) load->clear_aim();

        if (!panes) workspace_->clear_aims();

        if (bin_->throwable(what.carried.get()) && bin_->carried() != what.carried) {
            bin_->show_drop(what.carried);
            foot_->choose(*bin_);
        }
    }, tal::Phase::capture));

    journal_->follow(operations_);
    backed_ = std::make_shared<BackedFiles>(files_, operations_->elevation());
    chronicle_ = std::make_unique<Chronicle>(tal::Port<tal::fs::Files>{backed_});
    chronicle_->follow(journal_);
    printer_ = std::make_unique<Printer>(tal::Port<tal::fs::Files>{backed_});
    printer_->follow(journal_);
    hooks_.add(journal_->on<Noted>([this](Noted& what) {
        std::vector<Operation::Trace> traces;

        for (const Journal::Step& one : what.record.steps) traces.push_back(one.trace);

        relocate(traces, false);
        follow_found(traces, false);
        follow_trash(traces);
    }));
    hooks_.add(journal_->on<Replayed>([this](Replayed& what) {
        relocate(what.traces, what.undoing);
        follow_found(what.traces, what.undoing);
        follow_trash(what.traces);
        reread_tags(what.traces);
    }));
    hooks_.add(journal_->on<PlaceTurned>([this](PlaceTurned& what) {
        const std::optional<tal::fs::Share> share = tal::fs::addressed(what.address);

        if (!share) return;

        if (what.kept) (void)workspace_->places().add(*share);
        else (void)workspace_->places().remove(*share);

        logins_->show_places();
    }));
    hooks_.add(workspace_->on<Delivered>([this](Delivered& what) { offer_delivery(what); }));
    hooks_.add(workspace_->on<Shown>([this](Shown&) {
        show_hint();
        actions_->show_clipped();
        show_occupied();
        show_listing();
        retarget();
        show_sending();
    }));
    hooks_.add(workspace_->on<RefitAsked>([this](RefitAsked& what) { works_.run(refit(std::static_pointer_cast<Following>(what.card.shared_from_this()))); }));
    hooks_.add(workspace_->on<CardAsked>([this](CardAsked& what) { (void)workspace_->add(fresh(&what.pane), what.pane); }));
    hooks_.add(workspace_->on<OpenAsked>([this](OpenAsked& what) { ask_card_folder(what.pane); }));
    hooks_.add(workspace_->on<FileOpenAsked>([this](FileOpenAsked& what) { works_.run(launch(what.entry.where)); }));
    hooks_.add(workspace_->on<RestoreAsked>([this](RestoreAsked& what) { give_back(what.files, std::move(what.binned)); }));
    hooks_.add(workspace_->on<UnpackAsked>([this](UnpackAsked& what) {
        if (FolderCard* card = folder_card(); card != nullptr && card->in_archive()) begin_sending(*card, Sent::unpack, what.entries);
    }));
    hooks_.add(workspace_->on<PasswordAsked>([this](PasswordAsked& what) { locks_->unlock_for_card(what); }));
    hooks_.add(workspace_->on<SendingChanged>([this](SendingChanged&) { show_sending(); }));
    hooks_.add(workspace_->on<SendingGiven>([this](SendingGiven& what) {
        if (what.sending.what == Sent::compare) {
            if (FolderCard* card = folder_card()) works_.run(ask_synchronizing(std::static_pointer_cast<FolderCard>(card->shared_from_this())));

            return;
        }

        works_.run(what.sending.packing ? give_packing(std::move(what.sending), what.lock) : give_sending(std::move(what.sending)));
    }));
    hooks_.add(workspace_->on<RenamingChanged>([this](RenamingChanged&) { show_sending(); }));
    hooks_.add(workspace_->on<RenamingGiven>([this](RenamingGiven& what) {
        const std::string mask = what.renaming.rules.mask;

        std::erase(masks_, mask);
        masks_.insert(masks_.begin(), mask);

        if (masks_.size() > masks_kept) masks_.pop_back();

        works_.run(give_renaming(folder_card() != nullptr ? std::static_pointer_cast<FolderCard>(folder_card()->shared_from_this()) : nullptr, std::move(what.renaming), std::move(what.names)));
    }));
    hooks_.add(workspace_->on<LockAsked>([this](LockAsked& what) { locks_->ask_lock(what); }));
    hooks_.add(workspace_->on<TargetBrowseAsked>([this](TargetBrowseAsked& what) { browse_target(what); }));
    hooks_.add(workspace_->on<TrashEmptyAsked>([this](TrashEmptyAsked& what) {
        if (what.held) actions_->erase_binned(what.files, *what.held, true);
        else if (trash_ != nullptr) actions_->erase_binned(what.files, trash_->held(), true);
    }));
    hooks_.add(workspace_->on<CloseHeld>([this](CloseHeld& what) { ask_closing(what.card); }));
    hooks_.add(workspace_->on<CardMenuAsked>([this](CardMenuAsked& what) { show_card_menu(what.card, what.at); }));
    hooks_.add(workspace_->on<Filtered>([this](Filtered& what) { options_->set_filtering(what.how); }));
    hooks_.add(workspace_->on<OptionAsked>([this](OptionAsked& what) { change_option(what); }));
    hooks_.add(workspace_->on<TaskAsked>([this](TaskAsked& what) { answer_task(what); }));
    hooks_.add(workspace_->on<RightsAsked>([this](RightsAsked& what) { actions_->lend_rights(what); }));
    hooks_.add(operations_->on<tal::Changes>([this](tal::Changes&) { prune_reviews(); }));
    hooks_.add(workspace_->on<SaveAsked>([this](SaveAsked& what) { actions_->start_save(what.card, what.changes); }));
    hooks_.add(workspace_->on<TaggingAsked>([this](TaggingAsked& what) { actions_->start_tagging(what.card, what.steps); }));
    hooks_.add(workspace_->on<LinkGiven>([this](LinkGiven& what) { works_.run(seek_link(what.where, what.typed)); }));
    hooks_.add(workspace_->on<SaveEnded>([this](SaveEnded& what) { finish_saving(what.card); }));
    hooks_.add(workspace_->on<CheckAsked>([this](CheckAsked& what) { actions_->start_check(what.card); }));
    hooks_.add(workspace_->on<ChecksAsked>([this](ChecksAsked& what) { actions_->look_up(what.card); }));
    hooks_.add(workspace_->on<ReportAsked>([this](ReportAsked& what) { ask_report(what.card, what.at); }));
    hooks_.add(workspace_->on<SideShowAsked>([this](SideShowAsked& what) { show_side(what.card, what.entry); }));
    hooks_.add(workspace_->on<SideTrashAsked>([this](SideTrashAsked& what) { actions_->trash(what.card.files(), {what.entry}, false, true); }));
    hooks_.add(workspace_->on<ReleasesAsked>([this](ReleasesAsked& what) {
        const std::vector<std::shared_ptr<Source>> music = consulted(Subject::music);
        const auto found = std::find_if(music.begin(), music.end(), [](const std::shared_ptr<Source>& one) { return one->id() == "musicbrainz"; });

        lookups_->look_up(what.card, found != music.end() ? *found : nullptr, what.again);
    }));
    hooks_.add(workspace_->on<ValuesAsked>([this](ValuesAsked& what) { ask_values(what); }));
    hooks_.add(workspace_->on<TreeOpened>([this](TreeOpened& what) { open_from_tree(what.where); }));
    hooks_.add(workspace_->on<AboutAsked>([this](AboutAsked& what) {
        if (what.what == AboutAsked::What::licence) show_licence(what.licence);
        else show_settings_file(what.settings);
    }));
    hooks_.add(workspace_->on<GoAsked>([this](GoAsked&) { commands_.find("folder-go")->run(); }));
    hooks_.add(workspace_->on<LoginAsked>([this](LoginAsked& what) { logins_->ask_login(what); }));
    hooks_.add(workspace_->on<PlaceForgetAsked>([this](PlaceForgetAsked& what) { logins_->forgetting(what.share); }));
    hooks_.add(workspace_->on<FinishAsked>([this](FinishAsked& what) {
        (void)operations_->finish(what.forward ? Operation::Kind::finish : Operation::Kind::take_back, what.files, what.root, what.log);
    }));
    hooks_.add(workspace_->on<Journaled>([this](Journaled& what) {
        if (!what.traces.empty()) journal_->note(what.act, what.traces);
    }));
    hooks_.add(workspace_->on<ReturnAsked>([this](ReturnAsked& what) {
        const auto* following = dynamic_cast<const Following*>(&what.card);
        FolderCard* source = following != nullptr ? following->source() : nullptr;

        if (Pane* there = source != nullptr ? workspace_->pane_of(*source) : nullptr) workspace_->activate(*there);
    }));
    hooks_.add(workspace_->on<RevertAsked>([this](RevertAsked& what) { library_->revert(std::static_pointer_cast<HistoryCard>(what.card.shared_from_this()), what.numbers); }));
    hooks_.add(workspace_->on<PlaceAsked>([this](PlaceAsked& what) {
        if (!what.server) {
            ask_go_to("", true);

            return;
        }

        const std::string server = tal::fs::written(*what.server);

        ask_go_to(server + (server.starts_with("\\\\") ? "\\" : "/"), false);
    }));
    hooks_.add(workspace_->on<TreePinned>([this](TreePinned& what) { pin(what.where); }));
    hooks_.add(workspace_->on<CardLifted>([this](CardLifted&) { top_->set_carrying(true); }));
    hooks_.add(workspace_->on<CardLanded>([this](CardLanded&) {
        top_->set_carrying(false);
        show_bar_again();
    }));
    hooks_.add(workspace_->on<EntriesLanded>([this](EntriesLanded&) { show_bar_again(); }));
    hooks_.add(workspace_->on<PaneChosen>([this](PaneChosen& what) { carry_out(what); }));
    hooks_.add(top_->on<LayoutAsked>([this](LayoutAsked& what) { show_layouts(what.card.lock()); }));
    hooks_.add(bin_->on<CloseAsked>([this](CloseAsked& what) { (void)workspace_->close(what.card); }));
    hooks_.add(bin_->on<EntriesThrown>([this](EntriesThrown& what) { actions_->trash(what.files, what.entries, false, false); }));

    hooks_.add(tasks_->on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        const std::shared_ptr<Operation> shown = tasks_->shown();

        if (what.press != tal::Press::click || what.button != tal::MouseButton::left || shown == nullptr) return;

        what.take();

        if (shown->stage() == Stage::asking) actions_->ask_again(shown);
        else show_queue();
    }, tal::Phase::capture));

    link_cards();
}

// The text of the layout to keep: the workspace as it stands. None when the saved layout was
// broken and nothing has changed since, so that the broken file stays for whoever wants to look at
// it, and none when a newer twa saved it, so that this one does not drop what it does not know.
std::optional<std::string> Screen::layout() const {
    std::string made = tal::json::written(recorded(), true);

    if (layout_newer_ || (!broken_.empty() && made == first_)) return std::nullopt;

    return made;
}

// The state as it is kept: the workspace's record, with the habits of the folders (the orders and
// the columns chosen by hand in them) and the places of the network kept.
tal::json::Value Screen::recorded() const {
    tal::json::Value made = workspace_->saved();

    if (workspace_->habits().count() > 0) made.put("folders", workspace_->habits().saved());

    if (!workspace_->places().all().empty()) made.put("places", workspace_->places().saved());

    if (workspace_->visits().count() > 0) made.put("visits", workspace_->visits().saved());

    return made;
}

// Once shown: the sheet of twa, the focus in the pane that was active when the layout was kept (the
// first, for a number no pane has), the main menu as things stand, and one message with what the
// start has to say: files of a newer twa, keys of the settings passed over. A saved layout that
// does not read, or none, is passed over in silence.
void Screen::begin() {
    apply_skin();

    if (!workspace_->focus(starting_)) workspace_->activate(*workspace_->panes().front());

    refresh_commands();

    std::vector<std::string> told = notices_;

    if (journal_->newer()) told.push_back(said::journal_newer());

    if (told.empty()) return;

    std::string joined;

    for (const std::string& one : told) joined += (joined.empty() ? "" : "\n\n") + one;

    if (tal::Layers* above = layers())
        (void)above->open(std::make_shared<tal::Message>(said::title(), joined, std::vector<std::shared_ptr<tal::Action>>{std::make_shared<tal::Action>("OK")}));
}

// The commands with their keys, each hooked to what it does, and then their texts in the language
// spoken (`word_commands`).
void Screen::add_commands() {
    add_screen_commands();
    add_folder_commands();
    add_properties_commands();
    add_file_commands();
    add_sorting_commands();
    word_commands();
}

// Adds the command `id` with its key, without a text yet, and gives its action, whose `Run` is
// hooked to what it does.
std::shared_ptr<tal::Action> Screen::add_command(std::string id) {
    const std::optional<tal::Key> key = options_->key(id);

    return commands_.add(std::move(id), {}, key);
}

// The text of every command by its id, in the language spoken: a column of a library by what the
// library of the active folder card holds.
std::map<std::string, std::string> Screen::command_texts() const {
    std::map<std::string, std::string> made{
        {"palette", said::commands::palette()}, {"quit", said::commands::quit()}, {"menu", said::commands::menu()}, {"about", said::commands::about()},
        {"pane-next", said::commands::pane_next()}, {"pane-previous", said::commands::pane_previous()}, {"layouts", said::commands::layouts()}, {"pane-left", said::commands::pane_left()},
        {"pane-right", said::commands::pane_right()}, {"pane-up", said::commands::pane_up()}, {"pane-down", said::commands::pane_down()}, {"card-new", said::commands::card_new()},
        {"console-new", said::commands::console_new()}, {"tree", said::commands::tree()}, {"library-new", said::commands::library_new()},
        {"library-options", said::commands::library_options()}, {"library-tidy", said::commands::library_tidy()}, {"library-history", said::commands::library_history()},
        {"library-trash", said::commands::library_trash()}, {"card-close", said::commands::card_close()}, {"card-next", said::commands::card_next()},
        {"card-previous", said::commands::card_previous()}, {"card-beside-left", said::commands::card_beside_left()}, {"card-beside-right", said::commands::card_beside_right()},
        {"card-beside-up", said::commands::card_beside_up()}, {"card-beside-down", said::commands::card_beside_down()}, {"folder-up", said::commands::folder_up()},
        {"go-to-file", said::commands::go_to_file()}, {"folder-go", said::commands::folder_go()}, {"folder-back", said::commands::folder_back()},
        {"folder-forward", said::commands::folder_forward()}, {"folder-refresh", said::commands::folder_refresh()}, {"folder-sizes", said::commands::folder_sizes()},
        {"select-toggle", said::commands::select_toggle()}, {"select-up", said::commands::select_up()}, {"select-down", said::commands::select_down()},
        {"select-all", said::commands::select_all()}, {"select-none", said::commands::select_none()}, {"select-shown", said::commands::select_shown()},
        {"unselect-shown", said::commands::unselect_shown()}, {"select-invert", said::commands::select_invert()}, {"open", said::commands::open()}, {"open-in", said::commands::open_in()},
        {"open-with", said::commands::open_with()}, {"filter", said::commands::filter()}, {"hidden", said::commands::hidden()}, {"preview", said::commands::preview()},
        {"properties", said::commands::properties()}, {"properties-editable", said::commands::properties_editable()}, {"properties-changed", said::commands::properties_changed()},
        {"properties-filled", said::commands::properties_filled()}, {"properties-differing", said::commands::properties_differing()},
        {"properties-compare", said::commands::properties_compare()}, {"properties-pin", said::commands::properties_pin()}, {"properties-check", said::commands::properties_check()},
        {"properties-report", said::commands::properties_report()}, {"properties-musicbrainz", said::commands::properties_musicbrainz()}, {"carry", said::commands::carry()},
        {"unfollow", said::commands::unfollow()}, {"history", said::commands::history()}, {"copy", said::commands::copy()}, {"cut", said::commands::cut()},
        {"copy-path", said::commands::copy_path()}, {"copy-name", said::commands::copy_name()}, {"paste", said::commands::paste()}, {"paste-link", said::commands::paste_link()},
        {"copy-to", said::commands::copy_to()}, {"move-to", said::commands::move_to()}, {"trash", said::commands::trash()}, {"erase", said::commands::erase()},
        {"trash-go", said::commands::trash_go()}, {"restore", said::commands::restore()}, {"restore-to", said::commands::restore_to()}, {"unpack-here", said::commands::unpack_here()},
        {"unpack-named", said::commands::unpack_named()}, {"unpack-to", said::commands::unpack_to()}, {"pack", said::commands::pack()}, {"compare-with", said::commands::compare_with()},
        {"empty-trash", said::commands::empty_trash()}, {"rename", said::commands::rename()}, {"folder-new", said::commands::folder_new()}, {"file-new", said::commands::file_new()},
        {"edit", said::commands::edit()}, {"eject", said::commands::eject()}, {"elevation-end", said::commands::elevation_end()}, {"queue", said::commands::queue()},
        {"undo", said::commands::undo()}, {"redo", said::commands::redo()}, {"journal", said::commands::journal()}, {"options", said::commands::options()}, {"keys", said::commands::keys()},
        {"queue-clear", said::commands::queue_clear()}, {"sort-next", said::commands::sort_next()}, {"sort-reverse", said::commands::sort_reverse()},
        {"sort-name", said::commands::sort_name()}, {"sort-size", said::commands::sort_size()}, {"sort-modified", said::commands::sort_modified()},
        {"sort-created", said::commands::sort_created()}};

    for (std::size_t number = 1; number <= 9; ++number) made.emplace("pane-" + std::to_string(number), said::commands::pane_number(std::to_string(number)));

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) made.emplace("layout-" + std::string{one.id}, said::commands::layout(named_layout(one.id)));

    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;
    const std::optional<Holding> holding = known != nullptr ? std::optional<Holding>{known->library().holding} : std::nullopt;

    for (const auto& [id, by] : {std::pair{"sort-title", Order::title}, std::pair{"sort-year", Order::year}, std::pair{"sort-extent", Order::extent}, std::pair{"sort-format", Order::format},
                                 std::pair{"sort-series", Order::series}, std::pair{"sort-narrator", Order::narrator}})
        made.emplace(id, said::commands::sort_column(order_title(by, holding)));

    return made;
}

// Gives every command its text in the language spoken (`command_texts`).
void Screen::word_commands() {
    const std::map<std::string, std::string> texts = command_texts();

    for (const std::string& id : commands_.ids()) commands_.find(id)->set_text(texts.at(id));
}

// The commands of the screen, the panes and the cards: the palette, quit, the menu, about; the
// panes in turn, by number and by side; the layouts; a new card, console, tree, library, its
// options, tidying and history; a card closed, the next and the previous, the card shown moved to a
// new pane.
void Screen::add_screen_commands() {
    hooks_.add(add_command("palette")->on<tal::Run>([this](tal::Run&) {
        tal::Layers* above = layers();

        if (above == nullptr || palette_->parent() != nullptr) return;

        refresh_commands();
        (void)above->open(palette_);
    }));

    hooks_.add(add_command("quit")->on<tal::Run>([this](tal::Run&) { quit(); }));
    hooks_.add(add_command("menu")->on<tal::Run>([this](tal::Run&) {
        refresh_commands();
        menubar_->open(0);
    }));
    hooks_.add(add_command("about")->on<tal::Run>([this](tal::Run&) { show_about(); }));

    hooks_.add(add_command("pane-next")->on<tal::Run>([this](tal::Run&) { workspace_->activate_next(false); }));
    hooks_.add(add_command("pane-previous")->on<tal::Run>([this](tal::Run&) { workspace_->activate_next(true); }));

    for (std::size_t number = 1; number <= 9; ++number)
        hooks_.add(add_command("pane-" + std::to_string(number))->on<tal::Run>([this, number](tal::Run&) { (void)workspace_->focus(number); }));

    hooks_.add(add_command("layouts")->on<tal::Run>([this](tal::Run&) { show_layouts(); }));

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) {
        const std::string id = one.id;

        hooks_.add(add_command("layout-" + id)->on<tal::Run>([this, id](tal::Run&) { workspace_->lay(id); }));
    }

    hooks_.add(add_command("pane-left")->on<tal::Run>([this](tal::Run&) { (void)workspace_->focus(Side::left); }));
    hooks_.add(add_command("pane-right")->on<tal::Run>([this](tal::Run&) { (void)workspace_->focus(Side::right); }));
    hooks_.add(add_command("pane-up")->on<tal::Run>([this](tal::Run&) { (void)workspace_->focus(Side::up); }));
    hooks_.add(add_command("pane-down")->on<tal::Run>([this](tal::Run&) { (void)workspace_->focus(Side::down); }));
    hooks_.add(add_command("card-new")->on<tal::Run>([this](tal::Run&) {
        if (Pane* pane = workspace_->active()) (void)workspace_->add(fresh(pane), *pane);
    }));
    hooks_.add(add_command("console-new")->on<tal::Run>([this](tal::Run&) { open_shell(); }));
    hooks_.add(add_command("tree")->on<tal::Run>([this](tal::Run&) { show_tree(); }));
    hooks_.add(add_command("library-new")->on<tal::Run>([this](tal::Run&) { library_->open_founding(); }));
    hooks_.add(add_command("library-options")->on<tal::Run>([this](tal::Run&) {
        if (library_->shelved()) show_options(OptionsPart::library);
    }));
    hooks_.add(add_command("library-tidy")->on<tal::Run>([this](tal::Run&) { review_library(); }));
    hooks_.add(add_command("library-history")->on<tal::Run>([this](tal::Run&) { library_->show_history(); }));
    hooks_.add(add_command("library-trash")->on<tal::Run>([this](tal::Run&) { works_.run(library_->show_trash(options_->sorting())); }));
    hooks_.add(add_command("card-close")->on<tal::Run>([this](tal::Run&) {
        if (Pane* pane = workspace_->active(); pane != nullptr && pane->card() != nullptr) (void)workspace_->close(*pane->card());
    }));
    hooks_.add(add_command("card-next")->on<tal::Run>([this](tal::Run&) { workspace_->cycle(false); }));
    hooks_.add(add_command("card-previous")->on<tal::Run>([this](tal::Run&) { workspace_->cycle(true); }));
    hooks_.add(add_command("card-beside-left")->on<tal::Run>([this](tal::Run&) { divide_pane(Side::left); }));
    hooks_.add(add_command("card-beside-right")->on<tal::Run>([this](tal::Run&) { divide_pane(Side::right); }));
    hooks_.add(add_command("card-beside-up")->on<tal::Run>([this](tal::Run&) { divide_pane(Side::up); }));
    hooks_.add(add_command("card-beside-down")->on<tal::Run>([this](tal::Run&) { divide_pane(Side::down); }));
}

// The commands of folders: up, go, back, forward, refresh (a card of properties again), the sizes
// of the folders shown (in a tree too), the marks, open (in a pane, with a program), the filter,
// the hidden entries, the cards that follow.
void Screen::add_folder_commands() {
    hooks_.add(add_command("folder-up")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->up();
    }));
    hooks_.add(add_command("go-to-file")->on<tal::Run>([this](tal::Run&) {
        FolderCard* card = folder_card();
        const std::optional<tal::fs::Entry> chosen = card != nullptr ? card->current() : std::nullopt;

        if (chosen) card->go_to(chosen->where);
    }));
    hooks_.add(add_command("folder-go")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) ask_go_to(card->computer() ? std::string{} : card->folder().text(), false);
    }));
    hooks_.add(add_command("folder-back")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->back();
    }));
    hooks_.add(add_command("folder-forward")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->forward();
    }));
    hooks_.add(add_command("folder-refresh")->on<tal::Run>([this](tal::Run&) {
        if (PropertiesCard* properties = properties_card()) properties->refresh();
        else if (FolderCard* folder = folder_card()) folder->reread();
    }));
    hooks_.add(add_command("folder-sizes")->on<tal::Run>([this](tal::Run&) {
        if (TreeCard* tree = tree_card()) tree->weigh();
        else if (FolderCard* folder = folder_card()) folder->weigh_folders();
    }));
    hooks_.add(add_command("select-toggle")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->toggle();
    }));
    hooks_.add(add_command("select-up")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->mark_and_step(true);
    }));
    hooks_.add(add_command("select-down")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->mark_and_step(false);
    }));
    hooks_.add(add_command("select-all")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->select_all(true);
    }));
    hooks_.add(add_command("select-none")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->select_all(false);
    }));
    hooks_.add(add_command("select-shown")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->select_all(true);
    }));
    hooks_.add(add_command("unselect-shown")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->select_all(false);
    }));
    hooks_.add(add_command("select-invert")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->invert_marks();
    }));

    hooks_.add(add_command("open")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->pick(card->cursor());
    }));
    hooks_.add(add_command("open-in")->on<tal::Run>([this](tal::Run&) { open_in(); }));
    hooks_.add(add_command("open-with")->on<tal::Run>([this](tal::Run&) { open_with(); }));
    hooks_.add(add_command("filter")->on<tal::Run>([this](tal::Run&) { show_filter(); }));
    hooks_.add(add_command("hidden")->on<tal::Run>([this](tal::Run&) {
        Listing how = options_->listing();

        how.hidden = !how.hidden;
        options_->set_listing(how);
    }));
    hooks_.add(add_command("preview")->on<tal::Run>([this](tal::Run&) { preview(); }));
    hooks_.add(add_command("properties")->on<tal::Run>([this](tal::Run&) { follow_with("properties"); }));
}

// The commands of cards of properties: the rows sieved, compared, pinned, checked (those that
// follow the folder card, from it), reported, taken from MusicBrainz.
void Screen::add_properties_commands() {
    hooks_.add(add_command("properties-editable")->on<tal::Run>([this](tal::Run&) { toggle_sieve(&Sieving::editable); }));
    hooks_.add(add_command("properties-changed")->on<tal::Run>([this](tal::Run&) { toggle_sieve(&Sieving::changed); }));
    hooks_.add(add_command("properties-filled")->on<tal::Run>([this](tal::Run&) { toggle_sieve(&Sieving::filled); }));
    hooks_.add(add_command("properties-differing")->on<tal::Run>([this](tal::Run&) { toggle_sieve(&Sieving::differing); }));
    hooks_.add(add_command("properties-compare")->on<tal::Run>([this](tal::Run&) {
        if (PropertiesCard* card = properties_card()) (void)card->toggle_comparison();
        else show_versions();
    }));
    hooks_.add(add_command("properties-pin")->on<tal::Run>([this](tal::Run&) {
        if (PropertiesCard* card = properties_card()) card->pin(!card->pinned());
    }));
    hooks_.add(add_command("properties-check")->on<tal::Run>([this](tal::Run&) {
        if (PropertiesCard* card = properties_card()) {
            card->check();

            return;
        }

        const Pane* pane = workspace_->active();
        const auto* folder = pane != nullptr ? dynamic_cast<const FolderCard*>(pane->card()) : nullptr;

        for (Card* one : workspace_->cards())
            if (auto* card = dynamic_cast<PropertiesCard*>(one); card != nullptr && folder != nullptr && card->source() == folder) card->check();
    }));
    hooks_.add(add_command("properties-report")->on<tal::Run>([this](tal::Run&) {
        if (PropertiesCard* card = properties_card()) card->report();
    }));
    hooks_.add(add_command("properties-musicbrainz")->on<tal::Run>([this](tal::Run&) {
        Pane* pane = workspace_->active();

        if (auto* view = pane != nullptr ? dynamic_cast<PropertiesView*>(pane->view()) : nullptr) (void)view->take_brainz();
    }));
}

// The switch `which` of what a card of properties shows turned over in the active one, when there
// is one.
void Screen::toggle_sieve(bool Sieving::*which) {
    PropertiesCard* card = properties_card();

    if (card == nullptr) return;

    Sieving how = card->sieving();

    how.*which = !(how.*which);
    card->set_sieving(how);
}

// The commands of carrying, following and the history of a folder, and of the entries: copied,
// cut, pasted, copied or moved elsewhere, thrown away, erased, renamed, a new folder; the queue,
// the journal, undo and redo, the options and keys.
void Screen::add_file_commands() {
    hooks_.add(add_command("carry")->on<tal::Run>([this](tal::Run&) { actions_->carry_over(); }));
    hooks_.add(add_command("unfollow")->on<tal::Run>([this](tal::Run&) {
        Pane* pane = workspace_->active();

        if (auto* card = pane != nullptr ? dynamic_cast<Following*>(pane->card()) : nullptr) {
            card->unfollow();
            workspace_->point_arrows();
        }
    }));
    hooks_.add(add_command("history")->on<tal::Run>([this](tal::Run&) { show_history_menu(); }));

    hooks_.add(add_command("copy")->on<tal::Run>([this](tal::Run&) {
        if (!copy_properties()) actions_->hand(tal::Handing::copy);
    }));
    hooks_.add(add_command("cut")->on<tal::Run>([this](tal::Run&) { actions_->hand(tal::Handing::cut); }));
    hooks_.add(add_command("copy-path")->on<tal::Run>([this](tal::Run&) { actions_->copy_as_text(Copying::path); }));
    hooks_.add(add_command("copy-name")->on<tal::Run>([this](tal::Run&) { actions_->copy_as_text(Copying::name); }));
    hooks_.add(add_command("paste")->on<tal::Run>([this](tal::Run&) { actions_->paste(); }));
    hooks_.add(add_command("paste-link")->on<tal::Run>([this](tal::Run&) { paste_link(); }));
    hooks_.add(add_command("copy-to")->on<tal::Run>([this](tal::Run&) { start_sending(Sent::copy); }));
    hooks_.add(add_command("move-to")->on<tal::Run>([this](tal::Run&) { start_sending(Sent::move); }));
    hooks_.add(add_command("trash")->on<tal::Run>([this](tal::Run&) { actions_->discard(false); }));
    hooks_.add(add_command("erase")->on<tal::Run>([this](tal::Run&) { actions_->discard(true); }));
    hooks_.add(add_command("trash-go")->on<tal::Run>([this](tal::Run&) { show_trash(); }));
    hooks_.add(add_command("restore")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->restore_chosen();
    }));
    hooks_.add(add_command("restore-to")->on<tal::Run>([this](tal::Run&) { start_sending(Sent::restore); }));
    hooks_.add(add_command("unpack-here")->on<tal::Run>([this](tal::Run&) { unpack_current(Unpacking::here); }));
    hooks_.add(add_command("unpack-named")->on<tal::Run>([this](tal::Run&) { unpack_current(Unpacking::named); }));
    hooks_.add(add_command("unpack-to")->on<tal::Run>([this](tal::Run&) { unpack_current(Unpacking::chosen); }));
    hooks_.add(add_command("pack")->on<tal::Run>([this](tal::Run&) { start_packing(); }));
    hooks_.add(add_command("compare-with")->on<tal::Run>([this](tal::Run&) { start_comparing(); }));
    hooks_.add(add_command("empty-trash")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->ask_emptying();
    }));
    hooks_.add(add_command("rename")->on<tal::Run>([this](tal::Run&) { rename(); }));
    hooks_.add(add_command("folder-new")->on<tal::Run>([this](tal::Run&) { actions_->create_folder(); }));
    hooks_.add(add_command("file-new")->on<tal::Run>([this](tal::Run&) { actions_->create_file(); }));
    hooks_.add(add_command("edit")->on<tal::Run>([this](tal::Run&) { edit(); }));
    hooks_.add(add_command("eject")->on<tal::Run>([this](tal::Run&) { eject_chosen(); }));
    hooks_.add(add_command("elevation-end")->on<tal::Run>([this](tal::Run&) { operations_->elevation()->end(); }));
    hooks_.add(add_command("queue")->on<tal::Run>([this](tal::Run&) { show_queue(); }));
    hooks_.add(add_command("undo")->on<tal::Run>([this](tal::Run&) { undo(); }));
    hooks_.add(add_command("redo")->on<tal::Run>([this](tal::Run&) { redo(); }));
    hooks_.add(add_command("journal")->on<tal::Run>([this](tal::Run&) { actions_->show_journal(); }));
    hooks_.add(add_command("options")->on<tal::Run>([this](tal::Run&) { show_options(); }));
    hooks_.add(add_command("keys")->on<tal::Run>([this](tal::Run&) { show_options(OptionsPart::keys); }));
    hooks_.add(add_command("queue-clear")->on<tal::Run>([this](tal::Run&) { operations_->clear_finished(); }));
}

// The commands of sorting a folder: by each order (again, the other way), the next, reversed.
void Screen::add_sorting_commands() {
    for (const auto& [id, by] : {std::pair{"sort-name", Order::name}, std::pair{"sort-size", Order::size}, std::pair{"sort-modified", Order::modified}, std::pair{"sort-created", Order::created},
                                 std::pair{"sort-title", Order::title}, std::pair{"sort-year", Order::year}, std::pair{"sort-extent", Order::extent}, std::pair{"sort-format", Order::format},
                                 std::pair{"sort-series", Order::series}, std::pair{"sort-narrator", Order::narrator}})
        hooks_.add(add_command(id)->on<tal::Run>([this, by](tal::Run&) {
            if (FolderCard* card = folder_card()) card->sort(Sorting{by, card->sorting().by == by && !card->sorting().down});
        }));

    hooks_.add(add_command("sort-next")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->sort(Sorting{order_after(card->sortable(), card->sorting().by), false});
    }));
    hooks_.add(add_command("sort-reverse")->on<tal::Run>([this](tal::Run&) {
        if (FolderCard* card = folder_card()) card->sort(Sorting{card->sorting().by, !card->sorting().down});
    }));
}

// "Open in…" for the entry under the cursor of the active folder card: the panes are chosen. The
// active pane takes a folder here, in its card, and a file in a new card; another pane, or "+" on a
// strip, takes a new card of it. Nothing on the way up or without a folder card.
void Screen::open_in() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;

    if (entry == std::nullopt) return;

    const bool folder = entry->type == tal::fs::Type::folder || (entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder);

    choosing_ = said::choose::open(entry->where.name().empty() ? entry->where.text() : std::string{entry->where.name()});
    workspace_->choose(Choice{Choice::Kind::open, folder, card->weak_from_this(), card->files(), *entry});
}

// Opens the entry of a choice that opens a card in the pane chosen: in a folder card active there,
// the one the entry is in, a folder is gone into; anything else gets a new card there. Choices of
// other kinds the workspace carried out itself.
void Screen::carry_out(const PaneChosen& what) {
    const auto* choice = dynamic_cast<const EntryChoice*>(what.choice.get());

    if (choice == nullptr || !choice->opening.files) return;

    const Choice& made = choice->opening;

    const std::shared_ptr<Card> held = made.card.lock();

    if (!what.anew && &what.pane == workspace_->active() && made.folder && held != nullptr && what.pane.card() == held.get()) {
        static_cast<FolderCard&>(*held).go(made.entry.where);

        return;
    }

    (void)workspace_->add(card_for(*made.files, made.entry, options_->sorting()), what.pane);
}

// "Open a card" of the empty pane `pane`: the window of the folder of a new card there, starting
// with the folder the pane showed last (`Workspace::last_folder`), or the home folder. A folder
// that is there becomes the new card; else the window says so and stays.
void Screen::ask_card_folder(Pane& pane) {
    const tal::Path start = workspace_->last_folder(pane).value_or(home_);
    const std::weak_ptr<tal::Node> held = pane.weak_from_this();
    auto form = std::make_shared<OpenForm>(start);
    const std::weak_ptr<OpenForm> asking = form;

    hooks_.add(form->on<OpenChosen>([this, asking, held](OpenChosen& what) { works_.run(open_card_at(asking, held, what.folder)); }));
    hooks_.add(form->on<BrowseAsked>([this, asking](BrowseAsked& what) {
        hooks_.add(open_browsing(files_, what.folder, true)->on<BrowseChosen>([asking](BrowseChosen& chosen) {
            if (const std::shared_ptr<OpenForm> window = asking.lock()) window->take_browsed(chosen.path);
        }));
    }));

    if (open_window(form) != nullptr) form->focus_first();
}

// The window "Go to" for the folder card of the active pane, starting with `start`, or, `adding`,
// the window that adds a place of the network: a folder typed goes into the card once it is there
// (else the window says so and stays), a share is reached in it (`FolderCard::reach`), which keeps
// it among the places once it went; in the window that adds, a server alone is kept too, and this
// computer shows it.
void Screen::ask_go_to(std::string start, bool adding) {
    if (folder_card() == nullptr) return;

    auto form = std::make_shared<GoForm>(files_, std::move(start), adding);
    const std::weak_ptr<GoForm> held = form;

    hooks_.add(form->on<GoChosen>([this, held](GoChosen& what) { works_.run(go_to(held, what.text)); }));

    if (open_window(form) != nullptr) form->focus_first();
}

// Goes where `typed`, chosen in the window `form`, leads, in the folder card of the active pane:
// into a share (`FolderCard::reach`), or into a folder that is there; a server alone, in the window
// that adds places, is kept among them. Anything else keeps the window open, saying why.
tal::Task<void> Screen::go_to(std::weak_ptr<GoForm> form, std::string typed) {
    std::shared_ptr<GoForm> window = form.lock();

    if (window == nullptr) co_return;

    const bool adding = window->adding();

    if (const std::optional<tal::fs::Share> share = share_of(typed)) {
        if (share->server.empty() || (share->name.empty() && !adding)) {
            window->refuse(said::network::not_share(typed));

            co_return;
        }

        window->close();

        if (share->name.empty()) {
            (void)workspace_->places().add(*share);

            if (FolderCard* card = folder_card(); card != nullptr && card->computer()) card->refresh();
            else if (card != nullptr) card->go(tal::Path{});
        } else if (FolderCard* card = folder_card()) {
            card->reach(*share);
        }

        co_return;
    }

    if (adding) {
        window->refuse(said::network::not_share(typed));

        co_return;
    }

    window.reset();

    const tal::Path folder = folder_of(typed);
    bool there = folder.empty();

    try {
        if (!there) {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(folder);
            const std::optional<tal::fs::Entry> found = co_await std::move(looking);

            there = found && (found->type == tal::fs::Type::folder || (found->type == tal::fs::Type::link && found->reach == tal::fs::Type::folder));
        }
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<GoForm> still = form.lock();

    if (!there) {
        if (still != nullptr) still->refuse(said::network::no_such(typed));

        co_return;
    }

    if (still != nullptr) still->close();

    if (FolderCard* card = folder_card()) card->go(folder);
}

// The window of the folders of `files`, open down to `from` (this computer, when `from` is empty),
// which may choose this computer itself when `computer` says so, hidden folders shown as the
// options show hidden entries in cards, the network with the places kept, whose logins the screen
// asks for; the window, whose choice is told as `BrowseChosen`.
std::shared_ptr<BrowseForm> Screen::open_browsing(tal::Port<tal::fs::Files> files, const tal::Path& from, bool computer, Browsing choosing) {
    auto browse = std::make_shared<BrowseForm>(std::move(files), from, pane_folders(), computer, choosing, options_->listing().hidden);

    browse->set_places(workspace_->places_held());
    hooks_.add(browse->on<LoginAsked>([this](LoginAsked& what) { logins_->ask_login(what); }));

    if (open_window(browse) != nullptr) browse->focus_first();

    return browse;
}

// The folders the panes show, each with its pane's number.
std::vector<PaneFolder> Screen::pane_folders() const {
    std::vector<PaneFolder> made;

    for (const Pane* pane : workspace_->panes())
        if (const auto* card = dynamic_cast<const FolderCard*>(pane->card())) made.push_back(PaneFolder{card->folder(), pane->number()});

    return made;
}

// Opens a card of `folder` (this computer, for an empty path) in `pane` through the window `form`,
// when the folder is there: the window closes and the card shows in the pane, which becomes active.
// A folder not there, or something else than a folder, keeps the window open saying so; a pane gone
// meanwhile takes nothing.
tal::Task<void> Screen::open_card_at(std::weak_ptr<OpenForm> form, std::weak_ptr<tal::Node> pane, tal::Path folder) {
    bool there = folder.empty();

    try {
        if (!there) {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(folder);
            const std::optional<tal::fs::Entry> found = co_await std::move(looking);

            there = found && found->type == tal::fs::Type::folder;
        }
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<OpenForm> window = form.lock();

    if (!there) {
        if (window != nullptr) window->refuse(said::forms::no_folder(folder.text()));

        co_return;
    }

    if (window != nullptr) window->close();

    const std::shared_ptr<tal::Node> held = pane.lock();
    auto* into = dynamic_cast<Pane*>(held.get());
    const std::vector<Pane*> all = workspace_->panes();

    if (into != nullptr && std::find(all.begin(), all.end(), into) != all.end()) (void)workspace_->add(std::make_shared<FolderCard>(files_, folder, options_->sorting()), *into);
}

// F8 (or "⊞ Layout" over the panes): the window of the layouts the options offer, the
// workspace's own under the cursor; a layout picked lays the panes out so, its cell picked too.
// With the card `carried` over "⊞ Layout", the window asks where it should go: the panes are laid
// out as for any choice, and the card goes into the pane of the cell picked, shown there.
void Screen::show_layouts(std::shared_ptr<Card> carried) {
    const std::weak_ptr<Card> held = carried;
    auto form = std::make_shared<LayoutsForm>(pane_words(), options_->offered(), workspace_->layout(), workspace_->panes().size(), carried != nullptr ? std::optional<std::string>{carried->title()} : std::nullopt);

    hooks_.add(form->on<LayoutPicked>([this, held](LayoutPicked& what) {
        const std::shared_ptr<Card> card = held.lock();

        if (card == nullptr || !what.cell) {
            workspace_->lay(what.layout, what.cell);

            return;
        }

        (void)workspace_->lay_for(*card, what.layout, *what.cell);
    }));

    if (open_window(form) != nullptr) form->focus_first();
}

// The menu under the right button at `at` on the screen in the folder view `view`, of commands as
// the menus of the bar have them (`fill_positions`), with a strip of icons at its foot
// (`fill_strip`). On an entry, which becomes current: Open, Open in, Open with (not for a folder),
// Edit (a file of a disk or the network), Preview, Properties (on a folder of a disk or the
// network, Folder sizes after it); Pack, New folder; Copy path, Copy name; Erase; in the strip Cut,
// Copy, Paste, Rename, To the trash; under its row, or over it where there is no room below ("Copy
// to" and "Move to" open the line of the card by their keys and the menu of the bar alone). On the
// way up or below the last row, the folder's own: New folder, New file, Refresh, Folder sizes,
// Paste link; Copy path (of the folder), the properties of the folder; Paste in the strip. In this
// computer a folder of its own, a favourite or a folder visited most has Open, Open in, Properties
// and Copy in the strip, the last also Forget (Del), and the trash Open and Open in; its other rows
// have the folder's own menu, Eject after it on a volume that can be ejected. In the trash an
// entry, by the name it had, has Restore, Restore to, Properties, Copy path, Copy name and Erase,
// Cut and Copy in the strip; the trash's own menu has Empty the trash. Elsewhere Copy path and Copy
// name end the commands of an entry. Everywhere but in this computer the menu ends with Select
// shown, Unselect shown and Invert selection. Paste is greyed once the clipboard is found to hold
// nothing to paste, and Paste link with it.
void Screen::show_context_menu(FolderView& view, tal::Spot at) {
    FolderCard& card = view.folder();
    const std::optional<std::size_t> row = view.row_at(at);

    if (row) view.table().current = *row;

    const std::optional<tal::fs::Entry> entry = row ? card.current() : std::nullopt;
    const std::optional<Place> spot = row && card.computer() ? card.place(*row) : std::nullopt;
    const bool placed = spot && (spot->kind == Place::Kind::known || spot->kind == Place::Kind::favourite || spot->kind == Place::Kind::frequent || spot->kind == Place::Kind::trash);
    const bool own = card.computer() ? !placed : entry == std::nullopt;
    const std::vector<tal::fs::Binned> binned = card.in_trash() && entry ? card.binned_marked() : std::vector<tal::fs::Binned>{};
    const bool folder = entry && (entry->type == tal::fs::Type::folder || (entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder));
    std::vector<std::string> ids;
    std::vector<std::string> strip;

    const bool archive = entry && entry->type == tal::fs::Type::file && card.in_folder() && archive_named(entry->where);

    if (own && card.in_trash()) {
        ids = {"empty-trash"};
    } else if (own && card.in_archive()) {
        ids = card.archive_writable() ? std::vector<std::string>{"unpack-to", "folder-new", "folder-refresh"} : std::vector<std::string>{"unpack-to", "folder-refresh"};

        if (card.archive_writable()) strip = {"paste"};
    } else if (own) {
        ids = {"folder-new", "file-new", "folder-refresh", "folder-sizes", "", "paste-link"};
        strip = {"paste"};
    } else if (placed && spot->kind == Place::Kind::trash) {
        ids = {"open", "open-in"};
    } else if (placed) {
        ids = {"open", "open-in", "properties"};
        strip = {"copy"};
    } else if (card.in_trash()) {
        ids = {"restore", "restore-to", "", "properties", "", "erase"};
        strip = {"cut", "copy"};
    } else if (card.in_archive() && card.archive_writable()) {
        ids = {"open", "open-with", "preview", "properties", "", "unpack-to", "folder-new", "", "erase"};
        strip = {"cut", "copy", "paste", "rename", "trash"};
    } else if (card.in_archive()) {
        ids = {"open", "open-with", "preview", "properties", "", "unpack-to"};
        strip = {"copy"};
    } else if (archive) {
        ids = {"open", "open-in", "unpack-here", "unpack-named", "unpack-to", "", "open-with", "preview", "properties", "", "pack", "folder-new", "", "erase"};
        strip = {"cut", "copy", "paste", "rename", "trash"};
    } else {
        ids = {"open", "open-in", "open-with", "preview", "properties", "", "pack", "folder-new", "", "erase"};
        strip = {"cut", "copy", "paste", "rename", "trash"};
    }

    if (folder) std::erase(ids, std::string{"open-with"});

    // On a difference of two folders compared, nothing that changes it past its synchronization.
    if (card.comparison() != nullptr) {
        ids = own ? std::vector<std::string>{"folder-refresh"} : std::vector<std::string>{"open", "open-with", "preview", "properties"};
        strip.clear();
    }

    // On what a search in depth found, its folder comes first; nothing is made or named in place.
    if (card.delve() && entry && !own) {
        ids.insert(ids.begin(), {"go-to-file", ""});
        std::erase(ids, std::string{"folder-new"});
        std::erase(strip, std::string{"paste"});
        std::erase(strip, std::string{"rename"});
    }

    // A file of a disk or of the network is edited (F4), after Open with.
    if (entry && !folder && card.in_folder())
        if (const auto with = std::find(ids.begin(), ids.end(), std::string{"open-with"}); with != ids.end()) ids.insert(with + 1, "edit");

    // The path and the name as text, a group of their own before Erase (else at the end).
    if (const auto erase = std::find(ids.begin(), ids.end(), std::string{"erase"}); erase != ids.end() && erase != ids.begin() && (erase - 1)->empty())
        ids.insert(erase - 1, {"", "copy-path", "copy-name"});
    else if (!own)
        ids.insert(ids.end(), {"", "copy-path", "copy-name"});

    // On a folder of a disk or of the network, after Properties, how much the folders hold.
    if (folder && card.in_folder())
        if (const auto after = std::find(ids.begin(), ids.end(), std::string{"properties"}); after != ids.end()) ids.insert(after + 1, "folder-sizes");

    // The marks of everything shown (what a filter lets through), set, taken away or turned over.
    if (!card.computer()) ids.insert(ids.end(), {"", "select-shown", "unselect-shown", "select-invert"});

    if (card.computer()) {
        std::erase(ids, std::string{"folder-new"});
        std::erase(ids, std::string{"file-new"});
        std::erase(ids, std::string{"paste-link"});
        std::erase(strip, std::string{"paste"});

        while (!ids.empty() && ids.back().empty()) ids.pop_back();
    }

    // On a volume of this computer that can be ejected, Eject, a group of its own.
    if (const std::optional<tal::fs::Volume> drive = row && card.computer() ? card.volume_chosen() : std::nullopt; drive && drive->ejectable) ids.insert(ids.end(), {"", "eject"});

    const std::string named = own                            ? card.title()
                              : binned.size() == 1          ? std::string{binned.front().trashed.from.name()}
                              : entry->where.name().empty() ? entry->where.text()
                                                            : std::string{entry->where.name()};
    auto popup = std::make_shared<Popup>(named);
    const std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> shown = fill_positions(*popup, ids);

    // "Unpack to" an archive's own folder says the folder's name.
    for (const auto& [id, one] : shown)
        if (id == "unpack-named" && entry) one->set_text(said::commands::unpack_named_as(archive_stem(entry->where)));

    // The folder's own menu (not in the trash nor this computer): the folder's path as text, and on
    // a disk or the network its properties.
    if (own && !card.computer() && !card.in_trash()) {
        std::vector<std::string> texts;

        for (const auto& [id, one] : shown) texts.push_back(one->text());

        texts.push_back(said::commands::copy_path());

        if (card.in_folder()) texts.push_back(said::menu::folder_info());

        const std::vector<std::optional<char32_t>> letters = lettered(texts);
        const std::weak_ptr<FolderCard> held = std::static_pointer_cast<FolderCard>(card.shared_from_this());
        auto copying = std::make_shared<tal::Action>(said::commands::copy_path(), letters[shown.size()]);

        copying->set_icon("command.copy-path");
        popup->add_separator();
        hooks_.add(copying->on<tal::Run>([this, held](tal::Run&) {
            if (const std::shared_ptr<FolderCard> one = held.lock()) actions_->give_text({one->folder().system_text()}, Copying::path);
        }));
        popup->offer(copying);

        if (card.in_folder()) {
            auto made = std::make_shared<tal::Action>(said::menu::folder_info(), letters.back());

            made->set_icon("command.properties");
            hooks_.add(made->on<tal::Run>([this, held](tal::Run&) {
                if (const std::shared_ptr<FolderCard> one = held.lock()) works_.run(show_folder_properties(one->files(), one->folder()));
            }));
            popup->offer(made);
        }
    }

    if (row && card.comparison() != nullptr) {
        std::vector<std::string> texts;

        for (const auto& [id, one] : shown) texts.push_back(one->text());

        offer_courses(*popup, card, *row, std::move(texts));
    }

    if (placed && spot->kind == Place::Kind::frequent) {
        std::vector<std::string> texts;

        for (const auto& [id, one] : shown) texts.push_back(one->text());

        texts.push_back(said::computer::forget());

        auto made = std::make_shared<tal::Action>(said::computer::forget(), lettered(texts).back(), commands_.find("trash")->key());
        const std::weak_ptr<FolderCard> held = std::static_pointer_cast<FolderCard>(card.shared_from_this());
        const std::size_t forgotten = *row;

        made->set_icon("command.forget");
        popup->add_separator();
        popup->offer(made);
        hooks_.add(made->on<tal::Run>([held, forgotten](tal::Run&) {
            if (const std::shared_ptr<FolderCard> one = held.lock()) (void)one->forget(forgotten);
        }));
    }

    for (const auto& [id, one] : fill_strip(*popup, strip))
        if ((id == "paste" || id == "paste-link") && one->enabled()) works_.run(grey_paste(one));

    popup->set_anchor(row && !own ? tal::Spot{at.x, at.y + 1} : at, row && !own ? 1 : 0);
    pop(popup, std::nullopt);
}

// Fills `popup` with the commands `ids` in order (an empty id draws a line), each a position of its
// own following its command as the menus of the bar do: its text, icon and key, whether it is
// enabled, its letter the first free one (`lettered`); run, it runs the command. Gives the
// positions with their commands' ids.
std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> Screen::fill_positions(Popup& popup, const std::vector<std::string>& ids) {
    std::vector<std::string> texts;

    for (const std::string& id : ids) texts.push_back(id.empty() ? std::string{} : commands_.find(id)->text());

    const std::vector<std::optional<char32_t>> letters = lettered(texts);
    std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> made;

    for (std::size_t at = 0; at < ids.size(); ++at) {
        if (ids[at].empty()) {
            if (at + 1 < ids.size()) popup.add_separator();

            continue;
        }

        std::shared_ptr<tal::Action> one = position_of(ids[at], letters[at]);

        popup.offer(one);
        run_command(*one, ids[at]);
        made.emplace_back(ids[at], std::move(one));
    }

    return made;
}

// Puts the commands `ids` in the strip at the foot of `popup`, each a button of its icon alone
// following its command (`position_of`, without a letter); none for no ids. Gives the buttons with
// their commands' ids.
std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> Screen::fill_strip(Popup& popup, const std::vector<std::string>& ids) {
    std::vector<std::pair<std::string, std::shared_ptr<tal::Action>>> made;
    std::vector<std::shared_ptr<tal::Action>> buttons;

    for (const std::string& id : ids) {
        std::shared_ptr<tal::Action> one = position_of(id, std::nullopt);

        buttons.push_back(one);
        made.emplace_back(id, std::move(one));
    }

    popup.strip(std::move(buttons));

    for (const auto& [id, one] : made) run_command(*one, id);

    return made;
}

// A position of a menu for the command `id`, with `letter`: its text, icon and key, whether it is
// destructive and enabled, as the command's. Restore and Restore to have no keys of their own: in
// the trash Open and Move to do what they do, and they show those keys.
std::shared_ptr<tal::Action> Screen::position_of(const std::string& id, std::optional<char32_t> letter) const {
    const std::shared_ptr<tal::Action> command = commands_.find(id);
    const std::shared_ptr<tal::Action> keyed = id == "restore" ? commands_.find("open") : id == "restore-to" ? commands_.find("move-to") : command;
    auto one = std::make_shared<tal::Action>(command->text(), letter, command->key() ? command->key() : keyed->key());

    one->set_icon(command->icon());
    one->set_destructive(command->destructive());
    one->enable(command->enabled());

    return one;
}

// Runs the command `id` when `one` runs: hooked after the popup it stands in, so that the popup
// closes first and the command (a name edited on the spot, a window) has the focus after it.
void Screen::run_command(tal::Action& one, const std::string& id) {
    const std::weak_ptr<tal::Action> runs = commands_.find(id);

    hooks_.add(one.on<tal::Run>([runs](tal::Run&) {
        if (const std::shared_ptr<tal::Action> held = runs.lock()) held->run();
    }));
}

// Greys the position `paste` of a menu once the clipboard is found to hold nothing twa can paste
// (no files, or an empty list of them).
tal::Task<void> Screen::grey_paste(std::shared_ptr<tal::Action> paste) {
    const std::weak_ptr<tal::Action> held = paste;

    paste.reset();

    tal::Task<std::optional<tal::Handed>> taking = clipboard_->taken();
    const std::optional<tal::Handed> found = co_await std::move(taking);

    if (const std::shared_ptr<tal::Action> one = held.lock(); one != nullptr && (!found || found->paths.empty())) one->enable(false);
}

// The properties of the folder `folder` itself, looked up through `files`, in a card of their own
// in the pane beside the active one.
tal::Task<void> Screen::show_folder_properties(tal::Port<tal::fs::Files> files, tal::Path folder) {
    tal::Task<std::optional<tal::fs::Entry>> looking = files->look(folder);
    std::optional<tal::fs::Entry> entry = co_await std::move(looking);
    Pane* from = workspace_->active();
    Pane* other = from != nullptr ? open_pane_beside(*from) : nullptr;

    if (other == nullptr || !entry) co_return;

    (void)workspace_->add(std::make_shared<PropertiesCard>(files, std::move(*entry)), *other);
    workspace_->activate(*from);
}

// The menu of `card`, asked for at `at` (the right button on its pane's strip): Close; Close the
// others, while its pane holds others; Move to a pane…, while there are other panes; Stop
// following, for a card that follows another. Each acts on that card, whichever is active.
void Screen::show_card_menu(Card& card, tal::Spot at) {
    const Pane* pane = workspace_->pane_of(card);

    if (pane == nullptr) return;

    const std::weak_ptr<Card> held = card.weak_from_this();
    auto popup = std::make_shared<Popup>(card.title());
    const auto card_close = std::make_shared<tal::Action>(said::menu::card_close::text(), said::menu::card_close::key());

    popup->add(card_close, card_close->on<tal::Run>([this, held](tal::Run&) {
        if (const std::shared_ptr<Card> one = held.lock()) (void)workspace_->close(*one);
    }));

    if (pane->cards().size() > 1) {
        const auto card_others = std::make_shared<tal::Action>(said::menu::card_others::text(), said::menu::card_others::key());

        popup->add(card_others, card_others->on<tal::Run>([this, held](tal::Run&) {
            const std::shared_ptr<Card> one = held.lock();
            const Pane* in = one != nullptr ? workspace_->pane_of(*one) : nullptr;

            if (in == nullptr) return;

            std::vector<std::weak_ptr<Card>> others;

            for (const std::shared_ptr<Card>& other : in->cards())
                if (other != one) others.push_back(other);

            for (const std::weak_ptr<Card>& other : others)
                if (const std::shared_ptr<Card> still = other.lock()) (void)workspace_->close(*still);
        }));
    }

    if (workspace_->panes().size() > 1) {
        const auto card_move = std::make_shared<tal::Action>(said::menu::card_move::text(), said::menu::card_move::key());

        popup->add(card_move, card_move->on<tal::Run>([this, held](tal::Run&) { move_card(held); }));
    }

    if (const auto* following = dynamic_cast<const Following*>(&card); following != nullptr && !following->source_id().empty()) {
        const auto card_unfollow = std::make_shared<tal::Action>(said::menu::card_unfollow::text(), said::menu::card_unfollow::key());

        popup->add(card_unfollow, card_unfollow->on<tal::Run>([this, held](tal::Run&) {
            const std::shared_ptr<Card> one = held.lock();

            if (auto* still = dynamic_cast<Following*>(one.get())) {
                still->unfollow();
                workspace_->point_arrows();
            }
        }));
    }

    pop(popup, at);
}

// The menu of the columns of the folder `card` shows, asked for at `at` (the right button on the
// titles of the columns): Size, Modified, Created and Attributes, each checked while it shows, a
// choice showing it or not in this folder alone (`FolderCard::set_columns`), then "As in the
// options", checked while the folder has no columns of its own, which gives it the options' again.
void Screen::show_column_menu(FolderCard& card, tal::Spot at) {
    const std::weak_ptr<Card> held = card.weak_from_this();
    const Columns now = card.columns();
    auto popup = std::make_shared<Popup>(said::folder::columns());
    const auto choice = [&popup, held](std::string text, bool on, std::optional<Columns> made) {
        auto one = std::make_shared<tal::Action>(std::move(text));

        one->set_checked(on);
        popup->add(one, one->on<tal::Run>([held, made](tal::Run&) {
            if (const std::shared_ptr<Card> kept = held.lock()) static_cast<FolderCard&>(*kept).set_columns(made);
        }));
    };
    const auto flipped = [now](bool Columns::*column) {
        Columns made = now;

        made.*column = !(now.*column);

        return made;
    };

    choice(said::folder::size(), now.size, flipped(&Columns::size));
    choice(said::folder::modified(), now.modified, flipped(&Columns::modified));
    choice(said::folder::created(), now.created, flipped(&Columns::created));
    choice(said::folder::attributes(), now.attributes, flipped(&Columns::attributes));
    popup->add_separator();
    choice(said::folder::columns_options(), !card.columned(), std::nullopt);
    pop(popup, at);
}

// Moves the card the active pane shows into a new pane on its side `side`, the pane divided in half
// for it; a pane too small for two says so in a window. A pane's only card stays.
void Screen::divide_pane(Side side) {
    Pane* pane = workspace_->active();

    if (pane == nullptr || pane->cards().size() < 2) return;

    if (workspace_->move_beside(*pane->card(), *pane, side)) return;

    auto ok = std::make_shared<tal::Action>("OK");

    (void)open_window(std::make_shared<tal::Message>(said::mainmenu::card_beside(), said::panes::too_small(), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// "Move to a pane…" of the card `held`: the panes are chosen (a digit, Enter for the active one, a
// click), and the card goes after the cards of the one chosen; Esc gives it up.
void Screen::move_card(const std::weak_ptr<Card>& held) {
    const std::shared_ptr<Card> card = held.lock();

    if (card == nullptr) return;

    choosing_ = said::choose::move(card->title());
    workspace_->choose(Choice{Choice::Kind::move, false, held});
}

// The menu of the history of the active folder view: the folders behind it (the nearest first),
// then those ahead; a choice goes there in one step.
void Screen::show_history_menu() {
    FolderCard* card = folder_card();

    if (card == nullptr) return;

    const std::vector<tal::Path> behind = card->behind();
    const std::vector<tal::Path> ahead = card->ahead();

    if (behind.empty() && ahead.empty()) return;

    auto popup = std::make_shared<Popup>(said::history());
    const auto choice = [this, &popup](std::string text, std::ptrdiff_t steps) {
        auto made = std::make_shared<tal::Action>(std::move(text));

        popup->add(made, made->on<tal::Run>([this, steps](tal::Run&) {
            if (FolderCard* now = folder_card()) now->travel(steps);
        }));
    };

    for (std::size_t at = 0; at < behind.size(); ++at) choice("← " + behind[at].text(), -static_cast<std::ptrdiff_t>(at + 1));

    if (!behind.empty() && !ahead.empty()) popup->add_separator();

    for (std::size_t at = 0; at < ahead.size(); ++at) choice("→ " + ahead[at].text(), static_cast<std::ptrdiff_t>(at + 1));

    pop(popup, std::nullopt);
}

// A card of the kind `asked` following the active folder card ("preview" or "properties", which in
// a library of music is the album card), in a pane other than the active one: the one there is
// (of the properties, the album card too), shown in its pane when that is another, else moved to
// the pane active before (in a second pane, from one); or a new one there. The active pane stays
// active.
void Screen::follow_with(std::string_view asked) {
    FolderCard* card = folder_card();
    Pane* from = workspace_->active();

    if (card == nullptr || from == nullptr) return;

    const bool properties = asked == "properties";
    Card* found = nullptr;

    for (Card* one : workspace_->cards()) {
        const auto* following = dynamic_cast<const Following*>(one);
        const bool kind = properties ? one->kind() == "properties" || one->kind() == "album" || one->kind() == "book" || one->kind() == "comic" : one->kind() == asked;

        if (following != nullptr && following->source() == card && kind) found = one;
    }

    if (found != nullptr)
        if (Pane* there = workspace_->pane_of(*found); there != nullptr && there != from) {
            there->show(*found);
            workspace_->point_arrows();

            return;
        }

    Pane* other = open_pane_beside(*from);

    if (other == nullptr) return;

    if (found != nullptr) {
        (void)workspace_->move(*found, *other, std::nullopt);
    } else {
        std::shared_ptr<Following> made = properties ? properties_for(*card) : std::make_shared<PreviewCard>(card->files());

        made->follow(*card);
        (void)workspace_->add(made, *other);
    }

    workspace_->activate(*from);
}

// A new card of the properties for the folder card `source`: in a library of music the album card,
// in one of books the card of the book, else the card of the properties, with the filter, switches
// and pin it had the last time one gave its place to an album card (`refit`).
std::shared_ptr<Following> Screen::properties_for(const FolderCard& source) const {
    if (source.music()) return std::make_shared<AlbumCard>(source.files(), consulted(Subject::music));

    if (source.books()) return std::make_shared<BookCard>(source.files(), consulted(Subject::books));

    if (source.comics()) return std::make_shared<ComicCard>(source.files(), consulted(Subject::comics));

    if (!properties_kept_) return std::make_shared<PropertiesCard>(source.files());

    return PropertiesCard::restored(source.files(), *properties_kept_);
}

// A card that follows asked for one of another kind (`RefitAsked`): in a turn of its own, as the
// card asking still runs, the card of the properties fitting the folder card it follows
// (`properties_for`) takes its place in its pane, following the same; nothing once it is gone or
// fits again (`Following::fits`, which a card that follows none does).
tal::Task<void> Screen::refit(std::weak_ptr<Following> card) {
    const std::shared_ptr<Following> old = card.lock();

    if (old == nullptr || old->fits()) co_return;

    FolderCard* source = old->source();

    if (old->kind() == "properties") properties_kept_ = old->saved();

    std::shared_ptr<Following> made = properties_for(*source);

    made->follow(*source);
    (void)workspace_->replace(*old, made);
    workspace_->point_arrows();
}

// The cards that follow a folder card follow the one shown in the active pane, once it is another
// (unless they follow none, unfollowed): their arrows point at its pane.
void Screen::retarget() {
    FolderCard* folder = folder_card();

    if (folder == nullptr) return;

    bool moved = false;

    for (Card* one : workspace_->cards())
        if (auto* following = dynamic_cast<Following*>(one); following != nullptr && !following->source_id().empty() && following->source() != nullptr && following->source() != folder) {
            following->follow(*folder);
            moved = true;
        }

    if (moved) workspace_->point_arrows();
}

// The entries the queue works on now (`Operations::occupied`), shown in every folder card, which
// lets nothing else change them (`FolderCard::set_occupied`), and left out of the reviews
// (`Intake::set_occupied`). What was weighed of them and of the folders they lie in goes
// (`Weights::forget`), both of those worked on now and of those worked on till now.
void Screen::show_occupied() {
    const std::vector<Occupied> taken = operations_->occupied();

    for (const Occupied& one : occupied_) workspace_->weights().forget(one.where);

    for (const Occupied& one : taken) workspace_->weights().forget(one.where);

    occupied_ = taken;

    for (Card* card : workspace_->cards())
        if (auto* folder = dynamic_cast<FolderCard*>(card)) folder->set_occupied(taken);

    for (const std::shared_ptr<Operation>& one : operations_->all())
        if (const auto reading = std::dynamic_pointer_cast<IntakeReading>(one->reading()); reading != nullptr && reading->intake() != nullptr) reading->intake()->set_occupied(taken);
}

// The libraries whose log of a coming in or a tidying an operation of the queue holds now, which
// the folder cards share (`FolderCard::hold`): such a log is not one that stopped. The cards in a
// library no operation holds any more read their folder again, so that they say whether what
// ended there stopped short.
void Screen::hold_logs() {
    std::set<std::string> now;

    for (const std::shared_ptr<Operation>& one : operations_->all())
        if (!one->finished() && !one->root().empty() && (one->shelving() || one->finishing())) now.insert(one->root().text());

    if (now == *held_) return;

    std::vector<std::string> freed;

    for (const std::string& one : *held_)
        if (!now.contains(one)) freed.push_back(one);

    *held_ = std::move(now);

    for (Card* card : workspace_->cards())
        if (auto* folder = dynamic_cast<FolderCard*>(card))
            for (const std::string& one : freed)
                if (folder->folder().within(tal::Path{one})) {
                    folder->refresh();

                    break;
                }
}

// The folder cards go along with the folders twa moved (`traces`, taken back when `undoing`): one
// in a folder moved, or below it, goes to the same place where it went (`FolderCard::relocate`).
void Screen::relocate(const std::vector<Operation::Trace>& traces, bool undoing) {
    for (const Operation::Trace& one : traces) {
        if (one.deed != Operation::Deed::moved) continue;

        for (Card* card : workspace_->cards())
            if (auto* folder = dynamic_cast<FolderCard*>(card)) folder->relocate(undoing ? one.to : one.from, undoing ? one.from : one.to);
    }
}

// What the searches in depth of the folder cards found (`FolderCard::forget_found`) loses what
// `traces` took away: what was moved, thrown away or erased; taken back (`undoing`), what a move,
// a copy or a making had brought.
void Screen::follow_found(const std::vector<Operation::Trace>& traces, bool undoing) {
    using Deed = Operation::Deed;

    for (Card* card : workspace_->cards()) {
        auto* folder = dynamic_cast<FolderCard*>(card);

        if (folder == nullptr || !folder->delve()) continue;

        for (const Operation::Trace& one : traces) {
            if (!undoing && (one.deed == Deed::moved || one.deed == Deed::trashed || one.deed == Deed::erased || (one.deed == Deed::bound && !one.kept.empty() && !one.from.same(one.to)))) folder->forget_found(one.from);
            else if (undoing && (one.deed == Deed::moved || one.deed == Deed::copied || one.deed == Deed::made || one.deed == Deed::created || one.deed == Deed::bound)) folder->forget_found(one.to);
        }
    }
}

// The pane for a card that goes with what `from` shows: the pane used most lately but `from`, the
// workspace laid out in two columns first when it has one pane; none when there is still no other.
Pane* Screen::open_pane_beside(const Pane& from) {
    if (workspace_->panes().size() == 1) workspace_->lay("cols2");

    for (Pane* one : workspace_->recent())
        if (one != &from) return one;

    return nullptr;
}

// Enter on a file. A file of an archive is unpacked first into twa's folder aside
// (`unpacked_aside`), its password asked for first when it is locked by one
// (`ArchiveLocks::unlock_chosen`), and the copy opens; changes to it stay there. A program
// (`tal::Desktop::program`) runs, one from the internet only after a window asks, Cancel standing
// first (`run_program`). Any other file opens by the rule of twa for its extension, with the
// program of the rule, or else in the program the system gives its type (`await_opening`). A file
// the system cannot look at, or one that cannot be unpacked, says why.
tal::Task<void> Screen::launch(tal::Path file) {
    std::optional<tal::Command> program;
    std::string trouble;

    if (within_archive(file)) {
        tal::fs::Entry chosen;

        chosen.where = file;

        const Clearance clearance = co_await locks_->unlock_chosen(files_, {chosen});

        if (!clearance.cleared) co_return;

        try {
            file = co_await unpacked_aside(files_, file);
        } catch (const std::exception& failed) {
            trouble = failed.what();
        }

        if (!trouble.empty()) {
            say_refused(file, trouble);

            co_return;
        }
    }

    try {
        program = co_await desktop_->program(file);
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    if (!trouble.empty()) {
        say_refused(file, trouble);

        co_return;
    }

    if (!program) {
        const std::optional<Rule> rule = options_->rule_for(file.extension());

        if (!rule) {
            co_await await_opening(file, desktop_->open(file));
        } else if (!rule->program.empty()) {
            co_await await_opening(file, desktop_->open_by(file, tal::Path{rule->program}));
        } else {
            co_await await_opening(file, desktop_->open_with(file, tal::Application{rule->name, rule->application, false, false}));
        }

        co_return;
    }

    const tal::Origin origin = co_await desktop_->origin(file);

    if (origin == tal::Origin::here) {
        run_program(*program, file);

        co_return;
    }

    auto run = std::make_shared<tal::Action>(said::forms::run());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::internet_title(), said::forms::internet(shown_name(file)), std::vector<std::shared_ptr<tal::Action>>{run, cancel});
    make_primary(*asking, *run);

    asking->add_class("error");

    hooks_.add(run->on<tal::Run>([this, command = *program, file](tal::Run&) { run_program(command, file); }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *cancel)) hooks_.add(standing(*asking, *kept));
}

// Runs the program `file` by `command`: on a terminal in a console card (`open_console`), or on its
// own.
void Screen::run_program(const tal::Command& command, const tal::Path& file) {
    if (command.mode == tal::Mode::terminal) {
        open_console(command, file);

        return;
    }

    works_.run(spawn(command, file));
}

// A console card running `command` for `file` (named after it) in the pane beside the active one,
// which takes the focus.
void Screen::open_console(const tal::Command& command, const tal::Path& file) {
    Pane* from = workspace_->active();
    Pane* into = from != nullptr ? open_pane_beside(*from) : nullptr;

    if (into == nullptr) return;

    auto made = std::make_shared<ConsoleCard>(command, shown_name(file), processes_, clipboard_);

    (void)workspace_->add(made, *into);
    made->run();
}

// Ctrl+O: a console card in the active pane, which takes the focus, running the shell the options
// name (the system's when they name none) in the folder of the active card when it is a folder
// card, else in the folder the pane showed last, or the home folder.
void Screen::open_shell() {
    Pane* pane = workspace_->active();

    if (pane == nullptr) return;

    const tal::Path folder = active_folder();
    const std::string named = options_->console_shell();
    tal::Command command;

    command.program = named.empty() ? system_shell() : tal::Path{named};
    command.folder = folder;

    auto made = std::make_shared<ConsoleCard>(command, said::console::shell(shown_name(folder)), processes_, clipboard_, true);

    made->run();
    (void)workspace_->add(made, *pane);
}

// The folder of the active pane: of its folder card, else the one it showed last, else the home
// folder.
tal::Path Screen::active_folder() const {
    Pane* pane = workspace_->active();

    if (pane == nullptr) return home_;

    const auto* card = dynamic_cast<const FolderCard*>(pane->card());

    return card != nullptr && !card->computer() ? card->folder() : workspace_->last_folder(*pane).value_or(home_);
}

// Alt+D: the tree of the places, in a pane other than the active one, leading the active folder
// card, open down to its folder, and taking the focus; the tree there is, shown in its pane, when
// it leads that card already. Without a folder card the tree comes into the active pane, leading
// nothing.
void Screen::show_tree() {
    Pane* from = workspace_->active();

    if (from == nullptr) return;

    FolderCard* card = folder_card();

    for (Card* one : workspace_->cards())
        if (auto* tree = dynamic_cast<TreeCard*>(one); tree != nullptr && card != nullptr && tree->follower() == card) {
            if (Pane* there = workspace_->pane_of(*tree)) {
                there->show(*tree);
                workspace_->activate(*there);
            }

            return;
        }

    Pane* into = card != nullptr ? open_pane_beside(*from) : from;

    if (into == nullptr) return;

    auto made = std::make_shared<TreeCard>(files_, options_->favourites(), options_->listing().hidden);

    if (card != nullptr && !card->computer()) {
        made->lead(*card);
        made->reveal(card->folder());
    }

    (void)workspace_->add(made, *into);
}

// Enter in a tree on `folder`: the folder card it leads shows it and takes the focus; a tree that
// leads none gets a new one in a pane beside it, which it leads.
void Screen::open_from_tree(const tal::Path& folder) {
    Pane* from = workspace_->active();
    auto* tree = from != nullptr ? dynamic_cast<TreeCard*>(from->card()) : nullptr;

    if (tree == nullptr) return;

    if (FolderCard* led = tree->follower()) {
        if (!led->folder().same(folder)) led->go(folder);

        if (Pane* there = workspace_->pane_of(*led)) {
            there->show(*led);
            workspace_->activate(*there);
        }

        return;
    }

    Pane* into = open_pane_beside(*from);

    if (into == nullptr) return;

    auto made = std::make_shared<FolderCard>(files_, folder, options_->sorting());

    tree->lead(*made);
    (void)workspace_->add(made, *into);
}

// Ctrl+D in a tree on `folder`: pinned among the favourites, after them, or taken off when it is
// one.
void Screen::pin(const tal::Path& folder) {
    std::vector<tal::Path> all = options_->favourites();
    const auto found = std::find_if(all.begin(), all.end(), [&folder](const tal::Path& one) { return one.same(folder); });

    if (found != all.end()) all.erase(found);
    else all.push_back(folder);

    options_->set_favourites(all);
}

// Starts `command`, which runs on its own; a window says when it cannot.
tal::Task<void> Screen::spawn(tal::Command command, tal::Path file) {
    std::string trouble;

    try {
        tal::Task<tal::Process> starting = processes_->start(std::move(command));

        (void)co_await std::move(starting);

        co_return;
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    say_refused(file, trouble);
}

// Waits for the opening of `file` by `work` and carries out the answer: nothing more once it
// opened; the window "Open with" for a type no program opens (`offer_programs`); a window saying
// there is no graphical session; a console card for a program that runs on a terminal. A window
// says why the file did not open; the system's window for choosing closed without a choice does
// nothing.
tal::Task<void> Screen::await_opening(tal::Path file, tal::Task<tal::Opened> work) {
    std::string trouble;

    try {
        const tal::Opened done = co_await std::move(work);

        switch (done.started) {
            case tal::Started::opened: break;
            case tal::Started::unassociated: works_.run(offer_programs(file)); break;
            case tal::Started::sessionless: {
                auto ok = std::make_shared<tal::Action>("OK");

                (void)open_window(std::make_shared<tal::Message>(said::forms::sessionless_title(), said::forms::sessionless(shown_name(file)), std::vector<std::shared_ptr<tal::Action>>{ok}));

                break;
            }
            case tal::Started::terminal: open_console(done.command, file); break;
        }

        co_return;
    } catch (const tal::Cancelled&) {
        co_return;
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    say_refused(file, trouble);
}

// The window saying that `file` did not open, and `why`.
void Screen::say_refused(const tal::Path& file, const std::string& why) {
    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(said::title(), said::forms::unopened(shown_name(file), why), std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)open_window(told_on);
}

// Ctrl+F: the line of the filter in the view of the active folder card (not this computer), with
// the options of the filter used last (`FolderView::open_filter`); in a card of media properties,
// its field of the filter (`PropertiesView::focus_filter`).
void Screen::show_filter() {
    Pane* pane = workspace_->active();

    if (auto* properties = pane != nullptr ? dynamic_cast<PropertiesView*>(pane->view()) : nullptr) {
        properties->focus_filter();

        return;
    }

    auto* view = pane != nullptr ? dynamic_cast<FolderView*>(pane->view()) : nullptr;

    if (view == nullptr || view->folder().computer()) return;

    view->open_filter(options_->filtering(), switch_keys_);
}

// The commands as things stand, before anything can run one (a key, a press, the palette, the
// menu): a command that would do nothing now is disabled, and with it its position in the menu,
// while the palette leaves it out and its key goes on to what lies under it; in the menu the
// sorting of the active folder card, hidden files while they show and the active pane checked.
// While the active folder card shows the memory's list (`FolderCard::recalled`) nothing that
// touches files runs: the list may be old.
void Screen::refresh_commands() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;
    const bool file = entry && entry->type != tal::fs::Type::folder && !(entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder);
    const Pane* active = workspace_->active();
    const auto* following = active != nullptr ? dynamic_cast<const Following*>(active->card()) : nullptr;
    const std::vector<Pane*> panes = workspace_->panes();
    const auto& all = operations_->all();
    // Two folders compared are changed by their synchronization alone.
    const std::set<std::string_view> barred = card != nullptr && card->comparison() != nullptr
                                                  ? std::set<std::string_view>{"cut", "paste", "paste-link", "move-to", "trash", "erase", "rename", "folder-new", "file-new", "folder-sizes", "pack", "carry"}
                                                  : std::set<std::string_view>{};
    const auto enable = [this, &barred](std::string_view id, bool on) { commands_.find(id)->enable(on && !barred.contains(id)); };
    const bool recalled = card != nullptr && card->recalled();

    enable("open", entry.has_value() && !(recalled && file));
    enable("open-with", file && !recalled);
    enable("folder-back", card != nullptr && !card->behind().empty());
    enable("folder-forward", card != nullptr && !card->ahead().empty());
    enable("paste", tree_card() != nullptr ? tree_card()->place().has_value() : card != nullptr && !card->computer() && !recalled);
    enable("select-none", card != nullptr && !card->marks().empty());
    enable("unselect-shown", card != nullptr && !card->marks().empty());
    enable("folder-sizes", tree_card() != nullptr || (card != nullptr && card->in_folder() && !recalled));
    enable("edit", card != nullptr && card->in_folder() && !recalled && (file || !card->marks().empty()));
    enable("file-new", card != nullptr && card->in_folder() && !recalled);
    enable("paste-link", card != nullptr && card->in_folder() && !recalled);
    enable("eject", volume_chosen().has_value());
    enable("elevation-end", operations_->elevation()->running());

    for (const std::string_view id : {"copy-path", "copy-name"}) enable(id, !actions_->copied_texts(Copying::path).empty());
    enable("unfollow", following != nullptr && !following->source_id().empty());
    enable("queue-clear", std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& one) { return one->finished(); }));
    enable("card-close", active != nullptr && active->card() != nullptr);

    for (const std::string_view id : {"card-beside-left", "card-beside-right", "card-beside-up", "card-beside-down"}) enable(id, active != nullptr && active->cards().size() > 1);

    enable("library-new", card != nullptr && !card->computer() && card->shelf() != Found::library && !recalled);
    enable("library-options", library_->shelved());
    enable("library-tidy", library_->reviewable());
    enable("library-history", library_->shelved());
    enable("library-trash", library_->shelved());
    enable("go-to-file", card != nullptr && card->delve().has_value() && card->current().has_value() && !recalled);

    enable("properties", card != nullptr && !recalled);

    for (const std::string_view id : {"restore-to", "empty-trash"}) enable(id, card != nullptr && card->in_trash());

    // What a library's trash does not know the place of goes back only by "Restore to…".
    const std::vector<tal::fs::Binned> restored = card != nullptr && card->in_trash() ? card->binned_marked() : std::vector<tal::fs::Binned>{};

    enable("restore", !restored.empty() && std::all_of(restored.begin(), restored.end(), restorable));

    // In an archive of a format that is not written, nothing is cut, moved, thrown away or named.
    const bool archived = card != nullptr && card->in_archive();
    const bool fixed = archived && !card->archive_writable();
    const bool archive = file && card != nullptr && card->in_folder() && archive_named(entry->where);

    for (const std::string_view id : {"copy", "copy-to", "preview", "select-toggle", "select-up", "select-down", "select-all", "select-shown", "select-invert"}) enable(id, !recalled);

    for (const std::string_view id : {"cut", "move-to", "trash", "erase", "rename", "folder-new", "carry"}) enable(id, !recalled && !fixed);

    enable("pack", card != nullptr && card->in_folder() && !recalled && !packable_formats().empty());

    if (fixed) enable("paste", false);

    for (const std::string_view id : {"unpack-here", "unpack-named"}) enable(id, archive && !recalled);

    enable("unpack-to", (archive || archived) && !recalled);

    for (const std::string_view id : {"properties-editable", "properties-changed", "properties-filled", "properties-differing", "properties-pin", "properties-musicbrainz", "properties-report"})
        enable(id, properties_card() != nullptr);

    const Difference* difference = card != nullptr ? card->difference() : nullptr;

    enable("properties-compare", (properties_card() != nullptr && properties_card()->entries().size() == 2) || (difference != nullptr && difference->here && difference->there && difference->found != Difference::Found::unreadable));
    enable("compare-with", card != nullptr && card->in_folder() && !recalled);

    menu_->check("hidden", options_->listing().hidden);

    const std::vector<Order> sortable = card != nullptr && !card->computer() ? card->sortable() : std::vector<Order>{};

    for (const auto& [id, by] : {std::pair{"sort-name", Order::name}, std::pair{"sort-size", Order::size}, std::pair{"sort-modified", Order::modified}, std::pair{"sort-created", Order::created},
                                 std::pair{"sort-title", Order::title}, std::pair{"sort-year", Order::year}, std::pair{"sort-extent", Order::extent}, std::pair{"sort-format", Order::format},
                                 std::pair{"sort-series", Order::series}, std::pair{"sort-narrator", Order::narrator}}) {
        enable(id, std::find(sortable.begin(), sortable.end(), by) != sortable.end());

        const bool on = card != nullptr && !card->computer() && card->sorting().by == by;

        menu_->check(id, on, on ? (card->sorting().down ? "↓" : "↑") : "");
    }

    for (const std::string_view id : {"sort-next", "sort-reverse"}) enable(id, !sortable.empty());

    for (std::size_t number = 1; number <= 9; ++number) {
        const std::string id = "pane-" + std::to_string(number);

        enable(id, number <= panes.size());
        menu_->check(id, number <= panes.size() && panes[number - 1] == active);
    }
}

// The card of media properties in the active pane, or none.
PropertiesCard* Screen::properties_card() const {
    Pane* pane = workspace_->active();

    return pane != nullptr ? dynamic_cast<PropertiesCard*>(pane->card()) : nullptr;
}

// Enter in the comparison of `card`: the card of `entry` alone in the pane of the comparison, which
// it covers until Esc closes it (`PropertiesCard::make_passing`).
void Screen::show_side(PropertiesCard& card, const tal::fs::Entry& entry) {
    Pane* pane = workspace_->pane_of(card);

    if (pane == nullptr) return;

    auto made = std::make_shared<PropertiesCard>(card.files(), entry);

    made->make_passing();
    (void)workspace_->add(made, *pane);
}

// An operation of the queue asked about in its card (`TaskAsked`): stopping it
// (`FileActions::stop`), its menu (`show_task_menu`), its target (`Operation::destination`) as a
// folder card in the active pane, or opening it: the window of a review (`show_review`), the
// history of the library of a tidying (`LibraryDesk::show_history`).
void Screen::answer_task(const TaskAsked& what) {
    if (what.operation == nullptr) return;

    switch (what.what) {
        case TaskAsked::What::stop: actions_->stop(what.operation); return;
        case TaskAsked::What::menu: show_task_menu(what.operation, what.at); return;
        case TaskAsked::What::target: {
            const tal::Path where = what.operation->destination();
            Pane* pane = workspace_->active();

            if (!where.empty() && pane != nullptr) (void)workspace_->add(std::make_shared<FolderCard>(files_, where, options_->sorting()), *pane);

            return;
        }
        case TaskAsked::What::open:
            if (what.operation->tidying()) library_->show_history(what.operation->root());
            else (void)show_review(what.operation);

            return;
    }
}

// The menu of the operation `one` of the queue, shown `at` that place: Pause or Resume and Stop…
// (of a review read, too, which takes it off the list); Up, Down and To the front of the queue for
// one waiting, each only where it may go (never past one it depends on, `Operations::depended`);
// Show the target in the pane, of a review Open the review; Pause all or Resume all (as
// Ctrl+Space); Clear the finished. What does not apply is greyed.
void Screen::show_task_menu(const std::shared_ptr<Operation>& one, std::optional<tal::Spot> at) {
    namespace menu = said::operations::menu;

    auto popup = std::make_shared<Popup>(twa::described(*one));
    const std::weak_ptr<Operation> held = one;
    Operations& queue = *operations_;
    const std::vector<std::shared_ptr<Operation>> queued = queue.waiting();
    const auto here = std::find(queued.begin(), queued.end(), one);
    const bool waiting = here != queued.end();
    const std::size_t index = waiting ? static_cast<std::size_t>(here - queued.begin()) : 0;
    const auto may = [&](std::size_t place) { return waiting && place != index && place < queued.size() && queue.depended(*one, place) == nullptr; };
    const auto choice = [](std::string text, char32_t letter, bool on) {
        auto made = std::make_shared<tal::Action>(std::move(text), letter);

        made->enable(on);

        return made;
    };
    const auto placed = [this, held](std::size_t place) {
        if (const std::shared_ptr<Operation> moving = held.lock()) (void)operations_->reorder(*moving, place);
    };
    const auto& all = queue.all();
    const bool any_going = std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& other) { return other->pausable() && other->stage() != Stage::paused; });
    const bool any_ended = std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& other) { return other->finished(); });

    if (one->stage() == Stage::paused) {
        const auto resume = choice(menu::resume::text(), menu::resume::key(), !one->resuming());

        popup->add(resume, resume->on<tal::Run>([held](tal::Run&) {
            if (const std::shared_ptr<Operation> going = held.lock()) going->resume();
        }));
    } else {
        const auto pause = choice(menu::pause::text(), menu::pause::key(), one->pausable());

        popup->add(pause, pause->on<tal::Run>([held](tal::Run&) {
            if (const std::shared_ptr<Operation> going = held.lock()) going->pause();
        }));
    }

    const bool review = one->kind() == Operation::Kind::review;
    const auto stop = choice(menu::stop::text(), menu::stop::key(), !one->finished() || (review && one->stage() == Stage::done));

    popup->add(stop, stop->on<tal::Run>([this, held](tal::Run&) { actions_->stop(held.lock()); }));
    popup->add_separator();

    const auto up = choice(menu::up::text(), menu::up::key(), index > 0 && may(index - 1));

    popup->add(up, up->on<tal::Run>([placed, index](tal::Run&) { placed(index - 1); }));

    const auto down = choice(menu::down::text(), menu::down::key(), may(index + 1));

    popup->add(down, down->on<tal::Run>([placed, index](tal::Run&) { placed(index + 1); }));

    const auto first = choice(menu::first::text(), menu::first::key(), index > 0 && may(0));

    popup->add(first, first->on<tal::Run>([placed](tal::Run&) { placed(0); }));
    popup->add_separator();

    if (review) {
        const auto open_review = choice(menu::open_review::text(), menu::open_review::key(), one->stage() != Stage::cancelled && one->reading() != nullptr);

        popup->add(open_review, open_review->on<tal::Run>([this, held](tal::Run&) {
            if (const std::shared_ptr<Operation> shown = held.lock()) (void)show_review(shown);
        }));
    } else {
        const auto show = choice(menu::show::text(), menu::show::key(), !one->destination().empty());

        popup->add(show, show->on<tal::Run>([this, held](tal::Run&) {
            if (const std::shared_ptr<Operation> shown = held.lock()) {
                const TaskAsked asked{TaskAsked::What::target, shown};

                answer_task(asked);
            }
        }));
    }

    if (any_going) {
        const auto pause_all = choice(menu::pause_all::text(), menu::pause_all::key(), true);

        popup->add(pause_all, pause_all->on<tal::Run>([this](tal::Run&) { operations_->pause_all(); }));
    } else {
        const auto resume_all = choice(menu::resume_all::text(), menu::resume_all::key(), std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& other) { return other->stage() == Stage::paused; }));

        popup->add(resume_all, resume_all->on<tal::Run>([this](tal::Run&) { operations_->resume_all(); }));
    }

    const auto clear = choice(menu::clear::text(), menu::clear::key(), any_ended);

    popup->add(clear, clear->on<tal::Run>([this](tal::Run&) { operations_->clear_finished(); }));
    pop(popup, at);
}

// What to do with the report of the entries `card` shows (`report_of`), asked in a popup shown `at`
// that place (else in the middle): its text or JSON copied, or saved beside the file
// (`report_destination`); the card says how it went.
void Screen::ask_report(PropertiesCard& card, std::optional<tal::Spot> at) {
    namespace choices = said::report::choices;
    std::vector<Report> reports;
    std::vector<tal::fs::Entry> entries;

    for (std::size_t index = 0; index < card.entries().size() && index < card.described().size(); ++index) {
        if (!card.described()[index]) continue;

        reports.push_back(report_of(card.entries()[index], *card.described()[index]));
        entries.push_back(card.entries()[index]);
    }

    if (reports.empty()) return;

    const std::weak_ptr<PropertiesCard> kept = std::static_pointer_cast<PropertiesCard>(card.shared_from_this());
    const tal::Port<tal::fs::Files> files = card.files();
    const std::string text = report_text(reports);
    const std::string json = report_json(reports);
    auto popup = std::make_shared<Popup>(said::report::title());
    const auto copy_text = std::make_shared<tal::Action>(choices::copy_text::text(), choices::copy_text::key());
    const auto copy_json = std::make_shared<tal::Action>(choices::copy_json::text(), choices::copy_json::key());
    const auto save_text = std::make_shared<tal::Action>(choices::save_text::text(), choices::save_text::key());
    const auto save_json = std::make_shared<tal::Action>(choices::save_json::text(), choices::save_json::key());

    popup->add(copy_text, copy_text->on<tal::Run>([this, kept, text](tal::Run&) { works_.run(copy_report(kept, text)); }));
    popup->add(copy_json, copy_json->on<tal::Run>([this, kept, json](tal::Run&) { works_.run(copy_report(kept, json)); }));
    popup->add(save_text, save_text->on<tal::Run>([this, kept, files, where = report_destination(entries, false), text](tal::Run&) { works_.run(save_report(kept, files, where, text)); }));
    popup->add(save_json, save_json->on<tal::Run>([this, kept, files, where = report_destination(entries, true), json](tal::Run&) { works_.run(save_report(kept, files, where, json)); }));
    pop(popup, at);
}

// Puts `text` on the clipboard; the card `card`, while it lives, says whether it went there.
tal::Task<void> Screen::copy_report(std::weak_ptr<PropertiesCard> card, std::string text) {
    bool went = false;

    try {
        tal::Task<bool> giving = clipboard_->copy(std::move(text));

        went = co_await std::move(giving);
    } catch (const tal::Trouble&) {
    }

    if (const std::shared_ptr<PropertiesCard> held = card.lock()) held->take_report(went ? said::report::copied() : said::report::uncopied(), went);
}

// Writes `text` to `where` through `files`; a file there already is not written over unless the
// card `card` asked about it the last time (`PropertiesCard::overwrites`), else it asks now. The
// card, while it lives, says how it went.
tal::Task<void> Screen::save_report(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, tal::Path where, std::string text) {
    const std::string name{where.name()};
    bool over = false;
    bool there = false;

    if (const std::shared_ptr<PropertiesCard> asked = card.lock()) over = asked->overwrites(where);

    if (!over) {
        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files->look(where);

            there = (co_await std::move(looking)).has_value();
        } catch (const tal::Trouble&) {
        }
    }

    bool written = false;

    if (!there) {
        try {
            tal::Task<void> writing = files->write(where, tal::bytes(text));

            co_await std::move(writing);
            written = true;
        } catch (const tal::Trouble&) {
        }
    }

    const std::shared_ptr<PropertiesCard> held = card.lock();

    if (held == nullptr) co_return;

    if (there) held->take_report(said::report::overwrite(name), false, where);
    else held->take_report(written ? said::report::saved(name) : said::report::unsaved(name), written);
}

// Ctrl+C in a card of properties: the rows picked, or else those in sight, copied to the clipboard
// (`PropertiesCard::copied`); whether the active card was one.
bool Screen::copy_properties() {
    const PropertiesCard* card = properties_card();

    if (card == nullptr) return false;

    works_.run([](tal::Port<tal::Clipboard> board, std::string copied) -> tal::Task<void> {
        tal::Task<bool> copying = board->copy(std::move(copied));

        (void)co_await std::move(copying);
    }(clipboard_, card->copied()));

    return true;
}

// The values of a row of several entries asked for (`ValuesAsked`): the window of the values entry
// by entry (`ValuesForm`), the track numbers with a numbering from 1; the values given go to the
// card (`PropertiesCard::give_each`), which may refuse them, the window staying open.
void Screen::ask_values(const ValuesAsked& what) {
    const SheetRow* row = row_in(what.card.sheet(), what.key);

    if (row == nullptr) return;

    std::vector<std::string> names;
    std::vector<std::string> values = row->values;

    for (const tal::fs::Entry& one : what.card.entries()) names.emplace_back(one.where.name());

    for (const Change& change : what.card.pending())
        if (change.key == what.key)
            for (std::size_t at = 0; at < what.card.entries().size() && at < values.size(); ++at)
                if (std::any_of(change.paths.begin(), change.paths.end(), [&](const tal::Path& one) { return one.same(what.card.entries()[at].where); })) values[at] = change.raw;

    auto form = std::make_shared<ValuesForm>(row->label, std::move(names), std::move(values), what.key == "tags.track");
    const std::weak_ptr<PropertiesCard> card = std::static_pointer_cast<PropertiesCard>(what.card.shared_from_this());
    const std::weak_ptr<ValuesForm> kept = form;
    const SheetRow given = *row;

    hooks_.add(form->on<ValuesGiven>([card, kept, given](ValuesGiven& told) {
        const std::shared_ptr<PropertiesCard> one = card.lock();
        const std::shared_ptr<ValuesForm> window = kept.lock();

        if (one == nullptr || window == nullptr) return;

        if (const std::optional<std::string> why = one->give_each(given, told.values)) window->refuse(*why);
        else window->close();
    }));

    if (open_window(form) != nullptr) form->focus_first();
}

// A card of properties ended a save: one asked to close when saved closes, and once every card
// asked to save before quitting has saved, twa quits (`quit`); one that failed stays.
void Screen::finish_saving(PropertiesCard& card) {
    std::erase_if(closing_, [this, &card](const std::weak_ptr<PropertiesCard>& one) {
        const std::shared_ptr<PropertiesCard> held = one.lock();

        if (held == nullptr) return true;

        if (held.get() != &card || held->busy()) return false;

        (void)workspace_->close(*held, true);

        return true;
    });

    if (!quit_saved_ || card.busy() || !card.trouble().empty()) {
        if (!card.trouble().empty()) quit_saved_ = false;

        return;
    }

    for (Card* one : workspace_->cards())
        if (const auto* properties = dynamic_cast<const PropertiesCard*>(one); properties != nullptr && properties->busy()) return;

    quit_saved_ = false;
    quit();
}

// Before quitting: the cards of properties with changes waiting. With any, a window asks whether to
// save them (and quit once they are saved), throw them away and quit, or stay; whether it asked.
bool Screen::ask_unsaved() {
    std::vector<std::weak_ptr<PropertiesCard>> waiting;
    std::size_t many = 0;

    for (Card* one : workspace_->cards())
        if (auto* properties = dynamic_cast<PropertiesCard*>(one); properties != nullptr && !properties->pending().empty()) {
            waiting.push_back(std::static_pointer_cast<PropertiesCard>(properties->shared_from_this()));
            many += properties->pending().size();
        }

    if (waiting.empty()) return false;

    auto save = std::make_shared<tal::Action>(said::forms::unsaved::save());
    auto drop = std::make_shared<tal::Action>(said::forms::unsaved::discard());
    auto stay = std::make_shared<tal::Action>(said::forms::unsaved::stay());
    auto asking = std::make_shared<tal::Message>(said::forms::unsaved::title(), said::forms::unsaved::quitting(many, std::to_string(many)), std::vector<std::shared_ptr<tal::Action>>{save, drop, stay});
    make_primary(*asking, *save);

    hooks_.add(save->on<tal::Run>([this, waiting](tal::Run&) {
        quit_saved_ = true;

        for (const std::weak_ptr<PropertiesCard>& one : waiting)
            if (const std::shared_ptr<PropertiesCard> held = one.lock()) held->save();
    }));
    hooks_.add(drop->on<tal::Run>([this, waiting](tal::Run&) {
        for (const std::weak_ptr<PropertiesCard>& one : waiting)
            if (const std::shared_ptr<PropertiesCard> held = one.lock()) held->discard();

        quit();
    }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *stay)) hooks_.add(standing(*asking, *kept));

    return true;
}

// Shift+Enter ("Open with…") on the entry under the cursor of the active folder card, when it is
// no folder (`offer_programs`).
void Screen::open_with() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;

    if (!entry || entry->type == tal::fs::Type::folder || (entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder)) return;

    works_.run(offer_programs(entry->where));
}

// F4: the marked files of the active folder card (its folders passed over), else the file under its
// cursor, opened to be edited (`edit_files`); nothing in an archive, the trash or this computer.
void Screen::edit() {
    FolderCard* card = folder_card();

    if (card == nullptr || !card->in_folder() || card->recalled()) return;

    std::vector<tal::fs::Entry> chosen = card->marked();
    std::vector<tal::Path> files;

    if (chosen.empty())
        if (const std::optional<tal::fs::Entry> under = card->current()) chosen.push_back(*under);

    for (const tal::fs::Entry& one : chosen)
        if (one.type == tal::fs::Type::file || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::file)) files.push_back(one.where);

    if (!files.empty()) works_.run(edit_files(std::move(files)));
}

// Opens `files` to be edited: in the editor the options name, all at once (`run_editor`); without
// one, each in the system's editor (`tal::Desktop::edit`), one that runs on a terminal in a console
// card. When the system has no editor, or no graphical session for one, the window "Editor" asks
// for a program (`ask_editor`); a window says why a file did not open.
tal::Task<void> Screen::edit_files(std::vector<tal::Path> files) {
    const Editor editor = options_->editor();

    if (!editor.program.empty()) {
        run_editor(editor, files);

        co_return;
    }

    for (const tal::Path& one : files) {
        tal::Opened done;

        try {
            tal::Task<tal::Opened> editing = desktop_->edit(one);

            done = co_await std::move(editing);
        } catch (const tal::Cancelled&) {
            co_return;
        } catch (const std::exception& failed) {
            say_refused(one, failed.what());

            co_return;
        }

        switch (done.started) {
            case tal::Started::opened: break;
            case tal::Started::terminal: open_console(done.command, one); break;
            case tal::Started::unassociated:
            case tal::Started::sessionless: ask_editor(std::move(files)); co_return;
        }
    }
}

// Runs `editor` with `files` (as the system writes their paths) in the folder of the first: on a
// terminal in a console card, or on its own.
void Screen::run_editor(const Editor& editor, const std::vector<tal::Path>& files) {
    if (files.empty()) return;

    tal::Command made;

    made.program = editor.program;
    made.folder = files.front().parent();
    made.mode = editor.console ? tal::Mode::terminal : tal::Mode::detached;

    for (const tal::Path& one : files) made.arguments.push_back(one.system_text());

    if (editor.console) open_console(made, files.front());
    else works_.run(spawn(std::move(made), files.front()));
}

// The window "Editor": the system has none to edit `files` in; "Choose a program…", which has the
// focus, lets one be chosen (`choose_editor`), which then edits them.
void Screen::ask_editor(std::vector<tal::Path> files) {
    auto pick = std::make_shared<tal::Action>(said::forms::editor_pick());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::editor_title(), said::forms::editor_none(), std::vector<std::shared_ptr<tal::Action>>{pick, cancel});

    make_primary(*asking, *pick);
    hooks_.add(pick->on<tal::Run>([this, files = std::move(files)](tal::Run&) { choose_editor(files); }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *pick)) hooks_.add(standing(*asking, *kept));
}

// A program chosen in the window of the folders becomes the editor (its console switch kept), and
// edits `then`, when there are files.
void Screen::choose_editor(std::vector<tal::Path> then) {
    hooks_.add(open_browsing(files_, home_, false, Browsing::program)->on<BrowseChosen>([this, then = std::move(then)](BrowseChosen& chosen) {
        Editor made = options_->editor();

        made.program = chosen.path;
        options_->set_editor(made);
        run_editor(made, then);
    }));
}

// The window "Open with" for `file`: the programs the system has for it (none when it cannot say),
// "Other program…", on Windows the system's own window. A program chosen opens the file
// (`tal::Desktop::open_with`); "Other program…" lets a program be chosen in the window of the
// folders (`tal::Desktop::open_by`); the system's window chooses by itself. With the box ticked
// the program becomes the rule of twa for the file's extension.
tal::Task<void> Screen::offer_programs(tal::Path file) {
    std::vector<tal::Application> programs;

    try {
        programs = co_await desktop_->applications(file);
    } catch (const std::exception&) {
        programs.clear();
    }

    const std::string extension{file.extension()};
    auto form = std::make_shared<OpenWithForm>(shown_name(file), extension, std::move(programs), windows);

    hooks_.add(form->on<ProgramChosen>([this, file, extension](ProgramChosen& what) {
        if (what.always) options_->rule(extension, Rule{what.program.name, what.program.id, {}});

        works_.run(await_opening(file, desktop_->open_with(file, what.program)));
    }));
    hooks_.add(form->on<ProgramNamed>([this, file, extension](ProgramNamed& what) {
        hooks_.add(open_browsing(files_, file.parent(), false, Browsing::program)->on<BrowseChosen>([this, file, extension, always = what.always](BrowseChosen& chosen) {
            if (always) options_->rule(extension, Rule{std::string{chosen.path.name()}, {}, std::string{chosen.path.stored()}});

            works_.run(await_opening(file, desktop_->open_by(file, chosen.path)));
        }));
    }));
    hooks_.add(form->on<SystemChosen>([this, file](SystemChosen&) { works_.run(await_opening(file, desktop_->chosen(file))); }));

    (void)open_window(form);
}

// Closing a busy `card`. A card of properties with changes waiting: a window asks whether to save
// them (and close it once saved), throw them away and close it, or stay. Another, whose program
// still runs: a window asks whether to end it, Back standing first; End ends it with its card.
void Screen::ask_closing(Card& card) {
    if (auto* properties = dynamic_cast<PropertiesCard*>(&card); properties != nullptr && !properties->pending().empty()) {
        const std::weak_ptr<PropertiesCard> kept_card = std::static_pointer_cast<PropertiesCard>(properties->shared_from_this());
        const std::size_t many = properties->pending().size();
        auto save = std::make_shared<tal::Action>(said::forms::unsaved::save());
        auto drop = std::make_shared<tal::Action>(said::forms::unsaved::discard());
        auto stay = std::make_shared<tal::Action>(said::forms::unsaved::stay());
        auto asking = std::make_shared<tal::Message>(said::forms::unsaved::title(), said::forms::unsaved::closing(many, std::to_string(many), card.title()), std::vector<std::shared_ptr<tal::Action>>{save, drop, stay});
        make_primary(*asking, *save);

        hooks_.add(save->on<tal::Run>([this, kept_card](tal::Run&) {
            if (const std::shared_ptr<PropertiesCard> held_card = kept_card.lock()) {
                closing_.push_back(kept_card);
                held_card->save();
            }
        }));
        hooks_.add(drop->on<tal::Run>([this, kept_card](tal::Run&) {
            if (const std::shared_ptr<PropertiesCard> held_card = kept_card.lock()) {
                held_card->discard();
                (void)workspace_->close(*held_card, true);
            }
        }));

        if (open_window(asking) != nullptr)
            if (tal::Button* kept = button_of(*asking, *stay)) hooks_.add(standing(*asking, *kept));

        return;
    }

    auto end = std::make_shared<tal::Action>(said::forms::end());
    auto back = std::make_shared<tal::Action>(said::forms::back());
    auto asking = std::make_shared<tal::Message>(said::forms::busy_title(), said::forms::busy(card.title()), std::vector<std::shared_ptr<tal::Action>>{end, back});
    make_primary(*asking, *end);
    const std::weak_ptr<Card> kept_card = card.weak_from_this();

    hooks_.add(end->on<tal::Run>([this, kept_card](tal::Run&) {
        if (const std::shared_ptr<Card> held_card = kept_card.lock(); held_card != nullptr) (void)workspace_->close(*held_card, true);
    }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *back)) hooks_.add(standing(*asking, *kept));
}

// The cards of the layout that follow others follow them again, by their ids; one whose card is
// gone follows nothing. A tree leads again the folder card it led, open down to its folder. The
// cards of the queue show the queue of the screen.
void Screen::link_cards() {
    const std::vector<Card*> all = workspace_->cards();

    for (Card* one : all) {
        if (auto* queue = dynamic_cast<QueueCard*>(one)) queue->show(operations_);

        if (auto* journal = dynamic_cast<JournalCard*>(one)) journal->show(journal_);

        if (auto* tree = dynamic_cast<TreeCard*>(one); tree != nullptr && tree->follower() == nullptr && !tree->follower_id().empty()) {
            const auto led = std::find_if(all.begin(), all.end(), [tree](const Card* other) { return other->id() == tree->follower_id(); });

            if (auto* folder = led != all.end() ? dynamic_cast<FolderCard*>(*led) : nullptr) {
                tree->lead(*folder);
                tree->reveal(folder->folder());
            }
        }

        auto* following = dynamic_cast<Following*>(one);

        if (following == nullptr || following->source_id().empty() || following->source() != nullptr) continue;

        const auto found = std::find_if(all.begin(), all.end(), [following](const Card* other) { return other->id() == following->source_id(); });
        auto* source = found != all.end() ? dynamic_cast<FolderCard*>(*found) : nullptr;

        if (source != nullptr) {
            following->follow(*source);
        } else {
            following->unfollow();
        }
    }

    workspace_->point_arrows();
}

// The folders a copy or a move from `from` may go to, each once and never its own, this computer
// nor the trash: those shown in the panes (the latest active first), marked with the number of the
// pane; those of the other cards, unmarked; then the earlier targets, marked ↶.
std::vector<Offer> Screen::offered(const FolderCard& from) const {
    std::vector<Offer> made;

    const auto add = [&made, &from](std::string mark, const std::string& one) {
        const bool taken = std::any_of(made.begin(), made.end(), [&one](const Offer& offer) { return offer.path == one; });

        if (!one.empty() && one != from.folder().text() && !taken) made.push_back(Offer{std::move(mark), one});
    };

    for (Pane* pane : workspace_->recent())
        if (const auto* shown = dynamic_cast<const FolderCard*>(pane->card()); shown != nullptr && shown->in_folder() && shown->files().shared() == from.files().shared())
            add(std::to_string(pane->number()), shown->folder().text());

    for (const Card* one : workspace_->cards())
        if (const auto* other = dynamic_cast<const FolderCard*>(one); other != nullptr && other->in_folder() && other->files().shared() == from.files().shared()) add(" ", other->folder().text());

    for (auto earlier = targets_.rbegin(); earlier != targets_.rend(); ++earlier) add("↶", *earlier);

    return made;
}

// "Copy to…", "Move to…" or "Restore to…" (`what`) for the entries chosen in the active folder
// card: the line of the sending in the card (`begin_sending`); nothing is moved out of this
// computer.
void Screen::start_sending(Sent what) {
    FolderCard* card = folder_card();
    std::vector<tal::fs::Entry> entries = actions_->chosen();

    if (card == nullptr || entries.empty() || (card->computer() && what != Sent::copy)) return;

    begin_sending(*card, what, std::move(entries));
}

// Begins sending `entries` of `card` (`what`; an archive unpacked whole, with what it holds,
// `inside`) by the line of the card (`FolderCard::begin_sending`): to the folder of another pane
// first, as offered (`offered`), else to the latest earlier target, else to the card's own folder
// (of an archive, the one it lies in; else the home); the folders offered drop down from the line,
// and the key of the filter's conditions opens its options.
void Screen::begin_sending(FolderCard& card, Sent what, std::vector<tal::fs::Entry> entries, std::vector<tal::fs::Entry> inside) {
    Sending made;

    made.what = what;
    made.files = card.files();
    made.entries = std::move(entries);
    made.whole = !inside.empty();
    made.inside = std::move(inside);
    made.offered = offered(card);
    made.options_key = switch_keys_[7];

    const auto paned = std::find_if(made.offered.begin(), made.offered.end(), [](const Offer& one) { return !one.mark.empty() && std::isdigit(static_cast<unsigned char>(one.mark.front())) != 0; });

    made.target = paned != made.offered.end() ? paned->path : !targets_.empty() ? targets_.back() : card.in_folder() ? card.folder().text() : card.in_archive() ? card.archive_place().parent().text() : home_.text();
    card.begin_sending(std::move(made));
}

// "Compare with…": the folder of the active card compared with that of another pane, when one shows
// another, by the line of the card (`FolderCard::begin_sending`); else the line waits for it. The
// folders offered are those of a copy.
void Screen::start_comparing() {
    FolderCard* card = folder_card();

    if (card == nullptr || !card->in_folder()) return;

    Sending made;

    made.what = Sent::compare;
    made.files = card->files();
    made.offered = offered(*card);
    made.options_key = switch_keys_[7];

    const auto paned = std::find_if(made.offered.begin(), made.offered.end(), [](const Offer& one) { return !one.mark.empty() && std::isdigit(static_cast<unsigned char>(one.mark.front())) != 0; });

    if (paned != made.offered.end()) made.target = paned->path;

    card->begin_sending(std::move(made));
}

// Synchronizes the folders `card` compares (`synchronize`), after a question that says what will be
// done (`question_text`), Cancel standing first, when something will be thrown away, a newer
// version is replaced by an older, or one is replaced on a share or a removable medium, where there
// may be no trash to bring it back from.
tal::Task<void> Screen::ask_synchronizing(std::shared_ptr<FolderCard> card) {
    const tal::Port<tal::fs::Files> files = card->files();
    const std::vector<SyncStep> steps = sync_steps(card->comparison()->differences());
    const SyncSum sum = summed_up(card->comparison()->differences());
    bool trashless = false;

    for (const tal::Path& folder : {card->comparison()->here(), card->comparison()->there()}) {
        if (std::none_of(steps.begin(), steps.end(), [&folder](const SyncStep& one) { return one.deed == SyncStep::Deed::replace && one.to.within(folder); })) continue;

        try {
            tal::Task<tal::fs::Volume> asking = files->volume(folder);
            const tal::fs::Volume volume = co_await std::move(asking);

            trashless = trashless || volume.remote || volume.removable;
        } catch (const tal::Trouble&) {
        }
    }

    if (sum.erased() == 0 && sum.outdated == 0 && !trashless) {
        works_.run(synchronize(card, steps));

        co_return;
    }

    auto go = std::make_shared<tal::Action>(said::syncing::go());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto question = std::make_shared<tal::Message>(said::syncing::question(), question_text(sum, trashless), std::vector<std::shared_ptr<tal::Action>>{go, cancel});

    make_primary(*question, *go);
    hooks_.add(go->on<tal::Run>([this, card, steps](tal::Run&) { works_.run(synchronize(card, steps)); }));

    if (open_window(question) != nullptr)
        if (tal::Button* kept = button_of(*question, *cancel)) hooks_.add(standing(*question, *kept));
}

// Puts the `steps` the comparison of `card` came to in the queue (`Operations::synchronize`), what
// is thrown away where there is no trash done as the options say; the other folder is offered as a
// target from now on. Done, the card compares the folders again.
tal::Task<void> Screen::synchronize(std::shared_ptr<FolderCard> card, std::vector<SyncStep> steps) {
    if (card->comparison() == nullptr) co_return;

    const tal::Path here = card->comparison()->here();
    const tal::Path there = card->comparison()->there();
    const std::shared_ptr<Operation> made = operations_->synchronize(card->files(), std::move(steps), here, there);

    if (const Trashless trashless = options_->trashless(); trashless != Trashless::ask) made->answer_all(Question::Concern::trashless, trashless == Trashless::skip ? Answer::skip : Answer::erase);

    std::erase(targets_, there.text());
    targets_.push_back(there.text());

    tal::Pending<void> ended;
    const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
        if (made->finished() && !ended.settled()) ended.settle();
    });

    if (!made->finished()) co_await ended.task();

    if (const FolderComparison* compared = card->comparison(); compared != nullptr && compared->here().same(here) && compared->there().same(there)) card->compare_again();
}

// Both versions of the difference under the cursor of the folder card shown compared by their
// properties, those that differ, in a card that covers it until Esc closes it
// (`PropertiesCard::make_passing`).
void Screen::show_versions() {
    const FolderCard* card = folder_card();
    const Difference* one = card != nullptr ? card->difference() : nullptr;
    Pane* pane = workspace_->active();

    if (one == nullptr || !one->here || !one->there || pane == nullptr) return;

    auto made = std::make_shared<PropertiesCard>(card->files(), std::vector<tal::fs::Entry>{*one->here, *one->there});

    made->set_sieving(Sieving{false, false, false, true});
    made->make_passing();
    (void)workspace_->add(made, *pane);
}

// Adds to `popup`, whose positions say `texts`, where the difference in `row` of `card` may go, the
// way it goes now checked, and the comparison of both its versions, when it has two.
void Screen::offer_courses(Popup& popup, FolderCard& card, std::size_t row, std::vector<std::string> texts) {
    const Difference* one = card.difference();
    const std::vector<Course> open = card.courses(row);
    const std::weak_ptr<FolderCard> held = std::static_pointer_cast<FolderCard>(card.shared_from_this());
    const std::size_t before = texts.size();

    if (one == nullptr) return;

    for (const Course each : open) texts.push_back(course_said(each));

    if (one->here && one->there && one->found != Difference::Found::unreadable) texts.push_back(said::syncing::both_versions());

    if (texts.size() == before) return;

    const std::vector<std::optional<char32_t>> letters = lettered(texts);

    popup.add_separator();

    for (std::size_t at = 0; before + at < texts.size(); ++at) {
        auto made = std::make_shared<tal::Action>(texts[before + at], letters[before + at], at < open.size() ? std::nullopt : commands_.find("properties-compare")->key());

        if (at < open.size()) {
            const Course course = open[at];

            if (one->course == course) made->set_checked(true);

            hooks_.add(made->on<tal::Run>([held, row, course](tal::Run&) {
                if (const std::shared_ptr<FolderCard> compared = held.lock()) compared->set_course(row, course);
            }));
        } else {
            hooks_.add(made->on<tal::Run>([this](tal::Run&) { show_versions(); }));
        }

        popup.offer(made);
    }
}

// The sending `given` by the line of a card: what it sends copied (unpacked) or moved (restored)
// into its target, in the queue (`queue`), the folder made first when it is not there (asked of the
// disk only when the card has not seen it; an archive that does not even list without its password
// is there; `take_arrival` asks for it); "When already there" settles the clashes ahead.
tal::Task<void> Screen::give_sending(Sending given) {
    const Operation::Kind kind = given.what == Sent::copy || given.what == Sent::unpack ? Operation::Kind::copy : Operation::Kind::move;
    std::vector<tal::fs::Entry> entries = given.whole ? std::move(given.inside) : std::move(given.entries);
    const tal::Path to{given.target};
    const std::optional<Answer> clashing = given.clashing == Clashing::replace ? std::optional<Answer>{Answer::replace}
                                           : given.clashing == Clashing::skip  ? std::optional<Answer>{Answer::skip}
                                           : given.clashing == Clashing::both  ? std::optional<Answer>{Answer::both}
                                                                               : std::nullopt;
    bool there = given.there == Sending::There::folder;

    try {
        if (!there) {
            tal::Task<std::optional<tal::fs::Entry>> looking = given.files->look(to);

            there = (co_await std::move(looking)).has_value();
        }
    } catch (const tal::Trouble& why) {
        there = why.kind() == tal::Kind::denied && archive_along(to).has_value();
    }

    if (there) queue(kind, given.files, std::move(entries), to, clashing);
    else co_await make_then_queue(kind, given.files, std::move(entries), to, clashing);
}

// The window of the folders asked for by the line of a sending (`asked`), open at its target; the
// folder chosen becomes the target.
void Screen::browse_target(const TargetBrowseAsked& asked) {
    const std::shared_ptr<FolderCard> card = asked.card.lock();

    if (card == nullptr) return;

    const std::weak_ptr<FolderCard> held = card;

    hooks_.add(open_browsing(card->files(), asked.folder, false)->on<BrowseChosen>([held](BrowseChosen& chosen) {
        if (const std::shared_ptr<FolderCard> sending = held.lock()) sending->send_to(chosen.path.text());
    }));
}

// How the sending of the active folder card stands, beyond its card: the pane whose folder is its
// target says so on its strip (`Pane::set_note`), and the foot shows what is done and the keys
// that work (in the place of its bar, as a name given on the spot does), so for a renaming by the
// line too; the bar again once it ends.
void Screen::show_sending() {
    const FolderCard* card = folder_card();
    const std::optional<Sending>* sending = card != nullptr && card->sending() ? &card->sending() : nullptr;
    const bool aiming = sending != nullptr && !(*sending)->viewing && !(*sending)->target.empty();

    for (Pane* pane : workspace_->panes()) {
        const auto* shown = dynamic_cast<const FolderCard*>(pane->card());

        const bool aimed = aiming && shown != nullptr && shown != card && !shown->computer() && shown->folder().same(tal::Path{(*sending)->target});

        pane->set_note(!aimed ? std::string{} : (*sending)->what == Sent::compare ? said::syncing::aimed() : said::sending::aimed());
    }

    if (card != nullptr && card->renaming()) {
        const std::optional<tal::Key> rules = card->renaming()->keys.rules;

        naming_title_->drop_class("wrong");
        naming_title_->text = said::commands::rename();
        naming_said_->text = " · " + (rules ? said::renaming::keys(tal::to_string(*rules)) : said::renaming::keys_plain());
        sending_shown_ = true;

        if (foot_->chosen() != naming_) foot_->choose(*naming_);

        return;
    }

    if (sending == nullptr) {
        if (std::exchange(sending_shown_, false) && foot_->chosen() == naming_) foot_->choose(*bar_);

        return;
    }

    const Sent what = (*sending)->what;
    const std::string doing = what == Sent::copy     ? said::sending::doing_copy()
                              : what == Sent::move   ? said::sending::doing_move()
                              : what == Sent::unpack ? said::sending::doing_unpack()
                                                     : said::sending::doing_restore();
    const std::string keys = what == Sent::compare ? (card->comparison() != nullptr ? said::syncing::keys() : said::syncing::keys_field()) : what == Sent::pack ? said::sending::keys_packing() : (*sending)->viewing ? said::sending::keys_viewing(doing) : said::sending::keys(doing);

    naming_title_->drop_class("wrong");
    naming_title_->text = what == Sent::copy ? said::commands::copy_to() : what == Sent::move ? said::commands::move_to() : what == Sent::unpack ? said::commands::unpack_to() : what == Sent::restore ? said::commands::restore_to() : what == Sent::compare ? said::commands::compare_with() : said::commands::pack();
    naming_said_->text = " · " + keys;

    sending_shown_ = true;

    if (foot_->chosen() != naming_) foot_->choose(*naming_);
}

// A press of the left button in another pane than the active one while its folder card sends by
// its line (not while it shows the target): the folder that pane shows becomes the target, and
// what the press would have done there is swallowed. Whether it was so. A press in the pane of the
// folder already compared goes there as any does.
bool Screen::point_target(const tal::MouseEvent& what) {
    FolderCard* card = folder_card();

    if (what.press != tal::Press::down || what.button != tal::MouseButton::left || card == nullptr || !card->sending() || card->sending()->viewing) return false;

    for (const Pane* pane : workspace_->panes()) {
        const std::optional<tal::Spot> here = pane->local(what.screen);

        if (!here || here->x < 0 || here->y < 0 || here->x >= pane->area().size.wide || here->y >= pane->area().size.high) continue;

        const auto* shown = dynamic_cast<const FolderCard*>(pane->card());

        if (pane == workspace_->active() || shown == nullptr || shown->computer()) return false;

        if (card->comparison() != nullptr && shown->folder().same(card->comparison()->there())) return false;

        card->send_to(shown->folder().text());

        return true;
    }

    return false;
}

// The entries of the trash `binned` on `files` given back where they were
// (`FileActions::give_back`); for those whose place a library's trash does not know (`restorable`),
// the window "Restore to…" asks where instead, in the active folder card of that trash.
void Screen::give_back(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned) {
    std::vector<tal::fs::Entry> unknown;

    std::erase_if(binned, [&unknown](const tal::fs::Binned& one) {
        if (!restorable(one)) unknown.push_back(one.entry);

        return !restorable(one);
    });

    if (!binned.empty()) actions_->give_back(std::move(files), std::move(binned));

    if (FolderCard* card = folder_card(); card != nullptr && card->in_trash() && !unknown.empty()) begin_sending(*card, Sent::restore, std::move(unknown));
}

// Alt+J: links in the folder of the active folder card to what the clipboard holds
// (`paste_link_into`); nothing in the trash, an archive or this computer.
void Screen::paste_link() {
    FolderCard* card = folder_card();

    if (card == nullptr || !card->in_folder() || card->recalled()) return;

    works_.run(paste_link_into(card->files(), card->folder()));
}

// Links in `to` through `files` to what the clipboard holds, each by its name (`make_links`), of
// the kind made last (the shortcut of the shell on Windows before any); a path that is gone goes as
// it is, and the link to it is made all the same.
tal::Task<void> Screen::paste_link_into(tal::Port<tal::fs::Files> files, tal::Path to) {
    tal::Task<std::optional<tal::Handed>> taking = clipboard_->taken();
    const std::optional<tal::Handed> held = co_await std::move(taking);

    if (!held || held->paths.empty()) co_return;

    std::vector<tal::fs::Entry> entries;

    for (const tal::Path& one : held->paths) {
        tal::fs::Entry entry;

        entry.where = one;

        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files->look(one);

            if (std::optional<tal::fs::Entry> found = co_await std::move(looking)) entry = std::move(*found);
        } catch (const tal::Trouble&) {
        }

        entries.push_back(std::move(entry));
    }

    tal::Task<void> making = make_links(std::move(files), std::move(entries), std::move(to), options_->link_kind(), false);

    co_await std::move(making);
}

// Links to `entries` through `files`, of `kind`: at `to` itself when `named` (the one link's whole
// path), else in the folder `to`, each by its entry's name (a shortcut's ending in ".lnk"). A
// symbolic link leads to the entry's whole path, a shortcut to it from its folder. A folder that is
// not there is said and nothing is made; a name taken passes its entry over. The journal notes the
// links made as one record, and the foot of the screen says how many came and how many were passed
// over. A trouble stops the rest and is said; a symbolic link Windows refuses for want of rights
// asks to make shortcuts of the rest instead (`offer_shortcuts`).
tal::Task<void> Screen::make_links(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, LinkKind kind, bool named) {
    const tal::Path folder = named ? to.parent() : to;
    bool there = false;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files->look(folder);
        const std::optional<tal::fs::Entry> found = co_await std::move(looking);

        there = found && (found->type == tal::fs::Type::folder || (found->type == tal::fs::Type::link && found->reach == tal::fs::Type::folder));
    } catch (const tal::Trouble&) {
    }

    if (!there) {
        say_unlinked(said::forms::link_nowhere(folder.text()));

        co_return;
    }

    std::vector<Operation::Trace> made;
    std::size_t skipped = 0;
    std::size_t stopped = entries.size();
    std::string trouble;
    bool rights = false;

    for (std::size_t at = 0; at < entries.size(); ++at) {
        const tal::fs::Entry& one = entries[at];
        const tal::Path link = named ? to : folder / (std::string{one.where.name()} + ending_of(kind));

        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files->look(link);

            if ((co_await std::move(looking)).has_value()) {
                ++skipped;

                continue;
            }

            if (kind == LinkKind::shortcut) {
                tal::Task<void> making = desktop_->make_shortcut(link, one.where);

                co_await std::move(making);
            } else {
                tal::Task<void> linking = files->link(link, one.where);

                co_await std::move(linking);
            }

            made.push_back(Operation::Trace{kind == LinkKind::shortcut ? Operation::Deed::shortcut : Operation::Deed::linked, one.where, link, {}, {}, {}});
        } catch (const tal::Trouble& why) {
            trouble = why.what();
            rights = why.kind() == tal::Kind::denied;
            stopped = at;
        }

        if (!trouble.empty()) break;
    }

    if (!made.empty()) journal_->note(Journal::Act::link, made);

    if (!made.empty() || skipped > 0)
        actions_->note(skipped == 0 ? said::forms::linked(made.size(), std::to_string(made.size()))
                                    : said::forms::linked_skipped(made.size(), std::to_string(made.size()), std::to_string(skipped)));

    if (trouble.empty()) co_return;

    std::vector<tal::fs::Entry> rest{entries.begin() + static_cast<std::ptrdiff_t>(stopped), entries.end()};

    if (rights && kind == LinkKind::symbolic && Options::link_kinds().size() > 1) offer_shortcuts(std::move(files), std::move(rest), named ? tal::Path{to.text() + ending_of(LinkKind::shortcut)} : to, named);
    else say_unlinked(trouble);
}

// The window "Symbolic link": Windows did not allow one (it wants the mode of developers or an
// administrator); "Make a .lnk shortcut", which has the focus, makes shortcuts of `entries` at `to`
// instead (`make_links`), this once: the kind chosen in the options stays.
void Screen::offer_shortcuts(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, bool named) {
    auto shortcut = std::make_shared<tal::Action>(said::forms::link_instead());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::link_symbolic(), said::forms::link_rights(), std::vector<std::shared_ptr<tal::Action>>{shortcut, cancel});

    make_primary(*asking, *shortcut);
    hooks_.add(shortcut->on<tal::Run>([this, files = std::move(files), entries = std::move(entries), to = std::move(to), named](tal::Run&) {
        works_.run(make_links(files, entries, to, LinkKind::shortcut, named));
    }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *shortcut)) hooks_.add(standing(*asking, *kept));
}

// The window saying that the links were not made, and `why`.
void Screen::say_unlinked(const std::string& why) {
    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(said::forms::link_title(), why, std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)open_window(told_on);
}

// The volume Eject (Alt+X) takes, when it can be ejected: in the tree the volume of its row under
// the cursor, else what the active folder card chooses (`FolderCard::volume_chosen`).
std::optional<tal::fs::Volume> Screen::volume_chosen() const {
    std::optional<tal::fs::Volume> found;

    if (const TreeCard* tree = tree_card()) found = tree->volume();
    else if (const FolderCard* card = folder_card()) found = card->volume_chosen();

    return found && found->ejectable ? found : std::nullopt;
}

// Eject (Alt+X): the volume chosen (`volume_chosen`), ejected (`eject_volume`).
void Screen::eject_chosen() {
    if (std::optional<tal::fs::Volume> volume = volume_chosen()) works_.run(eject_volume(std::move(*volume)));
}

// Ejects `volume` through the system (`tal::Desktop::eject`), unless the queue works on something
// on it, which a window says. First every card that shows something on it leaves it for this
// computer (`FolderCard::leave`, `TreeCard::leave`), so that twa holds nothing there; a turn passes
// for their watches to end. Done, the foot of the screen says it is safe to remove and the cards of
// this computer and the trees read the volumes again; refused, a window says the medium is in use,
// with what holds it when the system tells (`offer_eject_again`); a trouble is said.
tal::Task<void> Screen::eject_volume(tal::fs::Volume volume) {
    const std::string named = volume_named(volume);

    if (operations_->occupies(volume.where)) {
        say_uneject(said::forms::eject_queued(named));

        co_return;
    }

    for (Card* card : workspace_->cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(card)) (void)folder->leave(volume.where);
        else if (auto* tree = dynamic_cast<TreeCard*>(card)) tree->leave(volume.where);
    }

    co_await tal::after(std::chrono::milliseconds{0});

    tal::Ejected ejected;

    try {
        tal::Task<tal::Ejected> ejecting = desktop_->eject(volume.where);

        ejected = co_await std::move(ejecting);
    } catch (const tal::Trouble& why) {
        say_uneject(why.what());

        co_return;
    }

    if (!ejected.done) {
        offer_eject_again(std::move(volume), ejected.blocker.empty() ? said::forms::eject_busy(named) : said::forms::eject_held(named, ejected.blocker));

        co_return;
    }

    actions_->note(said::forms::ejected(named));

    for (Card* card : workspace_->cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(card); folder != nullptr && folder->computer()) folder->refresh();
        else if (auto* tree = dynamic_cast<TreeCard*>(card)) tree->reread();
    }
}

// The window "Eject" saying `why` the volume stays: "Try again", which has the focus, ejects it
// once more (`eject_volume`); OK leaves it.
void Screen::offer_eject_again(tal::fs::Volume volume, std::string why) {
    auto again = std::make_shared<tal::Action>(said::forms::eject_retry());
    auto ok = std::make_shared<tal::Action>("OK");
    auto asking = std::make_shared<tal::Message>(said::forms::eject_title(), std::move(why), std::vector<std::shared_ptr<tal::Action>>{again, ok});

    make_primary(*asking, *again);
    hooks_.add(again->on<tal::Run>([this, volume = std::move(volume)](tal::Run&) { works_.run(eject_volume(volume)); }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *again)) hooks_.add(standing(*asking, *kept));
}

// The window "Eject" saying `why` nothing was ejected.
void Screen::say_uneject(const std::string& why) {
    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(said::forms::eject_title(), why, std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)open_window(told_on);
}

// Gives the operations, the naming on the spot and what is written into the libraries beside them
// (`BackedFiles`) `one` for the rights of an administrator (in place of the system's own, for
// trials).
void Screen::set_elevation(tal::Port<tal::fs::Elevation> one) {
    backed_->set_elevation(one);
    operations_->set_elevation(std::move(one));
    heed_elevation();
}

// Shows whether the helper with the rights of an administrator runs (its mark at the foot,
// "elevation-end", `show_lifted_mark`); once it runs, waits for its end to take the mark away
// (`await_elevation_end`).
void Screen::heed_elevation() {
    refresh_commands();
    show_lifted_mark();

    if (heeding_elevation_ || !operations_->elevation()->running()) return;

    heeding_elevation_ = true;
    works_.run(await_elevation_end());
}

// Waits for the helper with the rights of an administrator to end, then takes its mark away.
tal::Task<void> Screen::await_elevation_end() {
    tal::Task<void> waiting = operations_->elevation()->ended();

    co_await std::move(waiting);
    heeding_elevation_ = false;
    refresh_commands();
    show_lifted_mark();
}

// The mark of the helper with the rights of an administrator at the foot, before the queue's,
// while it runs; gone, it takes no room.
void Screen::show_lifted_mark() {
    const bool running = operations_->elevation()->running();
    const bool shown = lifted_mark_->parent() != nullptr;

    if (running == shown || bar_ == nullptr || queue_mark_ == nullptr) return;

    if (!running) {
        (void)bar_->children().remove(*lifted_mark_);

        return;
    }

    std::size_t at = 0;

    for (const tal::Node& one : bar_->children()) {
        if (&one == queue_mark_) break;

        ++at;
    }

    (void)bar_->children().insert(at, lifted_mark_);
}

// Puts the copy or move (`kind`) of `entries` into `to` in the queue, keeping `to` as the newest of
// the earlier targets; its clashes settled ahead as `clashing` says, when it does.
void Screen::queue(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, const tal::Path& to, std::optional<Answer> clashing) {
    std::erase(targets_, to.text());
    targets_.push_back(to.text());
    works_.run(take_arrival(kind, std::move(files), std::move(entries), to, clashing));
}

// Makes the folder `to` through `files`, then queues the copy or move (`kind`) of `entries` into it
// (`queue`, with `clashing`); one that cannot be made here is the operation's to make, or to say
// why not.
tal::Task<void> Screen::make_then_queue(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, std::optional<Answer> clashing) {
    try {
        tal::Task<void> making = files->make(to);

        co_await std::move(making);
    } catch (const tal::Trouble&) {
    }

    queue(kind, std::move(files), std::move(entries), to, clashing);
}

// "Pack…": the line of packing (`Sent::pack`) in the folder card shown for the entries chosen, the
// name at first that of the only one, or of the folder, and the format packed last; each lies in
// the archive by its path from the folder shown, which for an entry found in depth has the folders
// on the way.
void Screen::start_packing() {
    FolderCard* card = folder_card();
    const std::vector<tal::archive::Format> formats = packable_formats();
    Sending made;

    made.what = Sent::pack;
    made.entries = actions_->chosen();

    if (card == nullptr || !card->in_folder() || made.entries.empty() || formats.empty()) return;

    const tal::Path& first = made.entries.front().where;
    const bool whole = made.entries.front().type == tal::fs::Type::folder || made.entries.front().reach == tal::fs::Type::folder;
    std::string name = made.entries.size() == 1 ? (whole ? std::string{first.name()} : std::string{first.stem()}) : std::string{card->folder().name()};

    if (name.empty()) name = said::archive::unnamed();

    for (const tal::fs::Entry& one : made.entries) made.names.push_back(under(card->folder(), one.where));

    made.files = card->files();
    made.packing = Packing{std::move(name), formats, format_ended(options_->pack_format()).value_or(formats.front())};
    made.target = card->folder().text();
    card->begin_sending(std::move(made));
}

// The packing `given` by the line of a card, in the queue (`Operations::pack`), its format kept for
// the next time; the folder of the archive is made first when it is not there (one that cannot be
// made is the packing's trouble), and an entry inside another that is packed goes with that one.
// The archive is encrypted by `lock` when there is one.
tal::Task<void> Screen::give_packing(Sending given, std::optional<tal::archive::Lock> lock) {
    const tal::Path place = packed_place(given);
    const tal::archive::Format format = given.packing->format;
    std::vector<tal::fs::Entry> entries;
    std::vector<std::string> names;

    options_->set_pack_format(std::string{format_ending(format).substr(1)});

    for (std::size_t at = 0; at < given.entries.size(); ++at) {
        const tal::Path& where = given.entries[at].where;

        if (std::any_of(given.entries.begin(), given.entries.end(), [&where](const tal::fs::Entry& one) { return !one.where.same(where) && where.within(one.where); })) continue;

        entries.push_back(given.entries[at]);
        names.push_back(given.names[at]);
    }

    try {
        const tal::Path folder{given.target};
        tal::Task<std::optional<tal::fs::Entry>> looking = given.files->look(folder);

        if (!(co_await std::move(looking)).has_value()) {
            tal::Task<void> making = given.files->make(folder);

            co_await std::move(making);
        }
    } catch (const tal::Trouble&) {
    }

    (void)operations_->pack(given.files, std::move(entries), place, format, std::move(names), lock);

    if (lock) tal::crypto::wipe(lock->password);
}

// The archive of `job` written anew in the queue (`Operations::rewrite`), its password asked for
// first when it is encrypted and no card knows it (`ArchiveLocks::unlock_whole`), as it is
// encrypted by it again; the operation holds the key while it lasts. None when the window is
// cancelled.
tal::Task<std::shared_ptr<Operation>> Screen::rewrite(tal::Port<tal::fs::Files> files, Rewrite job) {
    Clearance clearance = co_await locks_->unlock_whole(files, job.archive);

    if (!clearance.cleared) co_return nullptr;

    const std::shared_ptr<Operation> made = operations_->rewrite(files, std::move(job));

    if (made != nullptr && clearance.key.held()) made->hold(std::move(clearance.key));

    co_return made;
}

// `rewrite` for the commands on files, which wait for nothing.
tal::Task<void> Screen::rewrite_asked(tal::Port<tal::fs::Files> files, Rewrite job) { (void)co_await rewrite(std::move(files), std::move(job)); }

// "Rename": several entries marked in a folder card that may change them, by the line of the card
// (`FolderCard::begin_renaming`), the counter wide enough for all of them; else the one under the
// cursor on the spot (`FileActions::rename`).
void Screen::rename() {
    FolderCard* card = folder_card();

    if (card == nullptr || card->marks().size() < 2 || (!card->in_folder() && !(card->in_archive() && card->archive_writable()))) {
        actions_->rename();

        return;
    }

    Renaming made;

    made.files = card->files();
    made.rules.digits = first_digits(card->marks().size());
    made.keys = RenameKeys{switch_keys_[1], switch_keys_[2], switch_keys_[7]};
    made.recent = masks_;
    card->begin_renaming(std::move(made));
}

// Gives the entries of `given` the names `names`, in the queue as one operation in an order in
// which none finds its name taken (`rename_steps`, `Operations::rename`), or in an archive by
// writing it anew once. Done, the marks and the cursor of `card` go on under the new names.
tal::Task<void> Screen::give_renaming(std::shared_ptr<FolderCard> card, Renaming given, std::vector<NewName> names) {
    const std::vector<RenameStep> steps = rename_steps(given, names);
    const tal::Path folder = card != nullptr ? card->folder() : given.entries.front().where.parent();
    std::shared_ptr<Operation> made;
    std::vector<RenameStep> ends;

    for (std::size_t at = 0; at < names.size(); ++at)
        if (names[at].changed) ends.push_back(RenameStep{given.entries[at].where, given.entries[at].where.parent() / names[at].name});

    if (within_archive(given.entries.front().where)) {
        try {
            tal::Task<std::optional<tal::archive::Archive>> opening = archive_of(given.files, given.entries.front().where);
            const std::optional<tal::archive::Archive> archive = co_await std::move(opening);

            if (!archive) co_return;

            Rewrite job{archive->where()};

            for (const RenameStep& one : steps) job.changes.push_back(tal::archive::Change{tal::archive::Change::Kind::rename, inner_of(*archive, one.from), {}, inner_of(*archive, one.to)});

            made = co_await rewrite(given.files, std::move(job));

            if (made == nullptr) co_return;
        } catch (const tal::Trouble&) {
            co_return;
        }
    } else {
        made = operations_->rename(given.files, steps, ends.size(), folder.root() ? folder.text() : std::string{folder.name()});
    }

    tal::Pending<void> ended;
    const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
        if (made->finished() && !ended.settled()) ended.settle();
    });

    if (!made->finished()) co_await ended.task();

    if (card == nullptr || !card->folder().same(folder)) co_return;

    // An entry passed over keeps its name, and its mark with it; an archive has all or none.
    std::erase_if(ends, [&made](const RenameStep& one) {
        if (made->kind() == Operation::Kind::archive) return made->stage() != Stage::done;

        return std::none_of(made->traces().begin(), made->traces().end(), [&one](const Operation::Trace& trace) { return trace.to.same(one.to); });
    });
    card->take_renamed(ends, given.under);
}

// "Unpack here", "Unpack to its folder" and "Unpack to…" (`how`): the archive under the cursor of
// the folder card shown unpacked whole (`unpack`); inside an archive, "Unpack to…" asks where the
// entries chosen go (`FolderCard::ask_unpacking`).
void Screen::unpack_current(Unpacking how) {
    FolderCard* card = folder_card();

    if (card == nullptr) return;

    if (card->in_archive()) {
        if (how == Unpacking::chosen) card->ask_unpacking();

        return;
    }

    const std::optional<tal::fs::Entry> entry = card->current();

    if (!card->in_folder() || !entry || entry->type != tal::fs::Type::file || !archive_named(entry->where)) return;

    works_.run(unpack(card->files(), *entry, card->folder(), how));
}

// Alt+V: the card of the preview follows the folder card shown (`follow_with`); a file of an
// archive locked by a password asks for it first (`preview_unlocked`).
void Screen::preview() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr && card->in_archive() ? card->current() : std::nullopt;
    const tal::archive::Member* member = entry ? card->member_of(*entry) : nullptr;

    if (member != nullptr && member->type == tal::fs::Type::file && member->refusal == tal::archive::Refusal::encrypted) {
        works_.run(preview_unlocked(card->files(), *entry));

        return;
    }

    follow_with("preview");
}

// The preview of `entry`, a file of an archive locked by a password, once the password fits
// (`ArchiveLocks::unlock_chosen`); nothing follows when the window is cancelled.
tal::Task<void> Screen::preview_unlocked(tal::Port<tal::fs::Files> files, tal::fs::Entry entry) {
    const Clearance clearance = co_await locks_->unlock_chosen(std::move(files), {std::move(entry)});

    if (clearance.cleared) follow_with("preview");
}

// Everything the archive `archive` holds unpacked through `files`: into `folder` (`here`), into a
// folder of the archive's name there, made first (`named`), or where the window of the target
// says (`chosen`); a copy out of the archive in the queue. An archive that cannot be read says why.
tal::Task<void> Screen::unpack(tal::Port<tal::fs::Files> files, tal::fs::Entry archive, tal::Path folder, Unpacking how) {
    std::vector<tal::fs::Entry> inside;
    std::string failed;

    try {
        inside = co_await files->list(archive.where);
    } catch (const tal::Trouble& why) {
        failed = why.kind() == tal::Kind::denied && !decryptable(archive.where) ? said::archive::undecryptable() : std::string{why.what()};
    }

    if (!failed.empty()) {
        say_refused(archive.where, failed);

        co_return;
    }

    if (inside.empty()) co_return;

    if (how == Unpacking::here) {
        queue(Operation::Kind::copy, std::move(files), std::move(inside), folder);
    } else if (how == Unpacking::named) {
        co_await make_then_queue(Operation::Kind::copy, std::move(files), std::move(inside), folder / archive_stem(archive.where));
    } else if (FolderCard* card = folder_card(); card != nullptr) {
        begin_sending(*card, Sent::unpack, {std::move(archive)}, std::move(inside));
    }
}

// Ctrl+Z: the newest change in the journal is undone, as an operation of the queue; nothing when
// there is none left.
void Screen::undo() { (void)journal_->undo(files_); }

// F7: the card of the queue, shown in its pane, which becomes active (`FileActions::show_queue`).
void Screen::show_queue() { actions_->show_queue(); }

// The parts of the screen, made once the line under the panes is there: the library of the active
// folder card (`LibraryDesk`), the places of the network (`ShareLogins`), the passwords of archives
// (`ArchiveLocks`), the commands on files (`FileActions`) and the releases of MusicBrainz the cards
// of properties ask for (`ReleaseLookups`). A window any of them wants opens over the screen
// (`WindowWanted`); a copy or move the commands on files ask for goes into the queue as it comes
// into a library (`take_arrival`), a place they ask to forget is forgotten by the places of the
// network, and a library whose removal they ask for is shown in the options for it
// (`show_removal`).
void Screen::make_parts() {
    library_ = std::make_unique<LibraryDesk>(files_, *workspace_, operations_);
    logins_ = std::make_unique<ShareLogins>(*workspace_, journal_, processes_, clipboard_);
    locks_ = std::make_unique<ArchiveLocks>(*workspace_);
    actions_ = std::make_unique<FileActions>(*workspace_, operations_, journal_, checks_, options_, clipboard_, *summary_, *tasks_);
    lookups_ = std::make_unique<ReleaseLookups>(*workspace_, releases_);

    const auto over = [this](WindowWanted& what) { what.opened = open_window(what.window) != nullptr; };

    hooks_.add(library_->on<WindowWanted>(over));
    hooks_.add(logins_->on<WindowWanted>(over));
    hooks_.add(locks_->on<WindowWanted>(over));
    hooks_.add(actions_->on<WindowWanted>(over));
    hooks_.add(actions_->on<ArrivalAsked>([this](ArrivalAsked& what) { works_.run(take_arrival(what.kind, what.files, what.entries, what.to)); }));
    hooks_.add(actions_->on<RewriteAsked>([this](RewriteAsked& what) { works_.run(rewrite_asked(what.files, what.job)); }));
    hooks_.add(actions_->on<LibraryRemovalAsked>([this](LibraryRemovalAsked& what) { show_removal(what.root); }));
    hooks_.add(actions_->on<PlaceForgetAsked>([this](PlaceForgetAsked& what) { logins_->forgetting(what.share); }));
    hooks_.add(actions_->on<NamingShown>([this](NamingShown& what) { show_naming(what); }));
    hooks_.add(actions_->on<LiftChanged>([this](LiftChanged&) { heed_elevation(); }));
    hooks_.add(actions_->on<EditAsked>([this](EditAsked& what) { works_.run(edit_files(what.files)); }));
}

// Ctrl+Y: the change undone last is done again, as an operation of the queue; nothing when there is
// none.
void Screen::redo() { (void)journal_->redo(files_); }

// Ctrl+Q: with changes of properties waiting, a window asks first (`ask_unsaved`); then quits at
// once while no operation is under way; else the view of the queue comes forward and a short window
// asks whether to stop them and quit, quit once they end (the paused ones resumed, else they would
// never end), or go back.
void Screen::quit() {
    if (ask_unsaved()) return;

    if (!operations_->busy()) {
        Quit told;

        notify(told);

        return;
    }

    show_queue();

    const std::size_t many = static_cast<std::size_t>(std::count_if(operations_->all().begin(), operations_->all().end(), [](const std::shared_ptr<Operation>& one) { return !one->finished(); }));
    auto stop = std::make_shared<tal::Action>(said::forms::stop_quit());
    auto wait = std::make_shared<tal::Action>(said::forms::quit_done());
    auto back = std::make_shared<tal::Action>(said::forms::back());
    auto asking = std::make_shared<tal::Message>(said::forms::running(many, std::to_string(many)), std::string{}, std::vector<std::shared_ptr<tal::Action>>{stop, wait, back});
    make_primary(*asking, *stop);

    hooks_.add(stop->on<tal::Run>([this](tal::Run&) {
        operations_->stop_all();

        Quit told;

        notify(told);
    }));
    hooks_.add(wait->on<tal::Run>([this](tal::Run&) {
        quitting_ = true;
        operations_->resume_all();
    }));

    if (open_window(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *back)) hooks_.add(standing(*asking, *kept));
}

// The hints of an empty pane with the keys bound now: a new card, carrying one there, the layout
// (a command without a key gives no line).
void Screen::hint_panes() {
    std::vector<std::string> lines;

    if (const std::optional<tal::Key> key = commands_.find("card-new")->key()) lines.push_back(said::panes::new_card(tal::to_string(*key)));

    lines.push_back(said::panes::carry());

    if (const std::optional<tal::Key> key = commands_.find("layouts")->key()) lines.push_back(said::panes::layout(tal::to_string(*key)));

    workspace_->set_hints(std::move(lines));
}

// The carrying ended: the foot shows its bar again in place of the bin.
void Screen::show_bar_again() {
    bin_->show_drop(nullptr);
    foot_->choose(*bar_);
}

// The cards of an album, of a book and of a comic that show a file whose tags `traces`, undone or
// redone, changed read it again: a folder does not change with the tags of what lies deeper in it.
void Screen::reread_tags(const std::vector<Operation::Trace>& traces) {
    const auto changed = [&traces](const auto& card) {
        return std::any_of(traces.begin(), traces.end(), [&card](const Operation::Trace& one) {
            return (one.deed == Operation::Deed::altered && card.showing(one.from)) || (one.deed == Operation::Deed::bound && (card.showing(one.from) || card.showing(one.to)));
        });
    };

    for (Card* one : workspace_->cards()) {
        if (auto* album = dynamic_cast<AlbumCard*>(one); album != nullptr && !album->busy() && changed(*album)) album->relook();
        else if (auto* tagged = dynamic_cast<TaggedCard*>(one); tagged != nullptr && changed(*tagged)) tagged->relook();
    }
}

// The trash read again after twa changed it, as the steps `traces` say: something thrown into it,
// given back or removed from it for good (its watch may have nothing to watch yet).
void Screen::follow_trash(const std::vector<Operation::Trace>& traces) {
    const bool touched = std::any_of(traces.begin(), traces.end(), [](const Operation::Trace& one) {
        return one.deed == Operation::Deed::trashed || one.deed == Operation::Deed::restored || one.deed == Operation::Deed::erased;
    });

    if (touched && trash_ != nullptr) trash_->reread();
}

// "Trash": the active folder card goes to the system's trash, or a new card in the active pane
// shows it when the active card is not a folder card.
void Screen::show_trash() {
    if (FolderCard* card = folder_card()) {
        card->go(trash_place());

        return;
    }

    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<FolderCard>(files_, trash_place(), options_->sorting()), *pane);
}

// Entries carried to the middle of a folder view: a small menu where they fell, Copy here, Move
// here or Link here (not into an archive; the kind of link made last); dropped with Alt held, they
// are linked so at once. Carried to the trash (its card or its place in a tree), they are thrown
// away as by Del.
void Screen::offer_delivery(const Delivered& what) {
    if (what.folder == trash_place()) {
        actions_->trash(what.files, what.entries, false, false);

        return;
    }

    const bool linkable = !within_archive(what.folder);

    if (what.linking && linkable) {
        works_.run(make_links(what.files, what.entries, what.folder, options_->link_kind(), false));

        return;
    }

    auto popup = std::make_shared<Popup>(std::string{});
    const tal::Port<tal::fs::Files> files = what.files;
    const std::vector<tal::fs::Entry> entries = what.entries;
    const tal::Path folder = what.folder;
    const auto choice = [&popup, this, files, entries, folder](std::string text, char32_t letter, Operation::Kind kind) {
        auto made = std::make_shared<tal::Action>(std::move(text), letter);

        popup->add(made, made->on<tal::Run>([this, files, entries, folder, kind](tal::Run&) { works_.run(take_arrival(kind, files, entries, folder)); }));
    };

    choice(said::forms::here_copy::text(), said::forms::here_copy::key(), Operation::Kind::copy);
    choice(said::forms::here_move::text(), said::forms::here_move::key(), Operation::Kind::move);

    if (linkable) {
        auto linking = std::make_shared<tal::Action>(said::forms::here_link::text(), said::forms::here_link::key());

        popup->add(linking, linking->on<tal::Run>([this, files, entries, folder](tal::Run&) { works_.run(make_links(files, entries, folder, options_->link_kind(), false)); }));
    }

    pop(popup, what.at);
}

// Opens `window` over the screen and gives it back; none when the screen lies in no layers. The
// keys it tells (`KeysTold`) stand at the foot while it is open (`show_keys`).
std::shared_ptr<tal::Window> Screen::open_window(std::shared_ptr<tal::Window> window) {
    tal::Layers* above = layers();

    if (above == nullptr) return nullptr;

    const tal::Window* one = window.get();

    hooks_.add(window->on<KeysTold>([this, one](KeysTold& what) { show_keys(one, what.keys); }));
    hooks_.add(window->on<tal::Closed>([this, one](tal::Closed&) { show_keys(one, {}); }));
    (void)above->open(window);

    return window;
}

// The keys `keys` the window `by` tells, none once it closed: the foot shows those of the window
// that told last of those open, in place of all it holds (the commands, the hint, the summary,
// the options), and holds those again once no open window tells any.
void Screen::show_keys(const tal::Window* by, std::string keys) {
    std::erase_if(told_, [by](const std::pair<const tal::Window*, std::string>& one) { return one.first == by; });

    if (!keys.empty()) told_.emplace_back(by, std::move(keys));

    const bool telling = !told_.empty();

    if (telling) told_keys_->text = told_.back().second;

    if (telling == !bar_kept_.empty()) return;

    if (telling) {
        while (!bar_->children().empty()) bar_kept_.push_back(bar_->children().remove(*bar_->children().begin()));

        (void)bar_->children().insert(0, told_keys_);

        return;
    }

    (void)bar_->children().remove(*told_keys_);

    for (std::shared_ptr<tal::Node>& one : bar_kept_) (void)bar_->children().insert(bar_->children().size(), std::move(one));

    bar_kept_.clear();
}

// Opens `popup` at `at` on the screen, or in the middle.
void Screen::pop(std::shared_ptr<Popup> popup, std::optional<tal::Spot> at) {
    tal::Layers* above = layers();

    if (above == nullptr) return;

    if (at) popup->set_anchor(*at);

    (void)above->open(std::move(popup));
}

// How a name given on the spot stands (`what`), in the foot in place of its bar: the title of what
// is done (class "naming-title") and the keys that work (class "naming"), or, while the name is
// wrong, why (the title in the class "wrong" too); the bar again once the naming ends.
void Screen::show_naming(const NamingShown& what) {
    if (what.what == NamingShown::What::none) {
        if (foot_->chosen() == naming_) foot_->choose(*bar_);

        return;
    }

    if (what.flaw.empty()) {
        naming_title_->drop_class("wrong");

        switch (what.what) {
            case NamingShown::What::making:
                naming_title_->text = said::naming::make();
                naming_said_->text = " · " + said::naming::make_keys(what.unnamed);
                break;
            case NamingShown::What::creating:
                naming_title_->text = said::naming::create();
                naming_said_->text = " · " + said::naming::create_keys(what.unnamed);
                break;
            default:
                naming_title_->text = said::naming::rename();
                naming_said_->text = " · " + said::naming::rename_keys();
                break;
        }
    } else {
        naming_title_->add_class("wrong");
        naming_title_->text = what.flaw;
        naming_said_->text = std::string{};
    }

    if (foot_->chosen() != naming_) foot_->choose(*naming_);
}

// The layers the screen lies in, or none.
tal::Layers* Screen::layers() const { return dynamic_cast<tal::Layers*>(parent()); }

// The folder card shown in the active pane, or none.
FolderCard* Screen::folder_card() const {
    Pane* pane = workspace_->active();

    return pane == nullptr ? nullptr : dynamic_cast<FolderCard*>(pane->card());
}

// The tree shown in the active pane, or none.
TreeCard* Screen::tree_card() const {
    Pane* pane = workspace_->active();

    return pane == nullptr ? nullptr : dynamic_cast<TreeCard*>(pane->card());
}

// A card for a new place, in the order the options give new cards: of the folder an empty pane
// showed last (or of the home folder), else as the options say: of the folder of the card `pane`
// shows (the active pane, when none is given; the home folder without a folder card there), of
// the home folder or of this computer.
std::shared_ptr<Card> Screen::fresh(const Pane* pane) const {
    if (pane == nullptr) pane = workspace_->active();

    const auto* card = pane != nullptr ? dynamic_cast<const FolderCard*>(pane->card()) : nullptr;

    const Sorting sorting = options_->sorting();

    if (pane != nullptr && pane->cards().empty()) return std::make_shared<FolderCard>(files_, workspace_->last_folder(*pane).value_or(home_), sorting);

    switch (options_->card_start()) {
        case CardStart::home: return std::make_shared<FolderCard>(files_, home_, sorting);
        case CardStart::computer: return std::make_shared<FolderCard>(files_, tal::Path{}, sorting);
        case CardStart::current: break;
    }

    return std::make_shared<FolderCard>(files_, card != nullptr ? card->folder() : home_, sorting);
}

// The hint at the foot of the screen: while panes are being chosen, what is chosen for and how;
// else nothing.
void Screen::show_hint() {
    const std::optional<Choice::Kind> kind = workspace_->chosen_kind();

    if (!kind) {
        choosing_.clear();
        hint_->text = std::string{};

        return;
    }

    hint_->text = *kind == Choice::Kind::card ? std::string{} : choosing_;
}

}
