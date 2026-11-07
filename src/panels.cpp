#include "twa/panels.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/following.hpp"
#include "talcite/child.hpp"
#include "talcite/choice.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/footed.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/message.hpp"
#include "talcite/pixels.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/share.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/layout.hpp"
#include "twa/about.hpp"
#include "twa/help.hpp"
#include "twa/handbook.hpp"
#include "twa/lang.hpp"
#include "twa/carddialog.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/places.hpp"
#include "twa/sharelogin.hpp"
#include "twa/roster.hpp"
#include "twa/skins.hpp"
#include "twa/preferences.hpp"
#include "twa/finddialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/sizes.hpp"
#include "archives.hpp"
#include "batch.hpp"
#include "cells.hpp"
#include "commandline.hpp"
#include "den.hpp"
#include "journal.hpp"
#include "libraries.hpp"
#include "looking.hpp"
#include "mailroom.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "pacing.hpp"
#include "postroom.hpp"
#include "prompts.hpp"
#include "recent.hpp"
#include "scales.hpp"
#include "searches.hpp"
#include "shareroom.hpp"
#include "stocks.hpp"
#include "subshell.hpp"
#include "tips.hpp"
#include "usermenu.hpp"

namespace twa::ui {

namespace {

// How many deeper looks at folders the session remembers (`remember`).
constexpr std::size_t inspected_most = 256;

// How many libraries "This computer" remembers (`known`).
constexpr std::size_t known_most = 16;

// How many network shares "This computer" lists after they were visited.
constexpr std::size_t shares_most = 8;

// How many places the "Go to..." history keeps (`went_to`).
constexpr std::size_t went_most = 20;

// How long a panel reads where it goes before its status line says so (`Panels::heading`): a
// folder read sooner comes without a word, so a quick entry does not flicker.
constexpr std::chrono::milliseconds heralding{300};

// Every button inside a window, at any depth, in tree order.
[[nodiscard]] std::vector<std::shared_ptr<talcite::ui::Button>> buttons_of(const talcite::ui::Node& one) {
    std::vector<std::shared_ptr<talcite::ui::Button>> made;

    for (const std::shared_ptr<talcite::ui::Node>& child : one.children()) {
        if (auto button = std::dynamic_pointer_cast<talcite::ui::Button>(child)) made.push_back(std::move(button));

        for (std::shared_ptr<talcite::ui::Button>& inner : buttons_of(*child)) made.push_back(std::move(inner));
    }

    return made;
}

// How sizes are written, from the settings. A value outside the list means the default, the way
// MC writes them.
Sizes sizes_of(const Settings& settings) {
    return Sizes{settings.get<std::string>("panel", "sizes") == "short",
                        settings.get<std::string>("panel", "units") == "1000",
                        settings.get<std::string>("panel", "prefixes") == "norm"};
}

using talcite::ui::Size;

}

// A screen as in Midnight Commander: the menu bar at the top, two panels, the hint line, the
// command line and the key bar at the bottom. MC's layout.c computes the panels' height as
// lines - menubar - message - command - keybar, and this is the same split. The key bar is the
// outer window and the menu bar sits inside it, so a dropped-down menu gets the rows down to the
// last but one and cannot paint over the key bar. The texts of the menu and the bar come from
// `Lang`; there are no literals here. The clipboard for files is the program's, the one its
// editors share; without one, Ctrl+C says that the clipboard did not take the files. The desktop
// opens files in the programs of the system (`open_file`); without one, a file opens nowhere.
// The screen's schedule keeps `time`: the real clock, or a manual one in the trials.
Panels::Panels(Settings& settings, codecs::Readers readers, std::vector<talcite::Seam<shelf::Source>> sources,
               talcite::Seam<talcite::ImageProvider> images, talcite::Seam<talcite::Clipboard> clipboard,
               talcite::Seam<talcite::Desktop> desktop, talcite::Clock& time)
    : Hooked<talcite::ui::Root>(time), settings_(settings), readers_(std::move(readers)), sources_(std::move(sources)), images_(std::move(images)),
      clipboard_(std::move(clipboard)), desktop_(std::move(desktop)),
      modals_(std::make_shared<talcite::ui::Modals>()),
      keybar_(std::make_shared<talcite::ui::KeyBar>()),
      menubar_(std::make_shared<talcite::ui::Menubar>()),
      left_(std::make_shared<Panel>()),
      right_(std::make_shared<Panel>()), active_(left_),
      hint_(std::make_shared<talcite::ui::Span>("")),
      command_(std::make_shared<CommandField>(*this)) {
    mailroom_ = std::make_shared<Mailroom>(*this);
    shareroom_ = std::make_shared<Shareroom>(*this);
    postroom_ = std::make_shared<Postroom>(*this);
    queue_ = std::make_shared<Queue>(*this);
    lookouts_ = std::make_shared<Lookouts>();
    subshell_ = std::make_shared<Subshell>(*this);

    // Two panels side by side: the left one in a box that wants half, the right one in a box with
    // no wish, which takes the rest; `Row` asks its children in turn about what is left. The split
    // is fixed at half; a slider as in MC can come when there is something to move it with.
    //
    // The boxes of the sides are kept (`sides_`): a box holds the panel or, in Quick view or Info
    // mode, a view in its place, while the panel waits outside the tree with all its state.
    const auto split = std::make_shared<talcite::ui::Row>();
    const auto column = std::make_shared<talcite::ui::Footed>();

    sides_[0] = std::make_shared<talcite::ui::Box>([](Size room) { return Size{room.wide / 2, room.high}; });
    sides_[1] = std::make_shared<talcite::ui::Box>();
    quick_ = std::make_shared<QuickView>(images_, readers_);
    info_ = std::make_shared<InfoView>(readers_, images_);
    tree_ = std::make_shared<DirectoryTree>();
    tree_view_ = std::make_shared<TreeView>(tree_);

    sides_[0]->children().add(left_);
    sides_[1]->children().add(right_);
    split->children().add(sides_[0]);
    split->children().add(sides_[1]);

    hint_->role("twa.hint");
    hint_->elide(talcite::ui::Elide::right);

    // The command line: the prompt with the active panel's folder, and the field, which takes what
    // is typed over the panels (`Commands`). The field stands in a box that takes the rest of the
    // row, one row high.
    const auto line = std::make_shared<talcite::ui::Row>();
    const auto rest = std::make_shared<talcite::ui::Box>([](Size room) { return Size{room.wide, std::min(room.high, 1)}; });

    rest->children().add(command_);
    line->children().add(std::make_shared<CommandPrompt>(*this));
    line->children().add(rest);

    keep(command_->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        Commands::submitted(*this);

        return true;
    }));

    // The hint line: the panel's sentence on the left, and at the right end, while they run, the
    // progress of the build of a local base, of the lookings through a library and of file
    // operations.
    const auto strip = std::make_shared<Strip>();
    const auto tray = std::make_shared<Tray>();

    tray->children().add(std::make_shared<Restocking>(restocks_));
    tray->children().add(std::make_shared<Looking>(lookouts_));
    tray->children().add(std::make_shared<Underway>(queue_->meter()));

    strip->role("twa.hint");
    strip->children().add(hint_);
    strip->children().add(tray);

    // The hint line stands right under the panels, since it speaks of them and of their jobs; the
    // terminal comes under it, in as many rows as the settings give it (`Dock`), none until its
    // shell starts (`start_shell`), and the command line right under the terminal: the output of
    // the shell and its prompt stand together, as in any terminal. Without the terminal it is MC's
    // order.
    column->children().add(split);
    column->children().add(strip);
    column->children().add(subshell_->dock());
    column->children().add(line);

    menubar_->content(column);
    keybar_->content(menubar_);

    // The modal layer is above everything: an error message covers the key bar too, as in MC.
    modals_->content(keybar_);

    children().add(modals_);

    rekeyed();

    // Sort order, hiding, "shelf only" and the columns come from the settings, the same for both
    // panels, from birth, before anything is entered; dropping menus down from F9 (like "Drop down
    // menus" in MC) goes to the bar. The panel does not know the settings: it gets the values.
    sizes(sizes_of(settings_));

    treed(settings_);

    for (const std::shared_ptr<Panel>& one : {left_, right_}) {
        one->sort(settled(settings_));
        one->hidden(settings_.get<bool>("panel", "hidden"));
        one->scrollbar(settings_.get<bool>("panel", "scrollbar"));
        one->only(settings_.get<bool>("shelf", "only"));
        one->columns(settings_.get<std::vector<std::string>>("panel", "columns"),
                     settings_.get<std::vector<std::string>>("shelf", "columns"));
    }

    menubar_->dropdown(settings_.get<bool>("appearance", "dropdown"));

    // A gesture of the mouse on a row that does not mark (`GestureEvent`) does what the settings
    // give it, as a key would: the cursor goes to the row first, so the action works on what was
    // clicked. A gesture no action has does nothing.
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        keep(one->on<GestureEvent>([this, weak = std::weak_ptr<Panel>{one}](GestureEvent& what) {
            const std::shared_ptr<Panel> kept = weak.lock();

            if (!kept) return false;

            const std::optional<Act> act = shortcuts_.struck(what.gesture());

            if (!act.has_value()) return true;

            kept->table()->focus();
            kept->table()->which(what.row());

            if (reachable(*act)) Menus::did(*this, *act);

            return true;
        }));

    // Enter on a panel is announced as a `PickEvent`, as in a talcite button and list item. The
    // panel only asks for a folder and does not know that folders are read from disk; the screen
    // asks `current()` what is under the cursor and enters it. The handler takes the event, because
    // nobody higher up waits for it. The handler holds the panel weakly: the handler lives in the
    // panel itself, and a strong pointer would keep the panel alive forever.
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        keep(one->on<talcite::ui::PickEvent>([this, weak = std::weak_ptr<Panel>{one}](talcite::ui::PickEvent&) {
            const std::shared_ptr<Panel> kept = weak.lock();

            if (!kept) return false;

            if (const Place* spot = kept->place()) {
                // A share from "This computer" goes the address way, with a login when the system
                // refuses.
                if (spot->group == Place::Group::share)
                    if (const auto share = talcite::fs::addressed(talcite::fs::to_string(spot->where))) {
                        approach(kept, *share);

                        return true;
                    }

                visit(kept, spot->where);
            } else if (const talcite::fs::Entry* held = kept->current()) visit(kept, held->where);

            return true;
        }));

    // The active panel is the one whose table took the focus last, like current_panel in MC. It is
    // remembered here, because a panel without the focus returns to the `twa.panel` role and there
    // is nothing to read it from afterwards; and the preview takes the focus away to the Viewer and
    // must know where to give it back. The panel is held weakly: the table is inside the panel, so
    // a strong pointer in its handler would be a cycle.
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        keep(one->table()->on<talcite::ui::FocusEvent>([this, weak = std::weak_ptr<Panel>{one}](talcite::ui::FocusEvent&) {
            if (const std::shared_ptr<Panel> kept = weak.lock(); kept && kept != active_) {
                active_ = kept;

                retell();

                subshell_->followed();
            }

            Menus::governed(*this);

            return false;
        }));

    // The cursor of the other panel may have moved, so the view in this panel's place looks again.
    // We listen on ourselves: the event travels up from the panel, and a panel outside the tree
    // says nothing anyway.
    keep(on<PointedEvent>([this](PointedEvent&) {
        looked();
        outlived();

        return false;
    }));

    // Cancel beside the bar of the queue or of a looking.
    keep(on<CancelEvent>([this](CancelEvent& what) {
        cancel(what.which());

        return true;
    }));

    // Insert on an entry waiting in the queue, or the mouse marking it, takes it out of the queue:
    // the panel has taken its mark off already.
    keep(on<WithdrawEvent>([this](WithdrawEvent& what) {
        queue_->withdrawn(what.where());

        return true;
    }));

    // A click on the footer of a filtered panel opens the filter window of that panel, as Filter...
    // in the menu of its side; so does a quick filter going on to the window, with the filter from
    // before it for Cancel.
    keep(on<FilterEvent>([this](FilterEvent& what) {
        for (const std::shared_ptr<Panel>& one : {left_, right_})
            if (what.target() == one.get() && modals_->current() == nullptr) Menus::filtering(*this, one, what.before());

        return true;
    }));

    // Stop at the end of a panel's status line gives up the reading of that panel, as Esc does.
    keep(on<AbandonEvent>([this](AbandonEvent& what) {
        for (std::size_t side = 0; side < 2; ++side)
            if (what.target() == panel_at(side).get()) (void)abandoned(side);

        return true;
    }));

    // A quick filter kept in a panel goes into the state, as a filter from its window does.
    keep(on<FilteredEvent>([this](FilteredEvent&) {
        placed();

        return true;
    }));

    // A click on a column header sets the sort order of the panel clicked, like OK in the sort
    // window of its side, and the state keeps it.
    keep(on<SortEvent>([this](SortEvent& what) {
        for (const std::shared_ptr<Panel>& one : {left_, right_})
            if (what.target() == one.get()) one->sort(what.sort());

        placed();

        return true;
    }));

    // A link followed anywhere on the screen, in a window over it too, says in the hint line when
    // its address went to the clipboard rather than to the browser (over ssh, without a graphical
    // session, for an address the program does not open), or nowhere; an address opened needs no
    // word, the browser shows it.
    keep(on<talcite::ui::FollowedEvent>([this](talcite::ui::FollowedEvent& what) {
        const Lang& said = Lang::instance();

        if (what.how() == talcite::Launched::copied) announce(filled(said.get("link", "copied"), {what.address()}));
        else if (what.how() == talcite::Launched::refused) announce(filled(said.get("link", "refused"), {what.address()}));

        return false;
    }));

    // The directory tree beside a panel: Enter sends the panel beside to the folder under the
    // cursor, the tree's keys come as `TreeEvent`s (from the window's tree too), and the key bar
    // speaks of the tree while it has the focus. The tree's file comes from the program
    // (`tree_at`); without one the tree lives only as long as the screen.
    keep(tree_view_->on<FolderEvent>([this](FolderEvent& what) {
        visit(beside_tree(), what.folder());

        return true;
    }));

    keep(on<TreeEvent>([this](TreeEvent& what) {
        treed(what);

        return true;
    }));

    // A button of Info: the change of the thing it shows (`changing.cpp`).
    keep(info_->on<ChangeEvent>([this](ChangeEvent& what) {
        info_changed(what.what(), what.pointed());

        return true;
    }));

    keep(tree_view_->body()->on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        Menus::labelled(*this);
        Menus::governed(*this);

        return false;
    }));

    keep(tree_view_->body()->on<talcite::ui::UnfocusEvent>([this](talcite::ui::UnfocusEvent&) {
        Menus::labelled(*this);
        Menus::governed(*this);

        return false;
    }));

    // The focus starts on the left panel; this also sets `active_`, through the same handler.
    left_->table()->focus();
}


