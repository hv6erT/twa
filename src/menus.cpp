#include "menus.hpp"
#include "mailroom.hpp"
#include "shareroom.hpp"

#include <array>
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
#include "talcite/row.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "dialogs.hpp"
#include "bars.hpp"
#include "promises.hpp"

// The menu bar, the key bar and the small operation windows of the panels screen. All of them are
// static members of `Panels::Menus`, a private nested class of the screen: the builders and windows
// keep no state (whatever must be remembered, the screen or the window remembers), and nesting gives
// them access to the private operations of the screen (`quit`, `view`, `edit`, `open_help`,
// `open_card`, `open_options`, `tend`), which nothing outside the screen should call.
namespace twa::ui {

namespace {

// The shortcut hint from `Lang`, read from the same entry the key handler reads, so the menu never
// promises a key other than the one that works. A malformed entry gives an empty hint: the operation
// is then only in the menu.
std::string shortcut(const Lang& said, const char* item) { return key_shown(said.get("command", item, "shortcut")); }

// The sort key stands in the settings as a word, not a number, since people read and write the
// file.
constexpr std::array<std::pair<Order, const char*>, 5> orders{{{Order::name, "name"},
                                                              {Order::extension, "extension"},
                                                              {Order::size, "size"},
                                                              {Order::modified, "written"},
                                                              {Order::none, "none"}}};

// The order named by a word from the settings; an unknown word means by name.
Order ordered(const std::string& said) {
    for (const auto& [order, name] : orders)
        if (said == name) return order;

    return Order::name;
}

// The settings word for an order.
const char* named(Order order) {
    for (const auto& [one, name] : orders)
        if (one == order) return name;

    return "name";
}

// The message about a failed operation: the sentence from `Lang` (`error.copy` and so on) with the
// path, and below it `what()`, in English like every error. It returns just the handler for the
// promise's `fail`, a talcite mechanism, not a function to be passed further.
auto blamed(Panels& panels, const char* key, const std::filesystem::path& where) {
    return [&panels, key, where](const std::exception& why) {
        if (cancelled(why)) return;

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

    return filled(said.get(what, "many"), {std::to_string(these.size())});
}

}

// The sort order from the settings: `panel.sort` as a word, with three flags beside it. One setting
// serves both panels, like sort_order in Midnight Commander; a separate order per panel is kept
// only by the session.
Sort settled(const Settings& settings) {
    Sort made;

    made.order = ordered(settings.get<std::string>("panel", "sort"));
    made.reverse = settings.get<bool>("panel", "reverse");
    made.exact = settings.get<bool>("panel", "exact");
    made.runnable = settings.get<bool>("panel", "runnable");

    return made;
}

// Writes the settings to disk in the screen's care: the windows that change them close at once,
// while the promise of the write must outlive the window, so the screen's duties hold it. A refusal
// of the disk or a damaged file ends in a message instead of vanishing silently.
void Panels::Menus::stored(Panels& panels) {
    panels.tend(panels.settings_.write().here().fail([&panels](const std::exception& why) {
        if (cancelled(why)) return;

        failed(*panels.modals(),
               filled(Lang::instance().get("error", "save"), {talcite::fs::to_string(panels.settings_.where())}) + "\n" +
                   why.what());
    }),
                {});
}

// Puts the sort order into the settings and writes them.
void Panels::Menus::settle(Panels& panels, const Sort& given) {
    Settings& settings = panels.settings_;

    settings.set("panel", "sort", std::string{named(given.order)});
    settings.set("panel", "reverse", given.reverse);
    settings.set("panel", "exact", given.exact);
    settings.set("panel", "runnable", given.runnable);

    stored(panels);
}

// The Sort order window as in Midnight Commander: a choice of key, three switches, OK and Cancel.
// OK sets the order on both panels and saves it in the settings; Cancel and Esc change nothing. The
// caller closes the window, as with a message; the handlers hold a weak pointer, because a strong
// one would make a cycle.
void Panels::Menus::sorting(Panels& panels) {
    const Lang& said = Lang::instance();

    const Sort now = panels.active()->sort();

    const Boxed made = boxed(said, said.get("sort", "title"));
    const auto row = std::make_shared<talcite::ui::Row>(2);
    const auto keys = std::make_shared<talcite::ui::Column>();
    const auto flags = std::make_shared<talcite::ui::Column>();

    std::vector<std::string> options;

    for (const auto& [order, name] : orders) options.push_back(said.get("sort", name));

    const auto choice = std::make_shared<talcite::ui::Choice>(std::move(options));

    choice->value(said.get("sort", named(now.order)));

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

    (void)made.ok->on<talcite::ui::PickEvent>(
        [weak, &panels, choice, runnable, exact, reverse](talcite::ui::PickEvent&) {
            const Lang& told = Lang::instance();

            Sort chosen;

            for (const auto& [order, name] : orders)
                if (choice->value() == told.get("sort", name)) chosen.order = order;

            chosen.runnable = runnable->ticked();
            chosen.exact = exact->ticked();
            chosen.reverse = reverse->ticked();

            panels.left()->sort(chosen);
            panels.right()->sort(chosen);

            settle(panels, chosen);

            if (const auto kept = weak.lock()) kept->close();

            return true;
        });

    panels.modals()->open(made.form);
}

// Filter...: the filter belongs to one panel, as in Midnight Commander, and does not go into the
// settings, since it is working state, not a preference. An empty pattern removes it. It is saved in
// the panels' state together with the folder, so after a restart it comes back where it was; the
// same notice that a folder change sends asks for the save.
void Panels::Menus::filtering(Panels& panels) {
    const std::shared_ptr<Panel> panel = panels.active();

    const auto asked = std::make_shared<Pattern>(Lang::instance().get("filter", "title"), panel->filter());
    const std::weak_ptr<Pattern> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, panel, weak](talcite::ui::CloseEvent&) {
        if (const auto one = weak.lock(); one && one->changed()) {
            panel->filter(one->value());
            panels.placed();
        }

        return false;
    });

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

