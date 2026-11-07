#include "menus.hpp"
#include "mailroom.hpp"
#include "shareroom.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/choice.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/submenu.hpp"
#include "talcite/row.hpp"
#include "talcite/tick.hpp"
#include "twa/convention.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"
#include "twa/settings.hpp"
#include "bars.hpp"
#include "cells.hpp"
#include "commandline.hpp"
#include "dialogs.hpp"
#include "filterdialog.hpp"
#include "hotkey.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "subshell.hpp"
#include "tips.hpp"

// The menu bar, the key bar and the small operation windows of the panels screen. All of them are
// static members of `Panels::Menus`, a private nested class of the screen: the builders and windows
// keep no state (whatever must be remembered, the screen or the window remembers), and nesting
// gives them access to the private operations of the screen (`quit`, `view`, `edit`, `open_help`,
// `open_card`, `open_options`, `tend`), which nothing outside the screen should call.
namespace twa::ui {

namespace {

// The message about a failed operation: the sentence from `Lang` (`error.copy` and so on) with the
// path, and below it `what()`, in English like every error. It returns just the handler for the
// promise's `recover`, a talcite mechanism, not a function to be passed further.
auto blamed(Panels& panels, const char* key, const std::filesystem::path& where) {
    return [&panels, key, where](const std::exception& why) {
        failed(*panels.modals(),
               filled(Lang::instance().get("error", key), {talcite::fs::to_string(where)}) + "\n" + why.what());
    };
}

// The paths of the entries the operation works on (`Panel::targets`). The queue works on paths,
// because panel entries live only until the next filtering, while the queue lasts longer.
std::vector<std::filesystem::path> pathed(const std::vector<const talcite::fs::Entry*>& these) {
    std::vector<std::filesystem::path> made;

    for (const talcite::fs::Entry* each : these) made.push_back(each->where);

    return made;
}

// The question about an operation: for one entry with its name and kind (Copy file "x"), for many
// with their count (Copy 3 files), like one_format and many_format in Midnight Commander. The kind
// comes from the entry itself, also a selected one, so a single selected folder asks Delete
// directory.
std::string phrased(const char* what, const std::vector<const talcite::fs::Entry*>& these) {
    const Lang& said = Lang::instance();

    if (these.size() == 1)
        return filled(said.get(what, these.front()->kind == talcite::fs::Kind::folder ? "directory" : "file"), {talcite::fs::to_string(these.front()->where.filename())});

    return filled(said.counted(these.size(), what, "many"), {std::to_string(these.size())});
}

}

// The default sort order from the settings: `panel.sort` as a word, with three flags beside it.
// Each panel keeps an order of its own in the state, as each panel of Midnight Commander keeps its
// own in panels.ini; the default is where a panel starts without one, and it applies to both panels
// when Options changes it.
Sort settled(const Settings& settings) {
    Sort made;

    made.order = worded_order(settings.get<std::string>("panel", "sort"));
    made.reverse = settings.get<bool>("panel", "reverse");
    made.exact = settings.get<bool>("panel", "exact");
    made.runnable = settings.get<bool>("panel", "runnable");

    return made;
}

// Writes the settings to disk in the screen's care: the windows that change them close at once,
// while the promise of the write must outlive the window, so the screen's duties hold it. A refusal
// of the disk or a damaged file ends in a message instead of vanishing silently.
void Panels::Menus::stored(Panels& panels) {
    panels.tend(panels.settings_.write().here().recover([&panels](const std::exception& why) {
        failed(*panels.modals(),
               filled(Lang::instance().get("error", "save"), {talcite::fs::to_string(panels.settings_.where())}) + "\n" +
                   why.what());
    }),
                {});
}

// The Sort order window as in Midnight Commander: a choice of key, three switches, OK and Cancel.
// It belongs to the side whose menu opened it: OK sets the order of that panel alone, and the state
// keeps it (the same notice that a folder change sends asks for the save); the default in the
// settings stays. Cancel and Esc change nothing. The caller closes the window, as with a message;
// the handlers hold a weak pointer, because a strong one would make a cycle.
void Panels::Menus::sorting(Panels& panels, const std::shared_ptr<Panel>& panel) {
    const Lang& said = Lang::instance();

    const Sort now = panel->sort();

    const Boxed made = boxed(said, said.get("sort", "title"));
    const auto row = std::make_shared<talcite::ui::Row>(2);
    const auto keys = std::make_shared<talcite::ui::Column>();
    const auto flags = std::make_shared<talcite::ui::Column>();

    // The orders by the card only in a library root, where there are cards to sort by; elsewhere a
    // panel keeps such an order from the state (it sorts by name there) and the window stands on
    // Name.
    std::vector<std::string> options;

    for (const auto& [order, name] : order_words())
        if (panel->shelved() || !carded(order)) options.push_back(order_named(order));

    const auto choice = std::make_shared<talcite::ui::Choice>(std::move(options));

    choice->value(order_named(panel->shelved() || !carded(now.order) ? now.order : Order::name));

    const auto runnable = ticked(said, "sort", "runnable", now.runnable);
    const auto exact = ticked(said, "sort", "exact", now.exact);
    const auto reverse = ticked(said, "sort", "reverse", now.reverse);

    keys->children().add(choice);
    flags->children().add(runnable);
    flags->children().add(exact);
    flags->children().add(reverse);

    row->children().add(keys);
    row->children().add(flags);

    made.form->body()->children().add(row);

    const std::weak_ptr<talcite::ui::Form> weak = made.form;

    made.form->keep(made.ok->on<talcite::ui::PickEvent>(
        [weak, &panels, panel, choice, runnable, exact, reverse](talcite::ui::PickEvent&) {
            Sort chosen;

            for (const auto& [order, name] : order_words())
                if (choice->value() == order_named(order)) chosen.order = order;

            chosen.runnable = runnable->ticked();
            chosen.exact = exact->ticked();
            chosen.reverse = reverse->ticked();

            panel->sort(chosen);
            panels.placed();

            if (const auto kept = weak.lock()) kept->close();

            return true;
        }));

    panels.modals()->open(made.form);
}

// Filter...: the filter belongs to one panel, the one of the menu's side (or the panel whose
// footer was clicked, or whose quick filter went on to it), as in Midnight Commander, and does not
// go into the settings, since it is working state, not a preference. The window sifts the panel as
// it changes (`SiftEvent`) and shows the tally after every sift; OK and Clear keep what it shows,
// Cancel and Esc bring back the filter from before: the panel's, or the one given (`before`, the
// filter from before a quick filter that went on to the window, so that Cancel takes back both). A
// kept filter is saved in the panels' state together with the folder, so after a restart it comes
// back where it was; the same notice that a folder change sends asks for the save.
void Panels::Menus::filtering(Panels& panels, const std::shared_ptr<Panel>& panel, const std::optional<Filter>& before_given) {
    Sieving given;

    given.given = panel->filter();
    given.shelved = panel->shelved();
    given.genres = panel->values_of(Order::genre);
    given.ratings = panel->values_of(Order::rated);
    given.tally = panel->tally();

    for (std::size_t at = 0; at < given.signs.size(); ++at)
        talcite::utf8::encode(panel->sign(std::string{"twa.state."} + mark_words()[at].second), given.signs[at]);

    const Filter before = before_given.value_or(panel->filter());

    const auto asked = std::make_shared<FilterDialog>(std::move(given));
    const std::weak_ptr<FilterDialog> weak = asked;

    asked->keep(asked->on<SiftEvent>([panel, weak](SiftEvent& what) {
        panel->filter(what.filter());

        if (const auto one = weak.lock()) one->tallied(panel->tally());

        return true;
    }));

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, panel, weak, before](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->answered()) {
            panel->filter(one->value());
            panels.placed();
        } else {
            panel->filter(before);
        }