// Announces that the program is to end. "The program is to end" and "the display settings
// changed" are events, not slots for a function. The screen does not know, and is not meant to
// know, what happens to them: `Program` is held by whoever owns the terminal and stops it, and that
// owner also knows the `Term` to reconfigure. An event needs no single slot, no single listener
// and no check for emptiness at every use, and it travels up the tree like any other.
//
// `Handler::trigger` is protected, so only `Panels` can call it on itself; the menu and the key
// bar (`Panels::Menus`) call these methods as a nested class.
//
// While something is unfinished, quitting asks first and names it: the jobs of the queue, the
// running one with the entry it is at and those waiting behind it, and a command still running in
// the terminal under the panels, which quitting hangs up with its shell. Cancel is the primary
// button, so Enter and Esc leave everything running. Stop and quit closes the queue safely
// (`Queue::closing`): the waiting jobs go, and the running one finishes or takes back what it is
// at and starts nothing more. Meanwhile a window without buttons says what twa waits for
// (`ending_`); once the queue is idle, the program ends (`departed`, from `hauled`). That window
// takes the keys and the clicks, so F10 and the menu do not come here again meanwhile. What was
// running may have ended while the question stood: then the program ends at once.
void Panels::quit() {
    const bool hauling = queue_->busy();
    const bool commanding = subshell_->busy();

    if (!hauling && !commanding) {
        QuitEvent what;

        (void)trigger(what);

        return;
    }

    const Lang& said = Lang::instance();

    std::string text = said.get("leave", "unfinished");

    for (const std::string& one : queue_->unfinished()) text += "\n" + one;

    if (commanding) text += "\n" + said.get("leave", "terminal");

    text += "\n";

    if (hauling) text += "\n" + said.get("leave", "safely");

    if (commanding) text += "\n" + said.get("leave", "hung");

    const std::shared_ptr<Confirm> asked = confirmed(*modals_, said.get("leave", "title"), text, "leave", "go");
    const std::weak_ptr<Confirm> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->agreed()) return false;

        leaving_ = true;

        // A job resting for a plan being counted would never reach its end.
        yielded();

        if (!queue_->busy()) {
            departed();

            return false;
        }

        const Lang& words = Lang::instance();
        const auto ending = std::make_shared<Hooked<talcite::ui::Message>>(
            words.get("leave", "ending"), filled(words.get("leave", "waiting"), {queue_->doing()}), unboxed);

        ending_ = ending;
        modals_->open(ending);

        queue_->closing();

        return false;
    }));
}

// The queue has closed after Stop and quit, or there was only a command in the terminal: the
// window that waited goes and the program ends. Should the program stay after all (an editor
// keeps its unsaved file), the panels are as before: F10 asks again, and the queue rests for a
// plan being counted, as it did.
void Panels::departed() {
    leaving_ = false;

    yielded();

    if (const auto window = ending_.lock()) window->close();

    QuitEvent what;

    (void)trigger(what);
}

// Starts the shell of the terminal under the panels, in the active panel's folder, or at home on
// This computer. `Program` calls it once the panels stand where they start; until then, and without
// it, commands take the whole screen.
void Panels::start_shell() { subshell_->open(folder_of(*active_)); }

// Before the program ends: the terminal's shell is hung up and its startup files are removed, and
// so is the folder of the members F3 and Enter took out of archives (a file a program still holds
// open stays, on Windows), on the pool.
talcite::Promise<void> Panels::parted() {
    std::vector<talcite::Promise<void>> both;

    both.push_back(subshell_->parted());

    if (!scratch_.empty()) both.push_back(talcite::fs::erase(scratch_).recover([](const std::exception&) {}));

    return talcite::all(std::move(both));
}

// The folder a command from the command line runs in: the shell's own when it does not follow the
// panel, the active panel's otherwise (`folder_of`); empty on This computer and when the shell has
// not told it.
std::filesystem::path Panels::command_folder() const {
    if (const std::optional<std::filesystem::path> own = subshell_->folder()) return *own;

    return folder_of(*active_);
}

// The folder on the disk a panel stands in, for a shell and a command: its own folder, the folder
// that holds the archive's file in an archive, nothing on This computer.
std::filesystem::path Panels::folder_of(const Panel& one) {
    if (one.computer()) return {};

    if (const Inside* in = one.inside(); in != nullptr) return in->outermost().archive.where().parent_path();

    return one.where();
}

// Opens a window that comes by itself, not as the answer to a key: a question from the queue in the
// middle of copying, a mailbox asking for consent after a job wrote into it, a friend's delivery.
// Such a window must not take a key that was meant for something else, so for a moment after it
// appears it withholds every answer (`panel.guard`, in milliseconds; zero turns it off): keys are
// swallowed before the focus (`foresee`), and its buttons are dimmed, which also stops a click and
// shows that the window is not listening yet. The moment counts from the first frame that shows the
// window on top (`paint`), so a window that opened while another screen was in front waits until it
// is seen. The button that had the focus gets it back when the guard is lifted. While twa waits
// to quit after Stop and quit (`leaving_`) nothing comes: the program ends a moment later, so the
// window would only flash. The result of a plan stays in the library's history.
void Panels::unbidden(const std::shared_ptr<talcite::ui::Modal>& one) {
    if (leaving_) return;

    modals_->open(one);

    const int lasting = std::clamp(settings_.get<int>("panel", "guard"), 0, guard_most);

    if (lasting == 0) return;

    Guard made;

    made.window = one;
    made.lasting = std::chrono::milliseconds{lasting};

    if (talcite::ui::Node* focused = focused_node(); focused != nullptr) made.focus = focused->weak_from_this();

    for (const std::shared_ptr<talcite::ui::Button>& button : buttons_of(*one)) {
        if (!button->enabled()) continue;

        button->enabled(false);

        made.dimmed.push_back(button);
    }

    guards_.push_back(std::move(made));
}

// Lifts the guards whose moment has passed: the dimmed buttons come back and the focus returns
// where it was. A guard whose window has closed meanwhile simply goes.
void Panels::lifted(std::chrono::steady_clock::time_point now) {
    std::erase_if(guards_, [now](Guard& one) {
        if (one.window.expired()) return true;

        if (!one.since.has_value() || now - *one.since < one.lasting) return false;

        for (const std::weak_ptr<talcite::ui::Button>& each : one.dimmed)
            if (const auto button = each.lock()) button->enabled(true);

        if (const auto node = one.focus.lock(); node != nullptr && node->focusable()) node->focus();

        return true;
    });
}

// Whether the window on top still withholds its answers, after lifting the guards whose moment has
// passed; a window not yet shown withholds too.
bool Panels::withheld() {
    lifted(schedule().now());

    return withholding();
}

// Whether the window on top is guarded and its moment has not passed yet. It does not lift
// anything, so it can be asked from anywhere. The moment is measured on the screen's clock, which
// `root()`, the screen itself, gives also here.
bool Panels::withholding() const {
    const talcite::ui::Modal* top = modals_->current();

    if (top == nullptr) return false;

    const auto now = root()->schedule().now();

    for (const Guard& one : guards_) {
        if (one.window.lock().get() != top) continue;

        return !one.since.has_value() || now - *one.since < one.lasting;
    }

    return false;
}

// Before drawing: guards whose moment has passed are lifted, and the window on top starts its
// moment with the first frame that shows it. The tree is settled before the drawing begins. A
// started guard makes an appointment with the screen's schedule for the end of its moment
// (`lifting`), so the next frame comes then and the dimmed buttons light up without waiting for a
// key. The moment is measured on the clock the appointment is made on, the screen's (`time`: the
// real one, or a manual one in the trials), so the appointment never comes before the moment ends.
void Panels::layout(talcite::ui::Size given) {
    const auto now = schedule().now();

    subshell_->framed();

    lifted(now);

    if (const talcite::ui::Modal* top = modals_->current(); top != nullptr)
        for (Guard& one : guards_)
            if (one.window.lock().get() == top && !one.since.has_value()) {
                one.since = now;
                one.lifting = schedule().after(one.lasting, [] {});
            }

    Root::layout(given);
}

// Stops the file operations after a question: the running one and those waiting behind it. The
// question names how many wait, since they go too. With nothing running there is nothing to ask.
void Panels::halt() {
    if (!queue_->busy()) return;

    const Lang& said = Lang::instance();

    std::string text = said.get("halt", "ask");

    if (queue_->waiting() > 0) text += "\n" + filled(said.get("halt", "waiting"), {std::to_string(queue_->waiting())});

    const auto asked = std::make_shared<Question>(said.get("halt", "title"), text, true,
                                                  std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && one->value() == "yes") queue_->halt();

        return false;
    }));

    modals_->open(asked);
}

// The key of Cancel: it stops the work that began last of those running, a looking or the job of
// the queue, as Cancel beside its bar would (`cancel(Work)`). With nothing running it does nothing.
void Panels::cancel() {
    std::optional<Work> latest;
    std::chrono::steady_clock::time_point since;

    if (queue_->busy()) {
        latest = Work::queue;
        since = queue_->meter()->since;
    }

    for (const Work which : {Work::library, Work::drop})
        if (const Lookout& one = lookouts_->of(which); one.active && (!latest || one.since > since)) {
            latest = which;
            since = one.since;
        }

    if (latest) cancel(*latest);
}

// Cancel beside a bar: beside that of the queue the running job stops, and those waiting go on
// (Stop, `halt`, is the one that empties the whole queue); beside that of a looking the looking
// ends, and no window comes of it.
void Panels::cancel(Work which) {
    if (which == Work::queue) {
        queue_->cancel();

        return;
    }

    stop_looking(which);
}

// Claims the looking `which` for the library at `root`, with the sentence the hint line shows
// beside its bar (`said`). One looking of each kind runs at a time: while one runs, another one is
// refused and the hint line says what runs and that Cancel beside the bar stops it, so nothing is
// broken off without a word. The caller then hands the work over (`keep_looking`).
bool Panels::look_out(Work which, std::filesystem::path root, std::string said) {
    Lookout& one = lookouts_->of(which);

    if (one.active) {
        tell(side_of(active_),
             filled(Lang::instance().get("looking", "busy"), {talcite::fs::to_string(one.root.filename())}));

        return false;
    }

    one.active = true;
    one.root = std::move(root);
    one.said = std::move(said);
    one.since = std::chrono::steady_clock::now();

    yielded();

    return true;
}

// Holds the work of a claimed looking, which ends in the loop's thread with what it found (a
// window, a message), and frees the looking when it ends. A promise is never let go from its own
// continuation; the work that ended stays until the next looking of the kind takes its place.
void Panels::keep_looking(Work which, talcite::Promise<void> work) {
    std::optional<talcite::Promise<void>>& slot = which == Work::drop ? dropping_ : tidying_;

    slot.reset();

    slot.emplace(std::move(work).then([this, which] {
        lookouts_->of(which).active = false;

        yielded();
    }));
}

// Cancel of a looking: its work is let go, so nothing comes of it, and the looking is free.
void Panels::stop_looking(Work which) {
    if (which == Work::queue) return;

    (which == Work::drop ? dropping_ : tidying_).reset();

    lookouts_->of(which).active = false;

    yielded();
}

// Whether the program's own work holds the library at `root` now: a looking through it for a plan,
// or a job of the queue on it. Removing the library meanwhile would pull the ground from under it.
bool Panels::engaged(const std::filesystem::path& root) const {
    return (lookouts_->library.active && twa::within(lookouts_->library.root, root)) || queue_->holds(root);
}

// Whether a job of the queue works on the library `root` lies in, so it takes no second plan now: a
// plan counted on the disk before the first one has run would be stale at once. The hint line says
// so. A looking through the library is the looking's own business (`look_out`).
bool Panels::busy_with(const std::filesystem::path& root) {
    if (!queue_->holds(root)) return false;

    tell(side_of(active_), filled(Lang::instance().get("library", "busy"), {talcite::fs::to_string(root.filename())}));

    return true;
}

// Whether file operations run or wait in the queue.
bool Panels::hauling() const { return queue_->busy(); }

// The queue started or ended a job: the File menu's Stop item is live only while something runs.
void Panels::hauled() {
    if (const auto item = halting_.lock()) item->enabled(queue_->busy());

    // A job has ended, or the queue stopped: the full reading each panel is owed may go now
    // (`haul_unseen`).
    for (std::size_t side = 0; side < 2; ++side) rested(side);

    // Quitting waited for the queue (`quit`).
    if (leaving_ && !queue_->busy()) departed();
}

// An entry joins the queue of file operations or leaves it (`on`): both panels count it, whatever
// they show, so either panel standing in the entry's folder dims it, now or when it comes there.
// Joining also takes its mark off: the job has it now, the dimming tells that, and a mark left
// behind would take the entry into the next operation again, whatever this job made of it (a file
// skipped or failed is told by the job's result).
void Panels::queued(const std::filesystem::path& where, bool on) {
    left_->queued(where, on);
    right_->queued(where, on);

    if (!on) return;

    left_->unmark(where);
    right_->unmark(where);
}

// A job has taken an entry and works on it, or is done with it (`on`): both panels count it, so it
// stays dimmed in either until the job is done.
void Panels::underway(const std::filesystem::path& where, bool on) {
    left_->underway(where, on);
    right_->underway(where, on);
}