    (void)asked->on<talcite::ui::CloseEvent>([panel, on, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && !one->value().pattern.empty()) panel->mark(one->value(), on);

        return false;
    });

    panels.modals()->open(asked);
}

// The Command menu as in Midnight Commander (create_command_menu): User menu, Library settings...,
// Card..., Tidy up..., Undo, Redo and Library history..., then mailboxes, sharing and the screen
// list. The rest will come together with its operations.
void Panels::Menus::command_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("command", "user", "text"), said.get("command", "user", "key"), "F2");

    one.children().add(made);

    (void)made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_user_menu();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> initialized =
        itemed(said.get("command", "initialize", "text"), said.get("command", "initialize", "key"), "");

    one.children().add(initialized);

    (void)initialized->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> carded =
        itemed(said.get("command", "card", "text"), said.get("command", "card", "key"), shortcut(said, "card"));

    one.children().add(carded);

    (void)carded->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_card();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> tidied =
        itemed(said.get("command", "tidy", "text"), said.get("command", "tidy", "key"), shortcut(said, "tidy"));

    one.children().add(tidied);

    (void)tidied->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_tidy();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> undone =
        itemed(said.get("command", "undo", "text"), said.get("command", "undo", "key"), shortcut(said, "undo"));

    one.children().add(undone);

    (void)undone->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.undo_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> redone =
        itemed(said.get("command", "redo", "text"), said.get("command", "redo", "key"), shortcut(said, "redo"));

    one.children().add(redone);

    (void)redone->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.redo_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> chronicled =
        itemed(said.get("command", "history", "text"), said.get("command", "history", "key"), "");

    one.children().add(chronicled);

    (void)chronicled->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_history();

        return true;
    });

    // Mailboxes: the list, a new mailbox and Sync now.
    const std::shared_ptr<talcite::ui::MenuItem> mailed =
        itemed(said.get("command", "mail", "text"), said.get("command", "mail", "key"), "");

    one.children().add(mailed);

    (void)mailed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.mailroom_->open_list();

        return true;
    });

    // Sharing: an invitation from what the panel points at, the list of invitations, what was
    // received from others, and friends.
    const auto shared = [&one, &said](const char* key) {
        const std::shared_ptr<talcite::ui::MenuItem> item =
            itemed(said.get("command", key, "text"), said.get("command", key, "key"), "");

        one.children().add(item);

        return item;
    };

    (void)shared("share")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_share();

        return true;
    });

    (void)shared("invitations")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_invitations();

        return true;
    });

    (void)shared("received")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_received();

        return true;
    });

    (void)shared("friends")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_friends();

        return true;
    });

    // Screen list as in Midnight Commander. The screen list does not belong to the panels: the
    // panels send themselves the same key that `Program` listens for, just as the fields of the
    // viewer's key bar send the card a space.
    const std::shared_ptr<talcite::ui::MenuItem> listed =
        itemed(said.get("command", "screens", "text"), said.get("command", "screens", "key"), "Alt+`");

    one.children().add(listed);

    (void)listed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        talcite::ui::KeyEvent what{talcite::ui::Key{U'`', talcite::ui::Mods{.alt = true}}};

        (void)panels.dispatch(what);

        return true;
    });
}