        return false;
    }));

    panels.modals()->open(asked);
}

// The + and - keys: select or unselect by a pattern; the window starts with "*", as in Midnight
// Commander. An empty pattern does nothing.
void Panels::Menus::selecting(Panels& panels, bool on) {
    const std::shared_ptr<Panel> panel = panels.active();

    Filter start;

    start.pattern = "*";

    const auto asked = std::make_shared<Pattern>(Lang::instance().get("select", on ? "on" : "off"), start);
    const std::weak_ptr<Pattern> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([panel, on, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && !one->value().pattern.empty()) panel->mark(one->value(), on);

        return false;
    }));

    panels.modals()->open(asked);
}

// The Command menu as in Midnight Commander (create_command_menu): User menu and Directory tree,
// then mailboxes, sharing and the screen list. The commands of a library live in the Library
// submenu of the Left and Right menus, since each panel may stand in a library of its own. The rest
// will come together with its operations.
void Panels::Menus::command_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("command", "user", "text"), said.get("command", "user", "key"), panels.shortcuts().shown(Act::menu));

    one.children().add(made);

    panels.menu_hooks_.push_back(made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::menu);

        return true;
    }));

    // The directory tree in a window of its own, as in Midnight Commander.
    const std::shared_ptr<talcite::ui::MenuItem> treed = itemed(said.get("command", "tree", "text"), said.get("command", "tree", "key"), "");

    one.children().add(treed);

    panels.menu_hooks_.push_back(treed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_tree();

        return true;
    }));

    // Mailboxes: the list, a new mailbox and Sync now.
    const std::shared_ptr<talcite::ui::MenuItem> mailed =
        itemed(said.get("command", "mail", "text"), said.get("command", "mail", "key"), "");

    one.children().add(mailed);

    panels.menu_hooks_.push_back(mailed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.mailroom_->open_list();

        return true;
    }));

    // Sharing: an invitation from what the panel points at, accepting one from someone else, and
    // the window with everything shared, received and the friends.
    const auto shared = [&one, &said](const char* key) {
        const std::shared_ptr<talcite::ui::MenuItem> item =
            itemed(said.get("command", key, "text"), said.get("command", key, "key"), "");

        one.children().add(item);

        return item;
    };

    panels.menu_hooks_.push_back(shared("share")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_share();

        return true;
    }));

    panels.menu_hooks_.push_back(shared("accept")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->accept();

        return true;
    }));

    panels.menu_hooks_.push_back(shared("sharing")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_sharing();

        return true;
    }));

    // Screen list as in Midnight Commander. The screen list does not belong to the panels: the
    // panels send themselves the same key that `Program` listens for, just as the fields of the
    // viewer's key bar send the card a space.
    const std::shared_ptr<talcite::ui::MenuItem> listed =
        itemed(said.get("command", "screens", "text"), said.get("command", "screens", "key"), "Alt+`");

    one.children().add(listed);

    panels.menu_hooks_.push_back(listed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        talcite::ui::KeyEvent what{talcite::ui::Key{U'`', talcite::ui::Mods{.alt = true}}};

        (void)panels.dispatch(what);

        return true;
    }));
}

// The Options menu as in Midnight Commander (create_options_menu), but with a single options
// window: Midnight Commander has nine separate windows here, twa one with a list of sections. Below
// it comes About....
void Panels::Menus::options_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("options", "open", "text"), said.get("options", "open", "key"));

    panels.menu_hooks_.push_back(made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_options();

        return true;
    }));

    one.children().add(made);

    // About... stands here because the bar follows Midnight Commander and has no help menu; the
    // list of keys is F1.
    const std::shared_ptr<talcite::ui::MenuItem> about =
        itemed(said.get("options", "about", "text"), said.get("options", "about", "key"));

    panels.menu_hooks_.push_back(about->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_about();

        return true;
    }));

    one.children().add(about);
}