// What a new action of the active panel works on (`Panel::targets`), without what the queue will
// take away from here (`Queue::taken`: moved or deleted by a job that waits or runs), so a second
// F6 does not move again what is on its way. What the queue only copies stays, so "copy, then
// delete the source" can wait in the queue in that order.
std::vector<const talcite::fs::Entry*> Panels::targets() const {
    std::vector<const talcite::fs::Entry*> made = active_->targets();

    const std::set<std::filesystem::path> taken = queue_->taken();

    std::erase_if(made, [&taken](const talcite::fs::Entry* one) { return taken.contains(one->where); });

    return made;
}

// Whether the active panel gives an action nothing only because the queue takes all of it away
// (`targets`); the hint line says so, and the action does not start.
bool Panels::held_back() {
    if (active_->computer()) return false;

    const std::vector<const talcite::fs::Entry*> chosen = active_->targets();

    if (chosen.empty()) return false;

    const std::set<std::filesystem::path> taken = queue_->taken();

    if (!std::all_of(chosen.begin(), chosen.end(), [&taken](const talcite::fs::Entry* one) { return taken.contains(one->where); })) return false;

    tell(side_of(active_), Lang::instance().get("queue", "held"));

    return true;
}

// The person comes first: while a plan the person asked for is being counted (a looking,
// `Lookout`), the queue rests (`Queue::rested`), so its copying does not hold the disk and the
// network the plan reads; it goes on when the plan window comes or the looking ends in any other
// way. While the program waits for the queue to quit (`leaving_`), it does not rest.
void Panels::yielded() { queue_->rested(!leaving_ && (lookouts_->library.active || lookouts_->drop.active)); }

// F3 on a file: the viewer is a separate screen the panels do not know, so we say what the user
// wants to view, and whoever holds the screens creates and shows the viewer. A member of an
// archive is viewed from its copy (`where`) under its path through the archive (`seen`).
void Panels::view(std::filesystem::path where, std::filesystem::path seen) {
    ViewEvent what{std::move(where), std::move(seen)};

    (void)trigger(what);
}

// F4 on a file: the editor is a separate screen the panels do not know, so we say what the user
// wants to edit, and whoever holds the screens creates and shows the editor.
void Panels::edit(std::filesystem::path where) {
    EditEvent what{std::move(where)};

    (void)trigger(what);
}

// The panels standing in `folder` are read again: after a save in the editor, which lives in
// another root and does not know about panels, after background work and after a command from the
// user menu. An empty path means no folder, so it refreshes nothing, not even a panel that has not
// been anywhere yet.
//
// Refreshes are merged. F5 on a thousand files finishes a thousand operations, and each would ask
// for a reading of the target folder, together with the shelf scan and the weighing, interrupting
// the previous one. So while a reading of this panel is running, a request is only recorded
// (`again_`), and after it ends one reading goes for all that came in the meantime
// (`refresh_owed`). In a library the shelf scan and the lens of the folder are not interrupted
// either: copying two hundred films into a library root takes longer per film than its scan, and
// restarting the scan after every film would never let one finish. While they run, a refresh reads
// only the listing (`relist`), so that a deleted or new entry shows at once, and the shelf work is
// owed (`owed_`): one full reading goes when it ends (`rested`).
void Panels::revisit(const std::filesystem::path& folder) {
    if (folder.empty()) return;

    for (const std::shared_ptr<Panel>& one : {left_, right_})
        if (!one->computer() && one->where() == folder) owe(side_of(one));

    // The directory tree reads a folder it has read before again, so that a folder made, moved or
    // deleted by twa shows in it.
    if (tree_->scanned(folder)) rescanned(folder);
}

// A refresh request for the panel on this side: recorded while a reading runs, otherwise it goes.
void Panels::owe(std::size_t side) {
    again_[side] = true;

    if (begun_[side] == ended_[side]) refresh_owed(side);
}

// The panel on this side listens to the folder it shows (`listened`), so that a change made outside
// twa shows by itself: a file another program copies in, deletes or renames. A new folder replaces
// the listening, giving up the old one, with the `watch` its visit set up before reading it, and
// This computer has none. The same folder keeps the listening it has. A panel in an archive
// listens to the folder that holds the archive's file, which tells when the file changes.
void Panels::listen(std::size_t side, talcite::fs::Watch watch) {
    const std::shared_ptr<Panel>& one = panel_at(side);
    const std::filesystem::path folder = one->inside() != nullptr ? one->inside()->outermost().archive.where().parent_path() : one->where();

    if (one->computer() || folder.empty()) {
        hearings_[side].reset();
        heeded_[side].clear();

        return;
    }

    if (hearings_[side] && heeded_[side] == folder) return;

    heeded_[side] = folder;
    hearings_[side] = listened(folder, std::move(watch)).recover([](const std::exception&) {});
}

// Listens to the folder through talcite (inotify, ReadDirectoryChangesW, or looking in on a share
// whose system does not tell), batch by batch, on the loop. After a batch it waits a moment
// (`watch_settling`): the changes that come meanwhile, the growing file of a copy above all, wait
// in the watch and come as one batch, so a stream of them reads the folder at most once in that
// time instead of without a break. The watch comes from the visit, set up before the reading;
// without one (its setup failed) it is set up here. A folder that cannot be watched simply is not:
// the request fails and the panel stays as it is, refreshed by twa's own work.
talcite::Promise<void> Panels::listened(std::filesystem::path where, talcite::fs::Watch watch) {

    if (!watch.held()) watch = co_await talcite::fs::watch(where).here();

    for (;;) {
        const std::vector<talcite::fs::Change> got = co_await watch.next().here();

        heard(where, got);

        co_await talcite::later(watch_settling).here();
    }
}

// Changes heard in a folder: the panels standing there read it again. When files only changed
// (written to, grown), the listing alone is read again (`relist`), which keeps the shelf items:
// a film being copied in changes its size many times, and each time a scan of the library would
// start anew. Anything else (an entry came, went, was renamed, or the watch lost count) is a full
// refresh. A reading under way takes a request instead and goes once it ends. A panel in an
// archive whose folder this is opens the archive again, but only when its file or the folder itself
// is among the changes (or the watch lost count): the other files of the folder are nothing to it.
void Panels::heard(const std::filesystem::path& where, const std::vector<talcite::fs::Change>& got) {
    const bool light = std::all_of(got.begin(), got.end(), [](const talcite::fs::Change& one) { return one.kind == talcite::fs::Change::Kind::modified; });

    for (const std::shared_ptr<Panel>& one : {left_, right_}) {
        const std::size_t side = side_of(one);

        if (const Inside* in = one->inside(); in != nullptr) {
            const std::filesystem::path& file = in->outermost().archive.where();

            const bool touched = std::any_of(got.begin(), got.end(), [&file, &where](const talcite::fs::Change& each) {
                return each.kind == talcite::fs::Change::Kind::overflow || each.where == file || each.was == file || each.where == where;
            });

            if (file.parent_path() == where && touched) owe(side);

            continue;
        }

        if (one->computer() || one->where() != where) continue;

        if (light && begun_[side] == ended_[side]) relist(one);
        else owe(side);
    }
}

// The end of a reading: successful, failed or interrupted by a newer one. Only the newest counts;
// whatever the panel is owed then goes (`refresh_owed`), from a separate promise, not from here:
// this is the continuation of the promise that `visit` would replace.
void Panels::visited(std::size_t side, std::uint64_t which) {
    if (begun_[side] != which) return;

    ended_[side] = which;

    waited_out(side);

    if (!again_[side] && !owed_[side]) return;

    tend(talcite::ready().here().then([this, side] {
        if (begun_[side] == ended_[side]) refresh_owed(side);
    }),
         {});
}

// The side of a panel, the index of everything `Panels` keeps per side: 1 for the right panel and 0
// for the left. One rule for every place that asks, so that no two count it differently.
std::size_t Panels::side_of(const std::shared_ptr<Panel>& one) const { return one == right_ ? 1 : 0; }

// The panel on `side`, by the rule of `side_of`: the right one for 1, the left one otherwise.
const std::shared_ptr<Panel>& Panels::panel_at(std::size_t side) const { return side == 1 ? right_ : left_; }

// The panel on the other side of `one`.
const std::shared_ptr<Panel>& Panels::opposite(const std::shared_ptr<Panel>& one) const { return one == left_ ? right_ : left_; }

// A reading of `target` (an empty path: This computer) begins on the panel of `side`; its number.
// The previous reading of this panel is cancelled: dropping its promise stops its listing on the
// pool. The number is assigned before that: its `finally` comes once its work has stopped and must
// see that it is not the newest. A reading of the place shown is everything a refresh asks for; an
// entry elsewhere settles what this place is owed only once it succeeds (`succeeded`), since after
// a failure or Esc the panel stays here. A refresh of the folder shown that this entry cancels is
// still owed to that folder, should the entry fail.
std::uint64_t Panels::entering(std::size_t side, const std::shared_ptr<Panel>& one, const std::filesystem::path& target) {
    const bool here = target.empty() ? one->computer() : !one->computer() && one->location() == target;

    if (begun_[side] != ended_[side] && reading_[side] == one->location() && !one->computer() && !here) again_[side] = true;

    const std::uint64_t which = ++begun_[side];

    reading_[side] = target;

    if (here) {
        again_[side] = false;
        owed_[side] = false;
    }

    visits_[side].reset();
    proposals_[side].reset();

    return which;
}

// The reading `which` of the panel of `side` came: the work of the place the panel showed until
// now ends, the shelf scan of a library, its lens and its scales included, and after an entry
// `elsewhere` so does what that place was owed. A refresh keeps the requests made while it ran: it
// may have read the place before the change they announce.
void Panels::succeeded(std::size_t side, std::uint64_t which, bool elsewhere) {
    held_[side] = which;

    scans_[side].reset();
    lenses_[side].reset();
    scales_[side].reset();

    if (elsewhere) {
        again_[side] = false;
        owed_[side] = false;
    }
}

// The panel goes to `where`: a reading of another folder, or the wait for a remembered place or a
// share. Once that has taken a while (`heralding`), the panel's status line says so with Stop
// (`Panel::reading`); while it already says so, it names the new folder at once. The end of the
// wait takes it back (`waited_out`).
void Panels::heading(std::size_t side, const std::filesystem::path& where) {
    const std::shared_ptr<Panel>& one = panel_at(side);
    const std::filesystem::path name = where.filename();
    std::string named = talcite::fs::to_string(name.empty() ? where : name);

    if (one->reading()) {
        one->reading(std::move(named));

        return;
    }

    heralds_[side] = schedule().after(heralding, [this, side, named = std::move(named)] {
        panel_at(side)->reading(named);
    });
}

// A wait of the panel may have ended: when no reading runs and no place is awaited, the status
// line no longer says that the panel goes anywhere, and what would have said it does not come.
void Panels::waited_out(std::size_t side) {
    if (expected_[side] || begun_[side] != ended_[side]) return;

    heralds_[side].stop();

    panel_at(side)->reading(std::nullopt);
}

// Esc, or Stop in the status line: gives up the panel's wait for a remembered place or a share and
// its reading still running, and says whether there was one. The panel stays where it was, and a
// panel that has not been anywhere yet goes to "This computer". The abandoned reading ends here
// for the panel, not when its listing finally gives up on the pool: a refresh asked for meanwhile
// goes at once.
bool Panels::abandoned(std::size_t side) {
    if (!expected_[side] && begun_[side] == ended_[side]) return false;

    const std::shared_ptr<Panel>& one = panel_at(side);

    arrivals_[side].reset();
    approaches_[side].reset();
    seekings_[side].reset();
    fetchings_[side].reset();
    visits_[side].reset();

    expected_[side] = false;

    visited(side, begun_[side]);

    if (!one->computer() && one->location().empty()) open_computer(one, {});

    return true;
}

// What a panel with no reading running is owed: with refresh requests and the shelf work of its
// folder still running, or the queue at work in the middle of a job (`haul_unseen`), a reading of
// the listing alone, at most twice a second (`relist_paced`), which leaves the full one owed;
// otherwise, with requests or with the full reading owed once the shelf work and the job are over,
// the full reading. So a copy of a thousand files reads the folders it fills twice a second and
// fully once at the end of the job, instead of fully after every file, and the scan and the lens of
// a library are not drawn anew after each film.
void Panels::refresh_owed(std::size_t side) {
    const std::shared_ptr<Panel>& one = panel_at(side);

    const bool waiting = shelf_busy(side) || haul_unseen(side);

    if (again_[side] && waiting) {
        again_[side] = false;
        owed_[side] = true;

        relist_paced(side);

        return;
    }

    if (again_[side] || (owed_[side] && !waiting)) visit(one, one->location());
}

// Whether the queue is in the middle of a job that the panel's last full reading has not seen the
// end of: a job that ended since (the count of finished jobs) has earned the panel one full
// reading.
bool Panels::haul_unseen(std::size_t side) const { return queue_->busy() && queue_->finished() == hauled_[side]; }

// A reading of the listing alone, but not sooner than half a second after the last one: a later
// request in that time waits for the end of the half second, and the requests that came meanwhile
// go as one. When the shelf work and the job are over by then, the full reading the panel is owed
// goes instead, from `rested`, so the wait asks for nothing more.
void Panels::relist_paced(std::size_t side) {
    constexpr std::chrono::milliseconds pace{500};

    const auto now = std::chrono::steady_clock::now();
    const auto since = now - relisted_[side];

    if (since >= pace) {
        relisted_[side] = now;
        relisting_[side].reset();

        relist(panel_at(side));

        return;
    }

    if (relisting_[side]) return;

    relisting_[side] = talcite::later(std::chrono::ceil<std::chrono::milliseconds>(pace - since))
                           .here()
                           .then([this, alive = std::weak_ptr<int>{life_}, side] {
                               if (alive.expired() || (!shelf_busy(side) && !haul_unseen(side))) return;

                               again_[side] = true;

                               if (begun_[side] == ended_[side]) refresh_owed(side);
                           });
}