// The Options menu as in Midnight Commander (create_options_menu), but with a single options
// window: Midnight Commander has nine separate windows here, twa one with a list of sections. Below
// it comes About....
void Panels::Menus::options_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("options", "open", "text"), said.get("options", "open", "key"));

    (void)made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_options();

        return true;
    });

    one.children().add(made);

    // About... stands here because the bar follows Midnight Commander and has no help menu; the list
    // of keys is F1.
    const std::shared_ptr<talcite::ui::MenuItem> about =
        itemed(said.get("options", "about", "text"), said.get("options", "about", "key"));

    (void)about->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_about();

        return true;
    });

    one.children().add(about);
}

// The Left and Right menus as in Midnight Commander (create_panel_menu in filemanager.c): the panel
// modes, then format, sort order, filter and encoding, then connections, and refreshing last. The
// modes, Sort order..., Filter..., This computer, Go to... and Rescan work; the rest stands in its
// place and waits for something to do.
void Panels::Menus::panel_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel) {
    const Lang& said = Lang::instance();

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

    (void)put("listing")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::listing);

        return true;
    });
    (void)put("quick", "C-x q")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::quick);

        return true;
    });
    (void)put("info", "C-x i")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::info);

        return true;
    });
    (void)put("tree");
    (void)put("panelize");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());
    (void)put("format");

    (void)put("sort")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        sorting(panels);

        return true;
    });
    (void)put("filter")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        filtering(panels);

        return true;
    });
    (void)put("encoding");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());
    (void)put("ftp");
    (void)put("shell");
    (void)put("sftp");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    // This computer under the key of the side, and Go to... under the shortcut from `Lang`: the
    // hint says what works without the menu.
    const talcite::ui::Code side = panel == panels.left() ? talcite::ui::Code::f1 : talcite::ui::Code::f2;

    (void)put("computer", talcite::ui::to_string(talcite::ui::Key{side, talcite::ui::Mods{.alt = true}}))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            panels.shown(panel);
            panel->table()->focus();
            panels.visit(panel, {});

            return true;
        });

    (void)put("destination", key_shown(said.get("panel", "destination", "shortcut")))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            panels.shown(panel);
            panel->table()->focus();
            panels.open_destination();

            return true;
        });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    (void)put("rescan", "C-r")->on<talcite::ui::PickEvent>(
        [&panels, panel](talcite::ui::PickEvent&) {
            panels.visit(panel, panel->where());

            return true;
        });
}

// F7: asks for the name of a new folder, relative to the active panel (an absolute one works too,
// since `/` knows what to do with it).
void Panels::Menus::making(Panels& panels) {
    if (panels.active()->computer()) return;

    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("make", "title"), said.get("make", "prompt"), "");
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        // The field gives UTF-8, while a path built from a std::string under MSVC reads the bytes as
        // ANSI; without `from_string` a folder typed with non-ASCII letters would get a different
        // name than the one typed.
        const std::filesystem::path where = panels.active()->where() / talcite::fs::from_string(one->value());

        panels.tend(talcite::fs::make_folder(where).here().fail(blamed(panels, "make", where)), where.parent_path());

        return false;
    });

    panels.modals()->open(asked);
}