// The Left and Right menus as in Midnight Commander (create_panel_menu in filemanager.c): the panel
// modes, then format, sort order, filter and encoding, then connections, and refreshing last. The
// modes, Sort order..., Filter..., This computer, Go to... and Rescan work; the rest stands in its
// place, dimmed, so that the menu keeps the shape of MC's and still promises nothing that does not
// work: a dimmed item answers neither its letter nor a click.
//
// Above them stands what MC does not have: the Library submenu of this panel (`library_menu`).
void Panels::Menus::panel_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel) {
    const Lang& said = Lang::instance();

    library_menu(one, panels, panel);
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    const auto put = [&one, &said](const char* key, std::string hint = {}) {
        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("panel", key, "text"), said.get("panel", key, "key"), std::move(hint));

        one.children().add(made);

        return made;
    };

    // The side's mode as in Midnight Commander: Quick view and Info put, in place of this panel, a
    // view of what the other one points at; File listing brings the panel back. The same effect as
    // Ctrl+X Q and Ctrl+X I, only with the active panel on the other side rather than this one.
    const std::size_t at = panel == panels.left() ? 0 : 1;

    panels.menu_hooks_.push_back(put("listing")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::listing);

        return true;
    }));
    panels.menu_hooks_.push_back(put("quick", panels.shortcuts().shown(Act::quick))->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        const std::size_t said = panels.messages_;

        panels.look(at, Look::quick);
        taught(panels, Act::quick, said);

        return true;
    }));
    panels.menu_hooks_.push_back(put("info", panels.shortcuts().shown(Act::info))->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        const std::size_t said = panels.messages_;

        panels.look(at, Look::info);
        taught(panels, Act::info, said);

        return true;
    }));
    panels.menu_hooks_.push_back(put("tree")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::tree);

        return true;
    }));
    put("panelize")->enabled(false);
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    // The library this panel stands in, shown as a plain folder or as a shelf, with its mark of
    // the state (`governed`).
    const std::shared_ptr<talcite::ui::MenuItem> bare = put("bare", panels.shortcuts().shown(Act::bare));

    bare->checked(false);
    panels.bares_[at] = bare;

    panels.menu_hooks_.push_back(bare->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
        const std::size_t before = panels.messages_;

        panels.bared(panel);
        taught(panels, Act::bare, before);

        return true;
    }));

    put("format")->enabled(false);

    panels.menu_hooks_.push_back(put("sort")->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
        sorting(panels, panel);

        return true;
    }));
    panels.menu_hooks_.push_back(put("filter")->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
        filtering(panels, panel);

        return true;
    }));
    put("encoding")->enabled(false);
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());
    put("ftp")->enabled(false);
    put("shell")->enabled(false);
    put("sftp")->enabled(false);
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    // This computer under the key of the side, and Go to... under its own: the hint says what works
    // without the menu.
    panels.menu_hooks_.push_back(put("computer", panels.shortcuts().shown(panel == panels.left() ? Act::left : Act::right))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            did(panels, panel == panels.left() ? Act::left : Act::right);

            return true;
        }));

    panels.menu_hooks_.push_back(put("destination", panels.shortcuts().shown(Act::destination))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            const std::size_t said = panels.messages_;

            panels.fronted(panel);
            panel->table()->focus();
            panels.open_destination();
            taught(panels, Act::destination, said);

            return true;
        }));

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    panels.menu_hooks_.push_back(put("rescan", panels.shortcuts().shown(Act::rescan))->on<talcite::ui::PickEvent>(
        [&panels, panel](talcite::ui::PickEvent&) {
            const std::size_t said = panels.messages_;

            panels.rescan(panel);
            taught(panels, Act::rescan, said);

            return true;
        }));
}

// The Library submenu at the top of the Left and Right menus: the commands of the library this
// panel stands in, for each panel its own, because two libraries may stand side by side. A submenu
// rather than items in the menu itself: ten of them would make the menu taller than a 24-row
// terminal. The submenu's hint names the library the panel stands in (`governed`).
//
// An item first makes its panel the active one and shows it, as This computer and Go to... do, and
// then does what the same command does for the active panel, so the keys (Alt+T, Ctrl+Z, Alt+C) and
// the items are one path. Which items can be used follows where the panel stands (`governed`):
// outside a library New library... and Tidy up..., inside one everything but New library..., and
// on This computer what acts on the place under the cursor.
void Panels::Menus::library_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel) {
    const Lang& said = Lang::instance();
    const std::size_t side = panel == panels.right() ? 1 : 0;

    const auto deeper = std::make_shared<talcite::ui::Submenu>(said.get("panel", "library", "text"));

    hotkeyed(deeper->keys(), said.get("panel", "library", "key"));

    one.children().add(deeper);

    panels.shelf_menus_[side] = deeper;
    panels.shelved_[side].clear();

    talcite::ui::Menu& list = deeper->menu();

    struct Item {
        const char* key;
        std::optional<Act> act;
        bool outside;
        bool inside;
        bool computer;
        void (*done)(Panels&);
    };

    // Each command in the order of the list, with where it can be used and what it does; a null key
    // is a separator.
    constexpr std::array<Item, 13> items{{
        {"found", std::nullopt, true, false, true, [](Panels& one) { one.open_founding(); }},
        {"initialize", std::nullopt, false, true, true, [](Panels& one) { one.open_library(); }},
        {"history", std::nullopt, false, true, false, [](Panels& one) { one.open_history(); }},
        {"trash", std::nullopt, false, true, false, [](Panels& one) { one.open_bin(); }},
        {nullptr, std::nullopt, false, false, false, nullptr},
        {"tidy", Act::tidy, true, true, false, [](Panels& one) { one.open_tidy(); }},
        {"recognize", std::nullopt, false, true, false, [](Panels& one) { one.open_recognize(); }},
        {"card", Act::card, false, true, false, [](Panels& one) { one.open_card(); }},
        {nullptr, std::nullopt, false, false, false, nullptr},
        {"undo", Act::undo, false, true, false, [](Panels& one) { one.undo_library(); }},
        {"redo", Act::redo, false, true, false, [](Panels& one) { one.redo_library(); }},
        {nullptr, std::nullopt, false, false, false, nullptr},
        {"remove", std::nullopt, false, true, true, [](Panels& one) { one.open_removal(); }},
    }};

    for (const Item& each : items) {
        if (each.key == nullptr) {
            list.children().add(std::make_shared<talcite::ui::MenuSeparator>());

            continue;
        }

        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("librarymenu", each.key, "text"), said.get("librarymenu", each.key, "key"),
                   each.act ? panels.shortcuts().shown(*each.act) : std::string{});

        list.children().add(made);

        panels.shelved_[side].push_back(Shelved{made, each.outside, each.inside, each.computer});

        panels.menu_hooks_.push_back(made->on<talcite::ui::PickEvent>([&panels, panel, done = each.done, act = each.act](talcite::ui::PickEvent&) {
            const std::size_t said = panels.messages_;

            panels.fronted(panel);
            panel->table()->focus();
            done(panels);

            if (act.has_value()) taught(panels, *act, said);

            return true;
        }));
    }
}

