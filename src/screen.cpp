#include "screen.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "tal/crypto.hpp"
#include "tal/secrets.hpp"
#include "tal/share.hpp"
#include "tal/json.hpp"
#include "tal/meta.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/menu.hpp"
#include "tal/style.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "arrangement.hpp"
#include "evidence.hpp"
#include "console.hpp"
#include "about.hpp"
#include "founding.hpp"
#include "photos.hpp"
#include "layouts.hpp"
#include "following.hpp"
#include "opening.hpp"
#include "info.hpp"
#include "preview.hpp"
#include "queue.hpp"
#include "said.hpp"
#include "speaking.hpp"
#include "shortcut.hpp"

namespace twa {

namespace {

#ifdef _WIN32
constexpr bool windows = true;
#else
constexpr bool windows = false;
#endif

// The name of `one` as the screen says it: the last part, or the whole path for a root.
std::string shown_name(const tal::Path& one) { return one.name().empty() ? one.text() : std::string{one.name()}; }

// The fields of a photo, which carry as a photo holds them.
constexpr std::array<Field, 7> photo_fields{Field::taken, Field::caption, Field::keywords, Field::rating, Field::author, Field::copyright, Field::orientation};

// The words of `text` between commas, without the spaces around them, none empty.
std::vector<std::string> worded(std::string_view text) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t comma = std::min(text.find(',', from), text.size());
        const std::string word{tal::text::trimmed(text.substr(from, comma - from))};

        if (!word.empty()) made.push_back(word);

        from = comma + 1;
    }

    return made;
}

// The fields `what` asks of the photo `one` (a field set to its text, an empty one cleared, the
// keywords added to its own or put in their place, the rating as a digit, the orientation turned
// "left" or "right" from its own), or none for text that says no such value.
std::optional<PhotoMeta> photo_asked(const PropertyAsked& what, const tal::meta::Description& one) {
    PhotoMeta made;
    const auto text = [&](PhotoField field, std::optional<std::string>& into) {
        if (what.text.empty()) made.cleared.push_back(field);
        else into = what.text;
    };

    switch (what.field) {
        case Field::taken: {
            const std::optional<std::chrono::system_clock::time_point> when = stamped(what.text);

            if (!when) return std::nullopt;

            const std::time_t moment = std::chrono::system_clock::to_time_t(*when);
            std::tm local{};
            char iso[32] = {};

#ifdef _WIN32
            (void)localtime_s(&local, &moment);
#else
            (void)localtime_r(&moment, &local);
#endif
            (void)std::strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%S", &local);
            made.set.taken = iso;
            break;
        }
        case Field::caption: text(PhotoField::caption, made.set.description); break;
        case Field::author: text(PhotoField::author, made.set.creator); break;
        case Field::copyright: text(PhotoField::copyright, made.set.copyright); break;
        case Field::keywords: {
            std::vector<std::string> words = what.what == PropertyAsked::What::add ? photo_keywords(one) : std::vector<std::string>{};

            for (std::string& word : worded(what.text))
                if (std::find(words.begin(), words.end(), word) == words.end()) words.push_back(std::move(word));

            if (words.empty()) made.cleared.push_back(PhotoField::keywords);
            else made.set.keywords = std::move(words);

            break;
        }
        case Field::rating: {
            if (what.text.size() != 1 || what.text[0] < '0' || what.text[0] > '5') return std::nullopt;

            made.set.rating = what.text[0] - '0';
            break;
        }
        case Field::orientation: {
            if (what.text != "left" && what.text != "right") return std::nullopt;

            made.set.orientation = turned(one.photo ? one.photo->orientation : std::uint8_t{1}, what.text == "right");
            break;
        }
        default: return std::nullopt;
    }

    return made;
}

// The ids of the keys that switch the options of the filter, in the order of its switches.
constexpr std::array<std::string_view, 6> switch_ids{"filter-mask", "filter-pattern", "filter-cased", "filter-unmarked", "filter-inverted", "filter-folders"};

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

            one->letter(std::nullopt);
            one->key(tal::Key{*letter});
        }

        menu_->add(one);
        bind(one);
        heard_.add(std::move(effect));
        heard_.add(one->on<tal::Run>([this](tal::Run&) { close(); }));
    }

    // A line between choices.
    void separator() { menu_->separator(); }

private:
    tal::Menu* menu_ = nullptr;
    std::vector<std::shared_ptr<tal::Action>> aliases_;
    tal::Hooks heard_;
};

// The screen of twa, in the class "screen", filling the terminal: the bar over the panes
// (`TopBar`), whose "⊞ Layout" opens the window of the layouts and whose "✕ Close", there while a
// card is carried, closes the card dropped on it; the workspace, an empty pane of which opens the
// window of a new card's folder (`opening`); and the foot of the screen (class "bar"): the
// commonest commands with their keys (`Shortcut`), a hint, the summary of the operations, a click
// on which shows their view (or, while none goes on, what twa gave the clipboard), and Options at
// the right end. Copy, Cut and Paste go through `clipboard`, the system's. The options come from
// `settings`, the text of the saved settings, when it reads (else they stand as at first); the
// skins they offer from `skins` (twa's own when none), those that did not read said at the start;
// the languages from `translations` the same way (read from the folder "texts" beside the settings
// when none come), that folder watched and a change in it read and spoken at once. The language the
// options choose is the one spoken (main speaks it first); another chosen later is spoken at once,
// every text of the screen with it, and a skin chosen or tried shows at once. The panes and their
// cards come from `layout`, the text of a saved layout, when it reads and the options bring it back
// (only its folder cards, when they say so); else, or when it does not (`broken` then knows why,
// and nothing is said of it), one pane shows `home`. Files open through `desktop`, programs run
// through `processes` (`launched`); a card whose program still runs asks before it closes (`held`).
// Keys run the commands bound to them once nothing inside takes them, and F1–F20 before anything
// inside, so a program in a console never gets them; while panes are being chosen a digit chooses
// that pane, Enter the active one, the letter of a new card (to open an entry) a new card in the
// active one, Esc gives up, and other keys do nothing; a press of the mouse chooses the pane under
// it ("+" on its strip a new card there), or else gives up, and the rest of that click goes no
// further. A click of the right button on a folder view opens the menu of the entry under it (on
// the titles of its columns, the menu of the columns, `columned`), one on a card on a pane's strip
// the menu of that card (`carded`). Something carried over
// anything besides the workspace leaves its panes neither taking nor aiming, and over anything
// besides the bar over them leaves "✕ Close" unlit, whatever takes it (the screen hears it before
// the rest). The cards of the layout that follow others follow them again.
Screen::Screen(tal::Port<tal::fs::Files> files, tal::Port<tal::Clipboard> clipboard, tal::Port<tal::Processes> processes, tal::Port<tal::Desktop> desktop,
               tal::Path home, std::optional<std::string> layout, std::shared_ptr<tal::Settings> settings, std::shared_ptr<const Skins> skins,
               std::shared_ptr<const Translations> translations)
    : files_(std::move(files)), clipboard_(std::move(clipboard)), processes_(std::move(processes)), desktop_(std::move(desktop)), home_(std::move(home)),
      options_(settings != nullptr ? std::make_shared<Options>(std::move(settings)) : std::make_shared<Options>()),
      every_source_{std::make_shared<TmdbSource>(), std::make_shared<WikidataSource>(), std::make_shared<TvmazeSource>(), std::make_shared<AnilistSource>(), std::make_shared<MusicBrainzSource>(), std::make_shared<CoverArtSource>()} {
    add_class("screen");
    full = true;

    if (options_->settings().newer()) notices_.push_back(said::settings::newer());

    if (skins != nullptr) {
        for (const SkinTrouble& one : skins->troubles()) notices_.push_back(said::skins::broken(one.file, one.why));

        options_->skins(std::move(skins));
    }

    if (translations != nullptr) {
        for (const TranslationTrouble& one : translations->troubles()) notices_.push_back(said::translations::broken(one.file, one.why));

        options_->translations(translations);
    }

    if (const tal::Path folder = texts_folder(*options_); !folder.empty()) works_.run(translated(folder, translations == nullptr));

    spoken_ = options_->language();

    tal::Column& column = children().add<tal::Column>();
    tal::Row& over = column.children().add<tal::Row>();

    over.add_class("top");

    menu_key_ = &over.children().add<tal::Label>();
    menu_key_->add_class("menukey");
    menubar_ = &over.children().add<tal::MenuBar>();
    menubar_->folded = said::top::menu();
    menubar_->share(tal::Share{1, 0});
    top_ = &over.children().add<TopBar>();
    over.share(tal::Share{0, 0, 2});
    workspace_ = &column.children().add<Workspace>();

    tal::Row& bar = column.children().add<tal::Row>(2);

    bar.add_class("bar");
    bar.share(tal::Share{0, 0, 1});
    commanded();
    keys_checked();
    menu_ = std::make_unique<MainMenu>(*menubar_, commands_);
    catalogued();
    journal_->most(static_cast<std::size_t>(options_->journal_most()));
    hooks_.add(options_->on<OptionsAltered>([this](OptionsAltered&) {
        applied();
        works_.run(kept_settings());
    }));
    hooks_.add(options_->on<SkinTried>([this](SkinTried&) { skinned(); }));
    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press == tal::Press::down) refreshed();
        },
        tal::Phase::capture));
    palette_ = std::make_shared<tal::Palette>(commands_.all(), said::palette());
    top_->shortcut(commands_.find("layouts")->key());

    if (const std::optional<tal::Key> key = commands_.find("menu")->key()) menu_key_->text = " " + tal::to_string(*key);

    for (const char* id : {"palette", "folder-go", "open-in", "queue"}) (void)bar.children().add<Shortcut>(commands_.find(id));

    hint_ = &bar.children().add<tal::Label>();
    hint_->share(tal::Share{0, 0});
    summary_ = &bar.children().add<tal::Label>();
    summary_->add_class("summary");
    summary_->elide = tal::Elide::end;
    summary_->justify = tal::Edge::end;
    summary_->share(tal::Share{1, 0});
    (void)bar.children().add<Shortcut>(commands_.find("options"));

    const Restored restoring = options_->restored();
    bool laid = false;

    if (layout) {
        try {
            const tal::json::Value record = tal::json::parsed(*layout);

            if (const tal::json::Value* kept = record.kind() == tal::json::Kind::object ? record.find("folders") : nullptr) workspace_->habits().read(*kept);

            if (const tal::json::Value* kept = record.kind() == tal::json::Kind::object ? record.find("places") : nullptr) workspace_->places().read(*kept);

            Arrangement made = arranged(record, files_, options_);

            if (restoring == Restored::folders) foldered(made, files_, home_, options_->sorting());

            if (restoring != Restored::none) {
                workspace_->hold(std::move(made.decks), made.layout, std::move(made.parts));
                starting_ = made.active;
                laid = true;
            }

            layout_newer_ = made.newer;

            if (made.newer) notices_.push_back(said::layout::newer());
        } catch (const std::exception& one) {
            broken_ = one.what();
        }
    }

    if (!laid) workspace_->hold({Deck{{std::make_shared<FolderCard>(files_, home_, options_->sorting())}, 0}}, "one");

    first_ = tal::json::written(recorded(), true);

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            if (!workspace_->choosing()) return;

            what.take();

            const std::optional<Choice::Kind> kind = workspace_->chosen_kind();
            const char32_t letter = what.key.letter();
            const std::vector<Pane*> panes = workspace_->panes();

            if (what.key == tal::Key{tal::Code::escape}) {
                workspace_->unchosen();
            } else if (kind == Choice::Kind::card || workspace_->active() == nullptr) {
                return;
            } else if (what.key == tal::Key{tal::Code::enter}) {
                (void)workspace_->chosen(*workspace_->active());
            } else if (letter >= U'1' && letter <= U'9' && static_cast<std::size_t>(letter - U'0') <= panes.size()) {
                (void)workspace_->chosen(*panes[static_cast<std::size_t>(letter - U'1')]);
            } else if (letter != 0 && kind == Choice::Kind::open) {
                std::string typed;

                tal::text::encoded(typed, letter);

                if (tal::text::folded(typed) == tal::text::folded(said::choose::key())) (void)workspace_->chosen(*workspace_->active(), true);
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

            if (!workspace_->choosing() || what.press != tal::Press::down) return;

            what.take();
            swallowing_ = true;

            for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
                if (auto* pane = dynamic_cast<Pane*>(at)) {
                    (void)workspace_->chosen(*pane, pane->adding_at(what.screen));

                    return;
                }

            workspace_->unchosen();
        },
        tal::Phase::capture));

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            const tal::Code code = what.key.code();

            refreshed();

            if (code < tal::Code::f1 || code > tal::Code::f20) return;

            what.take();
            (void)commands_.run(what.key);
        },
        tal::Phase::capture));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (commands_.run(what.key)) what.take();
    }));

    hooks_.add(otherwise<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::right) return;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if (auto* view = dynamic_cast<FolderView*>(at)) {
                what.take();

                if (view->headed_at(what.screen)) columned(view->folder(), what.screen);
                else contexted(what.screen);

                return;
            }
    }));

    hooks_.add(operations_->on<tal::Changes>([this](tal::Changes&) {
        asked();
        summed();

        if (quitting_ && !operations_->busy()) {
            quitting_ = false;

            Quit told;

            notified(told);
        }
    }));

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::enter}) return;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if (auto* queue = dynamic_cast<QueueView*>(at)) {
                const std::shared_ptr<Operation> under = queue->queue().current();

                if (under == nullptr || under->stage() != Stage::asking) return;

                what.take();
                waived_.reset();
                asked(under);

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

        if (!panes) workspace_->bypassed();

        if (!top) top_->unlit();
    }, tal::Phase::capture));

    journal_->follow(operations_);
    chronicle_ = std::make_unique<Chronicle>(files_);
    chronicle_->follow(journal_);
    printer_ = std::make_unique<Printer>(files_);
    printer_->follow(journal_);
    hooks_.add(journal_->on<PlaceTurned>([this](PlaceTurned& what) {
        const std::optional<tal::fs::Share> share = tal::fs::addressed(what.address);

        if (!share) return;

        if (what.kept) (void)workspace_->places().add(*share);
        else (void)workspace_->places().remove(*share);

        placed_anew();
    }));
    hooks_.add(workspace_->on<Delivered>([this](Delivered& what) { delivered(what); }));
    hooks_.add(workspace_->on<Shown>([this](Shown&) {
        hinted();
        clipped();
        showed();
    }));
    hooks_.add(workspace_->on<CardAsked>([this](CardAsked& what) { (void)workspace_->add(fresh(&what.pane), what.pane); }));
    hooks_.add(workspace_->on<OpenAsked>([this](OpenAsked& what) { opening(what.pane); }));
    hooks_.add(workspace_->on<FileOpenAsked>([this](FileOpenAsked& what) { works_.run(launched(what.entry.where)); }));
    hooks_.add(workspace_->on<CloseHeld>([this](CloseHeld& what) { held(what.card); }));
    hooks_.add(workspace_->on<CardMenuAsked>([this](CardMenuAsked& what) { carded(what.card, what.at); }));
    hooks_.add(workspace_->on<Filtered>([this](Filtered& what) { options_->filtering(what.how); }));
    hooks_.add(workspace_->on<OptionAsked>([this](OptionAsked& what) { asked_option(what); }));
    hooks_.add(workspace_->on<PropertyAsked>([this](PropertyAsked& what) { propertied(what); }));
    hooks_.add(workspace_->on<TreeOpened>([this](TreeOpened& what) { tree_opened(what.where); }));
    hooks_.add(workspace_->on<LicenceAsked>([this](LicenceAsked& what) { licenced(what.licence); }));
    hooks_.add(workspace_->on<GoAsked>([this](GoAsked&) { commands_.find("folder-go")->run(); }));
    hooks_.add(workspace_->on<LoginAsked>([this](LoginAsked& what) { logging_in(what.card, what.share, what.system); }));
    hooks_.add(workspace_->on<PlaceForgetAsked>([this](PlaceForgetAsked& what) { forgetting(what.share); }));
    hooks_.add(workspace_->on<Tidied>([this](Tidied& what) {
        if (!what.traces.empty()) journal_->noted(what.shelving ? Journal::Act::shelve : Journal::Act::move, what.traces);
    }));
    hooks_.add(workspace_->on<Journaled>([this](Journaled& what) {
        if (!what.traces.empty()) journal_->noted(what.act, what.traces);
    }));
    hooks_.add(workspace_->on<ItemAsked>([this](ItemAsked& what) { item_asked(what); }));
    hooks_.add(workspace_->on<ShelveAsked>([this](ShelveAsked& what) { (void)operations_->shelve(what.kind, what.files, what.shelving); }));
    hooks_.add(workspace_->on<ClashAsked>([this](ClashAsked& what) { clashing(what.card, what.item); }));
    hooks_.add(workspace_->on<PlainAsked>([this](PlainAsked& what) { plainly(what.card); }));
    hooks_.add(workspace_->on<CoverAsked>([this](CoverAsked& what) { covers_shown(what.card); }));
    hooks_.add(workspace_->on<RevertAsked>([this](RevertAsked& what) { works_.run(reverting(std::static_pointer_cast<HistoryCard>(what.card.shared_from_this()), what.numbers)); }));
    hooks_.add(workspace_->on<TitleAsked>([this](TitleAsked& what) { titling(what.name); }));
    hooks_.add(workspace_->on<PlaceAsked>([this](PlaceAsked& what) {
        if (!what.server) {
            going("", true);

            return;
        }

        const std::string server = tal::fs::written(*what.server);

        going(server + (server.starts_with("\\\\") ? "\\" : "/"), false);
    }));
    hooks_.add(workspace_->on<TreePinned>([this](TreePinned& what) { pinned(what.where); }));
    hooks_.add(workspace_->on<CardLifted>([this](CardLifted&) { top_->carrying(true); }));
    hooks_.add(workspace_->on<CardLanded>([this](CardLanded&) { top_->carrying(false); }));
    hooks_.add(top_->on<LayoutAsked>([this](LayoutAsked& what) { layouted(what.card.lock()); }));
    hooks_.add(top_->on<CloseAsked>([this](CloseAsked& what) { (void)workspace_->close(what.card); }));

    hooks_.add(summary_->on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left || !summary_->has_class("summary")) return;

        what.take();
        queued();
    }));

    linked();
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

    return made;
}