// A refresh during the shelf work of a library folder: the listing is read again and shown with the
// items the panel holds and what the library's memory says of the rest, while the scan and the
// lens go on over the listing they started with.
// Their result arrives as usual; the full reading they are owed comes after them (`rested`).
void Panels::relist(const std::shared_ptr<Panel>& one) {
    // An archive has no listing apart from itself: it is opened again whole.
    if (one->inside() != nullptr) {
        visit(one, one->location());

        return;
    }

    const std::size_t side = side_of(one);
    const std::filesystem::path where = one->where();

    tell(side, {});

    const std::uint64_t which = ++begun_[side];

    reading_[side] = where;

    visits_[side].reset();
    visits_[side].emplace(talcite::fs::list(where)
                              .here()
                              .then([this, one, where, side](std::vector<talcite::fs::Entry> made) {
                                  std::optional<std::vector<shelf::Item>> interim;
                                  std::map<std::filesystem::path, shelf::Identity> remembered;

                                  if (one->shelved()) {
                                      interim = one->items();
                                      remembered = one->remembered();
                                  }

                                  learnt(where, made);

                                  one->hold(where, std::move(made), std::move(interim), std::move(remembered));
                                  one->shelving(scans_[side] && !scans_[side]->ready());

                                  renamed_shown(side);

                                  // The hint line was cleared with the refresh; a folder outside a
                                  // library says its proposal again, from what was looked at
                                  // before.
                                  if (!one->shelved()) propose(one);

                                  Menus::governed(*this);

                                  placed();

                                  mailroom_->looked(where, Mailroom::Why::refresh);
                              })
                              // A folder that cannot be listed says nothing here: the full reading
                              // it is owed comes after the shelf work and tells it once.
                              .recover([](const std::exception&) {})
                              .finally([this, alive = std::weak_ptr<int>{life_}, side, which] {
                                  if (!alive.expired()) visited(side, which);
                              }));
}

// Whether the shelf scan or the lens of the folder the panel shows is still running.
bool Panels::shelf_busy(std::size_t side) const {
    return (scans_[side] && !scans_[side]->ready()) || (lenses_[side] && !lenses_[side]->ready());
}

// The end of a shelf scan or a lens: a full reading owed meanwhile goes once neither runs and no
// reading does (a reading still running sends it at its end). The check goes on the next turn of
// the loop, since this is called from the end of the very promise whose being over it asks about.
void Panels::rested(std::size_t side) {
    if (!owed_[side] && !again_[side]) return;

    tend(talcite::ready().here().then([this, side] {
        if (begun_[side] == ended_[side] && !shelf_busy(side)) refresh_owed(side);
    }),
         {});
}

// Announces that the display settings changed, with a `SetupEvent`.
void Panels::restyle() {
    SetupEvent what;

    (void)trigger(what);
}

// Entering a folder: the reading runs in the background and the result comes back to the drawing
// loop through `here()`, because the node tree may be touched only from there. The promise is
// kept, because dropping it cancels the reading; there is one per panel, and a new one replaces
// the old: whoever entered twice wants the second. A folder that cannot be read leaves the panel
// where it was and shows a message, from the loop, because `recover` goes the same way as `then`,
// through `here()`.
// A folder on the shelf gets the lens: the shelf scan goes along with the reading, on the same
// pool thread, right after it: one promise, one return to the loop, one `hold` with both at once.
// The disk says what the library is (`shelf::found`: the folder with .twa, from the entered one
// upwards), on the same pool, before the reading; its root then joins the libraries "This
// computer" knows (`known`). The library comes back to the loop
// together with the reading and stays with the panel (`shelves_`), and the card window takes it
// from there, without the disk. In a library the listing is shown at once and the shelf scan comes
// after it as a promise of its own (`scans_`): on a network share the scan of a library root takes
// many times longer than its listing, and the panel would stay on the old folder all that time.
// Shelf containers are weighed only after the items are shown (`Scales`). A new visit drops the
// previous reading at once, but the scan, the lens and the scales of the folder still on the panel
// only once the new folder has been read: a folder that cannot be read, or Esc, leaves the panel
// where it was, and that folder keeps its work.
void Panels::visit_folder(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    const std::size_t side = side_of(one);

    // A sentence in the hint line is about one panel and goes away on that panel's next entry.
    tell(side, {});

    // Going elsewhere is said once it takes a while; reading the folder shown again is not.
    if (one->computer() || one->location() != where) heading(side, where);

    std::optional<talcite::Promise<void>>& kept = visits_[side];

    struct Read {
        std::vector<talcite::fs::Entry> entries;
        std::optional<shelf::Library> on;
        std::shared_ptr<const shelf::Recall> kept;
        talcite::fs::Watch watch;
        std::optional<std::vector<shelf::Binned>> bins{};
    };

    const codecs::Json json = codecs::json();

    // The memory of a library is read from its file once in a session, on the pool beside the
    // listing; the roots already remembered are told to the pool, which does not touch `memories_`.
    std::set<std::filesystem::path> held;

    for (const auto& [root, kept] : memories_) held.insert(root);

    hauled_[side] = queue_->finished();

    const std::uint64_t which = entering(side, one, where);

    // A folder not yet listened to is watched before it is read, so that no change falls between
    // the reading and the listening; one already listened to keeps its watch.
    talcite::Promise<talcite::fs::Watch> watching = hearings_[side] && heeded_[side] == where
                                                        ? talcite::ready(talcite::fs::Watch{})
                                                        : talcite::fs::watch(where).recover([](const std::exception&) {
                                                              return talcite::fs::Watch{};
                                                          });

    kept.emplace(
        std::move(watching)
            .then([where, json](talcite::fs::Watch watch) {
                return shelf::found(where, json).then([watch](std::optional<shelf::Library> on) {
                    return std::pair{watch, std::move(on)};
                });
            })
            .then([where, json, held = std::move(held), folder = recall_folder_](std::pair<talcite::fs::Watch, std::optional<shelf::Library>> found) {
                return talcite::fs::list(where).then([watch = found.first, on = found.second, json, held, folder](std::vector<talcite::fs::Entry> made) {
                    std::shared_ptr<const shelf::Recall> kept;

                    if (on && !held.contains(on->root.lexically_normal()))
                        kept = std::make_shared<const shelf::Recall>(shelf::read_recall(shelf::recall_file(folder, on->root), json));

                    return Read{std::move(made), on, std::move(kept), watch};
                });
            })
            // A folder of the library's trash also reads what the history says of its entries
            // (`Panels::binned`).
            .then([where, json](Read made) -> talcite::Promise<Read> {
                if (!made.on || !twa::within(where, shelf::den_of(made.on->root) / "trash")) return talcite::ready(std::move(made));

                const std::filesystem::path root = made.on->root;

                return shelf::History{root, json}.binned().then([made = std::move(made)](std::vector<shelf::Binned> bins) mutable {
                    made.bins = std::move(bins);

                    return std::move(made);
                });
            })
            .here()
            .then([this, one, where, side, which](Read made) {
                // Entering another folder, not refreshing the same one: only then does a mailbox
                // ask.
                const bool arrived = one->computer() || one->location() != where;

                succeeded(side, which, arrived);

                shelves_[side] = made.on;

                if (made.on) known(made.on->root);

                if (made.on && made.kept) memories_.try_emplace(made.on->root.lexically_normal(), std::move(made.kept));

                std::map<std::filesystem::path, shelf::Identity> remembered = made.on ? remembering(*made.on, where, made.entries)
                                                                                      : std::map<std::filesystem::path, shelf::Identity>{};

                const std::vector<talcite::fs::Entry> listed = made.on ? made.entries : std::vector<talcite::fs::Entry>{};

                // A refresh of the same library folder keeps the items it showed until the new scan
                // brings its own, so the card columns do not go blank meanwhile; another folder
                // starts without items.
                std::vector<shelf::Item> interim = arrived || !one->shelved() ? std::vector<shelf::Item>{} : one->items();

                learnt(where, made.entries);

                one->library_root(made.on ? made.on->root : std::filesystem::path{});

                // The library's trash holds no shelf: nothing there is scanned or judged.
                if (made.bins) {
                    binned(one, where, *made.on, std::move(made.entries), std::move(*made.bins));

                    renamed_shown(side);
                } else {
                    bin_back_[side].clear();

                    one->hold(where, std::move(made.entries), made.on ? std::optional{std::move(interim)} : std::nullopt, std::move(remembered));

                    renamed_shown(side);

                    // The scan and the lens of this visit read each folder once, through one store.
                    const auto listings = std::make_shared<shelf::Listings>();

                    if (made.on) scan(one, where, *made.on, listed, which, listings);

                    lens(one, made.on, listings);

                    if (!made.on) propose(one);
                }

                // A network share we have been in is then listed in "This computer"; otherwise,
                // after leaving it, there would be no way back without typing the path.
                if (const std::filesystem::path share = share_of(where); !share.empty())
                    recent(shares_, share, shares_most, same);

                Menus::governed(*this);

                placed();

                listen(side, std::move(made.watch));

                if (one == active_) subshell_->followed();

                mailroom_->looked(where, arrived ? Mailroom::Why::arrival : Mailroom::Why::refresh);
            })
            .recover([this, where](const std::exception& why) {
                failed(*modals_, filled(Lang::instance().get("error", "visit"), {talcite::fs::to_string(where)}) +
                                    "\n" + why.what());
            })
            .finally([this, alive = std::weak_ptr<int>{life_}, side, which] {
                if (!alive.expired()) visited(side, which);
            }));
}

// Entering a place, whatever it is: back out of the library's trash (`..` at its top, which would
// lead into the folder of twa), This computer (an empty path: `..` from a root, a refresh and a
// step along the trail arrive here the same way as any entry, and the cursor stays on the place we
// came from), the same place of the archive the panel stands in again (a refresh: the outermost
// archive is opened again, since its file may have changed), a place in one of the levels of that
// archive (the deepest level it lies in: a folder there is walked without the disk, an archive
// inside it is gone down into), a path through an archive's file (asked of the disk first: a folder
// may have such a name too), or a folder.
void Panels::visit(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    if (const Bin* bin = one->bin(); bin != nullptr && twa::same(where, bin->top.parent_path())) {
        leave_bin(one);

        return;
    }

    if (where.empty()) {
        const Place* spot = one->place();

        open_computer(one, one->computer() ? (spot != nullptr ? spot->where : std::filesystem::path{}) : one->location());

        return;
    }

    if (const Inside* in = one->inside(); in != nullptr && where == one->location()) {
        const Inside& top = in->outermost();

        open_archive(one, top.archive.where(), archives::inner_of(top.place, where));

        return;
    }

    for (const Inside* level = one->inside(); level != nullptr; level = level->above.get()) {
        if (!twa::within(where, level->place)) continue;

        std::filesystem::path rest = archives::inner_of(level->place, where);

        if (archives::packed_in(level->archive, rest)) descend_archive(one, *level, std::move(rest));
        else walk_archive(one, *level, std::move(rest));

        return;
    }

    if (!archives::through(where).empty()) {
        seek_archive(one, std::move(where));

        return;
    }

    visit_folder(one, std::move(where));
}

// The shelf scan of a library folder after its listing is shown: a promise of its own, so that a
// new visit, which cancels it, reaches it while it runs (`scanning`). The items go to the panel
// only when the panel still shows this visit's listing (a newer reading still on its way does not
// count, since it may fail), and only after all of them are the containers weighed.
void Panels::scan(const std::shared_ptr<Panel>& one, const std::filesystem::path& where, const shelf::Library& on,
                  std::vector<talcite::fs::Entry> listed, std::uint64_t which, std::shared_ptr<shelf::Listings> listings) {
    const std::size_t side = side_of(one);

    one->shelving(true);

    scans_[side].emplace(scanning(one, where, on, std::make_shared<const std::vector<talcite::fs::Entry>>(std::move(listed)), which,
                                  std::move(listings))
                             .recover([one](const std::exception&) { one->shelving(false); })
                             .finally([this, alive = std::weak_ptr<int>{life_}, side] {
                                 if (!alive.expired()) rested(side);
                             }));
}

// The scan in portions, each a pool job: first the rows on the screen, then the rest in the order
// the panel gives at the moment the portion starts (`Panel::ahead`), so that whoever scrolls or
// jumps gets the rows now on the screen next. Each portion goes to the panel at once
// (`Panel::shelved`); at the end the panel gets all the items in name order (`Panel::shelve`), the
// containers are weighed, and the memory of the library keeps the rows and the NFOs read
// (`memorize`). The memory as it was at the visit goes to every portion, which takes from it the
// NFOs that have not changed; nothing in it changes while the scan runs. The folders of the items
// come through the listings of the visit (`listings`), which the lens reads through too.
talcite::Promise<void> Panels::scanning(std::shared_ptr<Panel> one, std::filesystem::path where, shelf::Library on,
                                        std::shared_ptr<const std::vector<talcite::fs::Entry>> listed, std::uint64_t which,
                                        std::shared_ptr<shelf::Listings> listings) {
    const std::size_t side = side_of(one);

    codecs::Readers readers = readers_;

    readers.listings = std::move(listings);

    const auto remembered = memories_.find(on.root.lexically_normal());
    const std::shared_ptr<const shelf::Recall> kept =
        remembered != memories_.end() && remembered->second ? remembered->second : std::make_shared<const shelf::Recall>();

    std::map<std::filesystem::path, std::size_t> left;

    for (std::size_t at = 0; at < listed->size(); ++at) left.emplace((*listed)[at].where, at);

    std::vector<shelf::Item> all;
    std::map<std::filesystem::path, shelf::Noted> notes;

    // The rows of every portion after the first (`scan_portion`), and the fewest of the first,
    // which is the whole screen: on a share, a portion of this size takes a fraction of a second.
    std::size_t much = std::max(one->high(), scan_portion);

    while (!left.empty()) {
        std::vector<talcite::fs::Entry> these;

        for (const std::filesystem::path& next : one->ahead(left, much)) {
            const auto found = left.find(next);

            these.push_back((*listed)[found->second]);
            left.erase(found);
        }

        // Entries the panel does not hold any more (a refresh changed its listing) go last, in
        // the listing's order.
        while (these.size() < much && !left.empty()) {
            these.push_back((*listed)[left.begin()->second]);
            left.erase(left.begin());
        }

        shelf::Scanned got = co_await talcite::run(talcite::io(), [where, on, readers, listed, these = std::move(these), kept] {
                                        return shelf::scanned(where, *listed, these, on, readers, *kept);
                                    }).here();

        if (held_[side] != which) co_return;

        for (auto& [at, note] : got.notes) notes.insert_or_assign(at, std::move(note));

        all.insert(all.end(), got.items.begin(), got.items.end());

        one->shelved(std::move(got.items));

        much = scan_portion;
    }

    std::sort(all.begin(), all.end(), [](const shelf::Item& left, const shelf::Item& right) {
        return talcite::fs::to_string(left.path.filename()) < talcite::fs::to_string(right.path.filename());
    });

    std::vector<std::filesystem::path> folders;

    for (const shelf::Item& item : all)
        if (!item.size) folders.push_back(item.path);

    one->shelve(std::move(all));

    scales_[side] = std::make_shared<Scales>(one, std::move(folders));
    scales_[side]->start();

    memorize(on, where, one->recalled(), &notes, listed.get());
}