namespace {

// A typed folder name without the spaces at the end of each of its parts: a name ending in a space
// is one that Windows Explorer cannot open, rename or delete, and the space is almost always a slip
// of the keyboard. A part that is only spaces stays empty, and a name with nothing left is no name.
std::string unspaced(std::string_view typed) {
    std::string made;
    std::string part;

    const auto ended = [&made, &part] {
        while (!part.empty() && part.back() == ' ') part.pop_back();

        made += part;
        part.clear();
    };

    for (const char one : typed) {
        if (one == '/' || one == '\\') {
            ended();
            made += one;
        } else {
            part += one;
        }
    }

    ended();

    return made;
}

}

// F7: asks for the name of a new folder, relative to the active panel (an absolute one works too,
// since `/` knows what to do with it). The spaces at the end of a name are cut off (`unspaced`).
void Panels::Menus::making(Panels& panels) {
    if (panels.active()->computer() || panels.active()->inside() != nullptr) return;

    making(panels, panels.active()->where());
}

// The same in a given folder: F7 of the directory tree makes the new folder in the folder under its
// cursor. That `tree` then learns the folders there again, the new one among them, and its cursor
// goes to the new folder, also when no panel stands where it was made.
void Panels::Menus::making(Panels& panels, const std::filesystem::path& base, std::weak_ptr<TreeView> tree) {
    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("make", "title"), said.get("make", "prompt"), "");
    const std::weak_ptr<Prompt> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, weak, base, tree](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string named = unspaced(one->value());

        if (named.empty()) return false;

        // The field gives UTF-8, while a path built from a std::string under MSVC reads the bytes
        // as ANSI; without `from_string` a folder typed with non-ASCII letters would get a
        // different name than the one typed.
        const std::filesystem::path where = base / talcite::fs::from_string(named);

        if (tree.expired()) {
            panels.tend(talcite::fs::make_folder(where).here().recover(blamed(panels, "make", where)), where.parent_path());

            return false;
        }

        panels.tend(talcite::fs::make_folder(where)
                        .here()
                        .then([&panels, where] { return panels.rescanning(where.parent_path()); })
                        .here()
                        .then([tree, where] {
                            if (const auto one = tree.lock()) one->select(where);
                        })
                        .recover(blamed(panels, "make", where)),
                    where.parent_path());

        return false;
    }));

    panels.modals()->open(asked);
}

// F8: the question as in Midnight Commander (Delete file or Delete directory with the name, or
// Delete 3 files?), then the erasing queue. In a library, also one shown as a folder, the question
// can be switched off (shelf.confirm_erase in the options, on by default); outside a library it is
// always asked, and in the library's trash it says that nothing comes back (`erasing_binned`). What
// the queue still has is not erased (`held_back`).
void Panels::Menus::erasing(Panels& panels) {
    if (panels.held_back()) return;

    if (panels.active()->bin() != nullptr) {
        erasing_binned(panels, panels.targets());

        return;
    }

    erasing(panels, panels.targets(), panels.active()->library_root().empty() || panels.settings_.get<bool>("shelf", "confirm_erase"));
}

// The same for given entries, asking first when `asking`: F8 of the directory tree always asks
// about the folder under its cursor.
void Panels::Menus::erasing(Panels& panels, const std::vector<const talcite::fs::Entry*>& targets, bool asking) {
    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    if (!asking) {
        Batch::start(panels, Operation::erase, these, {});

        return;
    }

    const Lang& said = Lang::instance();

    // A yes/no question in the error colors, the way Midnight Commander asks before deleting.
    const auto asked = std::make_shared<Question>(said.get("erase", "title"), phrased("erase", targets), true,
                                                  std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, these, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && one->value() == "yes") Batch::start(panels, Operation::erase, these, {});

        return false;
    }));

    panels.modals()->open(asked);
}

// F8 in the library's trash: always asked, since what goes from there is gone for good, by the
// names of the first things and how many more (`cells::items`), and then the erasing queue.
void Panels::Menus::erasing_binned(Panels& panels, const std::vector<const talcite::fs::Entry*>& targets) {
    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);
    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Question>(said.get("erase", "title"), filled(said.get("bin", "erase"), {cells::items(these)}), true,
                                                  std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, these, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && one->value() == "yes") Batch::start(panels, Operation::erase, these, {});

        return false;
    }));

    panels.modals()->open(asked);
}