// Once shown: the sheet of twa, the focus in the pane that was active when the layout was kept (the
// first, for a number no pane has), the main menu as things stand, and one message with what the
// start has to say: files of a newer twa, keys of the settings passed over. A saved layout that
// does not read, or none, is passed over in silence.
void Screen::begun() {
    skinned();

    if (!workspace_->focus(starting_)) workspace_->activate(*workspace_->panes().front());

    refreshed();

    std::vector<std::string> told = notices_;

    if (journal_->newer()) told.push_back(said::journal_newer());

    if (told.empty()) return;

    std::string joined;

    for (const std::string& one : told) joined += (joined.empty() ? "" : "\n\n") + one;

    if (tal::Layers* above = layers())
        (void)above->open(std::make_shared<tal::Message>(said::title(), joined, std::vector<std::shared_ptr<tal::Action>>{std::make_shared<tal::Action>("OK")}));
}

// The commands with their keys, each hooked to what it does; each command's text comes from what
// says it in the language spoken (`worded`, again after a change of language).
void Screen::commanded() {
    const auto added = [this](std::string id, std::function<std::string()> text, auto what) {
        const std::optional<tal::Key> key = options_->key(id);
        const std::shared_ptr<tal::Action> made = commands_.add(id, text(), key);

        wording_.emplace_back(std::move(id), std::move(text));
        hooks_.add(made->on<tal::Run>([what](tal::Run&) { what(); }));
    };

    const auto with_folder = [this](auto what) {
        return [this, what] {
            if (FolderCard* card = folder_card()) what(*card);
        };
    };

    added("palette", [=] { return said::commands::palette(); }, [this] {
        tal::Layers* above = layers();

        if (above == nullptr || palette_->parent() != nullptr) return;

        refreshed();
        (void)above->open(palette_);
    });

    added("quit", [=] { return said::commands::quit(); }, [this] { quitting(); });
    added("menu", [=] { return said::commands::menu(); }, [this] {
        refreshed();
        menubar_->open(0);
    });
    added("about", [=] { return said::commands::about(); }, [this] { about(); });

    added("pane-next", [=] { return said::commands::pane_next(); }, [this] { workspace_->next(false); });
    added("pane-previous", [=] { return said::commands::pane_previous(); }, [this] { workspace_->next(true); });

    for (std::size_t number = 1; number <= 9; ++number)
        added("pane-" + std::to_string(number), [=] { return said::commands::pane_number(std::to_string(number)); }, [this, number] { (void)workspace_->focus(number); });

    added("layouts", [=] { return said::commands::layouts(); }, [this] { layouted(); });

    for (const Layout& one : layouts()) {
        const std::string id = one.id;

        added("layout-" + id, [=] { return said::commands::layout(named_layout(id)); }, [this, id] { workspace_->lay(id); });
    }

    added("pane-left", [=] { return said::commands::pane_left(); }, [this] { (void)workspace_->focus(Side::left); });
    added("pane-right", [=] { return said::commands::pane_right(); }, [this] { (void)workspace_->focus(Side::right); });
    added("pane-up", [=] { return said::commands::pane_up(); }, [this] { (void)workspace_->focus(Side::up); });
    added("pane-down", [=] { return said::commands::pane_down(); }, [this] { (void)workspace_->focus(Side::down); });
    added("card-new", [=] { return said::commands::card_new(); }, [this] {
        if (Pane* pane = workspace_->active()) (void)workspace_->add(fresh(pane), *pane);
    });
    added("console-new", [=] { return said::commands::console_new(); }, [this] { shelled(); });
    added("tree", [=] { return said::commands::tree(); }, [this] { treed(); });
    added("library-new", [=] { return said::commands::library_new(); }, [this] { founding(); });
    added("library-options", [=] { return said::commands::library_options(); }, [this] {
        if (shelved()) optioned(OptionsPart::library);
    });
    added("library-tidy", [=] { return said::commands::library_tidy(); }, [this] { tidying(); });
    added("library-poster", [=] { return said::commands::library_poster(); }, [this] { postering(); });
    added("library-history", [=] { return said::commands::library_history(); }, [this] { historied(); });
    added("library-duplicates", [=] { return said::commands::library_duplicates(); }, [this] { duplicated(); });
    added("library-print", [=] { return said::commands::library_print(); }, [this] { printing_whole(); });
    added("card-close", [=] { return said::commands::card_close(); }, [this] {
        if (Pane* pane = workspace_->active(); pane != nullptr && pane->card() != nullptr) (void)workspace_->close(*pane->card());
    });
    added("card-next", [=] { return said::commands::card_next(); }, [this] { workspace_->cycle(false); });
    added("card-previous", [=] { return said::commands::card_previous(); }, [this] { workspace_->cycle(true); });

    added("folder-up", [=] { return said::commands::folder_up(); }, with_folder([](FolderCard& card) { card.up(); }));
    added("folder-go", [=] { return said::commands::folder_go(); }, with_folder([this](FolderCard& card) { going(card.computer() ? std::string{} : card.folder().text(), false); }));
    added("folder-back", [=] { return said::commands::folder_back(); }, with_folder([](FolderCard& card) { card.back(); }));
    added("folder-forward", [=] { return said::commands::folder_forward(); }, with_folder([](FolderCard& card) { card.forward(); }));
    added("folder-refresh", [=] { return said::commands::folder_refresh(); }, with_folder([](FolderCard& card) { card.reread(); }));
    added("select-toggle", [=] { return said::commands::select_toggle(); }, with_folder([](FolderCard& card) { card.toggle(); }));
    added("select-up", [=] { return said::commands::select_up(); }, with_folder([](FolderCard& card) { card.stepped(true); }));
    added("select-down", [=] { return said::commands::select_down(); }, with_folder([](FolderCard& card) { card.stepped(false); }));
    added("select-all", [=] { return said::commands::select_all(); }, with_folder([](FolderCard& card) { card.select_all(true); }));
    added("select-none", [=] { return said::commands::select_none(); }, with_folder([](FolderCard& card) { card.select_all(false); }));

    added("open", [=] { return said::commands::open(); }, with_folder([](FolderCard& card) { card.picked(card.cursor()); }));
    added("open-in", [=] { return said::commands::open_in(); }, [this] { opened_in(); });
    added("open-with", [=] { return said::commands::open_with(); }, [this] { opened_with(); });
    added("filter", [=] { return said::commands::filter(); }, [this] { filtered(); });
    added("hidden", [=] { return said::commands::hidden(); }, [this] {
        Listing how = options_->listing();

        how.hidden = !how.hidden;
        options_->listing(how);
    });
    added("preview", [=] { return said::commands::preview(); }, [this] { followed(false); });
    added("info", [=] { return said::commands::info(); }, [this] { followed(true); });
    added("carry", [=] { return said::commands::carry(); }, [this] { carried_over(); });
    added("unfollow", [=] { return said::commands::unfollow(); }, [this] {
        Pane* pane = workspace_->active();

        if (auto* card = pane != nullptr ? dynamic_cast<Following*>(pane->card()) : nullptr) {
            card->unfollow();
            workspace_->arrowed();
        }
    });
    added("history", [=] { return said::commands::history(); }, [this] { travelled(); });

    added("copy", [=] { return said::commands::copy(); }, [this] { handed(tal::Handing::copy); });
    added("cut", [=] { return said::commands::cut(); }, [this] { handed(tal::Handing::cut); });
    added("paste", [=] { return said::commands::paste(); }, [this] { pasted(); });
    added("copy-to", [=] { return said::commands::copy_to(); }, [this] { destined(Operation::Kind::copy); });
    added("move-to", [=] { return said::commands::move_to(); }, [this] { destined(Operation::Kind::move); });
    added("trash", [=] { return said::commands::trash(); }, [this] { discarded(false); });
    added("erase", [=] { return said::commands::erase(); }, [this] { discarded(true); });
    added("rename", [=] { return said::commands::rename(); }, [this] { renamed(); });
    added("folder-new", [=] { return said::commands::folder_new(); }, [this] { created(); });
    added("queue", [=] { return said::commands::queue(); }, [this] { queued(); });
    added("undo", [=] { return said::commands::undo(); }, [this] { undone(); });
    added("redo", [=] { return said::commands::redo(); }, [this] { redone(); });
    added("journal", [=] { return said::commands::journal(); }, [this] { journaled(); });
    added("options", [=] { return said::commands::options(); }, [this] { optioned(); });
    added("keys", [=] { return said::commands::keys(); }, [this] { optioned(OptionsPart::keys); });
    added("queue-clear", [=] { return said::commands::queue_clear(); }, [this] { operations_->cleared(); });

    for (const auto& [id, text, by] : {std::tuple{"sort-name", &said::commands::sort_name, Order::name}, std::tuple{"sort-size", &said::commands::sort_size, Order::size},
                                       std::tuple{"sort-modified", &said::commands::sort_modified, Order::modified}})
        added(id, text, with_folder([by](FolderCard& card) { card.sort(Sorting{by, card.sorting().by == by && !card.sorting().down}); }));
}

// "Open in…" for the entry under the cursor of the active folder card: the panes are chosen. The
// active pane takes a folder here, in its card, and a file in a new card; another pane, or "+" on a
// strip, takes a new card of it. Nothing on the way up or without a folder card.
void Screen::opened_in() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;

    if (entry == std::nullopt) return;

    const tal::Port<tal::fs::Files> files = card->files();
    const tal::fs::Entry chosen = *entry;
    const bool folder = chosen.type == tal::fs::Type::folder || (chosen.type == tal::fs::Type::link && chosen.reach == tal::fs::Type::folder);
    const std::weak_ptr<Card> from = card->weak_from_this();

    choosing_ = said::choose::open(chosen.where.name().empty() ? chosen.where.text() : std::string{chosen.where.name()});
    workspace_->choose(Choice{Choice::Kind::open, folder, nullptr, [this, files, chosen, folder, from](Pane& pane, bool anew) {
                                  const std::shared_ptr<Card> held = from.lock();

                                  if (!anew && &pane == workspace_->active() && folder && held != nullptr && pane.card() == held.get()) {
                                      static_cast<FolderCard&>(*held).go(chosen.where);

                                      return;
                                  }

                                  (void)workspace_->add(card_for(files, chosen, options_->sorting()), pane);
                              }});
}

// "Open a card" of the empty pane `pane`: the window of the folder of a new card there, starting
// with the folder the pane showed last (`Pane::last_folder`), or the home folder. A folder that is
// there becomes the new card; else the window says so and stays.
void Screen::opening(Pane& pane) {
    const tal::Path start = pane.last_folder().value_or(home_);
    const std::weak_ptr<tal::Node> held = pane.weak_from_this();
    auto form = std::make_shared<OpenForm>(start, [this, held](OpenForm& asking, tal::Path folder) {
        works_.run(opened_at(std::static_pointer_cast<OpenForm>(asking.shared_from_this()), held, std::move(folder)));
    });

    hooks_.add(form->on<BrowseAsked>([this, held = std::weak_ptr<OpenForm>(form)](BrowseAsked& what) {
        browsing(files_, what.folder, true, [held](tal::Path folder) {
            if (const std::shared_ptr<OpenForm> asking = held.lock()) asking->browsed(folder);
        });
    }));

    if (shown(form) != nullptr) form->focused();
}