// Where the memory of the libraries lives on this computer (the program's cache); empty, as in the
// trials, means no memory: nothing is read and nothing written. Info's census reads it too.
void Panels::recall_at(std::filesystem::path folder) {
    info_->recall_at(folder);

    recall_folder_ = std::move(folder);
}

// Where the history of the panels lives (the program's state folder): what F5, F6 and Info change
// outside the libraries goes there, for Ctrl+Z (`shelf::Logbook`). Empty, as in the trials, means
// none: nothing is written. An entry left open by a crash is closed first, and entries older than
// the program's trash period go, both in the background.
void Panels::panel_history_at(std::filesystem::path root) {
    panel_history_ = std::move(root);

    if (panel_history_.empty()) return;

    shelf::History history{panel_history_, codecs::json()};

    tend(history.recovered()
             .then([history, keep = trash_period(settings_)](const std::vector<shelf::Entry>&) mutable { return history.pruned(keep); })
             .then([](std::size_t) {})
             .recover([](const std::exception&) {}),
         {});
}

// What the memory of the library says the rows of this folder are: the identity of every entry
// whose date and size are the same as when the memory kept it, by name. An entry that has changed
// since waits for the scan.
std::map<std::filesystem::path, shelf::Identity> Panels::remembering(const shelf::Library& on, const std::filesystem::path& where,
                                                                     const std::vector<talcite::fs::Entry>& listed) const {
    std::map<std::filesystem::path, shelf::Identity> made;

    const auto found = memories_.find(on.root.lexically_normal());

    if (found == memories_.end() || !found->second) return made;

    const auto rows = found->second->rows.find(shelf::relative_to(on.root, where));

    if (rows == found->second->rows.end()) return made;

    std::map<std::filesystem::path, const talcite::fs::Entry*> named;

    for (const talcite::fs::Entry& one : listed) named.emplace(one.where.filename(), &one);

    for (const shelf::Recalled& one : rows->second) {
        const auto entry = named.find(shelf::unspelled(one.name));

        if (entry != named.end() && entry->second->modified == one.modified && entry->second->size == one.size)
            made.emplace(entry->first, one.identity);
    }

    return made;
}

// The memory of the library takes what a panel now shows in a folder: its rows (`rows`), and, after
// a scan, the NFOs the scan read or took from the memory (`notes`), which replace those noted
// before from the same folder. After a scan the listing it scanned (`listed`) also says which
// entries of the folder are gone: the rows and the NFOs of the folders inside them go from the
// memory too, so that it does not grow with what was renamed or deleted. A memory that does not
// change is not written.
void Panels::memorize(const shelf::Library& on, const std::filesystem::path& where, std::vector<shelf::Recalled> rows,
                      const std::map<std::filesystem::path, shelf::Noted>* notes, const std::vector<talcite::fs::Entry>* listed) {
    if (shelf::recall_file(recall_folder_, on.root).empty()) return;

    const std::filesystem::path root = on.root.lexically_normal();
    const std::filesystem::path folder = shelf::relative_to(on.root, where);

    const auto found = memories_.find(root);

    shelf::Recall made = found != memories_.end() && found->second ? *found->second : shelf::Recall{};

    if (rows.empty()) made.rows.erase(folder);
    else made.rows[folder] = std::move(rows);

    if (notes != nullptr) {
        std::erase_if(made.notes, [&folder](const auto& one) { return one.second.folder == folder; });

        for (const auto& [at, one] : *notes) made.notes.insert_or_assign(at, one);
    }

    if (listed != nullptr) {
        std::set<std::filesystem::path> present;

        for (const talcite::fs::Entry& one : *listed) present.insert(one.where.filename());

        const std::filesystem::path here = where.lexically_normal();

        // Whether the folder of the memory (relative to the root) lies inside an entry of this
        // folder that is not there any more.
        const auto gone = [&on, &here, &present](const std::filesystem::path& kept) {
            const std::optional<std::filesystem::path> inner = twa::inside(on.root / kept, here);

            return inner && *inner != "." && !present.contains(*inner->begin());
        };

        std::erase_if(made.rows, [&gone](const auto& one) { return gone(one.first); });
        std::erase_if(made.notes, [&gone](const auto& one) { return gone(one.second.folder); });
    }

    if (found != memories_.end() && found->second && *found->second == made) return;

    memories_[root] = std::make_shared<const shelf::Recall>(std::move(made));

    memorized(root);
}

// Writes the memory of the library with this root. One write at a time: a memory that changes
// while its file is being written is written again after it, as it is then.
void Panels::memorized(const std::filesystem::path& root) {
    if (memorizing_ && !memorizing_->ready()) {
        memories_owed_.insert(root);

        return;
    }

    const auto found = memories_.find(root);

    if (found == memories_.end()) return;

    memorizing_.emplace(shelf::written_recall(shelf::recall_file(recall_folder_, root), found->second, codecs::json())
                            .here()
                            .recover([](const std::exception&) {})
                            .finally([this, alive = std::weak_ptr<int>{life_}] {
                                if (alive.expired() || memories_owed_.empty()) return;

                                const std::filesystem::path next = *memories_owed_.begin();

                                memories_owed_.erase(memories_owed_.begin());

                                tend(talcite::ready().here().then([this, next] { memorized(next); }), {});
                            }));
}

// The lens after entering the root of a film library: an offline plan on the pool (the cache
// instead of the sources, the disk only read) and its result on the panel's rows. The sources and
// the language come from the current settings, because the cache shows only candidates of sources
// that may be asked. The next entry of this panel breaks off the computation, like a folder
// reading; a refresh (Ctrl+R, watching, the end of tidying up) computes again, and until then the
// old marks stay. Inside a library there is no lens: the plan speaks of the items of the root, and
// a row of a subfolder is not an item. The library's reckoning (`reckoning_of`) spares drawing
// again the entries of the root that have not changed since the last lens; Ctrl+R forgets it
// (`rescan`). The rows with the lens's titles go to the memory of the library (`memorize`). The
// lens reads the folders through the listings of the visit (`listings`), shared with the scan, and
// the NFOs the memory knows unchanged from the memory.
void Panels::lens(const std::shared_ptr<Panel>& one, const std::optional<shelf::Library>& on, std::shared_ptr<shelf::Listings> listings) {
    const std::size_t side = side_of(one);

    lenses_[side].reset();

    if (!on || !shelf::tidies(on->realm) || on->root.lexically_normal() != one->where().lexically_normal()) return;

    one->lensed();

    const std::weak_ptr<Panel> weak = one;

    // The lens reads the NFOs the memory of the library knows unchanged from the memory.
    codecs::Readers readers = readers_;

    if (const auto found = memories_.find(on->root.lexically_normal()); found != memories_.end()) readers.recall = found->second;

    readers.listings = std::move(listings);

    lenses_[side].emplace(shelf::reckoned(*on, readers, searched(settings_, sources_, on->realm), codecs::json(), reckoning_of(on->root))
                              .then([](const shelf::Plan& made) { return shelf::judged(made); })
                              .here()
                              .then([this, weak, library = *on](std::vector<shelf::Judgment> made) {
                                  const std::shared_ptr<Panel> held = weak.lock();

                                  if (!held) return;

                                  held->judged(std::move(made));

                                  // The rows now show the lens's titles, which the memory keeps.
                                  if (held->where().lexically_normal() == library.root.lexically_normal())
                                      memorize(library, held->where(), held->recalled(), nullptr, nullptr);
                              })
                              .recover([weak](const std::exception&) {
                                  // A lens that failed says nothing: the panel stays without marks,
                                  // and Alt+U shows the plan with a sentence anyway.
                                  if (const std::shared_ptr<Panel> held = weak.lock()) held->judged({});
                              })
                              .finally([this, alive = std::weak_ptr<int>{life_}, side] {
                                  if (!alive.expired()) rested(side);
                              }));
}

// The proposal: a folder outside any library that looks like films gets a sentence in the hint line
// ("Looks like films: 214 items.  Alt+U — tidy up"); tidying up then opens the New library window,
// because a library comes into being only when the person creates it. First a cheap check on what
// the panel has already read (`promising`), only then a deeper look on the pool (`inspected`),
// remembered until the end of the session, because a folder on a NAS is visited many times. The
// number of items is the number of folders and videos in the folder itself, from the panel's whole
// listing (`listing`), whatever the filter and without `..`, as Quick view counts them, without the
// disk. The next entry of this panel breaks off the look, and the sentence goes away like any hint.
// With menu nothing is said, and the folder waits for New library... or Alt+U.
void Panels::propose(const std::shared_ptr<Panel>& one) {
    const std::size_t side = side_of(one);

    proposals_[side].reset();

    const std::string how = settings_.get<std::string>("shelf", "recognize");

    if (how == "menu" || one->computer()) return;

    const std::span<const talcite::fs::Entry> listed = one->listing();

    if (!shelf::promising(listed)) return;

    const std::filesystem::path where = one->where();

    std::size_t positions = 0;

    for (const talcite::fs::Entry& each : listed) {
        const std::string name = talcite::fs::to_string(each.where.filename());

        if (name.empty() || name.front() == '.') continue;

        if (each.kind == talcite::fs::Kind::folder || shelf::media(each.where) == shelf::Media::video) ++positions;
    }

    const std::weak_ptr<Panel> weak = one;
    const codecs::Xml xml = readers_.xml;

    const auto known = inspections_.find(where);

    talcite::Promise<shelf::Inspection> looked =
        known != inspections_.end()
            ? talcite::ready(shelf::Inspection(known->second))
            : talcite::run(talcite::io(), [where, xml]() -> shelf::Inspection { return shelf::inspected(where, xml); });

    proposals_[side].emplace(std::move(looked).here().then(
        [this, weak, side, where, positions](shelf::Inspection guess) -> talcite::Promise<void> {
            remember(where, guess);

            const std::shared_ptr<Panel> held = weak.lock();

            if (!held || held->where() != where || guess.realm != shelf::Realm::film)
                return talcite::ready();

            const Lang& said = Lang::instance();

            tell(side, filled(said.counted(positions, "panel", "proposal"),
                              {std::to_string(positions), shortcuts_.shown(Act::tidy)}));

            return talcite::ready();
        })
        // A folder that could not be looked at says so in the hint line, without a window: it is
        // only a proposal.
        .recover([this, side](const std::exception& why) { tell(side, why.what()); }));
}

// Remembers the deeper look at a folder for the rest of the session, a bounded number of them: the
// oldest is forgotten first, so that wandering through thousands of folders does not keep them all.
void Panels::remember(const std::filesystem::path& where, const shelf::Inspection& guess) {
    if (inspections_.insert_or_assign(where, guess).second) inspected_.push_back(where);

    while (inspected_.size() > inspected_most) {
        inspections_.erase(inspected_.front());
        inspected_.pop_front();
    }
}

// Ctrl+R: the folder is read again from scratch, its remembered look, the reckoning of the library
// it lies in and the NFOs of the folder in the library's memory included, since whoever refreshes
// wants what the disk says now.
void Panels::rescan(const std::shared_ptr<Panel>& one) {
    const std::filesystem::path where = one->location();

    if (inspections_.erase(where) > 0) std::erase(inspected_, where);

    const std::optional<shelf::Library>& on = shelves_[side_of(one)];

    if (on.has_value() && !one->computer() && twa::within(where, on->root)) {
        reckonings_.erase(on->root.lexically_normal());

        // The NFOs of the folder are read from the disk again, not taken from the memory.
        if (const auto found = memories_.find(on->root.lexically_normal()); found != memories_.end() && found->second) {
            shelf::Recall made = *found->second;

            const std::filesystem::path folder = shelf::relative_to(on->root, where);

            std::erase_if(made.notes, [&folder](const auto& each) { return each.second.folder == folder; });

            found->second = std::make_shared<const shelf::Recall>(std::move(made));
        }
    }

    visit(one, where);
}

// The reckoning of the library with this root, made at its first lens in the session; both panels
// share it.
std::shared_ptr<shelf::Reckoning> Panels::reckoning_of(const std::filesystem::path& root) {
    std::shared_ptr<shelf::Reckoning>& kept = reckonings_[root.lexically_normal()];

    if (!kept) kept = shelf::reckoning();

    return kept;
}