// F5 and F6: Copy file "name" to: (or Copy 3 files to:) and a field with the folder of the other
// panel, as in Midnight Commander. A target that is a folder means "under its own name", and with
// several entries it must be one; otherwise it is the new path of a single entry. A relative target
// counts from the folder of the entries, the active panel, as in F7 and in Midnight Commander: a
// bare name under F6 renames in place, and the program's own working folder plays no part. A target
// in a film library may turn the copy into a drop with a plan; the screen decides that
// (`delivered`). When the other panel stands in a library, the window says beforehand that the plan
// comes first, so that Enter does not surprise. What the queue still has is not carried again
// (`held_back`): marks on it alone give a word in the hint line instead of a window. Browse...
// beside the field chooses the place in the directory tree (`browsing`).
void Panels::Menus::carrying(Panels& panels, Operation action) {
    if (panels.held_back()) return;

    const std::shared_ptr<Panel>& other =
        panels.active() == panels.left() ? panels.right() : panels.left();

    if (const Inside* in = panels.active()->inside(); in != nullptr) {
        if (action == Operation::copy) unpacking(panels, *in, panels.targets(), other->where());

        return;
    }

    carrying(panels, action, panels.targets(), panels.active()->where(), other->where());
}

// F5 in an archive: the marked members, or the one under the cursor, are extracted, in the window
// of a copy titled Unpacking, the field starting with the folder of the other panel. A relative
// path typed there is taken from the folder that holds the (outermost) archive's file, where
// Browse... starts too. The job extracts in the queue as a copy carries (`Batch::unpack`).
void Panels::Menus::unpacking(Panels& panels, const Inside& in, const std::vector<const talcite::fs::Entry*>& targets,
                              const std::filesystem::path& to) {
    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);
    const std::filesystem::path here = in.outermost().archive.where().parent_path();
    const std::filesystem::path place = in.place;
    const talcite::archive::Archive archive = in.archive;

    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("unpack", "title"), phrased("unpack", targets), talcite::fs::to_string(to), true);
    const std::weak_ptr<Prompt> weak = asked;

    asked->keep(asked->on<BrowseEvent>([&panels, here, weak](BrowseEvent& what) {
        panels.tend(panels.browsing(what.typed(), here, true)
                        .here()
                        .then([weak](std::optional<std::string> got) {
                            if (const auto one = weak.lock()) one->browsed(got);
                        })
                        .recover([](const std::exception&) {}),
                    {});

        return true;
    }));

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, these, here, place, archive, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed()) Batch::unpack(panels, archive, place, these, here / talcite::fs::from_string(one->value()));

        return false;
    }));

    panels.modals()->open(asked);
}

// The same for given entries lying in `here`, the field starting with `to`: F5 and F6 of the
// directory tree carry the folder under its cursor, to the folder of the panel beside by default.
// The hint about a library's plan speaks of the library a panel stands in at `to`, by the rule of
// `ahead`.
void Panels::Menus::carrying(Panels& panels, Operation action, const std::vector<const talcite::fs::Entry*>& targets,
                             const std::filesystem::path& here, const std::filesystem::path& to) {
    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    const Lang& said = Lang::instance();

    const char* what = Batch::key(action);

    const auto asked = std::make_shared<Prompt>(said.get(what, "title"), phrased(what, targets), talcite::fs::to_string(to), true);
    const std::weak_ptr<Prompt> weak = asked;

    for (std::size_t side = 0; side < 2; ++side) {
        const std::shared_ptr<Panel>& panel = side == 0 ? panels.left() : panels.right();
        const std::optional<shelf::Library>& on = panels.shelves_[side];

        if (panel->computer() || panel->where() != to || !on.has_value()) continue;

        if (panels.settings_.get<std::string>("shelf", "drop") != "place") break;

        if (const std::string hint = ahead(*on, these); !hint.empty()) asked->hinted(hint);

        break;
    }

    // Browse...: the place chosen in the tree goes into the field, a new name typed for a single
    // entry staying after it, and the hint about a library's plan follows the place chosen, by the
    // rule the queue goes by (`forewarned`).
    asked->keep(asked->on<BrowseEvent>([&panels, these, here, weak](BrowseEvent& what) {
        panels.tend(panels.browsing(what.typed(), here, true)
                        .here()
                        .then([&panels, these, here, weak](std::optional<std::string> got) -> talcite::Promise<void> {
                            const auto one = weak.lock();

                            if (!one) return talcite::ready();

                            one->browsed(got);

                            if (!got) return talcite::ready();

                            return panels.forewarned(these, here / talcite::fs::from_string(*got))
                                .here()
                                .then([weak](std::string said) {
                                    if (const auto now = weak.lock()) now->hinted(said);
                                });
                        })
                        .recover([](const std::exception&) {}),
                    {});

        return true;
    }));

    asked->keep(asked->on<talcite::ui::CloseEvent>([&panels, these, action, here, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed())
            panels.delivered(these, here / talcite::fs::from_string(one->value()), action == Operation::move);

        return false;
    }));

    panels.modals()->open(asked);
}

// F3 on a file: the viewer, a separate screen, so the panels only say which file (`ViewEvent`). On
// a folder and on ".." nothing happens; Midnight Commander enters the folder then, which will come
// with the rest of the folder operations. The key bar and the View item of the File menu share this
// one entry point. A file inside an archive is taken out first (`fetch`).
void Panels::Menus::viewing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held == nullptr || held->kind != talcite::fs::Kind::file) return;

    if (panels.active()->inside() != nullptr) panels.fetch(panels.active(), held->where, Fetch::view);
    else panels.view(held->where);
}

// F4 on a file: the editor, a separate screen, so the panels only say which file (`EditEvent`). A
// folder is not edited. The key bar and the Edit item of the File menu share this one entry point.
void Panels::Menus::editing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held != nullptr && held->kind == talcite::fs::Kind::file) panels.edit(held->where);
}