// The window "Go to" for the folder card of the active pane, starting with `start`, or, `adding`,
// the window that adds a place of the network: a folder typed goes into the card once it is there
// (else the window says so and stays), a share is reached in it (`FolderCard::reach`), which keeps
// it among the places once it went; in the window that adds, a server alone is kept too, and this
// computer shows it.
void Screen::going(std::string start, bool adding) {
    if (folder_card() == nullptr) return;

    auto form = std::make_shared<GoForm>(files_, std::move(start), adding);
    const std::weak_ptr<GoForm> held = form;

    hooks_.add(form->on<GoChosen>([this, held](GoChosen& what) { works_.run(gone(held, what.text)); }));

    if (shown(form) != nullptr) form->focused();
}

// Goes where `typed`, chosen in the window `form`, leads, in the folder card of the active pane:
// into a share (`FolderCard::reach`), or into a folder that is there; a server alone, in the window
// that adds places, is kept among them. Anything else keeps the window open, saying why.
tal::Task<void> Screen::gone(std::weak_ptr<GoForm> form, std::string typed) {
    std::shared_ptr<GoForm> window = form.lock();

    if (window == nullptr) co_return;

    const bool adding = window->adding();

    if (const std::optional<tal::fs::Share> share = share_of(typed)) {
        if (share->server.empty() || (share->name.empty() && !adding)) {
            window->refused(said::network::not_share(typed));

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
        window->refused(said::network::not_share(typed));

        co_return;
    }

    window.reset();

    const tal::Path folder = folder_of(typed);
    bool there = folder.empty();

    try {
        if (!there) {
            tal::Task<tal::fs::Entry> looking = files_->look(folder);
            const tal::fs::Entry found = co_await std::move(looking);

            there = found.type == tal::fs::Type::folder || (found.type == tal::fs::Type::link && found.reach == tal::fs::Type::folder);
        }
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<GoForm> still = form.lock();

    if (!there) {
        if (still != nullptr) still->refused(said::network::no_such(typed));

        co_return;
    }

    if (still != nullptr) still->close();

    if (FolderCard* card = folder_card()) card->go(folder);
}

// The window of the folders of `files`, open down to `from` (this computer, when `from` is empty),
// which may choose this computer itself when `computer` says so, hidden folders shown as the
// options show hidden entries in cards; the folder chosen goes to `chosen`.
void Screen::browsing(tal::Port<tal::fs::Files> files, const tal::Path& from, bool computer, std::function<void(tal::Path)> chosen, Browsing choosing) {
    auto browse = std::make_shared<BrowseForm>(std::move(files), from, pane_folders(), computer, std::move(chosen), choosing, options_->listing().hidden);

    if (shown(browse) != nullptr) browse->focused();
}

// A click at `screen` beside the window `form`: a pane there showing a folder gives it to the
// window with its number; anything else gives nothing.
void Screen::pointed(DestinationForm& form, tal::Spot screen) const {
    for (const Pane* pane : workspace_->panes()) {
        const std::optional<tal::Spot> here = pane->local(screen);

        if (!here || here->x < 0 || here->y < 0 || here->x >= pane->area().size.wide || here->y >= pane->area().size.high) continue;

        if (const auto* card = dynamic_cast<const FolderCard*>(pane->card()); card != nullptr && !card->computer()) form.pointed(card->folder(), pane->number());

        return;
    }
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
tal::Task<void> Screen::opened_at(std::weak_ptr<OpenForm> form, std::weak_ptr<tal::Node> pane, tal::Path folder) {
    bool there = folder.empty();

    try {
        if (!there) {
            tal::Task<tal::fs::Entry> looking = files_->look(folder);
            const tal::fs::Entry found = co_await std::move(looking);

            there = found.type == tal::fs::Type::folder;
        }
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<OpenForm> window = form.lock();

    if (!there) {
        if (window != nullptr) window->refused(said::forms::no_folder(folder.text()));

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
void Screen::layouted(std::shared_ptr<Card> carried) {
    const std::weak_ptr<Card> held = carried;
    const auto chosen = [this, held](std::string layout, std::optional<std::size_t> cell) {
        const std::shared_ptr<Card> card = held.lock();

        if (card == nullptr || !cell) {
            workspace_->lay(layout, cell);

            return;
        }

        workspace_->lay(layout);

        const std::vector<Pane*> panes = workspace_->panes();

        if (*cell >= panes.size()) return;

        (void)workspace_->move(*card, *panes[*cell], std::nullopt);
        workspace_->pick(*card);
    };
    auto form = std::make_shared<LayoutsForm>(options_->offered(), workspace_->layout(), chosen, carried != nullptr ? std::optional<std::string>{carried->title()} : std::nullopt);

    if (shown(form) != nullptr) form->focused();
}

// F9 (or Options at the foot of the screen): the card of the options on `part`, shown in its pane,
// which becomes active; a new card in the active pane when there is none.
void Screen::optioned(OptionsPart part) {
    const tal::Path folder = active_folder();

    for (Card* one : workspace_->cards())
        if (auto* card = dynamic_cast<OptionsCard*>(one)) {
            card->place(files_, folder);
            card->kept(workspace_->places().all());
            card->part(part);
            workspace_->pick(*one);

            return;
        }

    if (Pane* pane = workspace_->active()) {
        auto made = std::make_shared<OptionsCard>(options_, part);

        made->place(files_, folder);
        made->kept(workspace_->places().all());
        (void)workspace_->add(made, *pane);
    }
}

// The menu of the entry under the cursor of the active folder view at `at` on the screen: open it
// (a folder), open it in another place, preview it, its Info; then the commands on files, Paste
// among them (into the folder shown).
void Screen::contexted(tal::Spot at) {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;

    if (entry == std::nullopt) return;

    const std::string name = entry->where.name().empty() ? entry->where.text() : std::string{entry->where.name()};
    auto popup = std::make_shared<Popup>(name);
    const tal::fs::Entry chosen = *entry;
    const auto choice = [&popup](std::string text, std::optional<char32_t> letter, auto what) {
        auto made = std::make_shared<tal::Action>(std::move(text), letter);

        popup->add(made, made->on<tal::Run>([what](tal::Run&) { what(); }));
    };

    if (chosen.type == tal::fs::Type::folder || (chosen.type == tal::fs::Type::link && chosen.reach == tal::fs::Type::folder)) {
        choice(said::menu::open::text(), said::menu::open::key(), [this, chosen] {
            if (FolderCard* now = folder_card()) now->go(chosen.where);
        });
    } else {
        choice(said::menu::open::text(), said::menu::open::key(), [this, chosen] { works_.run(launched(chosen.where)); });
        choice(said::menu::open_with::text(), said::menu::open_with::key(), [this] { opened_with(); });
    }

    choice(said::menu::open_in::text(), said::menu::open_in::key(), [this] { opened_in(); });
    choice(said::menu::preview::text(), said::menu::preview::key(), [this] { followed(false); });
    choice(said::menu::info::text(), said::menu::info::key(), [this] { followed(true); });
    popup->separator();
    choice(said::menu::copy::text(), said::menu::copy::key(), [this] { handed(tal::Handing::copy); });
    choice(said::menu::cut::text(), said::menu::cut::key(), [this] { handed(tal::Handing::cut); });
    choice(said::menu::paste::text(), said::menu::paste::key(), [this] { pasted(); });
    choice(said::menu::copy_to::text(), said::menu::copy_to::key(), [this] { destined(Operation::Kind::copy); });
    choice(said::menu::move_to::text(), said::menu::move_to::key(), [this] { destined(Operation::Kind::move); });
    choice(said::menu::rename::text(), said::menu::rename::key(), [this] { renamed(); });
    choice(said::menu::trash::text(), said::menu::trash::key(), [this] { discarded(false); });
    choice(said::menu::erase::text(), said::menu::erase::key(), [this] { discarded(true); });
    popped(popup, at);
}

// The menu of `card`, asked for at `at` (the right button on its pane's strip): Close; Close the
// others, while its pane holds others; Move to a pane…, while there are other panes; Stop
// following, for a card that follows another. Each acts on that card, whichever is active.
void Screen::carded(Card& card, tal::Spot at) {
    const Pane* pane = workspace_->pane_of(card);

    if (pane == nullptr) return;

    const std::weak_ptr<Card> held = card.weak_from_this();
    auto popup = std::make_shared<Popup>(card.title());
    const auto choice = [&popup](std::string text, std::optional<char32_t> letter, auto what) {
        auto made = std::make_shared<tal::Action>(std::move(text), letter);

        popup->add(made, made->on<tal::Run>([what](tal::Run&) { what(); }));
    };

    choice(said::menu::card_close::text(), said::menu::card_close::key(), [this, held] {
        if (const std::shared_ptr<Card> one = held.lock()) (void)workspace_->close(*one);
    });

    if (pane->cards().size() > 1) {
        choice(said::menu::card_others::text(), said::menu::card_others::key(), [this, held] {
            const std::shared_ptr<Card> one = held.lock();
            const Pane* in = one != nullptr ? workspace_->pane_of(*one) : nullptr;

            if (in == nullptr) return;

            std::vector<std::weak_ptr<Card>> others;

            for (const std::shared_ptr<Card>& other : in->cards())
                if (other != one) others.push_back(other);

            for (const std::weak_ptr<Card>& other : others)
                if (const std::shared_ptr<Card> still = other.lock()) (void)workspace_->close(*still);
        });
    }

    if (workspace_->panes().size() > 1) choice(said::menu::card_move::text(), said::menu::card_move::key(), [this, held] { moving(held); });

    if (const auto* following = dynamic_cast<const Following*>(&card); following != nullptr && !following->source_id().empty()) {
        choice(said::menu::card_unfollow::text(), said::menu::card_unfollow::key(), [this, held] {
            const std::shared_ptr<Card> one = held.lock();

            if (auto* still = dynamic_cast<Following*>(one.get())) {
                still->unfollow();
                workspace_->arrowed();
            }
        });
    }

    popped(popup, at);
}

// The menu of the columns of the folder `card` shows, asked for at `at` (the right button on the
// titles of the columns): Size, Modified, Created and Attributes, each checked while it shows, a
// choice showing it or not in this folder alone (`FolderCard::columns`), then "As in the options",
// checked while the folder has no columns of its own, which gives it the options' again.
void Screen::columned(FolderCard& card, tal::Spot at) {
    const std::weak_ptr<Card> held = card.weak_from_this();
    const Columns now = card.columns();
    auto popup = std::make_shared<Popup>(said::folder::columns());
    const auto choice = [&popup, held](std::string text, bool on, std::optional<Columns> made) {
        auto one = std::make_shared<tal::Action>(std::move(text));

        one->checked(on);
        popup->add(one, one->on<tal::Run>([held, made](tal::Run&) {
            if (const std::shared_ptr<Card> kept = held.lock()) static_cast<FolderCard&>(*kept).columns(made);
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
    popup->separator();
    choice(said::folder::columns_options(), !card.columned(), std::nullopt);
    popped(popup, at);
}

// "Move to a pane…" of the card `held`: the panes are chosen (a digit, Enter for the active one, a
// click), and the card goes after the cards of the one chosen; Esc gives it up.
void Screen::moving(const std::weak_ptr<Card>& held) {
    const std::shared_ptr<Card> card = held.lock();

    if (card == nullptr) return;

    choosing_ = said::choose::move(card->title());
    workspace_->choose(Choice{Choice::Kind::move, false, card.get(), [this, held](Pane& pane, bool) {
                                  if (const std::shared_ptr<Card> one = held.lock()) (void)workspace_->move(*one, pane, std::nullopt);
                              }});
}

// The menu of the history of the active folder view: the folders behind it (the nearest first),
// then those ahead; a choice goes there in one step.
void Screen::travelled() {
    FolderCard* card = folder_card();

    if (card == nullptr) return;

    const std::vector<tal::Path> behind = card->behind();
    const std::vector<tal::Path> ahead = card->ahead();

    if (behind.empty() && ahead.empty()) return;

    auto popup = std::make_shared<Popup>(said::history());
    const auto choice = [this, &popup](std::string text, std::ptrdiff_t steps) {
        auto made = std::make_shared<tal::Action>(std::move(text));

        popup->add(made, made->on<tal::Run>([this, steps](tal::Run&) {
            if (FolderCard* now = folder_card()) now->went(steps);
        }));
    };

    for (std::size_t at = 0; at < behind.size(); ++at) choice("← " + behind[at].text(), -static_cast<std::ptrdiff_t>(at + 1));

    if (!behind.empty() && !ahead.empty()) popup->separator();

    for (std::size_t at = 0; at < ahead.size(); ++at) choice("→ " + ahead[at].text(), static_cast<std::ptrdiff_t>(at + 1));

    popped(popup, std::nullopt);
}

// A preview (or, with `info`, the properties; in a library of music, the album card) following the
// active folder card, in a pane other than the active one: the one there is, shown in its pane when
// that is another, else moved to the pane active before (in a second pane, from one); or a new one
// there. The active pane stays active.
void Screen::followed(bool info) {
    FolderCard* card = folder_card();
    Pane* from = workspace_->active();

    if (card == nullptr || from == nullptr) return;

    const bool music = card->recognition() != nullptr && card->recognition()->library().holding == Holding::music;
    const std::string wanted = !info ? "preview" : music ? "album" : "info";
    Card* found = nullptr;

    for (Card* one : workspace_->cards()) {
        const auto* following = dynamic_cast<const Following*>(one);

        if (following != nullptr && following->source() == card && one->kind() == wanted) found = one;
    }

    if (found != nullptr)
        if (Pane* there = workspace_->pane_of(*found); there != nullptr && there != from) {
            there->show(*found);
            workspace_->arrowed();

            return;
        }

    Pane* other = beside(*from);

    if (other == nullptr) return;

    if (found != nullptr) {
        (void)workspace_->move(*found, *other, std::nullopt);
    } else {
        std::shared_ptr<Following> made;

        if (wanted == "album") {
            made = std::make_shared<AlbumCard>(card->files(), consulted(true));
        } else if (info) {
            made = std::make_shared<InfoCard>(card->files());
        } else {
            made = std::make_shared<PreviewCard>(card->files());
        }

        made->follow(*card);
        (void)workspace_->add(made, *other);
    }

    workspace_->activate(*from);
}

// The pane for a card that goes with what `from` shows: the pane used most lately but `from`, the
// workspace laid out in two columns first when it has one pane; none when there is still no other.
Pane* Screen::beside(const Pane& from) {
    if (workspace_->panes().size() == 1) workspace_->lay("cols2");

    for (Pane* one : workspace_->recent())
        if (one != &from) return one;

    return nullptr;
}

// Enter on a file. A program (`tal::Desktop::program`) runs, one from the internet only after a
// window asks, Cancel standing first (`ran`). Any other file opens by the rule of twa for its
// extension, with the program of the rule, or else in the program the system gives its type
// (`opened`). A file the system cannot look at says why.
tal::Task<void> Screen::launched(tal::Path file) {
    std::optional<tal::Command> program;
    std::string trouble;

    try {
        program = co_await desktop_->program(file);
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    if (!trouble.empty()) {
        refused(file, trouble);

        co_return;
    }

    if (!program) {
        const std::optional<Rule> rule = options_->rule_for(file.extension());

        if (!rule) {
            co_await opened(file, desktop_->open(file));
        } else if (!rule->program.empty()) {
            co_await opened(file, desktop_->open_by(file, tal::Path{rule->program}));
        } else {
            co_await opened(file, desktop_->open_with(file, tal::Application{rule->name, rule->application, false, false}));
        }

        co_return;
    }

    const tal::Origin origin = co_await desktop_->origin(file);

    if (origin == tal::Origin::here) {
        ran(*program, file);

        co_return;
    }

    auto run = std::make_shared<tal::Action>(said::forms::run());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::internet_title(), said::forms::internet(shown_name(file)), std::vector<std::shared_ptr<tal::Action>>{run, cancel});

    asking->add_class("error");

    hooks_.add(run->on<tal::Run>([this, command = *program, file](tal::Run&) { ran(command, file); }));

    if (shown(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *cancel)) hooks_.add(standing(*asking, *kept));
}

// Runs the program `file` by `command`: on a terminal in a console card (`consoled`), or on its
// own.
void Screen::ran(const tal::Command& command, const tal::Path& file) {
    if (command.mode == tal::Mode::terminal) {
        consoled(command, file);

        return;
    }

    works_.run(spawned(command, file));
}

// A console card running `command` for `file` (named after it) in the pane beside the active one,
// which takes the focus.
void Screen::consoled(const tal::Command& command, const tal::Path& file) {
    Pane* from = workspace_->active();
    Pane* into = from != nullptr ? beside(*from) : nullptr;

    if (into == nullptr) return;

    auto made = std::make_shared<ConsoleCard>(command, shown_name(file), processes_, clipboard_);

    (void)workspace_->add(made, *into);
    made->run();
}

// Ctrl+O: a console card in the active pane, which takes the focus, running the shell the options
// name (the system's when they name none) in the folder of the active card when it is a folder
// card, else in the folder the pane showed last, or the home folder.
void Screen::shelled() {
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

    return card != nullptr && !card->computer() ? card->folder() : pane->last_folder().value_or(home_);
}

// Whether the active card is a folder card in a library (one of the old twa's or a broken one too,
// whose options say what is wrong): Library → Options of the library goes only there.
bool Screen::shelved() const {
    const FolderCard* card = folder_card();

    return card != nullptr && card->shelf() != Found::none;
}

// Whether the active card is a folder card of a library of films that has recognized all its
// entries: Library → Tidy goes only there.
bool Screen::tidiable() const {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    return known != nullptr && !known->running() && known->counted(Standing::waiting) == 0;
}

// Alt+U: the tidying of the folder of the library the active folder card shows (`TidyCard`), in a
// pane other than the active one when there is one, which becomes active; its items are what the
// card has recognized there. Nothing for a card outside a library, or one that has not
// recognized everything yet.
void Screen::tidying() {
    if (!tidiable()) return;

    const Recognition* known = folder_card()->recognition();

    std::vector<TidyCard::Item> items;

    for (const auto& [name, one] : known->all()) {
        const tal::Path where = known->folder() / name;

        items.push_back(TidyCard::Item{name, where, one.now != under(known->root(), where), one});
    }

    Pane* into = workspace_->active();

    for (Pane* one : workspace_->panes())
        if (one != into) {
            into = one;

            break;
        }

    auto made = std::make_shared<TidyCard>(files_, known->root(), known->library(), std::move(items), known->inquiry());

    (void)workspace_->add(made, *into);
    workspace_->activate(*into);
}

// The history of the library the active folder card shows (`HistoryCard`), in a pane other than
// the active one when there is one, which becomes active; nothing outside a library.
void Screen::historied() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    Pane* into = workspace_->active();

    for (Pane* one : workspace_->panes())
        if (one != into) {
            into = one;

            break;
        }

    (void)workspace_->add(std::make_shared<HistoryCard>(files_, known->root()), *into);
    workspace_->activate(*into);
}

// The duplicates of the library the active folder card shows (`DuplicatesCard`), in a pane other
// than the active one when there is one, which becomes active; nothing outside a library.
void Screen::duplicated() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    Pane* into = workspace_->active();

    for (Pane* one : workspace_->panes())
        if (one != into) {
            into = one;

            break;
        }

    (void)workspace_->add(std::make_shared<DuplicatesCard>(files_, known->root()), *into);
    workspace_->activate(*into);
}

// "Print of the whole file": the films marked in the active folder card of a library (else the one
// under its cursor) printed whole in the background (`printed_whole`).
void Screen::printing_whole() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    std::vector<tal::Path> films;
    std::vector<tal::fs::Entry> chosen = card->marked();

    if (chosen.empty())
        if (const std::optional<tal::fs::Entry> under_cursor = card->current()) chosen.push_back(*under_cursor);

    for (const tal::fs::Entry& one : chosen)
        if (one.type == tal::fs::Type::file && video(one.where.name())) films.push_back(one.where);

    if (films.empty()) return;

    works_.run(printed_whole(card->files(), known->root(), std::move(films)));
}

// The prints of all the bytes of `films` in the library at `root` of `files`, kept with what the
// library knew of each (else what its name says) and written; the line under the panes says how
// many were printed.
tal::Task<void> Screen::printed_whole(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::Path> films) {
    Prints prints{files, root};
    std::size_t done = 0;

    co_await prints.read();

    for (const tal::Path& one : films) {
        Printed made;

        try {
            made.print = co_await print_of(files, one, true);
        } catch (const tal::Trouble&) {
            continue;
        }

        made.place = under(root, one);

        if (const Printed* kept = prints.at(made.place)) {
            made.title = kept->title;
            made.year = kept->year;
            made.season = kept->season;
            made.episode = kept->episode;
        } else {
            const Named name = twa::named(one, this_year(tal::Port<tal::Clock>{}));

            made.title = name.title;
            made.year = name.year;
            made.season = name.season;
            made.episode = name.episode;
        }

        made.when = std::chrono::system_clock::now();
        prints.keep(std::move(made));
        ++done;
    }

    try {
        co_await prints.write();
    } catch (const tal::Trouble&) {
    }

    summary_->text = said::prints::whole_done(std::to_string(done), std::to_string(films.size()));
}

// Takes back the entries `numbers` of the history `card` shows, one after another: each checked
// first (`unreversible`), then replayed backwards by the queue, and once all of it came back noted
// in the history as reverted (`chronicled`). The first that cannot be taken back, or does
// not come back whole, stops the rest; the card hears how it ended.
tal::Task<void> Screen::reverting(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) {
    tal::Port<tal::fs::Files> files;
    tal::Path root;

    if (const std::shared_ptr<HistoryCard> one = card.lock()) {
        files = one->files();
        root = one->root();
    } else {
        co_return;
    }

    const std::vector<HistoryEntry> entries = co_await chronicle_of(files, root);
    std::string why;

    for (const std::uint64_t number : numbers) {
        const auto found = std::find_if(entries.begin(), entries.end(), [number](const HistoryEntry& one) { return one.number == number; });

        if (found == entries.end()) continue;

        why = co_await unreversible(files, *found);

        if (!why.empty()) break;

        Journal::Record record;

        record.act = found->act;

        for (const Operation::Trace& step : found->steps) record.steps.push_back(Journal::Step{step, false});

        const std::shared_ptr<Operation> made = operations_->replay(Operation::Kind::undo, files, found->steps, twa::described(record));
        tal::Pending<void> ended;
        const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
            if (made->finished() && !ended.settled()) ended.settle();
        });

        if (!made->finished()) co_await ended.task();

        if (made->replayed().size() != found->steps.size()) {
            why = made->troubles().empty() ? said::chronicle::partly(std::to_string(made->replayed().size()), std::to_string(found->steps.size())) : made->troubles().back();

            break;
        }

        HistoryEntry back{0, std::chrono::system_clock::now(), found->act, found->steps, number};

        try {
            (void)co_await chronicled(files, root, std::move(back));
        } catch (const tal::Trouble& trouble) {
            why = trouble.what();
        }

        if (!why.empty()) break;
    }

    if (const std::shared_ptr<HistoryCard> one = card.lock()) one->reverted(why);
}

// A title asked for the item `item` of the tidying in the active pane: the window of its title
// and year, which sets it there, or says that it wants a year and stays (an album wants none:
// "Artist - Album", the year when it is known).
void Screen::titling(const std::string& item) {
    auto form = std::make_shared<TitleForm>(item);
    const std::weak_ptr<TitleForm> held = form;

    hooks_.add(form->on<TitleGiven>([this, held](TitleGiven& what) {
        const std::shared_ptr<TitleForm> window = held.lock();
        Pane* pane = workspace_->active();
        auto* card = pane != nullptr ? dynamic_cast<TidyCard*>(pane->card()) : nullptr;

        if (window == nullptr || card == nullptr) return;

        const Named given = twa::named(tal::Path{what.text + ".mkv"}, this_year(tal::Port<tal::Clock>{}));

        if (given.title.empty() || (!given.year && card->library().holding == Holding::films)) {
            window->refused(said::tidy::unparsed());

            return;
        }

        window->close();
        card->name(window->name(), what.text);
    }));

    if (shown(form) != nullptr) form->focused();
}

// Alt+B: a card in the active pane that founds a library on the folder of its folder card (none
// without one); it closes itself once the library is founded.
void Screen::founding() {
    Pane* pane = workspace_->active();
    const auto* card = pane != nullptr ? dynamic_cast<const FolderCard*>(pane->card()) : nullptr;

    if (card == nullptr || card->computer()) return;

    (void)workspace_->add(std::make_shared<FoundingCard>(files_, card->folder()), *pane);
}

// Alt+D: the tree of the places, in a pane other than the active one, leading the active folder
// card, open down to its folder, and taking the focus; the tree there is, shown in its pane, when
// it leads that card already. Without a folder card the tree comes into the active pane, leading
// nothing.
void Screen::treed() {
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

    Pane* into = card != nullptr ? beside(*from) : from;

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
void Screen::tree_opened(const tal::Path& folder) {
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

    Pane* into = beside(*from);

    if (into == nullptr) return;

    auto made = std::make_shared<FolderCard>(files_, folder, options_->sorting());

    tree->lead(*made);
    (void)workspace_->add(made, *into);
}

// Ctrl+D in a tree on `folder`: pinned among the favourites, after them, or taken off when it is
// one.
void Screen::pinned(const tal::Path& folder) {
    std::vector<tal::Path> all = options_->favourites();
    const auto found = std::find_if(all.begin(), all.end(), [&folder](const tal::Path& one) { return one.same(folder); });

    if (found != all.end()) all.erase(found);
    else all.push_back(folder);

    options_->favourites(all);
}

// Starts `command`, which runs on its own; a window says when it cannot.
tal::Task<void> Screen::spawned(tal::Command command, tal::Path file) {
    std::string trouble;

    try {
        tal::Task<tal::Process> starting = processes_->start(std::move(command));

        (void)co_await std::move(starting);

        co_return;
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    refused(file, trouble);
}

// Waits for the opening of `file` by `work` and carries out the answer: nothing more once it
// opened; the window "Open with" for a type no program opens (`offered`); a window saying there is
// no graphical session; a console card for a program that runs on a terminal. A window says why the
// file did not open; the system's window for choosing closed without a choice does nothing.
tal::Task<void> Screen::opened(tal::Path file, tal::Task<tal::Opened> work) {
    std::string trouble;

    try {
        const tal::Opened done = co_await std::move(work);

        switch (done.started) {
            case tal::Started::opened: break;
            case tal::Started::unassociated: works_.run(offered(file)); break;
            case tal::Started::sessionless: {
                auto ok = std::make_shared<tal::Action>("OK");

                (void)shown(std::make_shared<tal::Message>(said::forms::sessionless_title(), said::forms::sessionless(shown_name(file)), std::vector<std::shared_ptr<tal::Action>>{ok}));

                break;
            }
            case tal::Started::terminal: consoled(done.command, file); break;
        }

        co_return;
    } catch (const tal::Cancelled&) {
        co_return;
    } catch (const std::exception& failed) {
        trouble = failed.what();
    }

    refused(file, trouble);
}

// The window saying that `file` did not open, and `why`.
void Screen::refused(const tal::Path& file, const std::string& why) {
    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(said::title(), said::forms::unopened(shown_name(file), why), std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)shown(told_on);
}

// Ctrl+F: the line of the filter in the view of the active folder card (not this computer), with
// the options of the filter used last (`FolderView::filtering`).
void Screen::filtered() {
    Pane* pane = workspace_->active();
    auto* view = pane != nullptr ? dynamic_cast<FolderView*>(pane->view()) : nullptr;

    if (view == nullptr || view->folder().computer()) return;

    view->filtering(options_->filtering(), switch_keys_);
}

// The keys of the commands and of the filter's switches checked once they are given out: a key of
// the person's that does not read as one, and one of theirs that another command (another switch)
// has already, give way to the built-in one, which the settings keep from now on; a notice at the
// start names them.
void Screen::keys_checked() {
    std::vector<std::string> passed;

    const auto flawed = [this, &passed](std::string_view id) {
        if (!options_->key_flawed(id)) return;

        const std::string road = "keys." + std::string{id};

        passed.push_back(said::settings::flawed(std::string{id}, options_->settings().get(tal::Setting<std::string>{road})));
        options_->key_reset(id);
    };

    for (const std::string& id : commands_.ids()) flawed(id);

    for (const std::string_view id : switch_ids) flawed(id);

    // Among `ids`, whose actions (or keys) `key_of` gives, one of the person's keys that an earlier
    // command has goes back to the built-in one, which `give` sets.
    const auto clashing = [this, &passed](const std::vector<std::string>& ids, auto key_of, auto give) {
        for (std::size_t at = 0; at < ids.size(); ++at) {
            const std::optional<tal::Key> mine = key_of(at);

            if (!mine || !options_->key_changed(ids[at])) continue;

            for (std::size_t other = 0; other < ids.size(); ++other) {
                const std::optional<tal::Key> theirs = key_of(other);

                if (other == at || !theirs || !tal::alike(*theirs, *mine)) continue;

                passed.push_back(said::settings::taken(ids[at], ids[other], tal::to_string(*mine)));
                give(at, options_->builtin_key(ids[at]));
                options_->key_reset(ids[at]);

                break;
            }
        }
    };

    const std::vector<std::string> ids = commands_.ids();

    clashing(ids, [this, &ids](std::size_t at) { return commands_.find(ids[at])->key(); }, [this, &ids](std::size_t at, std::optional<tal::Key> key) { commands_.find(ids[at])->key(key); });

    const std::vector<std::string> switches{switch_ids.begin(), switch_ids.end()};

    for (std::size_t at = 0; at < switches.size(); ++at) switch_keys_[at] = options_->key(switches[at]);

    clashing(switches, [this](std::size_t at) { return switch_keys_[at]; }, [this](std::size_t at, std::optional<tal::Key> key) { switch_keys_[at] = key; });

    if (passed.empty()) return;

    std::string joined;

    for (const std::string& one : passed) joined += (joined.empty() ? "" : ", ") + one;

    notices_.push_back(said::settings::keys(joined));
}

// The commands whose keys the options show: those of the main menu in its order, then the others
// as they were added, then the switches of the filter's line.
void Screen::catalogued() {
    std::vector<KeyEntry> made;
    std::vector<std::string> ids = menu_->ids();

    for (const std::string& id : commands_.ids())
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);

    for (const std::string& id : ids) made.push_back(KeyEntry{id, commands_.find(id)->text(), false});

    const std::array<std::string, 6> names{said::options::switching::mask(), said::options::switching::pattern(), said::options::switching::cased(),
                                           said::options::switching::unmarked(), said::options::switching::inverted(), said::options::switching::folders()};

    for (std::size_t at = 0; at < switch_ids.size(); ++at) made.push_back(KeyEntry{std::string{switch_ids[at]}, names[at], true});

    options_->catalogue(std::move(made));
}

// The options changed: every command takes its key, the switches of the filter theirs, the bars
// show them, and the journal keeps as many changes as they say.
void Screen::applied() {
    for (const std::string& id : commands_.ids()) commands_.find(id)->key(options_->key(id));

    for (std::size_t at = 0; at < switch_ids.size(); ++at) switch_keys_[at] = options_->key(switch_ids[at]);

    const std::optional<tal::Key> menu = commands_.find("menu")->key();

    menu_key_->text = menu ? " " + tal::to_string(*menu) : std::string{};
    top_->shortcut(commands_.find("layouts")->key());
    journal_->most(static_cast<std::size_t>(options_->journal_most()));
    showed();
    skinned();

    for (Card* one : workspace_->cards())
        if (auto* tree = dynamic_cast<TreeCard*>(one); tree != nullptr && tree->places().favourites() != options_->favourites()) tree->favourites(options_->favourites());

    if (options_->language() != spoken_) {
        spoken_ = options_->language();
        works_.run(respoken());
    }
}

// Every folder card shows its entries as the options say (`FolderCard::listing`), asks the sources
// they turn on, in their order (`consulted`), and asks for logins in the window they choose.
void Screen::showed() {
    const Listing how = options_->listing();
    const std::vector<std::shared_ptr<Source>> sources = consulted(false);
    const std::vector<std::shared_ptr<Source>> music = consulted(true);

    for (Card* one : workspace_->cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) {
            folder->listing(how);
            folder->reading(Reads{options_->reads(false), options_->reads(true)});
            folder->consult(sources);
            folder->login(options_->login());
            folder->spare(spared_);
        } else if (auto* album = dynamic_cast<AlbumCard*>(one)) {
            album->consult(music);
        }
}

// The sources of films (or of `music`) the options turn on, in their order, the first the most
// trusted; a source twa cannot ask (IMDb gives files, not answers) is passed.
std::vector<std::shared_ptr<Source>> Screen::consulted(bool music) const {
    std::vector<std::shared_ptr<Source>> made;

    for (const SourceOption& one : options_->sources()) {
        if (!one.on) continue;

        const auto found = std::find_if(every_source_.begin(), every_source_.end(), [&one](const std::shared_ptr<Source>& source) { return source->id() == one.id; });

        if (found != every_source_.end() && (*found)->music() == music) made.push_back(*found);
    }

    return made;
}

// The skin to be seen (`Options::shown_skin`) on the screen: its sheet, unless it is there already.
void Screen::skinned() {
    tal::Document* in = document();
    const Skin& skin = options_->shown_skin();

    if (in == nullptr || skin.name == skin_shown_) return;

    skin_shown_ = skin.name;
    in->sheet(skin.sheet);
}

// Speaks the language chosen, with the languages the options offer, and puts every text of the
// screen in it (`reworded`). A choice made, or languages read anew (`again_`), while the dictionary
// is read is spoken after it, by the same task, so that the last one stands.
tal::Task<void> Screen::respoken() {
    if (speaking_) co_return;

    speaking_ = true;

    std::string wanted;

    do {
        wanted = spoken_;
        again_ = false;

        tal::Task<void> speaking = spoken(wanted, options_->translations_held());

        co_await std::move(speaking);
    } while (wanted != spoken_ || again_);

    speaking_ = false;
    reworded();
}

// Every text of the screen in the language spoken now: the commands' texts, the main menu and the
// palette made again (the letters of the menu given anew), the keys of the options, the panes
// (`Workspace::respoken`), the bar over them, the summary at the foot and the state of the menu.
void Screen::reworded() {
    for (const auto& [id, text] : wording_) commands_.find(id)->text(text());

    tal::Node& over = *menubar_->parent();
    std::size_t at = 0;

    for (tal::Node& one : over.children()) {
        if (&one == menubar_) break;

        ++at;
    }

    menu_.reset();
    (void)over.children().remove(*menubar_);
    menubar_ = &static_cast<tal::MenuBar&>(over.children().insert(at, std::make_shared<tal::MenuBar>()));
    menubar_->folded = said::top::menu();
    menubar_->share(tal::Share{1, 0});
    menu_ = std::make_unique<MainMenu>(*menubar_, commands_);
    palette_ = std::make_shared<tal::Palette>(commands_.all(), said::palette());
    catalogued();
    workspace_->respoken();
    top_->respoken();
    summed();
    refreshed();
}

// Writes the settings after a change; a file that cannot be written (or one a newer twa wrote)
// stays as it is.
tal::Task<void> Screen::kept_settings() {
    try {
        co_await options_->settings().write();
    } catch (const std::exception&) {
    }
}

// An option asked to be changed in the card of the options: a new key for a command or a switch,
// or another program for a rule.
void Screen::asked_option(const OptionAsked& what) {
    const tal::Path folder = texts_folder(*options_);

    switch (what.what) {
        case OptionAsked::What::key: recording(what.id); break;
        case OptionAsked::What::rule: works_.run(reruled(what.id)); break;
        case OptionAsked::What::sample:
            if (!folder.empty()) works_.run(sampled(folder));

            break;
        case OptionAsked::What::fill:
            if (!folder.empty()) works_.run(completed(folder, what.id));

            break;
        case OptionAsked::What::secret: keying(); break;
    }
}

// The window of the key of TMDB: a key given is checked with TMDB, then goes to the system's store
// (`tal::Secrets`) and the window closes, the options showing it kept; one TMDB or the store
// refuses keeps the window open, saying why. "Forget the key" takes it out of the store.
void Screen::keying() {
    const std::string store{tal::Port<tal::Secrets>{}->store()};
    auto form = std::make_shared<KeyForm>(store == "file" ? said::sources::file_named() : store);
    const std::weak_ptr<KeyForm> held = form;

    hooks_.add(form->on<KeyGiven>([this, held](KeyGiven& what) {
        works_.run(keyed(held, std::move(what.key), what.checked));
        tal::crypto::wiped(what.key);
    }));
    hooks_.add(form->on<KeyForgotten>([this, held](KeyForgotten&) { works_.run(keyed(held, std::nullopt, false)); }));

    if (shown(form) != nullptr) form->focused();
}

// Keeps `key` as the key of TMDB in the system's store, `checked` with TMDB first (the
// authentication of its API), or forgets it without one; the window `form` closes once that went,
// or says why it did not: TMDB refusing the key (nothing kept), or not reached (the key may be
// saved without checking).
tal::Task<void> Screen::keyed(std::weak_ptr<KeyForm> form, std::optional<std::string> key, bool checked) {
    std::string trouble;

    if (key && checked) {
        tal::net::Response answer;
        std::string unreached;

        try {
            answer = co_await tal::Port<Web>{}->fetched(TmdbSource::checking(*key));
        } catch (const tal::Trouble& why) {
            unreached = why.what();
        }

        if (unreached.empty() && answer.status != 200 && answer.status != 401 && answer.status != 403) unreached = "HTTP " + std::to_string(answer.status);

        const std::shared_ptr<KeyForm> window = form.lock();

        if (!unreached.empty() || answer.status == 401 || answer.status == 403) {
            if (window != nullptr && !unreached.empty()) window->unreached(said::sources::key_unreached(unreached));
            else if (window != nullptr) window->refused(said::sources::key_refused(std::to_string(answer.status), refusal_of(answer)));

            tal::crypto::wiped(*key);

            co_return;
        }
    }

    try {
        if (key) co_await tal::Port<tal::Secrets>{}->write(std::string{tmdb_secret}, std::move(*key));
        else co_await tal::Port<tal::Secrets>{}->remove(std::string{tmdb_secret});
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (key) tal::crypto::wiped(*key);

    const std::shared_ptr<KeyForm> window = form.lock();

    if (!trouble.empty()) {
        if (window != nullptr) window->refused(said::sources::unsaved(trouble));

        co_return;
    }

    if (window != nullptr) window->close();

    options_->touched();
}

// What TMDB says of a key it refuses in `answer` (its "status_message"), or nothing.
std::string Screen::refusal_of(const tal::net::Response& answer) {
    try {
        const tal::json::Value said = tal::json::parsed(tal::text::of(answer.body));
        const tal::json::Value* message = said.find("status_message");

        if (message != nullptr && message->kind() == tal::json::Kind::string) return message->string();
    } catch (const tal::Trouble&) {
    }

    return {};
}

// Reads the person's languages in `folder` (at once when `first`), then again whenever the folder
// changes (`reread`); while there is no folder yet, the one it would be in is watched until it is
// made. A disk that cannot watch, or a folder of settings that is not there, leaves the languages
// read once.
tal::Task<void> Screen::translated(tal::Path folder, bool first) {
    if (first) {
        tal::Task<void> reading = reread(folder);

        co_await std::move(reading);
    }

    while (true) {
        bool there = true;

        try {
            tal::Task<tal::fs::Entry> looking = files_->look(folder);

            (void)co_await std::move(looking);
        } catch (const tal::Trouble&) {
            there = false;
        }

        tal::fs::Watch watch;

        try {
            watch = files_->watch(there ? folder : folder.parent());
        } catch (const tal::Trouble&) {
            co_return;
        }

        if (!watch.held()) co_return;

        texts_watched_ = true;

        while (true) {
            const std::vector<tal::fs::Change> changes = co_await watch.next();

            if (changes.empty()) {
                texts_watched_ = false;

                co_return;
            }

            if (!there && std::none_of(changes.begin(), changes.end(), [&folder](const tal::fs::Change& one) { return one.where.same(folder) || one.where.within(folder); })) continue;

            tal::Task<void> reading = reread(folder);

            co_await std::move(reading);

            if (!there) break;
        }
    }
}

// Reads the person's languages in `folder` anew; when they changed, the options offer them and the
// language chosen is spoken again with them.
tal::Task<void> Screen::reread(tal::Path folder) {
    auto fresh = std::make_shared<Translations>();
    tal::Task<void> reading = fresh->read(files_, folder);

    co_await std::move(reading);

    if (*fresh == options_->translations()) co_return;

    options_->translations(std::move(fresh));
    again_ = true;
    works_.run(respoken());
}

// "Save the template": English to translate, written as `template_file` in `folder` (made when it
// is not there, and twa's folder of settings that holds it too), and a window that says where, or
// why not; the folder is watched from then on when it was not yet (`translated`).
tal::Task<void> Screen::sampled(tal::Path folder) {
    const tal::Path file = folder / template_file;

    try {
        for (const tal::Path& one : {folder.parent(), folder}) {
            bool there = true;

            try {
                tal::Task<tal::fs::Entry> looking = files_->look(one);

                (void)co_await std::move(looking);
            } catch (const tal::Trouble&) {
                there = false;
            }

            if (there) continue;

            tal::Task<void> making = files_->make(one);

            co_await std::move(making);
        }

        tal::Task<void> writing = files_->write(file, tal::bytes(template_text()));

        co_await std::move(writing);
    } catch (const tal::Trouble& why) {
        said_back(said::options::unwritten(file.text(), why.what()));

        co_return;
    }

    said_back(said::options::sampled(file.text()));

    if (!texts_watched_) works_.run(translated(folder, true));
}

// "Fill in missing": the file of the person's language `code` in `folder` with the texts it lacks
// in English (`Translations::filled`), and a window that says how many, that none were missing, or
// why it could not be written; nothing for a language not their own.
tal::Task<void> Screen::completed(tal::Path folder, std::string code) {
    const Translation* one = options_->translations().find(code);
    std::size_t added = 0;
    const std::optional<std::string> text = one != nullptr ? options_->translations().filled(code, added) : std::nullopt;

    if (!text) co_return;

    const std::string name = one->file;

    if (added == 0) {
        said_back(said::options::full(name));

        co_return;
    }

    try {
        const tal::Path file = folder / name;
        tal::Task<void> writing = files_->write(file, tal::bytes(*text));

        co_await std::move(writing);
    } catch (const tal::Trouble& why) {
        said_back(said::options::unwritten(name, why.what()));

        co_return;
    }

    said_back(said::options::filled(added, std::to_string(added), name));
}

// A window of the options that says `text`, with OK.
void Screen::said_back(std::string text) {
    auto ok = std::make_shared<tal::Action>("OK");

    (void)shown(std::make_shared<tal::Message>(said::options::title(), std::move(text), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// The window that records a new key for `id`, which knows who has which key in its scope (the
// commands, or the switches of the filter's line). Assigning a key another one has takes it from
// that one; the built-in key, when another one has it now, too.
void Screen::recording(const std::string& id) {
    const std::vector<KeyEntry>& all = options_->catalogue();
    const auto found = std::find_if(all.begin(), all.end(), [&id](const KeyEntry& one) { return one.id == id; });

    if (found == all.end()) return;

    std::vector<Holder> holders;

    for (const KeyEntry& one : all)
        if (one.line == found->line && one.id != id)
            if (const std::optional<tal::Key> key = options_->key(one.id)) holders.push_back(Holder{*key, one.id, one.text});

    auto form = std::make_shared<RecordForm>(found->text, options_->key(id), options_->builtin_key(id), holders);

    hooks_.add(form->on<ShortcutChosen>([this, id, holders](ShortcutChosen& what) {
        std::optional<tal::Key> key = what.key;

        if (what.way == ShortcutChosen::Way::builtin) key = options_->builtin_key(id);

        if (what.way != ShortcutChosen::Way::none && key)
            for (const Holder& one : holders)
                if (tal::alike(one.key, *key)) options_->key(one.id, std::nullopt);

        options_->key(id, key);
    }));

    (void)shown(form);
}

// Another program for the rule of `extension`: "Open with" for files of it, the programs the
// system has for them, then "Other program…"; the one taken becomes the rule.
tal::Task<void> Screen::reruled(std::string extension) {
    std::vector<tal::Application> programs;

    try {
        programs = co_await desktop_->applications_for("." + extension);
    } catch (const std::exception&) {
        programs.clear();
    }

    auto form = std::make_shared<OpenWithForm>("*." + extension, std::string{}, std::move(programs), false);

    hooks_.add(form->on<ProgramChosen>([this, extension](ProgramChosen& what) { options_->rule(extension, Rule{what.program.name, what.program.id, {}}); }));
    hooks_.add(form->on<ProgramNamed>([this, extension](ProgramNamed&) {
        browsing(files_, home_, false, [this, extension](tal::Path program) { options_->rule(extension, Rule{std::string{program.name()}, {}, std::string{program.stored()}}); }, Browsing::program);
    }));

    (void)shown(form);
}

// "About": the card of the program in the active pane (`AboutCard`), or the one there is, picked.
void Screen::about() {
    Pane* pane = workspace_->active();

    if (pane == nullptr) return;

    for (Card* one : workspace_->cards())
        if (dynamic_cast<AboutCard*>(one) != nullptr) {
            workspace_->pick(*one);

            return;
        }

    (void)workspace_->add(std::make_shared<AboutCard>(clipboard_, options_->settings().where()), *pane);
}

// The whole text of the licence `which` in a card of the active pane.
void Screen::licenced(Licence which) {
    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<LicenceCard>(which), *pane);
}

// The commands as things stand, before anything can run one (a key, a press, the palette, the
// menu): a command that would do nothing now is disabled, and with it its position in the menu,
// while the palette leaves it out and its key goes on to what lies under it; in the menu the
// sorting of the active folder card, hidden files while they show and the active pane checked.
void Screen::refreshed() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;
    const bool file = entry && entry->type != tal::fs::Type::folder && !(entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder);
    const Pane* active = workspace_->active();
    const auto* following = active != nullptr ? dynamic_cast<const Following*>(active->card()) : nullptr;
    const std::vector<Pane*> panes = workspace_->panes();
    const auto& all = operations_->all();
    const auto enable = [this](std::string_view id, bool on) { commands_.find(id)->enable(on); };

    enable("open", entry.has_value());
    enable("open-with", file);
    enable("folder-back", card != nullptr && !card->behind().empty());
    enable("folder-forward", card != nullptr && !card->ahead().empty());
    enable("paste", tree_card() != nullptr ? tree_card()->place().has_value() : card != nullptr && !card->computer());
    enable("select-none", card != nullptr && !card->marks().empty());
    enable("unfollow", following != nullptr && !following->source_id().empty());
    enable("queue-clear", std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& one) { return one->finished(); }));
    enable("card-close", active != nullptr && active->card() != nullptr);
    enable("library-options", shelved());
    enable("library-tidy", tidiable());
    enable("library-history", shelved());
    enable("library-duplicates", shelved());
    enable("library-print", shelved());
    const auto* info_active = dynamic_cast<const InfoCard*>(active != nullptr ? active->card() : nullptr);
    const auto* album_active = dynamic_cast<const AlbumCard*>(active != nullptr ? active->card() : nullptr);

    enable("library-poster", shelved() || (info_active != nullptr && info_active->item().has_value()) || (album_active != nullptr && album_active->folder().has_value()));
    menu_->check("hidden", options_->listing().hidden);

    for (const auto& [id, by] : {std::pair{"sort-name", Order::name}, std::pair{"sort-size", Order::size}, std::pair{"sort-modified", Order::modified}}) {
        enable(id, card != nullptr && !card->computer());

        const bool on = card != nullptr && card->sorting().by == by;

        menu_->check(id, on, on ? (card->sorting().down ? "↓" : "↑") : "");
    }

    for (std::size_t number = 1; number <= 9; ++number) {
        const std::string id = "pane-" + std::to_string(number);

        enable(id, number <= panes.size());
        menu_->check(id, number <= panes.size() && panes[number - 1] == active);
    }
}

// Shift+Enter ("Open with…") on the entry under the cursor of the active folder card, when it is
// no folder (`offered`).
void Screen::opened_with() {
    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : std::nullopt;

    if (!entry || entry->type == tal::fs::Type::folder || (entry->type == tal::fs::Type::link && entry->reach == tal::fs::Type::folder)) return;

    works_.run(offered(entry->where));
}

// The window "Open with" for `file`: the programs the system has for it (none when it cannot say),
// "Other program…", on Windows the system's own window. A program chosen opens the file
// (`tal::Desktop::open_with`); "Other program…" lets a program be chosen in the window of the
// folders (`tal::Desktop::open_by`); the system's window chooses by itself. With the box ticked
// the program becomes the rule of twa for the file's extension.
tal::Task<void> Screen::offered(tal::Path file) {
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

        works_.run(opened(file, desktop_->open_with(file, what.program)));
    }));
    hooks_.add(form->on<ProgramNamed>([this, file, extension](ProgramNamed& what) {
        browsing(files_, file.parent(), false, [this, file, extension, always = what.always](tal::Path program) {
            if (always) options_->rule(extension, Rule{std::string{program.name()}, {}, std::string{program.stored()}});

            works_.run(opened(file, desktop_->open_by(file, program)));
        }, Browsing::program);
    }));
    hooks_.add(form->on<SystemChosen>([this, file](SystemChosen&) { works_.run(opened(file, desktop_->chosen(file))); }));

    (void)shown(form);
}

// Closing `card`, whose program still runs: a window asks whether to end it, Back standing first;
// End ends it with its card.
void Screen::held(Card& card) {
    auto end = std::make_shared<tal::Action>(said::forms::end());
    auto back = std::make_shared<tal::Action>(said::forms::back());
    auto asking = std::make_shared<tal::Message>(said::forms::busy_title(), said::forms::busy(card.title()), std::vector<std::shared_ptr<tal::Action>>{end, back});
    const std::weak_ptr<Card> kept_card = card.weak_from_this();

    hooks_.add(end->on<tal::Run>([this, kept_card](tal::Run&) {
        if (const std::shared_ptr<Card> held_card = kept_card.lock(); held_card != nullptr) (void)workspace_->close(*held_card, true);
    }));

    if (shown(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *back)) hooks_.add(standing(*asking, *kept));
}

// The cards of the layout that follow others follow them again, by their ids; one whose card is
// gone follows nothing. A tree leads again the folder card it led, open down to its folder. The
// cards of the queue show the queue of the screen.
void Screen::linked() {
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

    workspace_->arrowed();
}

// The entries the commands on files take from the active folder card: the marked ones, or else the
// one under the cursor (never the way up); from a tree, the folder under its cursor; none without
// either.
std::vector<tal::fs::Entry> Screen::chosen() const {
    if (const TreeCard* tree = tree_card()) return tree->entry() ? std::vector<tal::fs::Entry>{*tree->entry()} : std::vector<tal::fs::Entry>{};

    FolderCard* card = folder_card();

    if (card == nullptr) return {};

    std::vector<tal::fs::Entry> made = card->marked();

    if (made.empty())
        if (const std::optional<tal::fs::Entry> under = card->current()) made.push_back(*under);

    return made;
}

// The folders a copy or a move from `from` may go to, each once and never its own nor this
// computer: those shown in the panes (the latest active first), marked with the number of the
// pane; those of the other cards, unmarked; then the earlier targets, marked ↶.
std::vector<Offer> Screen::offered(const FolderCard& from) const {
    std::vector<Offer> made;

    const auto add = [&made, &from](std::string mark, const std::string& one) {
        const bool taken = std::any_of(made.begin(), made.end(), [&one](const Offer& offer) { return offer.path == one; });

        if (!one.empty() && one != from.folder().text() && !taken) made.push_back(Offer{std::move(mark), one});
    };

    for (Pane* pane : workspace_->recent())
        if (const auto* shown = dynamic_cast<const FolderCard*>(pane->card()); shown != nullptr && shown->files().shared() == from.files().shared()) add(std::to_string(pane->number()), shown->folder().text());

    for (const Card* one : workspace_->cards())
        if (const auto* other = dynamic_cast<const FolderCard*>(one); other != nullptr && other->files().shared() == from.files().shared()) add(" ", other->folder().text());

    for (auto earlier = targets_.rbegin(); earlier != targets_.rend(); ++earlier) add("↶", *earlier);

    return made;
}

// "Copy to…" or "Move to…" (`kind`) for the entries chosen: the window of the target, and the
// operation once it is given. "Browse…" there opens the window of the folders (this computer not a
// target), and a click on a pane beside the window gives the pane's folder (`pointed`).
void Screen::destined(Operation::Kind kind) {
    FolderCard* card = folder_card();
    std::vector<tal::fs::Entry> entries = chosen();

    if (card == nullptr || entries.empty()) return;

    const tal::Port<tal::fs::Files> files = card->files();
    auto form = std::make_shared<DestinationForm>(kind, entries, files, offered(*card), [this, kind, files, entries](tal::Path to) {
        works_.run(aimed(kind, files, entries, std::move(to)));
    });
    const std::weak_ptr<DestinationForm> held = form;

    hooks_.add(form->on<BrowseAsked>([this, files, held](BrowseAsked& what) {
        browsing(files, what.folder, false, [held](tal::Path folder) {
            if (const std::shared_ptr<DestinationForm> asking = held.lock()) asking->browsed(folder);
        });
    }));
    hooks_.add(form->on<OutsideClicked>([this, held](OutsideClicked& what) {
        if (const std::shared_ptr<DestinationForm> asking = held.lock()) pointed(*asking, what.screen);
    }));

    if (shown(form) != nullptr) form->focused();
}

// Puts the copy or move (`kind`) of `entries` into `to` in the queue, keeping `to` among the
// earlier targets. A folder that is not there is made first when the person says so.
tal::Task<void> Screen::aimed(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to) {
    bool there = true;

    try {
        tal::Task<tal::fs::Entry> looking = files->look(to);

        (void)co_await std::move(looking);
    } catch (const tal::Trouble&) {
        there = false;
    }

    const auto queued_now = [this, kind, files, entries, to] {
        std::erase(targets_, to.text());
        targets_.push_back(to.text());
        works_.run(arriving(kind, files, entries, to));
    };

    if (there) {
        queued_now();

        co_return;
    }

    auto make = std::make_shared<tal::Action>(said::forms::create());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::folder_new(), said::forms::missing(to.text()), std::vector<std::shared_ptr<tal::Action>>{make, cancel});

    hooks_.add(make->on<tal::Run>([this, files, to, queued_now](tal::Run&) {
        works_.run([](tal::Port<tal::fs::Files> on, tal::Path folder, std::function<void()> then) -> tal::Task<void> {
            try {
                tal::Task<void> making = on->make(folder);

                co_await std::move(making);
            } catch (const tal::Trouble&) {
                co_return;
            }

            then();
        }(files, to, queued_now));
    }));
    (void)shown(asking);
}

// Del in this computer on a place of the network kept (a share or a server): a short question, then
// the place is forgotten and the journal notes it (Ctrl+Z keeps it again). Only the entry goes: the
// share, its files and the system's connection stay. A place the system lists by itself is not
// kept and is not forgotten.
void Screen::forgetting(const FolderCard& card) {
    const std::optional<Place> place = card.place(card.cursor());

    if (!place || (place->kind != Place::Kind::share && place->kind != Place::Kind::server)) return;

    forgetting(place->share);
}

// The place `share` forgotten, after a short question, when it is kept: only the entry goes, the
// journal notes it (Ctrl+Z keeps it again).
void Screen::forgetting(const tal::fs::Share& share) {
    if (!workspace_->places().holds(share)) return;

    const std::string address = tal::fs::written(share);
    auto forget = std::make_shared<tal::Action>(said::network::forget());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::network::forget_title(address), said::network::forget_said(), std::vector<std::shared_ptr<tal::Action>>{forget, cancel});

    hooks_.add(forget->on<tal::Run>([this, share, address](tal::Run&) {
        if (!workspace_->places().remove(share)) return;

        journal_->forgot(address);
        placed_anew();
    }));
    (void)shown(asking);
}

// A login asked for by `card` for `share`: twa's window (`LoginForm`), whose login the card
// connects with (`FolderCard::log_in`), the window closing once it went or saying why it was
// refused, and giving up the share when it closes otherwise; a system with no window of its own
// (`system`) lets gio ask in a console card instead (`gio_login`).
void Screen::logging_in(FolderCard& card, const tal::fs::Share& share, bool system) {
    if (system) {
        gio_login(card, share);

        return;
    }

    auto form = std::make_shared<LoginForm>(tal::fs::written(share), share.server, share.user, tal::fs::keeps_logins());
    const std::weak_ptr<LoginForm> held = form;
    const std::weak_ptr<FolderCard> asking = std::static_pointer_cast<FolderCard>(card.shared_from_this());

    hooks_.add(form->on<LoginGiven>([asking](LoginGiven& what) {
        if (const std::shared_ptr<FolderCard> one = asking.lock()) one->log_in(std::move(what.user), std::move(what.password), what.remember);

        tal::crypto::wiped(what.password);
    }));
    hooks_.add(form->on<tal::Closed>([asking](tal::Closed&) {
        if (const std::shared_ptr<FolderCard> one = asking.lock(); one != nullptr && one->reaching().stage == Reaching::Stage::asking) one->unreached();
    }));
    hooks_.add(card.on<LoginAnswered>([held](LoginAnswered& what) {
        const std::shared_ptr<LoginForm> window = held.lock();

        if (window == nullptr) return;

        if (what.refused.empty()) window->close();
        else window->refused(what.refused);
    }));

    if (shown(form) != nullptr) form->focused();
}

// Another login of `share` for `card` where the system has no window of its own (gio on Linux):
// `gio mount` in a console card beside it, where gio asks for the name and the password itself and
// twa sees neither; once gio ends, the card reaches the share again (which goes, or says why not)
// and a console that mounted it closes.
void Screen::gio_login(FolderCard& card, const tal::fs::Share& share) {
    Pane* from = workspace_->pane_of(card);

    if (from == nullptr) return;

    tal::Command command;

    command.program = tal::Path{"gio"};
    command.arguments = {"mount", "smb://" + share.server + "/" + share.name};

    auto made = std::make_shared<ConsoleCard>(command, said::network::gio(tal::fs::written(share)), processes_, clipboard_);
    const std::weak_ptr<ConsoleCard> console = made;
    const std::weak_ptr<FolderCard> asking = std::static_pointer_cast<FolderCard>(card.shared_from_this());
    tal::fs::Share wanted = share;

    wanted.rest.clear();
    hooks_.add(made->on<Restated>([this, console, asking, wanted](Restated&) {
        const std::shared_ptr<ConsoleCard> one = console.lock();

        if (one != nullptr && one->exit()) works_.run(gio_ended(console, asking, wanted));
    }));
    (void)workspace_->add(made, *from);
    made->run();
}

// After gio ended in the console card `console`, once its card told it (not while it tells): the
// folder card `asking` reaches `share` again and is shown, and a console whose gio mounted it
// closes.
tal::Task<void> Screen::gio_ended(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderCard> asking, tal::fs::Share share) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<ConsoleCard> one = console.lock();
    const std::shared_ptr<FolderCard> folder = asking.lock();

    if (one == nullptr || !one->exit()) co_return;

    const bool mounted = one->exit()->ended == tal::Exit::Ended::normal && one->exit()->code == 0;

    if (folder != nullptr) {
        folder->reach(share);

        if (Pane* there = workspace_->pane_of(*folder)) there->show(*folder);
    }

    if (mounted) (void)workspace_->close(*one);
}