// "This computer" in a panel. The list of places comes from the pool (`places`) the same way as a
// folder reading (a promise in `visits_`, a reading number, cancelling the previous one), and the
// details of the drives arrive one by one (`detailed`), each straight into the panel. Joining the
// details belongs to the same promise, so leaving "This computer" also cancels the questions about
// drives that have not come back yet.
void Panels::open_computer(const std::shared_ptr<Panel>& one, std::filesystem::path focus) {
    const std::size_t side = side_of(one);

    std::optional<talcite::Promise<void>>& kept = visits_[side];

    const std::uint64_t which = entering(side, one, {});

    const std::weak_ptr<Panel> weak = one;

    kept.emplace(places(libraries_, shares_)
                     .here()
                     .then([this, one, side, weak, focus, which](std::vector<Place> got) {
                         succeeded(side, which, !one->computer());

                         shelves_[side].reset();

                         one->hold(got, focus);

                         listen(side, {});

                         Menus::governed(*this);

                         placed();

                         // A drive whose details do not come stays as it was listed. A library
                         // root that is there but holds no library any more (erased or forgotten
                         // elsewhere) leaves the libraries this computer knows.
                         std::vector<talcite::Promise<void>> details;

                         for (Place& each : got)
                             if (each.group != Place::Group::folder)
                                 details.push_back(detailed(std::move(each))
                                                       .here()
                                                       .then([this, weak](Place made) {
                                                           if (made.group == Place::Group::library && made.vacant) unknown(made.where);

                                                           if (const std::shared_ptr<Panel> held = weak.lock()) held->detailed(made);
                                                       })
                                                       .recover([](const std::exception&) {}));

                         return talcite::all(std::move(details));
                     })
                     .recover([this](const std::exception& why) { failed(*modals_, why.what()); })
                     .finally([this, alive = std::weak_ptr<int>{life_}, side, which] {
                         if (!alive.expired()) visited(side, which);
                     }));
}

// Entering a remembered place, at startup and from the "Go to..." window: a place that may have
// disappeared since the last time. The search for the nearest existing folder runs on the pool,
// because a question about a share that is switched off waits for seconds; a panel that holds
// nothing yet says meanwhile where it is going. When we land somewhere other than asked, the hint
// line says why, until this panel's next entry. An entry the user made meanwhile wins: the answer
// from the pool then comes too late and does nothing. Esc abandons the wait (`handle`).
void Panels::arrive(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    const std::size_t side = side_of(one);

    if (where.empty()) {
        arrivals_[side].reset();
        expected_[side] = false;

        open_computer(one, {});

        return;
    }

    if (!one->computer() && one->location().empty()) one->expect(where);
    else heading(side, where);

    arrivals_[side].reset();

    const std::uint64_t which = awaiting(side);

    arrivals_[side].emplace(reached(where)
                                .here()
                                .then([this, one, side, which, where](std::filesystem::path found) {
                                    if (!awaited(side, which)) return;

                                    if (found.empty()) open_computer(one, where);
                                    else visit(one, found);

                                    if (found != where) {
                                        tell(side, filled(Lang::instance().get("places", "gone"),
                                                          {talcite::fs::to_string(where)}));
                                    }

                                    waited_out(side);
                                })
                                .recover([this, side, which](const std::exception& why) { stranded(side, which, why); }));
}

// The panel of `side` begins to wait for a way to a place (a remembered place, a share, a login):
// the hint line and Esc know it waits. The number of the reading the wait belongs to: an entry the
// user makes meanwhile is a newer one, and then the answer comes too late (`awaited`).
std::uint64_t Panels::awaiting(std::size_t side) {
    expected_[side] = true;

    return begun_[side];
}

// The wait of the panel of `side` ends with an answer or a failure; whether the wait still belongs
// to the panel's latest reading, so the answer may act.
bool Panels::awaited(std::size_t side, std::uint64_t which) {
    expected_[side] = false;

    return begun_[side] == which;
}

// A way to a place that failed instead of answering: the panel stops waiting and the sentence about
// waiting goes away, as with an answer. A message appears only when this is still the panel's
// latest way.
void Panels::stranded(std::size_t side, std::uint64_t which, const std::exception& why) {
    if (!awaited(side, which)) return;

    tell(side, {});

    waited_out(side);

    failed(*modals_, why.what());
}

// Restores the network shares visited earlier, listed in "This computer".
void Panels::shares(std::vector<std::filesystem::path> given) { shares_ = std::move(given); }

// The libraries "This computer" knows, from the session state at startup. Remembering what the
// program has seen is not a setting: the settings hold no list of libraries.
void Panels::libraries(std::vector<std::filesystem::path> given) { libraries_ = std::move(given); }

// A library seen just now goes to the front of the libraries "This computer" knows, once, and the
// list keeps a bounded number of them, the oldest leaving first. Only roots are kept: what a
// library is, its description says when "This computer" asks it (`detailed`).
void Panels::known(const std::filesystem::path& root) { recent(libraries_, root, known_most, same); }

// A root that is no longer a library leaves the libraries "This computer" knows.
void Panels::unknown(const std::filesystem::path& root) {
    std::erase_if(libraries_, [&root](const std::filesystem::path& one) { return same(one, root); });
}

// Restores the history of the "Go to..." window.
void Panels::went(std::vector<std::filesystem::path> given) { went_ = std::move(given); }

// Restores the commands the command line ran, newest first.
void Panels::commands(std::vector<std::string> given) { commands_ = std::move(given); }

// The panels moved elsewhere: we announce it, and whoever holds the program's state remembers it.
void Panels::placed() {
    PlacedEvent what;

    (void)trigger(what);
}

// "Go to...": a path typed or picked from the history, also a share \\server\resource that cannot
// be enumerated. Slashes either way, because people type as they find convenient; a relative path
// is taken from the active panel's folder, as on the command line. The entry goes through
// `arrive`, so a path that does not exist leads to the nearest one that does, with an explanation.
// Browse... beside the field chooses the folder in the directory tree (`browsing`); the field then
// holds the folder alone, since only a folder can be gone to.
void Panels::open_destination() {
    const Lang& said = Lang::instance();

    const std::filesystem::path here = active_->where();

    const auto asked = std::make_shared<Destination>(said.get("destination", "title"), said.get("destination", "prompt"),
                                                     here.empty() ? std::string{} : talcite::fs::to_string(here), went_, true);
    const std::weak_ptr<Destination> weak = asked;

    asked->keep(asked->on<BrowseEvent>([this, here, weak](BrowseEvent& what) {
        tend(browsing(what.typed(), here, false)
                 .here()
                 .then([weak](std::optional<std::string> got) {
                     if (const auto one = weak.lock()) one->browsed(got);
                 })
                 .recover([](const std::exception&) {}),
             {});

        return true;
    }));

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed()) steer_to(one->value());

        return false;
    }));

    modals_->open(asked);
}

// The active panel to a typed place, shared by "Go to..." and `cd` on the command line. A share
// address (\\NAS\films, //NAS/films, smb://NAS/films, with an IP and with a user) goes into the
// history in the system's spelling and takes the share way, not the path way: a smb:// path loses a
// slash when normalized. A path goes into the history and through `arrive`.
void Panels::steer_to(std::string typed) {
    if (const auto share = talcite::fs::addressed(typed)) {
        went_to(talcite::fs::from_string(talcite::fs::written(*share)));
        approach(active_, *share);

        return;
    }

    std::filesystem::path wanted = talcite::fs::from_string(typed);

    wanted.make_preferred();

    if (wanted.is_relative() && !active_->location().empty()) wanted = active_->location() / wanted;

    wanted = wanted.lexically_normal();

    // dir/.. normalizes to a trailing slash: the same folder, but a different panel path.
    if (!wanted.has_filename() && wanted.has_relative_path()) wanted = wanted.parent_path();

    went_to(wanted);

    arrive(active_, wanted);
}

// The history of "Go to...": newest at the top, no repeats, `went_most` entries.
void Panels::went_to(std::filesystem::path where) { recent(went_, std::move(where), went_most, same); }

// Entering a share, from "Go to...", from the history and from "This computer". A server alone
// gives a list of shares to choose from; a share gives a place that can be entered (`arrive`, so a
// folder missing in the share leads to the nearest one that exists). A login refusal opens the
// login window, any other failure a readable message. The question runs on the pool, and the hint
// line says where we are connecting, because a server that is asleep or absent answers after
// seconds. Esc abandons the wait, and an entry the user made meanwhile wins, as with `arrive`.
void Panels::approach(const std::shared_ptr<Panel>& one, talcite::fs::Share share) {
    const std::size_t side = side_of(one);

    approaches_[side].reset();

    tell(side, filled(Lang::instance().get("share", "reaching"), {talcite::fs::written(share)}));

    const std::uint64_t which = awaiting(side);

    // The end of the wait: the panel's sentence about it goes away.
    const auto waited = [this, side] { tell(side, {}); };

    if (share.name.empty()) {
        approaches_[side].emplace(talcite::fs::shares(share).here().then(
            [this, one, side, which, share, waited](talcite::fs::Offered got) {
                if (!awaited(side, which)) return;

                waited();

                if (got.refused == talcite::fs::Refused::login) {
                    ask_login(one, share, {});
                } else if (got.refused != talcite::fs::Refused::none) {
                    failed(*modals_, refusal(got.refused, share, got.told));
                } else if (got.names.empty()) {
                    failed(*modals_, filled(Lang::instance().get("share", "list", "empty"), {talcite::fs::written(share)}));
                } else {
                    pick_share(one, share, std::move(got.names));
                }

                waited_out(side);
            }).recover([this, side, which](const std::exception& why) { stranded(side, which, why); }));
    } else {
        approaches_[side].emplace(talcite::fs::reach(share).here().then(
            [this, one, side, which, share, waited](talcite::fs::Reached got) {
                if (!awaited(side, which)) return;

                waited();

                if (got.refused == talcite::fs::Refused::login) ask_login(one, share, {});
                else if (got.refused != talcite::fs::Refused::none) failed(*modals_, refusal(got.refused, share, got.told));
                else arrive(one, got.where);

                waited_out(side);
            }).recover([this, side, which](const std::exception& why) { stranded(side, which, why); }));
    }
}

// The server's list of shares, in the screen list window with another title; the chosen share goes
// into the history and on the share way.
void Panels::pick_share(const std::shared_ptr<Panel>& one, talcite::fs::Share server, std::vector<std::string> names) {
    const auto asked = std::make_shared<Roster>(
        filled(Lang::instance().get("share", "list", "title"), {talcite::fs::written(server)}), names, 0);
    const std::weak_ptr<Roster> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>(
        [this, weak, one, server, names = std::move(names)](talcite::ui::CloseEvent&) {
            const auto held = weak.lock();

            if (!held || !held->which() || *held->which() >= names.size()) return false;

            talcite::fs::Share chosen = server;

            chosen.name = names[*held->which()];

            went_to(talcite::fs::from_string(talcite::fs::written(chosen)));
            approach(one, chosen);

            return false;
        }));

    modals_->open(asked);
}

// The login window and connecting with what was entered. The password goes straight to `connect`
// and stays neither in the window nor here; a wrong pair comes back to the same window with the
// refusal above the fields and the user name filled in. A share without a name is a login to the
// server itself, after which the list of shares is fetched again, from a separate task, because a
// continuation cannot replace the promise it is a link of.
void Panels::ask_login(const std::shared_ptr<Panel>& one, talcite::fs::Share share, std::string trouble) {
    talcite::fs::Share root = share;

    root.rest.clear();

    const auto asked = std::make_shared<ShareLogin>(talcite::fs::written(root), share.user,
                                                    talcite::fs::keeps_logins(), trouble);
    const std::weak_ptr<ShareLogin> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, one, share](talcite::ui::CloseEvent&) {
        const auto held = weak.lock();

        if (!held) return false;

        std::optional<Login> got = held->taken();

        if (!got) return false;

        const std::size_t side = side_of(one);

        talcite::fs::Share given = share;

        given.user = got->user;

        approaches_[side].reset();

        tell(side, filled(Lang::instance().get("share", "reaching"), {talcite::fs::written(given)}));

        const std::uint64_t which = awaiting(side);

        approaches_[side].emplace(
            talcite::fs::connect(share, std::move(got->user), std::move(got->password), got->remember)
                .here()
                .then([this, one, side, which, given](talcite::fs::Reached made) {
                    if (!awaited(side, which)) return;

                    tell(side, {});

                    if (made.refused == talcite::fs::Refused::login) {
                        ask_login(one, given, refusal(made.refused, given, made.told));
                    } else if (made.refused != talcite::fs::Refused::none) {
                        failed(*modals_, refusal(made.refused, given, made.told));
                    } else if (given.name.empty()) {
                        tend(talcite::ready().here().then(
                                 [this, one, given] { approach(one, given); }),
                             {});
                    } else {
                        arrive(one, made.where);
                    }

                    waited_out(side);
                })
                .recover([this, side, which](const std::exception& why) { stranded(side, which, why); }));

        talcite::fs::wiped(got->password);

        return false;
    }));

    modals_->open(asked);
}

// An operation in the screen's care: the promise is kept, because dropping it would cancel the
// work; after it, successful or not, the panels standing in the touched folder are read again,
// because half a copied file is on the disk too. The error message is left to the caller: only it
// knows what it tried to do. An empty `touched` is an operation outside the panels' folders (saving
// the settings): there is nothing to read again, and a panel that has not been anywhere yet also
// has an empty path. The next `tend` lets go of the chores that have ended.
//
// Cancelling the tail of a chain reaches its source, so one promise is enough for both the
// operation and its follow-up.
void Panels::tend(talcite::Promise<void> work, std::filesystem::path touched) {
    std::erase_if(chores_, [](const talcite::Promise<void>& one) { return one.ready(); });

    chores_.push_back(std::move(work).finally(Revisit{life_, this, std::move(touched)}));
}

// Reads the touched folder again once a chore or a step has ended, unless the screen is gone by
// then: after a cancellation the end comes later, on the loop, when the screen may already be
// closed.
void Panels::Revisit::operator()() const {
    if (!alive.expired()) panels->revisit(touched);
}

// Writes of the library description go one after another, in the order of the user's actions.
// Otherwise OK in the library window followed at once by Forget would give two writes of the
// library file on the pool at the same time, and the one that reached the disk later would win
// rather than the one the user made later, bringing a forgotten library back. So each next write
// waits for the previous one, successful or not. The screen holds the latest write, so a write goes
// on to the end even when the chain that reports it is dropped.
talcite::Promise<void> Panels::after_library_writes() const {
    if (!library_writes_) return talcite::ready();

    return library_writes_.view().recover([](const std::exception&) {});
}