// The menu bar as in Midnight Commander: Left, File, Command, Options, Right. The screen keeps the
// hooks of its items until the bar is built again (`rebuilt`).
void Panels::Menus::penned(Panels& panels) {
    const Lang& said = Lang::instance();

    // A title in the bar gets a hot letter just like a menu item, from `menu.file.text` and
    // `menu.file.key`. talcite already supports this: `Menubar::handle` hands the key to the titles
    // in its default branch, and `Menu` inherits from `KeyedMixin` and catches it itself. The
    // titles only need to be given their keys, so that `marking` has a letter to underline and the
    // letter opens its menu after F9.
    //
    // The letter works only while the bar is active, that is after F9; that is how talcite works
    // and how Midnight Commander behaves. If it worked all the time, F typed over a panel would
    // open the File menu.
    for (const char* title : {"left", "file", "command", "options", "right"}) {
        const std::shared_ptr<talcite::ui::Menu> one =
            panels.menubar()->add(said.get("menu", title, "text"));

        const std::string& key = said.get("menu", title, "key");

        hotkeyed(one->keys(), key);

        if (std::string_view{title} == "left") panel_menu(*one, panels, panels.left());
        if (std::string_view{title} == "right") panel_menu(*one, panels, panels.right());
        if (std::string_view{title} == "file") file_menu(*one, panels);
        if (std::string_view{title} == "command") command_menu(*one, panels);
        if (std::string_view{title} == "options") options_menu(*one, panels);
    }
}

// The key bar of the panels, with the Midnight Commander labels from `Lang`. Field N holds the
// action whose keys in the settings include FN (`barred`), so the bar follows the settings: copy
// moved to F2 stands at 2, and a field whose key has no action stays empty in its place, since a
// key's number must stand where people look for it. It is built when the screen is born and after
// OK in the options (`rekeyed`); the viewer and the editor are separate screens with bars of their
// own. The screen keeps the hooks of the fields until the next build.
void Panels::Menus::labelled(Panels& one) {
    talcite::ui::KeyBar& bar = *one.keybar();

    bar.clear();
    one.keybar_hooks_.clear();

    const TreeView* tree = one.tree_focused();
    const TreeDialog* window = one.tree_dialog(tree);

    for (int number = 1; number <= 10; ++number) {
        const auto code = static_cast<talcite::ui::Code>(static_cast<int>(talcite::ui::Code::f1) + number - 1);

        // In a tree's window F10 closes the window (`TreeDialog`), and its field says so and does
        // the same.
        if (window != nullptr && code == talcite::ui::Code::f10) {
            one.keybar_hooks_.push_back(lively(bar, "keybar", code, "close")->on<talcite::ui::PickEvent>([&one](talcite::ui::PickEvent&) {
                if (TreeDialog* now = one.tree_dialog(one.tree_focused())) now->close();

                return true;
            }));

            continue;
        }

        // While a directory tree has the focus its keys take their numbers, as in Midnight
        // Commander's tree; the navigation's field names the mode it switches to. A tree choosing a
        // place does not copy, move or delete, so those fields stay empty there.
        if (const std::optional<Twig> twig = tree != nullptr ? one.twigs_.barred(number) : std::nullopt) {
            if (window != nullptr && window->choosing() && (*twig == Twig::copy || *twig == Twig::move || *twig == Twig::erase)) {
                blank(bar, code);

                continue;
            }

            const std::string label = *twig == Twig::navigate ? (tree->dynamic() ? "static" : "dynamic") : std::string{Twigs::label(*twig)};

            one.keybar_hooks_.push_back(lively(bar, "keybar", code, label.c_str())->on<talcite::ui::PickEvent>([&one, done = *twig](talcite::ui::PickEvent&) {
                if (TreeView* now = one.tree_focused()) now->acted(done);

                return true;
            }));

            continue;
        }

        const std::optional<Act> act = one.shortcuts().barred(number);

        if (!act.has_value()) {
            blank(bar, code);

            continue;
        }

        const std::string label{Shortcuts::name(*act)};

        one.keybar_hooks_.push_back(lively(bar, "keybar", code, label.c_str())->on<talcite::ui::PickEvent>([&one, done = *act](talcite::ui::PickEvent&) {
            did(one, done);

            return true;
        }));
    }
}

// The key bar tells the truth about the active panel. This computer has no files, so the fields of
// actions on files have nothing to work on (`Panels::reachable`): they go dim and come back when
// the active panel stands in a folder again. Called after every change of the active panel and
// after every visit.
//
// The File menu follows the same truth: its actions on files, and the selections, go dim on This
// computer, in an archive what would change it (`unpacked`), and in the library's trash what would
// make or edit things there (`binnable`). Not by `reachable`, which also asks for the focus in the
// table: while a menu is open the focus is in the menu, and the item must still work. In an archive
// F5 extracts, and in the trash F6 restores, and their fields say so.
void Panels::Menus::governed(Panels& one) {
    for (const Filed& each : one.filed_)
        if (const auto held = each.item.lock())
            held->enabled(!one.active()->computer() && (one.active()->inside() == nullptr || (each.act && unpacked(*each.act))) &&
                          (one.active()->bin() == nullptr || !each.act || binnable(*each.act)));

    // The Library submenu of each panel follows where that panel stands, and its hint names the
    // library the panel stands in. An archive is no library and holds none: all of it goes dim.
    for (std::size_t side = 0; side < 2; ++side) {
        const std::shared_ptr<Panel>& panel = side == 0 ? one.left() : one.right();
        const std::optional<shelf::Library>& on = one.shelves_[side];

        const bool computer = panel->computer();
        const bool inside = !computer && on.has_value();
        const bool archived = panel->inside() != nullptr;

        for (const Shelved& each : one.shelved_[side])
            if (const auto held = each.item.lock())
                held->enabled(!archived && (computer ? each.computer : inside ? each.inside : each.outside));

        if (const auto deeper = one.shelf_menus_[side].lock())
            deeper->hint(inside ? talcite::fs::to_string(on->root.filename()) : std::string{});

        // A library can be shown as a folder where it is a library and nothing else (`bared`).
        if (const auto bare = one.bares_[side].lock()) {
            bare->enabled(inside && !archived && panel->bin() == nullptr);
            bare->checked(panel->bare() != nullptr);
        }
    }

    const bool treed = one.tree_focused() != nullptr;

    for (const std::shared_ptr<talcite::ui::KeyBarItem>& item : one.keybar()->items()) {
        if (item->keys().empty()) continue;

        const int number = static_cast<int>(item->keys().front().code()) - static_cast<int>(talcite::ui::Code::f1) + 1;

        if (treed && one.twigs_.barred(number)) {
            item->enabled(true);
        } else if (const std::optional<Act> act = one.shortcuts().barred(number)) {
            item->enabled(one.reachable(*act));

            if (*act == Act::copy) item->text(Lang::instance().get("keybar", one.active()->inside() != nullptr ? "unpack" : "copy"));

            if (*act == Act::move) item->text(Lang::instance().get("keybar", one.active()->bin() != nullptr ? "restore" : "move"));
        }
    }
}