// The places kept changed: every folder card of this computer and every card of the options shows
// them anew.
void Screen::placed_anew() {
    for (Card* one : workspace_->cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->computer()) folder->refresh();

        if (auto* options = dynamic_cast<OptionsCard*>(one)) options->kept(workspace_->places().all());
    }
}

// Del (or, with `erase`, Shift+Del) for the entries chosen: into the trash, or for good, at once
// or, as the options say, after a confirmation that says what and how much (for good in the class
// "error"), Cancel standing first. Where there is no trash, the operation skips or erases unasked
// when the options say so.
void Screen::discarded(bool erase) {
    FolderCard* card = folder_card();
    const TreeCard* tree = tree_card();

    if (card != nullptr && card->computer()) {
        forgetting(*card);

        return;
    }

    std::vector<tal::fs::Entry> entries = chosen();

    if ((card == nullptr && tree == nullptr) || entries.empty()) return;

    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const Trashless trashless = options_->trashless();
    const auto discarding = [this, files, erase, trashless](std::vector<tal::fs::Entry> which) {
        const std::shared_ptr<Operation> made = operations_->add(erase ? Operation::Kind::erase : Operation::Kind::trash, files, std::move(which));

        if (trashless != Trashless::ask) made->answered(Question::Concern::trashless, trashless == Trashless::skip ? Answer::skip : Answer::erase);
    };

    if (!(erase ? options_->erase_asks() : options_->trash_asks())) {
        discarding(std::move(entries));

        return;
    }

    auto remove = std::make_shared<tal::Action>(erase ? said::forms::remove() : said::forms::trash());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const std::string text = erase ? chosen_said(entries) + "\n" + said::forms::erase_said() : chosen_said(entries);
    auto asking = std::make_shared<tal::Message>(erase ? said::forms::erase_title() : said::forms::trash_title(), text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    if (erase) asking->add_class("error");

    hooks_.add(remove->on<tal::Run>([discarding, entries](tal::Run&) { discarding(entries); }));

    if (shown(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *cancel)) hooks_.add(standing(*asking, *kept));
}

// F2: the window naming the entry under the cursor (of a folder card, or the folder of a tree)
// anew, the cursor before its extension.
void Screen::renamed() {
    FolderCard* card = folder_card();
    TreeCard* tree = tree_card();
    const std::optional<tal::fs::Entry> entry = card != nullptr ? card->current() : tree != nullptr ? tree->entry() : std::nullopt;

    if (entry == std::nullopt) return;

    const tal::Path from = entry->where;
    const std::string name{from.name()};
    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const std::weak_ptr<Card> seen = card != nullptr ? card->weak_from_this() : tree->weak_from_this();
    auto form = std::make_shared<NameForm>(said::forms::rename(), said::forms::change(), name, [this, files, seen, from](NameForm& asking, std::string chosen_name) {
        works_.run(named(std::static_pointer_cast<NameForm>(asking.shared_from_this()), files, seen, from, from.parent() / chosen_name));
    });
    const std::size_t dot = entry->type == tal::fs::Type::folder ? std::string::npos : name.rfind('.');

    form->field().cursor = dot != std::string::npos && dot > 0 ? dot : name.size();

    if (shown(form) != nullptr) form->focused();
}

// Ctrl+N: the window naming a new folder in the folder of the active folder card, or of the row
// under the cursor of a tree; nothing in this computer.
void Screen::created() {
    FolderCard* card = folder_card();
    TreeCard* tree = tree_card();
    const std::optional<tal::Path> place = tree != nullptr ? tree->place() : std::nullopt;

    if ((card == nullptr || card->computer()) && !place) return;

    const tal::Path folder = card != nullptr ? card->folder() : *place;
    const tal::Port<tal::fs::Files> files = card != nullptr ? card->files() : tree->files();
    const std::weak_ptr<Card> seen = card != nullptr ? card->weak_from_this() : tree->weak_from_this();
    auto form = std::make_shared<NameForm>(said::forms::folder_new(), said::forms::create(), said::forms::folder_named(), [this, files, seen, folder](NameForm& asking, std::string chosen_name) {
        works_.run(named(std::static_pointer_cast<NameForm>(asking.shared_from_this()), files, seen, std::nullopt, folder / chosen_name));
    });

    if (shown(form) != nullptr) form->focused();
}

// The window of a name (`form`) asked to rename `from` to `to` (or, without `from`, to make the
// folder `to`) through `files`: done, the window closes; what stood in the way the window says,
// staying.
tal::Task<void> Screen::named(std::weak_ptr<NameForm> form, tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to) {
    tal::Task<std::string> naming = renaming(std::move(files), std::move(card), std::move(from), std::move(to));
    const std::string trouble = co_await std::move(naming);
    const std::shared_ptr<NameForm> window = form.lock();

    if (window == nullptr) co_return;

    if (!trouble.empty()) window->refused(trouble);
    else window->close();
}

// Renames `from` to `to` (or, without `from`, makes the folder `to`) through `files`, unless
// something else stands there. Done, the journal notes it (not a name left as it was) and the
// folder card `card` reads its folder again with the cursor on the new name. What stood in the
// way, or nothing when it was done. A tree `card` is read again, its cursor on the new folder.
tal::Task<std::string> Screen::renaming(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to) {
    std::string trouble;

    try {
        bool taken = false;

        try {
            tal::Task<tal::fs::Entry> looking = files->look(to);

            (void)co_await std::move(looking);
            taken = !from || !to.same(*from);
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::missing) throw;
        }

        if (taken) {
            trouble = said::forms::flaw::taken(std::string{to.name()});
        } else if (from) {
            tal::Task<void> moving = files->move(*from, to, tal::fs::Conflict::fail);

            co_await std::move(moving);
        } else {
            tal::Task<void> making = files->make(to);

            co_await std::move(making);
        }
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (!trouble.empty()) co_return trouble;

    if (from) {
        if (!to.same(*from)) journal_->noted(Journal::Act::rename, {Operation::Trace{Operation::Deed::moved, *from, to, {}, {}, {}}});
    } else {
        journal_->noted(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, to, {}, {}, {}}});
    }

    if (auto* folder = dynamic_cast<FolderCard*>(card.lock().get())) folder->refresh(std::string{to.name()});

    if (auto* tree = dynamic_cast<TreeCard*>(card.lock().get())) tree->reveal(to);

    co_return std::string{};
}