// F8: the question as in Midnight Commander (Delete file or Delete directory with the name, or
// Delete 3 files?), then the erasing queue.
void Panels::Menus::erasing(Panels& panels) {
    const std::vector<const talcite::fs::Entry*> targets = panels.active()->targets();

    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    const Lang& said = Lang::instance();

    // A yes/no question in the error colors, the way Midnight Commander asks before deleting.
    const auto asked = std::make_shared<Question>(said.get("erase", "title"), phrased("erase", targets), true,
                                                  std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, these, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && one->value() == "yes") Batch::start(panels, Batch::Action::erase, these, {});

        return false;
    });

    panels.modals()->open(asked);
}

// F5 and F6: Copy file "name" to: (or Copy 3 files to:) and a field with the folder of the other
// panel, as in Midnight Commander. A target that is a folder means "under its own name", and with
// several entries it must be one; otherwise it is the new path of a single entry. A target in a film
// library may turn the copy into a drop with a plan; the screen decides that (`delivered`).
void Panels::Menus::carrying(Panels& panels, Batch::Action action) {
    const std::vector<const talcite::fs::Entry*> targets = panels.active()->targets();

    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    const Lang& said = Lang::instance();

    const char* what = Batch::key(action);

    const std::shared_ptr<Panel>& other =
        panels.active() == panels.left() ? panels.right() : panels.left();

    const auto asked =
        std::make_shared<Prompt>(said.get(what, "title"), phrased(what, targets), talcite::fs::to_string(other->where()));
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, these, action, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed())
            panels.delivered(these, talcite::fs::from_string(one->value()), action == Batch::Action::move);

        return false;
    });

    panels.modals()->open(asked);
}

// F3 on a file: the viewer, a separate screen, so the panels only say which file (`ViewEvent`). On
// a folder and on ".." nothing happens; Midnight Commander enters the folder then, which will come
// with the rest of the folder operations. The key bar and the View item of the File menu share this
// one entry point.
void Panels::Menus::viewing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held != nullptr && held->kind == talcite::fs::Kind::file) panels.view(held->where);
}

// F4 on a file: the editor, a separate screen, so the panels only say which file (`EditEvent`). A
// folder is not edited. The key bar and the Edit item of the File menu share this one entry point.
void Panels::Menus::editing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held != nullptr && held->kind == talcite::fs::Kind::file) panels.edit(held->where);
}

// The menu bar as in Midnight Commander: Left, File, Command, Options, Right.
void Panels::Menus::penned(Panels& panels) {
    const Lang& said = Lang::instance();

    // A title in the bar gets a hot letter just like a menu item, from `menu.file.text` and
    // `menu.file.key`. talcite already supports this: `Menubar::handle` hands the key to the titles
    // in its default branch, and `Menu` inherits from `KeyedNode` and catches it itself. The titles
    // only need to be given their keys, so that `marking` has a letter to underline and the letter
    // opens its menu after F9.
    //
    // The letter works only while the bar is active, that is after F9; that is how talcite works and
    // how Midnight Commander behaves. If it worked all the time, F typed over a panel would open the
    // File menu.
    for (const char* title : {"left", "file", "command", "options", "right"}) {
        const std::shared_ptr<talcite::ui::Menu> one =
            panels.menubar()->add(said.get("menu", title, "text"));

        const std::string& key = said.get("menu", title, "key");

        std::size_t at = 0;

        if (!key.empty()) one->keys().add(talcite::ui::Key{talcite::utf8::decode(key, at)});

        if (std::string_view{title} == "left") panel_menu(*one, panels, panels.left());
        if (std::string_view{title} == "right") panel_menu(*one, panels, panels.right());
        if (std::string_view{title} == "file") file_menu(*one, panels);
        if (std::string_view{title} == "command") command_menu(*one, panels);
        if (std::string_view{title} == "options") options_menu(*one, panels);
    }
}