// Remembers the latest library write, so that the next one waits for it.
void Panels::library_written(talcite::SharedPromise<void> write) { library_writes_ = std::move(write); }

// Help under F1 is a window, not a page, so it goes the way of the options window, not of the
// viewer: a new modal on every opening, `modals_->open`, and that is all. The panels, the menu
// and the key bar stay in place and can be seen under the window. It opens at the chapter of the
// panels, or of the directory tree while a tree has the focus.
//
// A new one on every opening, not one kept for good: the content is built from `Lang`, and the
// language changes in the options without a restart, so a window kept in a field would go on
// speaking the old one.
void Panels::open_help() { modals_->open(std::make_shared<Help>(tree_focused() != nullptr ? "tree" : "panels", settings_)); }

// The About window with the image seam: the logo is read from its file only now and is always
// drawn as well as the terminal allows, which talcite decides.
void Panels::open_about() { modals_->open(std::make_shared<About>(images_)); }

// The card window for the item under the active panel's cursor (Library → Card..., Alt+C).
// Without an item (.., a file beside a film, a folder off the shelf) nothing happens: there is
// nothing to tell. An entry of a library that could be an item but is not recognized has no card
// either, and the hint line says how to tell what it is: Left or Right → Library → Recognize as...,
// by the names the menu itself shows. Such an entry is one the lens marked as a place of an item,
// or, at the root of the library, where items stand, a folder or a video or audio file; deeper
// down a folder without a card belongs to its item (the extras of a film, the scans of an album).
// The window gets the item, the shelf (the layout for writing) and the XML seam, and does not read
// the disk on opening.
// After the NFO is written the folder is read again, so that the panel shows the description from
// the file, not from the name.
void Panels::open_card() {
    const shelf::Item* item = active_->item();
    const std::size_t side = side_of(active_);

    if (item == nullptr) {
        const talcite::fs::Entry* held = active_->current();
        const std::optional<shelf::Library>& on = shelves_[side];

        if (held == nullptr || !on.has_value() || !shelf::tidies(on->realm) || held->where.parent_path() != active_->where()) return;

        const shelf::Media kind = shelf::media(held->where);
        const bool rooted = active_->where().lexically_normal() == on->root.lexically_normal();
        const bool placeable = held->kind == talcite::fs::Kind::folder || kind == shelf::Media::video || kind == shelf::Media::audio;

        if (active_->judgment(held->where) == nullptr && !(rooted && placeable)) return;

        const Lang& said = Lang::instance();

        const std::string name = talcite::fs::to_string(held->where.filename());

        tell(side, filled(said.get("identity", "unknown"),
                          {name, said.get("menu", side == 0 ? "left" : "right", "text") + " → " + said.get("panel", "library", "text"),
                           said.get("librarymenu", "recognize", "text")}));

        return;
    }

    const std::optional<shelf::Library>& on = shelves_[side];

    if (!on.has_value()) return;

    // Without sources (an empty list for the realm in the metadata settings) the card hides the web
    // search by itself.
    const auto made = std::make_shared<CardDialog>(settings_, *item, *on, readers_.xml, searched(settings_, sources_, on->realm), images_);
    const std::weak_ptr<CardDialog> weak = made;

    // The card may have rewritten the item's NFO in place, which the lens's reckoning would not
    // notice, and so may the window of episodes it opens, whose saving the card does not count as
    // its change; so the item is forgotten either way.
    made->keep(made->on<talcite::ui::CloseEvent>([this, weak, root = on->root, path = item->path](talcite::ui::CloseEvent&) {
        shelf::forget(*reckoning_of(root), path);

        if (const auto kept = weak.lock(); kept && kept->changed()) visit(active_, active_->where());

        return false;
    }));

    modals_->open(made);
}

// The options window. It opens at once, with what the screen already knows: the sources, the
// languages with their names once read in this session, and no skins yet. What lives on disk the
// pool reads meanwhile (`skins::all`, `Lang::named`, the state of each local base) and hands to the
// open window as it comes (`skinned`, `voiced`, `restated`); the window reads nothing itself, and
// none of it holds the window up, however busy the pool is. A list that cannot be read leaves the
// window with what it has, and a base whose state cannot be read stands as none.
//
// The screen cannot tell OK from Cancel by the closing alone, so it asks the window (`changed`);
// after Cancel there is nothing to apply, because the store has not changed. The screen applies
// the changes: the window reads the settings and writes only when the screen tells it to, into
// the screen's `Settings&` (`apply`). A skin is read on the pool and applied when it arrives
// (`skins::read` and the root); a new language likewise (`Lang::read`), and once it speaks, the
// screen rebuilds what it built from words once: the menu bar, the key bar and a refresh of both
// panels (headers, status line). Only when both readings have settled do we announce a
// `PreferencesEvent`, because `Program` tunes the other screens (`tune`) with the skin the panels
// wear, and they then build their bars from the current `Lang`. A language that cannot be loaded
// is not there: `Lang` keeps the old words, and a message says what was missing. Colors and glyphs
// live in the library's `Setup`, which the screen does not know, so we say what happened
// (`restyle`), and `Program` rebuilds the `Setup`. A skin that cannot be loaded is not applied: a
// message from `what()` remains, naming the file; the name stays in the settings file, because
// that is what the user chose, and at the next start the program falls back to the built-in one.
// When the window closed because the Libraries page asked for the library window (`shelved`), that
// window opens at the end, with the list already changed. The caller can name the page the window
// opens on ("Enter the key..." in the plan window opens Keys straight away).
void Panels::open_options(std::string section) {
    Offers offers;

    for (const talcite::Seam<shelf::Source>& one : sources_) {
        if (serves(one.provider(), shelf::Realm::film)) offers.films.emplace_back(one.provider().id());
        if (serves(one.provider(), shelf::Realm::music)) offers.music.emplace_back(one.provider().id());
        if (one.provider().stocks())
            offers.stocked.push_back(Stocked{std::string{one.provider().id()}, std::string{one.provider().name()}, {}, false});
    }

    offers.restocks = restocks_;
    offers.skins = skinned_;
    offers.languages = voiced_;

    const std::string colored = settings_.get<std::string>("appearance", "colors");
    const std::string lettered = settings_.get<std::string>("appearance", "glyphs");
    const std::string pictured = settings_.get<std::string>("appearance", "pictures");
    const std::string spoken = settings_.get<std::string>("appearance", "language");
    const Sort ordered = settled(settings_);

    const auto made = std::make_shared<Preferences>(settings_, std::move(offers));
    const std::weak_ptr<Preferences> weak = made;

    if (!section.empty()) made->show(section);

    made->keep(made->on<talcite::ui::CloseEvent>([this, weak, colored, lettered, pictured, spoken,
                                             ordered](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->changed()) return false;

        kept->apply(settings_);

        Menus::stored(*this);

        // The keys may have changed; with a new language, "auto" keys change again
        // once it is read.
        rekeyed();
        proposing();

        const Settings& now = settings_;

        // The options also concern screens the panels do not know, such as an editor
        // in the screen list. We announce the confirmation when the skin and the
        // language are there (or it is known they will not be); whoever holds the
        // screens tunes them. Each reading reports its own trouble, so the join waits
        // for both, however they end.
        const auto noted = [this](const std::exception& why) { failed(*modals_, why.what()); };

        std::vector<talcite::Promise<void>> both;

        both.push_back(skins::read(now.get<std::string>("appearance", "skin"))
                           .here()
                           .then([this](talcite::ui::Skin worn) { skin(std::move(worn)); })
                           .recover(noted));

        const std::string language = now.get<std::string>("appearance", "language");

        if (language != spoken)
            both.push_back(Lang::instance()
                               .read(language)
                               .here()
                               .then([this] {
                                   shortcuts_ = Shortcuts::read(settings_);

                                   rebuilt();

                                   for (const std::shared_ptr<Panel>& one : {left_, right_}) one->reword();

                                   quick_->reword();
                                   info_->reword();
                                   tree_view_->reword();
                               })
                               .recover(noted));

        tend(talcite::all(std::move(both))
                 .here()
                 .then([this] {
                     PreferencesEvent what;

                     (void)trigger(what);
                 }),
             {});

        if (now.get<std::string>("appearance", "colors") != colored ||
            now.get<std::string>("appearance", "glyphs") != lettered ||
            now.get<std::string>("appearance", "pictures") != pictured)
            restyle();

        // The switches and columns from the settings go to both panels; otherwise the
        // Panel page of the options would take effect only after a restart. The panel
        // re-sifts new columns itself and does not read the folder again.
        // How sizes are written is shared by the whole program; the panels re-sift
        // after a change, and the viewer frame takes it on its next announcement.
        const Sizes was = sizes();
        const Sizes wanted = sizes_of(now);

        sizes(wanted);

        const bool resized = was.brief != wanted.brief || was.thousand != wanted.thousand || was.norm != wanted.norm;

        // A new default order is a decision about both panels, so it replaces the
        // order each of them kept; an unchanged default leaves them as they are.
        const bool reordered = settled(now) != ordered;

        for (const std::shared_ptr<Panel>& one : {left_, right_}) {
            if (resized) one->reword();

            if (reordered) one->sort(settled(now));

            one->hidden(now.get<bool>("panel", "hidden"));
            one->scrollbar(now.get<bool>("panel", "scrollbar"));
            one->only(now.get<bool>("shelf", "only"));
            one->columns(now.get<std::vector<std::string>>("panel", "columns"),
                         now.get<std::vector<std::string>>("shelf", "columns"));
        }

        treed(now);

        menubar_->dropdown(now.get<bool>("appearance", "dropdown"));
        shareroom_->autostart(now.get<bool>("share", "autostart"));
        shareroom_->sieved(share::sieve_of(now));
        shareroom_->limited(share::limit_of(now));

        subshell_->followed();
        subshell_->tuned();

        if (reordered) placed();

        if (const std::optional<std::string>& id = kept->stocked(); id.has_value()) restock(*id);

        return false;
    }));

    // Change... and Add... on the Programs page: the system lists the programs of the extension,
    // "Program for files" chooses one, and the choice goes back to the page's draft.
    made->keep(made->on<ProgramEvent>([this, weak](ProgramEvent& what) {
        if (!desktop_.bound()) return true;

        const std::string extension = what.extension();

        tend(desktop_.provider()
                 .applications_for(extension)
                 .here()
                 .then([this, weak, extension](std::vector<talcite::Application> listed) {
                     if (!weak.lock()) return;

                     const auto window = std::make_shared<OpenWithDialog>(extension, std::move(listed));
                     const std::weak_ptr<OpenWithDialog> chooser = window;

                     window->keep(window->on<talcite::ui::CloseEvent>([weak, chooser, extension](talcite::ui::CloseEvent&) {
                         const auto kept = chooser.lock();
                         const auto options = weak.lock();

                         if (!kept || !options) return false;

                         const std::optional<OpenWithDialog::Answer> answer = kept->answer();

                         if (!answer.has_value()) return false;

                         Program one{extension};

                         if (answer->application) {
                             one.id = answer->application->id;
                             one.name = answer->application->name;
                         } else {
                             one.program = answer->program;
                         }

                         options->programmed(std::move(one));

                         return false;
                     }));

                     browsed_with(window);

                     modals_->open(window);
                     window->begin();
                 })
                 .recover([this](const std::exception& why) { failed(*modals_, why.what()); }),
             {});

        return true;
    }));

    modals_->open(made);

    // The lists come to the open window as the pool reads them; the language names are read once a
    // session, since the files do not change under a running program.
    tend(skins::all()
             .here()
             .then([this, weak](std::vector<std::string> got) {
                 skinned_ = got;

                 if (const auto kept = weak.lock()) kept->skinned(std::move(got));
             })
             .recover([](const std::exception&) {}),
         {});

    if (voiced_.empty())
        tend(Lang::named()
                 .here()
                 .then([this, weak](std::vector<Spoken> got) {
                     voiced_ = got;

                     if (const auto kept = weak.lock()) kept->voiced(std::move(got));
                 })
                 .recover([](const std::exception&) {}),
             {});

    for (const talcite::Seam<shelf::Source>& one : sources_) {
        if (!one.provider().stocks()) continue;

        const std::string id{one.provider().id()};

        tend(one.provider()
                 .stock()
                 .here()
                 .then([weak, id](shelf::Stock got) {
                     if (const auto kept = weak.lock()) kept->restated(id, std::move(got));
                 })
                 .recover([weak, id](const std::exception&) {
                     if (const auto kept = weak.lock()) kept->restated(id, {});
                 }),
             {});
    }
}

// Download, Refresh or Stop beside a local base on the Metadata page. One build runs at a time,
// in the background: the panels stay free, the progress stands in the hint line (`Restocking`), and
// a sentence there says how it ended. Stop lets go of the build, which cancels it; the source then
// leaves its old base as it was. The language of the metadata says which region's titles the base
// keeps. The build's chain lets go of itself when it settles, and so the hint line goes quiet.
void Panels::restock(const std::string& id) {
    if (restocks_->now.has_value()) {
        if (restocks_->now->id != id) return;

        const std::string name = restocks_->now->name;

        restocks_->now.reset();

        announce(filled(Lang::instance().get("stock", "stopped"), {name}));

        return;
    }

    const auto found = std::find_if(sources_.begin(), sources_.end(),
                                    [&id](const talcite::Seam<shelf::Source>& one) { return one.provider().id() == id; });

    if (found == sources_.end()) return;

    shelf::Source& source = found->provider();

    const std::string name{source.name()};
    const shelf::Tongue tongue{Lang::spoken(settings_.get<std::string>("metadata", "language")),
                               Lang::spoken(settings_.get<std::string>("metadata", "fallback"))};

    const auto progress = std::make_shared<shelf::Stocking>();

    restocks_->now.emplace(Restock{id, name, progress, {}});

    restocks_->now->running =
        source.restocked(tongue, progress)
            .here()
            .then([this, name](const shelf::Stock& made) {
                restocks_->now.reset();

                announce(filled(Lang::instance().counted(made.entries, "stock", "ready"), {name, std::to_string(made.entries)}));
            })
            .recover([this, name](const std::exception& why) {
                restocks_->now.reset();

                announce(filled(Lang::instance().get("stock", "failed"), {name, why.what()}));
            });
}