// A property asked of the Info card in the active pane (`what`): the name, the day of the last
// change or the rights given in its row set (a name taken, or one the disk refuses, goes back to
// the card, `InfoCard::refused`), an attribute turned on for every entry shown, or off when every
// one has it; or the properties picked (the one asked, without any) copied to the clipboard as
// text: a value alone, or several as "name: value" lines.
void Screen::propertied(const PropertyAsked& what) {
    Pane* pane = workspace_->active();
    auto* info = pane != nullptr ? dynamic_cast<InfoCard*>(pane->card()) : nullptr;

    if (info == nullptr || info->entries().empty()) return;

    const std::vector<tal::fs::Entry> entries = info->entries();
    const tal::Port<tal::fs::Files> files = info->files();
    const std::weak_ptr<InfoCard> held = std::static_pointer_cast<InfoCard>(info->shared_from_this());

    if (what.what == PropertyAsked::What::copy) {
        std::vector<Property> chosen;

        for (const Property& one : info->properties())
            if (info->picked().contains(one.field) || (info->picked().empty() && one.field == what.field)) chosen.push_back(one);

        std::string text;

        for (const Property& one : chosen) text += (text.empty() ? "" : "\n") + (chosen.size() == 1 ? one.value : one.label + ": " + one.value);

        if (text.empty()) return;

        works_.run([](tal::Port<tal::Clipboard> board, std::string text_copied) -> tal::Task<void> {
            tal::Task<bool> copying = board->copy(std::move(text_copied));

            (void)co_await std::move(copying);
        }(clipboard_, std::move(text)));

        return;
    }

    switch (what.field) {
        case Field::name: {
            if (entries.size() != 1 || what.what != PropertyAsked::What::set) return;

            FolderCard* source = info->source();
            const std::weak_ptr<Card> seen = source != nullptr ? source->weak_from_this() : std::weak_ptr<Card>{};

            works_.run([](Screen& screen, tal::Port<tal::fs::Files> port, std::weak_ptr<Card> card, tal::Path was, std::string name, std::weak_ptr<InfoCard> asked) -> tal::Task<void> {
                const tal::Path to = was.parent() / name;
                tal::Task<std::string> naming = screen.renaming(std::move(port), std::move(card), was, to);
                const std::string trouble = co_await std::move(naming);
                const std::shared_ptr<InfoCard> shown = asked.lock();

                if (shown == nullptr) co_return;

                if (!trouble.empty()) shown->refused(Field::name, name, trouble);
                else if (shown->source() == nullptr) shown->look(to);
            }(*this, files, seen, entries.front().where, what.text, held));

            return;
        }
        case Field::modified: {
            const std::optional<std::chrono::system_clock::time_point> when = stamped(what.text);

            if (what.what != PropertyAsked::What::set || !when) return;

            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries) changes.emplace_back(one.where, Alteration{std::nullopt, *when, std::nullopt});

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::rights: {
            unsigned given = 0;
            const auto [end, fault] = std::from_chars(what.text.data(), what.text.data() + what.text.size(), given, 8);

            if (what.what != PropertyAsked::What::set || fault != std::errc{} || end != what.text.data() + what.text.size() || given > 0777U) return;

            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries)
                changes.emplace_back(one.where, Alteration{std::nullopt, std::nullopt, static_cast<std::uint16_t>((one.rights.value_or(0) & ~0777U) | given)});

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::readonly:
        case Field::hidden:
        case Field::system: {
            if (what.what != PropertyAsked::What::toggle) return;

            const auto flag = [&what](tal::fs::Attributes& one) -> bool& { return what.field == Field::readonly ? one.readonly : what.field == Field::hidden ? one.hidden : one.system; };
            const bool every = std::all_of(entries.begin(), entries.end(), [&flag](tal::fs::Entry one) { return flag(one.attributes); });
            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (const tal::fs::Entry& one : entries) {
                tal::fs::Attributes made = one.attributes;

                flag(made) = !every;
                changes.emplace_back(one.where, Alteration{made, std::nullopt, std::nullopt});
            }

            works_.run(altered(held, files, std::move(changes)));

            return;
        }
        case Field::taken:
        case Field::caption:
        case Field::keywords:
        case Field::rating:
        case Field::author:
        case Field::copyright:
        case Field::orientation: {
            const std::vector<std::optional<tal::meta::Description>>& described = info->described();
            std::vector<std::pair<tal::Path, Alteration>> changes;

            for (std::size_t at = 0; at < entries.size() && at < described.size(); ++at) {
                if (!described[at] || !described[at]->photo) continue;

                const std::optional<PhotoMeta> meta = photo_asked(what, *described[at]);

                if (meta) changes.emplace_back(entries[at].where, Alteration{std::nullopt, std::nullopt, std::nullopt, *meta});
            }

            if (!changes.empty()) works_.run(altered(held, files, std::move(changes)));

            return;
        }
        default: return;
    }
}