// The one place where an action of the screen happens, whichever way it came: a key, a chord after
// a prefix, a field of the key bar or an item of a menu. The action is carried out (`acted`), and
// the hint line says for a while what was done and under which key (`taught`).
void Panels::Menus::did(Panels& one, Act act) {
    const std::size_t said = one.messages_;

    acted(one, act);
    taught(one, act, said);
}

// Carries out an action of the screen.
void Panels::Menus::acted(Panels& one, Act act) {
    const std::size_t other = one.active() == one.left() ? 1 : 0;

    switch (act) {
        case Act::help: one.open_help(); return;
        // The user menu: `Handbook` from handbook.json, like .mc.menu in Midnight Commander, only
        // in JSON.
        case Act::menu: one.open_user_menu(); return;
        case Act::view: viewing(one); return;
        case Act::edit: editing(one); return;
        case Act::copy: carrying(one, Operation::copy); return;
        case Act::move:
            if (one.active()->bin() != nullptr) one.restore_binned();
            else carrying(one, Operation::move);

            return;
        case Act::mkdir: making(one); return;
        case Act::erase: erasing(one); return;
        // The same as the menu bar's own key: it toggles the bar. Focusing a menu instead would
        // open Left, while the key takes the bar folded.
        case Act::pull:
            if (one.menubar()->current() == nullptr) one.menubar()->enter();
            else one.menubar()->leave();

            return;
        case Act::quit: one.quit(); return;
        case Act::mark: one.active()->flip(); return;
        case Act::all: one.active()->mark_all(); return;
        case Act::select: selecting(one, true); return;
        case Act::unselect: selecting(one, false); return;
        case Act::invert: one.active()->invert(); return;
        case Act::clip: one.clip(talcite::Handing::copy); return;
        case Act::cut: one.clip(talcite::Handing::cut); return;
        case Act::paste: (void)one.pasted(true); return;
        case Act::halt: one.halt(); return;
        case Act::cancel: one.cancel(); return;
        // Rescan, like the item in the menu, because it is the same action.
        case Act::rescan: one.rescan(one.active()); return;
        // Hidden files as MC has it (ShowHidden = alt-dot); Ctrl+H cannot be the default: on a
        // terminal it is the same byte as Backspace and arrives as Backspace. In MC this is one
        // setting for both panels, not a property of a panel, so we switch both and save.
        case Act::hidden: {
            Settings& settings = one.settings_;

            const bool wanted = !settings.get<bool>("panel", "hidden");

            settings.set("panel", "hidden", wanted);
            stored(one);

            for (const std::shared_ptr<Panel>& each : {one.left(), one.right()}) each->hidden(wanted);

            one.treed(settings);

            return;
        }
        // The panel's trail, as in MC. The trail knows where the panel has been; reading the folder
        // belongs to the screen, so we move the position and enter where it says. A folder that no
        // longer exists leaves the position moved: the trail is a record of the walk, not a promise
        // that everything still stands.
        case Act::back:
        case Act::forward: {
            Trail& trail = one.active()->trail();

            if (trail.step(act == Act::back ? -1 : 1)) one.visit(one.active(), *trail.current());

            return;
        }
        // This computer in the left or the right panel, like the drive choice in Far; the panel
        // also gets the focus.
        case Act::left:
        case Act::right: {
            const std::shared_ptr<Panel> side = act == Act::left ? one.left() : one.right();

            one.fronted(side);
            side->table()->focus();

            one.visit(side, {});

            return;
        }
        // Quick view and Info in place of the other panel, as Ctrl+X Q and Ctrl+X I in MC; a second
        // time brings the listing back.
        case Act::quick: one.look(other, one.looks_[other] == Look::quick ? Look::listing : Look::quick); return;
        case Act::info: one.look(other, one.looks_[other] == Look::info ? Look::listing : Look::info); return;
        case Act::card: one.open_card(); return;
        case Act::tidy: one.open_tidy(); return;
        case Act::undo: one.undo_library(); return;
        case Act::redo: one.redo_library(); return;
        case Act::destination: one.open_destination(); return;
        case Act::bare: one.bared(one.active()); return;
        // The quick search starts with its key, as Ctrl+S in Midnight Commander, since the letters
        // belong to the command line; the panel takes the focus back for it, should the line have
        // it. The line takes the name, the path and earlier commands.
        case Act::search:
            one.active()->table()->focus();
            one.active()->seek();

            return;
        // The quick filter starts with its key the same way, and the same key ends it, keeping the
        // filter.
        case Act::narrow:
            one.active()->table()->focus();
            one.active()->narrow();

            return;
        case Act::name: Commands::named(one); return;
        case Act::path: Commands::pathed(one); return;
        case Act::older: Commands::recalled(one, true); return;
        case Act::newer: Commands::recalled(one, false); return;
        // The terminal under the panels: over the whole screen and back (Ctrl+O, as in MC), and
        // its keys to the panels and back while a command runs (Ctrl+X O).
        case Act::terminal: one.subshell_->toggle(); return;
        case Act::lend: one.subshell_->lend(); return;
        case Act::open: one.open_entry(); return;
        case Act::open_with: one.open_entry_with(); return;
    }
}