// The key bar of the panels, with the Midnight Commander labels from `Lang`. It is built when the
// screen is born and after the language changes in the options, together with the menu bar; the
// viewer and the editor are separate screens with bars of their own.
void Panels::Menus::legended(Panels& one) {
    using talcite::ui::Code;

    talcite::ui::Legend& legend = *one.legend();

    legend.clear();

    constexpr std::array<std::pair<Code, const char*>, 10> fields{{{Code::f1, "help"},
                                                                   {Code::f2, "menu"},
                                                                   {Code::f3, "view"},
                                                                   {Code::f4, "edit"},
                                                                   {Code::f5, "copy"},
                                                                   {Code::f6, "move"},
                                                                   {Code::f7, "mkdir"},
                                                                   {Code::f8, "delete"},
                                                                   {Code::f9, "pull"},
                                                                   {Code::f10, "quit"}}};

    for (const auto& [key, text] : fields)
        (void)lively(legend, "legend", key, text)->on<talcite::ui::PickEvent>([&one, key](talcite::ui::PickEvent&) {
            switch (key) {
                case Code::f1: one.open_help(); break;
                // F2 is the user menu: `Handbook` from handbook.json, like .mc.menu in Midnight
                // Commander, only in JSON.
                case Code::f2: one.open_user_menu(); break;
                case Code::f3: viewing(one); break;
                case Code::f4: editing(one); break;
                case Code::f5: carrying(one, Batch::Action::copy); break;
                case Code::f6: carrying(one, Batch::Action::move); break;
                case Code::f7: making(one); break;
                case Code::f8: erasing(one); break;
                // The field does exactly what the F9 key does: it toggles the bar. Focusing a menu
                // instead would open Left, while the key takes the bar folded.
                case Code::f9:
                    if (one.menubar()->current() == nullptr) one.menubar()->enter();
                    else one.menubar()->leave();

                    break;
                case Code::f10: one.quit(); break;
                default: break;
            }

            return true;
        });
}

// The key bar tells the truth about the active panel. This computer has no files, so F2-F8 have
// nothing to work on: the fields go dim and come back when the active panel stands in a folder
// again. Called after every change of the active panel and after every visit.
void Panels::Menus::governed(Panels& one) {
    const bool files = !one.active()->computer();

    const auto& items = one.legend()->items();

    for (std::size_t at = 1; at <= 7 && at < items.size(); ++at) items[at]->enabled(files);
}

// The File menu as in Midnight Commander (create_file_menu in filemanager.c): the same operations as
// the key bar, plus selecting by groups. It adds no operation of its own; each one works under its
// key, and the menu is a second entry point.
//
// The hint column carries the key that does the same without the menu, like C-r next to Rescan.
// Items that Midnight Commander has but twa cannot do yet (Chmod, Link, Quick cd) are left out: a
// menu should lead to operations, not announce plans.
void Panels::Menus::file_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const auto put = [&one, &said](const char* key, std::string hint = {}) {
        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("file", key, "text"), said.get("file", key, "key"), std::move(hint));

        one.children().add(made);

        return made;
    };

    (void)put("view", "F3")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        viewing(panels);

        return true;
    });
    (void)put("edit", "F4")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        editing(panels);

        return true;
    });
    (void)put("copy", "F5")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        carrying(panels, Batch::Action::copy);

        return true;
    });
    (void)put("move", "F6")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        carrying(panels, Batch::Action::move);

        return true;
    });
    (void)put("paste", "Ctrl+V")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        (void)panels.pasted(true);

        return true;
    });
    (void)put("mkdir", "F7")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        making(panels);

        return true;
    });
    (void)put("delete", "F8")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        erasing(panels);

        return true;
    });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    (void)put("select", "+")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        selecting(panels, true);

        return true;
    });
    (void)put("unselect", "-")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        selecting(panels, false);

        return true;
    });
    (void)put("invert", "*")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.active()->invert();

        return true;
    });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    const auto leaving =
        std::make_shared<talcite::ui::MenuItem>(said.get("menu", "quit"), "F10");

    (void)leaving->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.quit();

        return true;
    });

    one.children().add(leaving);
}

}