// Alt+P, in an Info card following a folder card or in that folder card: the properties picked in
// the Info that change (the last change, the attributes, the rights, the fields of a photo)
// carried from the entry under the cursor of the folder card onto the others marked there
// (`carrying`). With nothing picked, or nothing to take them, a window that says how it goes.
void Screen::carried_over() {
    Pane* pane = workspace_->active();
    auto* info = pane != nullptr ? dynamic_cast<InfoCard*>(pane->card()) : nullptr;

    if (const FolderCard* card = folder_card(); info == nullptr && card != nullptr)
        for (Card* one : workspace_->cards())
            if (auto* following = dynamic_cast<InfoCard*>(one); following != nullptr && following->source() == card) info = following;

    FolderCard* source = info != nullptr ? info->source() : nullptr;
    const std::optional<tal::fs::Entry> from = source != nullptr ? source->current() : std::nullopt;
    std::vector<tal::fs::Entry> onto;

    if (source != nullptr && from)
        for (tal::fs::Entry& one : source->marked())
            if (!one.where.same(from->where)) onto.push_back(std::move(one));

    std::vector<Field> fields;

    if (info != nullptr && from) {
        for (const Field one : {Field::modified, Field::readonly, Field::hidden, Field::system, Field::rights})
            if (info->picked().contains(one) && (one != Field::rights || from->rights) && (one == Field::rights || one == Field::modified || !from->rights)) fields.push_back(one);

        for (const Field one : photo_fields)
            if (info->picked().contains(one)) fields.push_back(one);
    }

    if (fields.empty() || onto.empty()) {
        carried_none();

        return;
    }

    const std::size_t number = workspace_->pane_of(*source) != nullptr ? workspace_->pane_of(*source)->number() : 0;

    works_.run(carrying(std::static_pointer_cast<InfoCard>(info->shared_from_this()), info->files(), *from, std::move(onto), std::move(fields), number));
}