// A build still under way is cancelled, so the pool, which the program waits for at the end, is not
// held by it.
Panels::~Panels() { restocks_->now.reset(); }

// F2: the user menu, in usermenu.cpp.
void Panels::open_user_menu() {
    // The user menu's commands run in the panel's folder; "This computer" is not a folder, and an
    // archive's members are no files its macros could name.
    if (active_->computer() || active_->inside() != nullptr) return;

    UserMenu::open(*this);
}

// The keys of the screen. Esc and Tab are fixed; every action has its keys in the settings
// (`Shortcuts`), and the key bar answers its own function keys before they get here. A key arrives
// here only when nobody lower down took it, so an open menu still gets its keys first, and the
// table's own keys (arrows, Enter, the quick search) stay with the table.
bool Panels::handle(talcite::ui::KeyEvent& what) {
    // The command line's Esc and the keys that walk the panel while the line has the focus.
    if (Commands::steered(*this, what)) return true;

    // Esc abandons the active panel's wait for a remembered place (`arrive`) and its reading still
    // running (`abandoned`).
    if (what.key() == talcite::ui::Code::escape && !what.mods().alt && !what.mods().ctrl && abandoned(side_of(active_)))
        return true;

    // Esc in the library's trash leads back where the panel stood before it (`leave_bin`).
    if (what.key() == talcite::ui::Code::escape && !what.mods().alt && !what.mods().ctrl && active_->bin() != nullptr) {
        leave_bin(active_);

        return true;
    }

    if (const std::optional<Act> act = shortcuts_.struck(what.key()); act.has_value() && reachable(*act)) {
        Menus::did(*this, *act);

        return true;
    }

    // Tab, with a view in place of the other panel, moves the focus into the view (to scroll the
    // preview, as in MC), and a second Tab returns to the panel whose cursor the view follows.
    if (what.key() == talcite::ui::Code::tab) {
        const std::size_t other = 1 - side_of(active_);

        if (looks_[other] == Look::listing) {
            panel_at(other)->table()->focus();

            return true;
        }

        const talcite::ui::Node* focused = focused_node();

        if (focused != nullptr && watched(*focused)) active_->table()->focus();
        else if (looks_[other] == Look::quick) quick_->enter();
        else if (looks_[other] == Look::tree) tree_view_->enter();
        else info_->enter();

        return true;
    }

    return Root::handle(what);
}

// Whether the action can run now. Those that work on the entries of a panel need the focus in its
// table: the command line keeps its characters (+, - and * are typed there) and its keys. Those
// that work on files have nothing to work on in This computer, which is why the key bar dims them
// there (`Menus::governed`). In an archive only those that read work (`unpacked`), in the library's
// trash only those that read it, restore or delete for good (`binnable`).
bool Panels::reachable(Act act) const {
    // The directory tree has keys of its own for its folders; the panel's actions on files would
    // reach the panel beside it unseen.
    if (tree_focused() != nullptr)
        switch (act) {
            case Act::menu:
            case Act::view:
            case Act::edit:
            case Act::copy:
            case Act::move:
            case Act::mkdir:
            case Act::erase: return false;
            default: break;
        }

    if (active_->inside() != nullptr && !unpacked(act)) return false;

    if (active_->bin() != nullptr && !binnable(act)) return false;

    switch (act) {
        case Act::open:
        case Act::open_with: return active_->table()->focused() && tree_focused() == nullptr;
        case Act::mark:
        case Act::all:
        case Act::select:
        case Act::unselect:
        case Act::invert:
        case Act::clip:
        case Act::cut:
        case Act::paste: return active_->table()->focused();
        case Act::menu:
        case Act::view:
        case Act::edit:
        case Act::copy:
        case Act::move:
        case Act::mkdir:
        case Act::erase: return !active_->computer();
        case Act::terminal:
        case Act::lend: return subshell_->here();
        default: return true;
    }
}

// Brings the settings up to this version of the program (`revised`) and, when that changed them,
// saves them and reads the keys again. Called once, after the screen is made from the settings.
void Panels::revise() {
    if (!revised(settings_)) return;

    Menus::stored(*this);
    rekeyed();
}

// Reads the keys from the settings again and, when they changed, builds everything that shows them
// (`rebuilt`). Called at birth and after OK in the options. Keys that stayed the same leave the
// menus alone: a menu rebuilt under someone's hand would be a different menu.
void Panels::rekeyed() {
    Shortcuts fresh = Shortcuts::read(settings_);
    Twigs twigs = Twigs::read(settings_);

    if (!menubar_->menus().empty() && fresh == shortcuts_ && twigs == twigs_) return;

    shortcuts_ = std::move(fresh);
    twigs_ = std::move(twigs);

    for (const std::shared_ptr<Panel>& one : {left_, right_}) one->marking(shortcuts_.gestures(Act::mark));

    tree_view_->keys(twigs_);

    for (const std::weak_ptr<TreeDialog>& each : {tree_window_, place_window_})
        if (const auto window = each.lock()) window->view()->keys(twigs_);

    rebuilt();
}

// Builds everything that shows the keys or the language: the menu bar with its hints, the key bar
// and the key that opens the menu bar. After a change of language the keys are read again first,
// since "auto" keys come from the language.
void Panels::rebuilt() {
    menubar_->keys().clear();
    menubar_->keys().add(shortcuts_.keys(Act::pull));

    menubar_->clear();
    menu_hooks_.clear();

    Menus::penned(*this);
    Menus::labelled(*this);
    Menus::governed(*this);

    for (const std::shared_ptr<Panel>& one : {left_, right_}) one->tidied_by(shortcuts_.shown(Act::tidy));

    proposing();
}

// Gives the quick view the key of tidying up for its sentence about a folder that looks like films,
// or none when the panels do not propose it (`shelf.recognize` set to menu), as `propose` does not.
void Panels::proposing() {
    const bool menu = settings_.get<std::string>("shelf", "recognize") == "menu";

    quick_->tidied_by(menu ? std::string{} : shortcuts_.shown(Act::tidy));
}

// Where the sharing daemon lives, for trials; the program finds it by itself.
void Panels::sharing_at(std::filesystem::path runtime, std::optional<talcite::Command> daemon) {
    shareroom_->at(std::move(runtime), std::move(daemon));
}

// The mode of a side: its box holds the panel, Quick view, Info or the directory tree. Only one
// view at a time, as in MC: a view on the other side then returns to the listing, because it would
// be looking at itself. A panel taken off the tree loses nothing: its trail, order, selection and
// content wait in it, and refreshes from disk reach it as always. The active panel cannot disappear
// under a view, so the focus then goes to the other panel, as MC does with Quick view from the
// active side's menu. The directory tree takes the focus itself on either side, the panel beside it
// being the active one.
void Panels::look(std::size_t side, Look how) {
    if (side > 1 || looks_[side] == how) return;

    const std::size_t other = 1 - side;
    const std::shared_ptr<Panel>& mine = panel_at(side);
    const std::shared_ptr<Panel>& theirs = panel_at(1 - side);

    if (how != Look::listing && looks_[other] != Look::listing) look(other, Look::listing);

    const talcite::ui::Node* focused = focused_node();
    const bool inside = focused != nullptr && watched(*focused);

    std::shared_ptr<talcite::ui::Node> put = mine;

    if (how == Look::quick) put = quick_;
    else if (how == Look::info) put = info_;
    else if (how == Look::tree) put = tree_view_;

    // A view taken away lets go of what it holds: the quick view of its picture and file, Info of
    // its questions about the drive and the owner.
    if (looks_[side] == Look::quick) quick_->look(Pointed{});
    else if (looks_[side] == Look::info) info_->look(Pointed{});

    sides_[side]->children().clear();
    sides_[side]->children().add(put);

    looks_[side] = how;

    // The removed view may have had the focus; the active panel may have been covered. The tree
    // takes the focus on whichever side it comes, since one opens it to walk it; the panel beside
    // it becomes, or stays, the active one.
    if (how == Look::tree) {
        if (active_ == mine) theirs->table()->focus();

        tree_view_->enter();
    } else if (how != Look::listing && active_ == mine) {
        theirs->table()->focus();
    } else if (inside || focused_node() == nullptr) {
        active_->table()->focus();
    }

    looked();
}

// A panel that is to get the focus, or content in front of the user, returns to its side.
void Panels::fronted(const std::shared_ptr<Panel>& one) {
    const std::size_t side = side_of(one);

    if (looks_[side] != Look::listing) look(side, Look::listing);
}

// The view on one side follows the cursor of the panel on the other; the directory tree follows the
// folder that panel stands in, which the tree knows from then on.
void Panels::looked() {
    for (std::size_t side = 0; side < 2; ++side) {
        if (looks_[side] == Look::listing) continue;

        const std::shared_ptr<Panel>& other = panel_at(1 - side);

        if (looks_[side] == Look::tree) {
            if (other->computer() || other->where().empty()) continue;

            const std::uint64_t was = tree_->version();

            tree_->known(other->where());

            if (tree_->version() != was) tree_saved();

            tree_view_->follow(other->where());

            continue;
        }

        const Pointed seen = other->pointed();

        if (looks_[side] == Look::quick) quick_->look(seen);
        else info_->look(seen);
    }
}

// Whether the node lies in a view that now stands in place of a panel.
bool Panels::watched(const talcite::ui::Node& one) const {
    return (quick_ && one.within(*quick_)) || (info_ && one.within(*info_)) || (tree_view_ && one.within(*tree_view_));
}

// A sentence of one panel in the hint line. Each panel keeps its own, and the line shows the
// sentence of the active panel, so after Tab it speaks about the panel the keys now go to. A
// message for the whole screen (`announce`) stays until that panel says something new; an empty
// sentence leaves such a message in place.
void Panels::tell(std::size_t side, std::string text) {
    hints_[side] = std::move(text);

    if (side != side_of(active_)) return;

    if (hints_[side].empty() && announcing_) return;

    announcing_ = false;

    hint_said(hints_[side]);
}

// A message for the whole screen in the hint line, not about one panel (a mailbox, a sweep). An
// empty one gives the line back to the active panel's sentence.
void Panels::announce(std::string text) {
    if (text.empty()) {
        retell();

        return;
    }

    announcing_ = true;

    hint_said(text);
}

// The hint line again speaks for the active panel; a message for the whole screen gives way.
void Panels::retell() {
    announcing_ = false;

    hint_said(hints_[side_of(active_)]);
}

// Puts the text into the hint line: what the line says (`said_`), shown as soon as neither a prefix
// nor a tip covers it (`relined`). Something to say, not an empty line, is news: it ends the tip at
// once, since a message weighs more than a reminder of a key, and it is counted (`messages_`), so
// an action that spoke for itself gets no tip after it (`Menus::taught`).
void Panels::hint_said(const std::string& text) {
    said_ = text;

    if (!text.empty()) {
        ++messages_;

        tip_.reset();
        tip_narrows_ = false;
        tipping_.stop();
    }

    relined();
}

// A tip in the hint line for a while: what was done and under which key (`Menus::taught`). It
// covers what the line says until it runs out, a message comes or the next tip takes its place.
void Panels::tip(std::string text) {
    tip_ = std::move(text);
    tip_narrows_ = false;

    tipping_ = schedule().after(tip_lasting, [this] {
        tip_.reset();
        tip_narrows_ = false;

        relined();
    });

    relined();
}

// The tip of the quick filter names keys that work only while the filter lasts (`Menus::taught`):
// once neither panel filters quickly any more (Enter, Esc, Tab on to the Filter window, another
// directory), the tip goes at once rather than after its time.
void Panels::outlived() {
    if (!tip_narrows_ || left_->narrowing() || right_->narrowing()) return;

    tip_.reset();
    tip_narrows_ = false;
    tipping_.stop();

    relined();
}

// A chord's first key waits for the second, and the hint line shows it waiting.
void Panels::prefixing(talcite::ui::Key key) {
    prefixed_ = true;
    prefix_ = key;

    relined();
}

// The chord's prefix ends, with its second key or without it.
void Panels::unprefixed() {
    prefixed_ = false;

    relined();
}

// What the hint line shows: a waiting prefix first, then a tip, then what the line says.
void Panels::relined() {
    if (prefixed_) hint_->text(talcite::ui::to_string(prefix_) + "…");
    else hint_->text(tip_.has_value() ? *tip_ : said_);
}

// Keys the screen takes before the focus: the prefix of a two-step chord and Shift marking in the
// panel (see below). A key that starts a chord in the settings (Ctrl+X by default, as in MC's
// mc.default.keymap) waits for the next one, and the next one belongs to the prefix, not to the
// focus, which would take a letter for the command line; hence here, before the panel sees it. The
// prefix lasts one key: a chord's second key does its action, Esc and any other key just abandon
// it. The hint line shows the prefix while it waits. With a window open there is no prefix: the
// window has its own keys.
bool Panels::foresee(talcite::ui::KeyEvent& what) {
    // A window that came by itself does not listen yet (`unbidden`).
    if (withheld()) return true;

    // While the terminal has the keys they are its program's, but for the few that take them back
    // (`Subshell::foreseen`).
    if (subshell_->foreseen(what)) return true;

    if (subshell_->holds()) return false;

    if (prefixed_) {
        unprefixed();

        if (const std::optional<Act> act = shortcuts_.after(prefix_, what.key()); act.has_value() && reachable(*act))
            Menus::did(*this, *act);

        return true;
    }

    if (modals_->current() == nullptr && shortcuts_.prefix(what.key())) {
        prefixing(what.key());

        return true;
    }

    // Shift with the cursor keys marks in the active panel (`Panel::stretched`). It has to be
    // here, before the focus: the table lies closer to the focus and would take Shift with an arrow
    // for a plain arrow.
    if (modals_->current() == nullptr && active_->table()->focused() && active_->stretched(what)) return true;

    // What is typed over a panel goes to the command line; the focus moves there before the key
    // reaches it, for the same reason.
    return Commands::typed(*this, what);
}

}