// The tip after an action in the hint line (`tip_of`). It comes every time, also after the key
// itself: someone learning keeps the key in mind by seeing it again, and a key pressed by mistake
// is as puzzling as a stray click. An action that put a message of its own into the hint line since
// `said` (the count of messages before it) gets no tip: the message tells more. Opening gets none
// either: it is Enter on every folder on the way, and a tip at every step would cover the hint line
// for good.
void Panels::Menus::taught(Panels& one, Act act, std::size_t said) {
    if (act == Act::open || one.messages_ != said || !tipping(&one.settings_)) return;

    // The state a switch left behind, when the action is one.
    std::optional<bool> on;

    switch (act) {
        case Act::hidden: on = one.settings_.get<bool>("panel", "hidden"); break;
        case Act::quick: on = one.looks_[0] == Look::quick || one.looks_[1] == Look::quick; break;
        case Act::info: on = one.looks_[0] == Look::info || one.looks_[1] == Look::info; break;
        case Act::terminal: on = one.subshell_->whole(); break;
        case Act::lend: on = one.subshell_->holds(); break;
        default: break;
    }

    // The quick filter has keys of its own while it lasts, and the tip that starts it names them
    // instead of the key that started it: Enter, Esc, and Tab on to the Filter window. The tip ends
    // with the filter (`outlived`).
    if (act == Act::narrow && one.active()->narrowing()) {
        const Lang& said = Lang::instance();

        one.tip(filled(said.get("tips", "taught"), {said.get("settings", "shortcuts", "panels", "narrow"),
                                                      filled(said.get("tips", "panels", "narrow", "keys"), {said.get("panel", "filter", "text")})}));

        one.tip_narrows_ = true;

        return;
    }

    // In the library's trash F6 restores and F8 deletes for good, and the tip says so.
    if ((act == Act::move || act == Act::erase) && one.active()->bin() != nullptr) {
        const Lang& said = Lang::instance();

        one.tip(filled(said.get("tips", "taught"), {said.get("bin", act == Act::move ? "restoring" : "deleting"), one.shortcuts_.shown(act)}));

        return;
    }

    one.tip(tip_of(one.shortcuts_, act, on));
}

// The File menu as in Midnight Commander (create_file_menu in filemanager.c): the same operations
// as the key bar, plus opening and selecting by groups. It adds no operation of its own; each one
// works under its key, and the menu is a second entry point.
//
// The hint column carries the first key that does the same without the menu, from the settings
// (`Shortcuts`), so it changes together with the key.
// Items that Midnight Commander has but twa cannot do yet (Chmod, Link, Quick cd) are left out: a
// menu should lead to operations, not announce plans.
void Panels::Menus::file_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    panels.filed_.clear();

    // Every item made here works on files or on the selection, so `governed` dims it on This
    // computer, and in an archive what would change it; the Stop item is the exception and leaves
    // the list again below. The hint is the first key of the item's action.
    const auto put = [&one, &said, &panels](const char* key, std::optional<Act> act) {
        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("file", key, "text"), said.get("file", key, "key"), act ? panels.shortcuts().shown(*act) : std::string{});

        one.children().add(made);
        panels.filed_.push_back(Filed{made, act});

        return made;
    };

    // Opening, first as in the menus of file managers: Open works on This computer too, where it
    // opens the place, so it leaves the list of what `governed` dims; Open with... needs a file.
    const std::shared_ptr<talcite::ui::MenuItem> opening = put("open", Act::open);

    panels.filed_.pop_back();

    panels.menu_hooks_.push_back(opening->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::open);

        return true;
    }));
    panels.menu_hooks_.push_back(put("open_with", Act::open_with)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::open_with);

        return true;
    }));

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    panels.menu_hooks_.push_back(put("view", Act::view)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::view);

        return true;
    }));
    panels.menu_hooks_.push_back(put("edit", Act::edit)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::edit);

        return true;
    }));
    panels.menu_hooks_.push_back(put("copy", Act::copy)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::copy);

        return true;
    }));
    panels.menu_hooks_.push_back(put("move", Act::move)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::move);

        return true;
    }));
    // Unpack... has no key of its own: it works on the archive under the cursor, and in an archive
    // F5 does what it would.
    panels.menu_hooks_.push_back(put("unpack", std::nullopt)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_unpack();

        return true;
    }));
    panels.menu_hooks_.push_back(put("paste", Act::paste)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::paste);

        return true;
    }));
    panels.menu_hooks_.push_back(put("mkdir", Act::mkdir)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::mkdir);

        return true;
    }));
    panels.menu_hooks_.push_back(put("delete", Act::erase)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::erase);

        return true;
    }));

    // Stopping the file operations is live only while one runs (`Panels::hauled`).
    const std::shared_ptr<talcite::ui::MenuItem> stopping = put("halt", Act::halt);

    panels.filed_.pop_back();

    panels.menu_hooks_.push_back(stopping->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::halt);

        return true;
    }));

    panels.halting_ = stopping;

    stopping->enabled(panels.queue_->busy());

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    panels.menu_hooks_.push_back(put("select", Act::select)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::select);

        return true;
    }));
    panels.menu_hooks_.push_back(put("unselect", Act::unselect)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::unselect);

        return true;
    }));
    panels.menu_hooks_.push_back(put("invert", Act::invert)->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::invert);

        return true;
    }));

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    const auto leaving =
        std::make_shared<talcite::ui::MenuItem>(said.get("menu", "quit"), panels.shortcuts().shown(Act::quit));

    panels.menu_hooks_.push_back(leaving->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        did(panels, Act::quit);

        return true;
    }));

    one.children().add(leaving);
}

}