// The window that says how carrying goes, when there is nothing to carry or nothing to take it.
void Screen::carried_none() {
    auto ok = std::make_shared<tal::Action>("OK");

    (void)shown(std::make_shared<tal::Message>(said::info::title(), said::forms::carry_none(), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// Carries `fields` of `from` onto the entries `onto`, marked in the pane numbered `pane`, after a
// window that says what goes where, Carry and Cancel; one change in the journal. The fields of a
// photo are read from `from` first and carried only when it is a photo: each as it holds it, one
// it lacks cleared on the others.
tal::Task<void> Screen::carrying(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<Field> fields, std::size_t pane) {
    const auto photographic = [](Field one) { return std::find(photo_fields.begin(), photo_fields.end(), one) != photo_fields.end(); };
    std::optional<tal::meta::Description> model;

    if (std::any_of(fields.begin(), fields.end(), photographic)) {
        try {
            tal::Task<tal::meta::Description> reading = tal::meta::described(from.where, files);

            model = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }
    }

    if (!model || !model->photo) fields.erase(std::remove_if(fields.begin(), fields.end(), photographic), fields.end());

    if (fields.empty()) {
        carried_none();

        co_return;
    }

    const auto has = [&fields](Field one) { return std::find(fields.begin(), fields.end(), one) != fields.end(); };
    std::string text = said::forms::carry_said(onto.size(), std::to_string(onto.size()), std::to_string(pane)) + "\n";

    for (const Property& one : properties_of({from}, {model}, model ? 1 : 0))
        if (has(one.field)) text += "\n• " + one.label + ": " + one.value;

    std::optional<PhotoMeta> photo;

    if (model && model->photo) {
        PhotoMeta made;
        const auto text_of = [&](Field field, PhotoField which, std::optional<std::string>& into) {
            if (!has(field)) return;

            if (const std::optional<std::string> held = photo_text(*model, which)) into = *held;
            else made.cleared.push_back(which);
        };

        text_of(Field::taken, PhotoField::taken, made.set.taken);
        text_of(Field::caption, PhotoField::caption, made.set.description);
        text_of(Field::author, PhotoField::author, made.set.creator);
        text_of(Field::copyright, PhotoField::copyright, made.set.copyright);

        if (has(Field::keywords)) {
            if (std::vector<std::string> words = photo_keywords(*model); !words.empty()) made.set.keywords = std::move(words);
            else made.cleared.push_back(PhotoField::keywords);
        }

        if (has(Field::rating)) {
            if (const std::optional<std::int64_t> rating = photo_rating(*model)) made.set.rating = *rating;
            else made.cleared.push_back(PhotoField::rating);
        }

        if (has(Field::orientation)) made.set.orientation = model->photo->orientation;

        if (made.set != tal::meta::Edit{} || !made.cleared.empty()) photo = std::move(made);
    }

    auto carry = std::make_shared<tal::Action>(said::forms::carry());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::forms::carry_title(shown_name(from.where)), text, std::vector<std::shared_ptr<tal::Action>>{carry, cancel});

    hooks_.add(carry->on<tal::Run>([this, info, files, from, onto, fields, photo](tal::Run&) {
        std::vector<std::pair<tal::Path, Alteration>> changes;
        const auto chosen = [&fields](Field one) { return std::find(fields.begin(), fields.end(), one) != fields.end(); };

        for (const tal::fs::Entry& one : onto) {
            Alteration made;
            tal::fs::Attributes attributes = one.attributes;

            if (chosen(Field::modified)) made.modified = from.modified;

            if (chosen(Field::rights)) made.rights = from.rights;

            if (chosen(Field::readonly)) attributes.readonly = from.attributes.readonly;

            if (chosen(Field::hidden)) attributes.hidden = from.attributes.hidden;

            if (chosen(Field::system)) attributes.system = from.attributes.system;

            if (chosen(Field::readonly) || chosen(Field::hidden) || chosen(Field::system)) made.attributes = attributes;

            made.photo = photo;
            changes.emplace_back(one.where, made);
        }

        works_.run(altered(info, files, std::move(changes)));
    }));

    (void)shown(asking);
}

// Changes the properties of every entry of `changes` through `files` as its alteration says (the
// fields of a photo written into it first, and left out for an entry that is no photo), the ones it
// had noted first (for a photo also its last change, which writing moves), so that the change goes
// to the journal and can be undone; an entry left with nothing to change is passed over, one that
// cannot be changed is said afterwards, the rest still changed. The Info card `info`, while it
// lives, looks its entries up again.
tal::Task<void> Screen::altered(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, Alteration>> changes) {
    std::vector<Operation::Trace> traces;
    std::vector<std::string> troubles;

    for (auto& [where, after] : changes) {
        try {
            tal::Task<tal::fs::Entry> looking = files->look(where);
            const tal::fs::Entry before = co_await std::move(looking);
            Alteration was;
            std::optional<tal::meta::Description> held;

            if (after.photo) {
                tal::Task<tal::meta::Description> reading = tal::meta::described(where, files);

                held = co_await std::move(reading);

                if (!held->photo) after.photo.reset();
            }

            if (!after.photo && !changes_entry(after)) continue;

            if (after.attributes) was.attributes = before.attributes;

            if (after.modified) was.modified = before.modified;

            if (after.rights) was.rights = before.rights;

            if (after.photo) {
                tal::Task<void> writing = photo_written(where, *after.photo, files);

                was.photo = photo_before(*held, *after.photo);
                was.modified = before.modified;
                co_await std::move(writing);
            }

            if (changes_entry(after)) {
                tal::Task<void> changing = files->change(where, changing_of(after));

                co_await std::move(changing);
            }

            traces.push_back(Operation::Trace{Operation::Deed::altered, where, {}, {}, was, after});
        } catch (const tal::Trouble& why) {
            troubles.push_back(said::forms::alter_failed(shown_name(where), why.what()));
        }
    }

    if (!traces.empty()) journal_->noted(Journal::Act::alter, std::move(traces));

    if (const std::shared_ptr<InfoCard> card = info.lock()) card->relook();

    if (troubles.empty()) co_return;

    std::string text;

    for (const std::string& one : troubles) text += (text.empty() ? "" : "\n") + one;

    auto ok = std::make_shared<tal::Action>("OK");

    (void)shown(std::make_shared<tal::Message>(said::info::title(), text, std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// Ctrl+Z: the newest change in the journal is undone, as an operation of the queue; nothing when
// there is none left.
void Screen::undone() { (void)journal_->undo(files_); }

// Ctrl+Y: the change undone last is done again, as an operation of the queue; nothing when there is
// none.
void Screen::redone() { (void)journal_->redo(files_); }

// Alt+Z: the card of the journal of changes, shown in its pane, which becomes active; a new card in
// the active pane when there is none.
void Screen::journaled() {
    for (Card* one : workspace_->cards())
        if (dynamic_cast<JournalCard*>(one) != nullptr) {
            workspace_->pick(*one);

            return;
        }

    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<JournalCard>(journal_), *pane);
}

// Alt+J: the card of the queue, shown in its pane, which becomes active; a new card in the active
// pane when there is none.
void Screen::queued() {
    for (Card* one : workspace_->cards())
        if (dynamic_cast<QueueCard*>(one) != nullptr) {
            workspace_->pick(*one);

            return;
        }

    if (Pane* pane = workspace_->active()) (void)workspace_->add(std::make_shared<QueueCard>(operations_), *pane);
}

// Ctrl+Q: quits at once while no operation is under way; else the view of the queue comes forward
// and a short window asks whether to stop them and quit, quit once they end, or go back.
void Screen::quitting() {
    if (!operations_->busy()) {
        Quit told;

        notified(told);

        return;
    }

    queued();

    const std::size_t many = static_cast<std::size_t>(std::count_if(operations_->all().begin(), operations_->all().end(), [](const std::shared_ptr<Operation>& one) { return !one->finished(); }));
    auto stop = std::make_shared<tal::Action>(said::forms::stop_quit());
    auto wait = std::make_shared<tal::Action>(said::forms::quit_done());
    auto back = std::make_shared<tal::Action>(said::forms::back());
    auto asking = std::make_shared<tal::Message>(said::forms::running(many, std::to_string(many)), std::string{}, std::vector<std::shared_ptr<tal::Action>>{stop, wait, back});

    hooks_.add(stop->on<tal::Run>([this](tal::Run&) {
        operations_->stopped();

        Quit told;

        notified(told);
    }));
    hooks_.add(wait->on<tal::Run>([this](tal::Run&) { quitting_ = true; }));

    if (shown(asking) != nullptr)
        if (tal::Button* kept = button_of(*asking, *back)) hooks_.add(standing(*asking, *kept));
}

// Shows the question of `one`, or else of the first operation that asks and was not waved away,
// unless a question is shown already. A question closed unanswered is waved away until it is asked
// anew or recalled from the view of the queue.
void Screen::asked(std::shared_ptr<Operation> one) {
    if (asking_.lock() != nullptr) return;

    if (const std::shared_ptr<Operation> waived = waived_.lock(); waived != nullptr && waived->stage() != Stage::asking) waived_.reset();

    if (one == nullptr)
        for (const std::shared_ptr<Operation>& other : operations_->all())
            if (other->stage() == Stage::asking && other != waived_.lock()) {
                one = other;

                break;
            }

    if (one == nullptr || one->stage() != Stage::asking || !one->question()) return;

    auto form = std::make_shared<QuestionForm>(one);
    const std::weak_ptr<Operation> asked_of = one;

    asking_ = form;
    hooks_.add(form->on<tal::Closed>([this, asked_of](tal::Closed&) {
        const std::shared_ptr<Operation> still = asked_of.lock();

        asking_.reset();

        if (still != nullptr && still->stage() == Stage::asking) waived_ = still;

        asked();
    }));

    if (shown(form) != nullptr) form->focused();
}

// The summary at the foot of the screen (in the class "summary"): how many operations are under
// way and how far the first is; while none is, what twa gave the clipboard, plain, or nothing.
void Screen::summed() {
    std::size_t many = 0;
    const Operation* first = nullptr;

    for (const std::shared_ptr<Operation>& one : operations_->all())
        if (!one->finished()) {
            ++many;

            if (first == nullptr) first = one.get();
        }

    if (first != nullptr) {
        summary_->add_class("summary");
        summary_->text = said::forms::summary(std::to_string(many), twa::progressed(*first).empty() ? twa::staged(first->stage()) : twa::progressed(*first)) + " · " + twa::described(*first);

        return;
    }

    summary_->drop_class("summary");

    if (!handed_) {
        summary_->text = std::string{};

        return;
    }

    const std::size_t held = handed_->paths.size();
    const std::string items = said::clipboard::items(held, std::to_string(held));

    summary_->text = handed_->how == tal::Handing::cut ? said::clipboard::cut(items) : said::clipboard::copied(items);
}

// What twa gave the clipboard, shown: the paths cut in the rows of every folder card, and the foot
// of the screen.
void Screen::clipped() {
    const std::vector<tal::Path> cut = handed_ && handed_->how == tal::Handing::cut ? handed_->paths : std::vector<tal::Path>{};

    for (Card* one : workspace_->cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) folder->cut(cut);

    summed();
}

// Copy or Cut (`how`) for the entries chosen: their paths go to the clipboard, and twa remembers
// what it gave (`clipped` shows it).
void Screen::handed(tal::Handing how) {
    const std::vector<tal::fs::Entry> entries = chosen();

    if (entries.empty()) return;

    tal::Handed given;

    given.how = how;

    for (const tal::fs::Entry& one : entries) given.paths.push_back(one.where);

    handed_ = given;
    clipped();
    works_.run([](tal::Port<tal::Clipboard> board, tal::Handed what) -> tal::Task<void> {
        tal::Task<bool> giving = board->give(std::move(what));

        (void)co_await std::move(giving);
    }(clipboard_, std::move(given)));
}

// Paste: what the clipboard holds goes into the folder of the active folder card, or of the row
// under the cursor of a tree (`pasting`); nothing in this computer.
void Screen::pasted() {
    if (const TreeCard* tree = tree_card()) {
        if (const std::optional<tal::Path> into = tree->place()) works_.run(pasting(tree->files(), *into));

        return;
    }

    FolderCard* card = folder_card();

    if (card == nullptr || card->computer()) return;

    works_.run(pasting(card->files(), card->folder()));
}

// What the clipboard holds, put into `to` through `files`: copied, or moved when it was cut, all
// but what lies in `to` already; a path that is gone goes as it is, and the operation meets the
// trouble. What twa gave before is forgotten once the clipboard holds something else, and a cut,
// once pasted, leaves the clipboard empty, as in Explorer.
tal::Task<void> Screen::pasting(tal::Port<tal::fs::Files> files, tal::Path to) {
    tal::Task<std::optional<tal::Handed>> taking = clipboard_->taken();
    const std::optional<tal::Handed> held = co_await std::move(taking);

    if (handed_ && held != handed_) {
        handed_.reset();
        clipped();
    }

    if (!held) co_return;

    const bool cut = held->how == tal::Handing::cut;
    std::vector<tal::fs::Entry> entries;

    for (const tal::Path& one : held->paths) {
        if (cut && one.parent().same(to)) continue;

        tal::fs::Entry entry;

        entry.where = one;

        try {
            tal::Task<tal::fs::Entry> looking = files->look(one);

            entry = co_await std::move(looking);
        } catch (const tal::Trouble&) {
        }

        entries.push_back(std::move(entry));
    }

    if (entries.empty()) co_return;

    works_.run(arriving(cut ? Operation::Kind::move : Operation::Kind::copy, files, std::move(entries), to));

    if (!cut) co_return;

    handed_.reset();
    clipped();

    tal::Task<bool> emptying = clipboard_->give(tal::Handed{});

    (void)co_await std::move(emptying);
}

// Entries carried to the middle of a folder view: a small menu where they fell, Copy here or Move
// here.
void Screen::delivered(const Delivered& what) {
    auto popup = std::make_shared<Popup>(std::string{});
    const tal::Port<tal::fs::Files> files = what.files;
    const std::vector<tal::fs::Entry> entries = what.entries;
    const tal::Path folder = what.folder;
    const auto choice = [&popup, this, files, entries, folder](std::string text, char32_t letter, Operation::Kind kind) {
        auto made = std::make_shared<tal::Action>(std::move(text), letter);

        popup->add(made, made->on<tal::Run>([this, files, entries, folder, kind](tal::Run&) { works_.run(arriving(kind, files, entries, folder)); }));
    };

    choice(said::forms::here_copy::text(), said::forms::here_copy::key(), Operation::Kind::copy);
    choice(said::forms::here_move::text(), said::forms::here_move::key(), Operation::Kind::move);
    popped(popup, what.at);
}

// Opens `window` over the screen and gives it back; none when the screen lies in no layers.
template <typename W>
std::shared_ptr<W> Screen::shown(std::shared_ptr<W> window) {
    tal::Layers* above = layers();

    if (above == nullptr) return nullptr;

    (void)above->open(window);

    return window;
}

// Opens `popup` at `at` on the screen, or in the middle.
void Screen::popped(std::shared_ptr<Popup> popup, std::optional<tal::Spot> at) {
    tal::Layers* above = layers();

    if (above == nullptr) return;

    if (at) popup->anchor(*at);

    (void)above->open(std::move(popup));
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

    if (pane != nullptr && pane->cards().empty()) return std::make_shared<FolderCard>(files_, pane->last_folder().value_or(home_), sorting);

    switch (options_->card_start()) {
        case CardStart::home: return std::make_shared<FolderCard>(files_, home_, sorting);
        case CardStart::computer: return std::make_shared<FolderCard>(files_, tal::Path{}, sorting);
        case CardStart::current: break;
    }

    return std::make_shared<FolderCard>(files_, card != nullptr ? card->folder() : home_, sorting);
}

// The hint at the foot of the screen: while panes are being chosen, what is chosen for and how;
// else nothing.
void Screen::hinted() {
    const std::optional<Choice::Kind> kind = workspace_->chosen_kind();

    if (!kind) {
        choosing_.clear();
        hint_->text = std::string{};

        return;
    }

    hint_->text = *kind == Choice::Kind::card ? std::string{} : choosing_;
}

}
