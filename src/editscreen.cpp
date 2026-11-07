#include "twa/editscreen.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/float.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/stack.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/roster.hpp"
#include "twa/settings.hpp"
#include "caret.hpp"
#include "filewindow.hpp"
#include "finder.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "strokes.hpp"

namespace twa::ui {

// The editor as a separate screen, like mcedit in MC: its own root with curtains, a key bar, a menu
// bar and windows. The panels lie in another root and EditScreen does not know them; it says what
// happened (`DoneEvent` after the last window, `SavedEvent` after a save), and only `Term` knows
// which screen is visible.
//
// Every file has its own window (`talcite::ui::Windows`), as in mcedit. A window is full by
// default, and then its frame has no border: only the text and the status line show, exactly as
// with a single file. Fullscreen in the menu takes the window out of full size, and it gets a frame
// with the file name and a place offset in steps, so that two windows do not land exactly on top of
// each other.
//
// The layout is fixed from the start: curtains → key bar → stack, and in the stack the menu bar
// (→ windows → frame → sheet) with the full-window icons above it.
//
// The editor's files: the file window with its trim (`filewindow.cpp`), searching (`finder.cpp`)
// and one table of actions from which the menus, the bar and the keys are built (`strokes.cpp`).
// The parts talk through events rather than calling functions handed to them: a window announces
// `FlipEvent`, `ShutEvent`, `LostEvent`, `SavedEvent` and `UnsavedEvent`, and the screen subscribes
// to them in its constructor. The screen in turn announces `DoneEvent` when it has left and
// `StayEvent` when it was meant to leave but stays.

namespace {

// Applies the editor settings to the talcite page: wrapping of long lines, the scrollbar at the
// side and the shape of the cursor (`editor.cursor`, `editor.blink`). `Page` has the first two and
// every node a cursor's shape; twa only passes the values.
void tuned(talcite::ui::Editor& page, const Settings& mine) {
    page.wrapped(mine.get<bool>("editor", "wrap"));
    page.scrollbar(mine.get<bool>("editor", "scrollbar"));
    page.caret_shape(caret_of(mine, "editor"));
}

}

// The editor screen: curtains, key bar, menu bar and windows, one per file (`FileWindow`).
struct EditScreen::Held {
    // What should happen to a window after consent, and after the save when the answer was "Yes".
    // One aim at a time, because the question is modal. An aim instead of a function handed over:
    // the question, the save and its result are events, and the screen only remembers what it was
    // heading for.
    enum class Aim : std::uint8_t { none, close, leave };

    EditScreen& owner;
    const Settings& settings;

    // One clipboard for all windows: what is cut in one is pasted in another. It is passed in from
    // outside so that tests do not reach the system clipboard.
    talcite::Seam<talcite::Clipboard> clipboard;

    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<talcite::ui::KeyBar> keybar = std::make_shared<talcite::ui::KeyBar>();
    std::shared_ptr<talcite::ui::Menubar> menubar = std::make_shared<talcite::ui::Menubar>();
    std::shared_ptr<talcite::ui::Windows> windows = std::make_shared<talcite::ui::Windows>();
    std::shared_ptr<talcite::ui::Stack> top = std::make_shared<talcite::ui::Stack>();

    std::vector<std::shared_ptr<FileWindow>> files;

    Finder finder{modals};

    std::weak_ptr<FileWindow> aimed;
    Aim aim = Aim::none;

    // The first key of a chord of two steps while the screen waits for the second (`chorded`).
    std::optional<talcite::ui::Key> waiting;

    // The editor's keys from the settings, read once and again when the options change (`tune`),
    // not at every key: reading parses every chord and checks them against each other.
    Keys<Deed> keys;

    // The hooks of the items of the menu bar and of the fields of the key bar, until they are built
    // again (`tune`).
    Hooks menu_hooks;
    Hooks keybar_hooks;

    // Keeps the owning screen, the settings and the shared clipboard, and reads the keys.
    Held(EditScreen& given, const Settings& read, talcite::Seam<talcite::Clipboard> kept)
        : owner(given), settings(read), clipboard(std::move(kept)), keys(Keys<Deed>::read(read)) {}

    // The way of saving from `editor.save`; the file window does not know the settings, so it is
    // given the way.
    [[nodiscard]] Rewrite::Way way() const { return Rewrite::way_of(settings.get<std::string>("editor", "save")); }

    // The current window. At the start there is one, and the last one never goes away without the
    // screen leaving.
    [[nodiscard]] FileWindow& current() const {
        const talcite::ui::Window* now = windows->current();

        for (const std::shared_ptr<FileWindow>& one : files)
            if (one.get() == now) return *one;

        return *files.front();
    }

    // The window's number in the list, or nothing: a window that left the list does not pose as the
    // first one.
    [[nodiscard]] std::optional<std::size_t> which(const FileWindow& one) const {
        for (std::size_t at = 0; at < files.size(); ++at)
            if (files[at].get() == &one) return at;

        return std::nullopt;
    }

    // The window the event came from, or nothing when it is no longer in the list.
    [[nodiscard]] std::shared_ptr<FileWindow> from(const talcite::ui::Event& what) const {
        for (const std::shared_ptr<FileWindow>& one : files)
            if (static_cast<talcite::ui::Handler*>(one.get()) == what.target()) return one;

        return nullptr;
    }

    // Arrow-key mode on the current window. A full window has nothing to move, as in mcedit, where
    // full size turns the mode off. The window knows about the mode from its start until the
    // curtain closes, however it got there, and computes the color of its frame from that.
    void gripped(Grip::How how) {
        const std::optional<std::size_t> at = which(current());

        if (!at) return;

        const std::shared_ptr<FileWindow> kept = files[*at];

        if (kept->full()) return;

        const auto grip = std::make_shared<Grip>(kept, how);
        const std::weak_ptr<FileWindow> watched = kept;

        grip->keep(grip->on<talcite::ui::CloseEvent>([watched](talcite::ui::CloseEvent&) {
            if (const std::shared_ptr<FileWindow> window = watched.lock()) window->gripped(false);

            return false;
        }));

        kept->gripped(true);
        modals->open(grip);
    }

    // A new window with an empty sheet. A click in the text raises the window; the window itself
    // does not see clicks on its content, because the content takes them.
    FileWindow& opened() {
        const auto one = std::make_shared<FileWindow>(modals, clipboard);

        const std::weak_ptr<FileWindow> clicked = one;

        one->keep(one->draft()->on<talcite::ui::ClickEvent>([clicked](talcite::ui::ClickEvent&) {
            if (const std::shared_ptr<FileWindow> window = clicked.lock()) window->raise();

            return false;
        }));

        files.push_back(one);
        windows->open(one);

        tuned(*one->draft()->editor(), settings);

        return *one;
    }

    // Removes a window: the window from its container and the entry from the list. The last one is
    // never removed this way, since a screen without a window would have nothing to show, so
    // closing the last one means the screen leaves.
    void dropped(FileWindow& one) {
        const std::optional<std::size_t> at = which(one);

        if (!at) return;

        const std::shared_ptr<FileWindow> kept = files[*at];

        files.erase(files.begin() + static_cast<std::ptrdiff_t>(*at));
        windows->close(*kept);
    }

    // An aim for a window: without unsaved changes it goes ahead at once, with them through a
    // question. An aim already under way (a question open, or a save after "Yes" in progress) does
    // not give way to another: F10 meanwhile does nothing, and the first one ends with `DoneEvent`
    // or `StayEvent`. A window that is saving without any aim cannot be closed or left now: the
    // screen stays and says so (`StayEvent`), so that whoever waits for it to leave does not wait
    // forever.
    void intended(FileWindow& one, Aim wanted) {
        if (aim != Aim::none && !aimed.expired()) return;

        if (one.draft()->editor()->busy()) {
            stayed();

            return;
        }

        if (!held(*one.draft()) || !one.draft()->editor()->dirty()) {
            proceeded(one, wanted);

            return;
        }

        one.raise();

        const std::optional<std::size_t> at = which(one);

        if (!at) return;

        aimed = files[*at];
        aim = wanted;

        asked();
    }

    // The question about unsaved changes, as in MC, and the only one where "no" means "leave and
    // lose them" while Esc means "stay". What comes next is decided when the question window closes
    // (`Question` carries the button's key): one place for all three buttons and for Esc. The
    // answer concerns the window that was asked about (`aimed`), not the one that is current when
    // it comes: the question does not hold the screen in place, because F4 in the panels raises
    // another window.
    void asked() {
        const Lang& said = Lang::instance();

        const auto one = std::make_shared<Question>(said.get("edit", "title"), said.get("edit", "changed"), true,
                                                    std::vector<const char*>{"yes", "no", "cancel"});
        const std::weak_ptr<Question> weak = one;

        one->keep(one->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            answered(kept && kept->changed() ? kept->value() : std::string{});

            return false;
        }));

        modals->open(one);
    }

    // Acts on the answer to the question: "Yes" saves first, "No" goes ahead, anything else stays.
    void answered(const std::string& reply) {
        const std::shared_ptr<FileWindow> window = aimed.lock();

        if (!window || (reply != "yes" && reply != "no")) {
            stayed();

            return;
        }

        // "Yes": the aim waits for the result of the save, `SavedEvent` or `UnsavedEvent` from this
        // window.
        if (reply == "yes") {
            window->write(way());

            return;
        }

        proceeded(*window, aim);
    }

    // Consent was given (or there was nothing to ask): closing removes the window, and the last one
    // ends the screen; leaving removes the windows one by one, from the last opened, and each one
    // asks about its own changes.
    void proceeded(FileWindow& one, Aim wanted) {
        aimed.reset();
        aim = Aim::none;

        if (files.size() == 1) {
            finished();

            return;
        }

        dropped(one);

        if (wanted == Aim::leave) intended(*files.back(), Aim::leave);
    }

    // The screen stays: the aim is dropped, and whoever waited for it to leave hears `StayEvent`.
    void stayed() {
        aimed.reset();
        aim = Aim::none;

        StayEvent what;

        (void)owner.trigger(what);
    }

    // The screen leaves, always from its last window: reading is cut off (as in the preview; a file
    // that arrives after leaving must not come back onto the sheet), the sheet is emptied, and
    // `DoneEvent` goes out. The screen does not take itself off the screen list, because it does
    // not know that it stands on one.
    void finished() {
        files.front()->unread();
        files.front()->draft()->clear();

        DoneEvent what;

        (void)owner.trigger(what);
    }
};

// Builds the screen with one empty window and subscribes to the events of its parts.
EditScreen::EditScreen(const Settings& settings, talcite::Seam<talcite::Clipboard> clipboard)
    : kept_(std::make_unique<Held>(*this, settings, std::move(clipboard))) {
    Held& held = *kept_;

    held.menubar->content(held.windows);
    held.top->children().add(held.menubar);
    // The icons in the top right corner, over the menu bar.
    const auto right = std::make_shared<talcite::ui::Right>();
    const auto upper = std::make_shared<talcite::ui::Top>();

    right->children().add(std::make_shared<WindowIcons>(held.windows));
    upper->children().add(right);
    held.top->children().add(upper);
    held.keybar->content(held.top);

    // The curtain window above everything: a message covers the key bar too, as in MC.
    held.modals->content(held.keybar);

    children().add(held.modals);

    // The screen subscribes to what its parts announce. Icons and double-clicks act on the window
    // they have just raised, that is on the current one; the same goes for the frame and the menu
    // bar (`WindowIcons`).
    keep(on<FlipEvent>([this](FlipEvent&) {
        fullscreen();

        return true;
    }));

    keep(on<ShutEvent>([this](ShutEvent&) {
        close();

        return true;
    }));

    // A file that cannot be opened: the window goes away, and when it was the only one the screen
    // leaves, because an empty editor has nothing to show.
    keep(on<LostEvent>([this](LostEvent& what) {
        const std::shared_ptr<FileWindow> gone = kept_->from(what);

        if (!gone) return true;

        if (kept_->files.size() == 1) kept_->finished();
        else kept_->dropped(*gone);

        return true;
    }));

    // The result of saving the window an aim was waiting for. `SavedEvent` goes on, since `Program`
    // listens to it too so that the panels read the folder again, so this handler does not take it.
    keep(on<SavedEvent>([this](SavedEvent& what) {
        const std::shared_ptr<FileWindow> window = kept_->from(what);

        if (window && window == kept_->aimed.lock() && kept_->aim != Held::Aim::none) kept_->proceeded(*window, kept_->aim);

        return false;
    }));

    keep(on<UnsavedEvent>([this](UnsavedEvent& what) {
        const std::shared_ptr<FileWindow> window = kept_->from(what);

        if (window && window == kept_->aimed.lock() && kept_->aim != Held::Aim::none) kept_->stayed();

        return true;
    }));

    (void)held.opened();

    held.menu_hooks = penned(*this);
    held.keybar_hooks = labelled(*this);

    held.menubar->dropdown(settings.get<bool>("appearance", "dropdown"));
}

EditScreen::~EditScreen() = default;

// The sheet of the current window.
const std::shared_ptr<Draft>& EditScreen::draft() const { return kept_->current().draft(); }

// The sheet of the window at `which`; throws when there is no such window.
const std::shared_ptr<Draft>& EditScreen::draft(std::size_t which) const { return kept_->files.at(which)->draft(); }

// How many windows are open.
std::size_t EditScreen::many() const { return kept_->files.size(); }

// The container of the file windows.
const std::shared_ptr<talcite::ui::Windows>& EditScreen::windows() const { return kept_->windows; }

// The editor's menu bar.
const std::shared_ptr<talcite::ui::Menubar>& EditScreen::menubar() const { return kept_->menubar; }

// The key bar around the screen.
const std::shared_ptr<talcite::ui::KeyBar>& EditScreen::keybar() const { return kept_->keybar; }

// The curtains of this screen, where questions and dialogs open.
const std::shared_ptr<talcite::ui::Modals>& EditScreen::modals() const { return kept_->modals; }

// The settings the screen was given, for the keys of its actions (`Keys`).
const Settings& EditScreen::settings() const { return kept_->settings; }

// The keys the screen takes before the focus: a chord of two steps from the settings (`chorded`).
bool EditScreen::foresee(talcite::ui::KeyEvent& what) { return chorded(*this, kept_->keys, what, kept_->waiting); }

// The keys nobody below took: an action from the table of the settings (`struck`), one place for
// the sheets of all windows. A key the text took never gets here, so it does not do an action too.
bool EditScreen::handle(talcite::ui::KeyEvent& what) {
    if (struck(*this, kept_->keys, what)) return true;

    return Root::handle(what);
}

// After the options are confirmed: the skin from the program (the same one the panels wear, so the
// editor does not read it) and what the screen takes from the settings: menus dropping down on F9,
// wrapping and the scrollbar, the last two for every window, because the setting belongs to the
// editor, not to a file. The menu bar and the key bar are rebuilt from the current `Lang`, because
// the language may have changed; the screen does not ask whether it did, since rebuilding costs
// nothing and asking would mean remembering the language code.
void EditScreen::tune(const talcite::ui::Skin& worn) {
    skin(worn);

    kept_->keys = Keys<Deed>::read(kept_->settings);

    kept_->menubar->clear();
    kept_->menu_hooks = penned(*this);
    kept_->keybar_hooks = labelled(*this);

    kept_->menubar->dropdown(kept_->settings.get<bool>("appearance", "dropdown"));

    for (const std::shared_ptr<FileWindow>& one : kept_->files) tuned(*one->draft()->editor(), kept_->settings);
}

// Opens a file for editing. The editor keeps the whole file in memory, so the file comes in whole,
// but a pool reads it, and until then the sheet shows only a frame: first the length (a second
// announcement, after `size()`), so that with a network file it is known how long the wait is, then
// the content.
//
// A file that is already open comes back to the top instead of opening a second time, as in mcedit.
// The empty sheet of the current window takes the file itself (this is how work starts when the
// screen has just been made); every further file gets its own window.
//
// A new window comes to the top by itself, because `Windows::open` raises what it opens; a window
// that is already current needs no second raise.
//
// A file that cannot be opened: the window goes away, and when it was the only one the screen
// leaves, because an empty editor has nothing to show. That happens only while the sheet still
// waits for this very file: the promise in the window is the only guard against late answers, and
// replacing it cuts the chain.
void EditScreen::edit(std::filesystem::path where) {
    Held& held = *kept_;

    for (const std::shared_ptr<FileWindow>& one : held.files)
        if (one->draft()->where() == where) {
            one->raise();

            return;
        }

    FileWindow& one = held.current().draft()->where().empty() && !held.current().draft()->editor()->dirty() &&
                        !held.current().draft()->awaiting()
                    ? held.current()
                    : held.opened();

    tuned(*one.draft()->editor(), held.settings);

    one.read(std::move(where));
}

// File → Open...: a window with a single path, like Go to line with a single number. An empty text
// does not get through (`Prompt`), and a file that cannot be opened reports the same as with F4
// from the panels.
void EditScreen::open() {
    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("openfile", "title"), said.get("openfile", "prompt"), "");
    const std::weak_ptr<Prompt> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        if (const auto one = weak.lock(); one && one->changed()) edit(talcite::fs::from_string(one->value()));

        return false;
    }));

    kept_->modals->open(asked);
}

// F2 and Save in the menu save the current window. The window announces the result (`SavedEvent`,
// `UnsavedEvent`).
void EditScreen::save() { kept_->current().write(kept_->way()); }

// Window → Close: closes the current window, asking about unsaved changes. Closing the last window
// closes the screen, as in mcedit: an editor without a file has nothing to show.
void EditScreen::close() { kept_->intended(kept_->current(), Held::Aim::close); }

// F10 ends the screen. The windows go one by one, and each asks about its own unsaved changes, as
// MC does when it closes the editor screen. The screen announces the end: `DoneEvent` when it has
// left, `StayEvent` when any question was answered with Cancel or a save failed.
void EditScreen::leave() { kept_->intended(*kept_->files.back(), Held::Aim::leave); }

// F7 and F4, Shift+F7 and Alt+L: searching has its own object (`Finder`), and the screen hands it
// the sheet of the current window.
void EditScreen::search(FindDialog::Mode mode) { kept_->finder.search(draft(), mode); }

// Repeats the last search on the current window's sheet.
void EditScreen::repeat() { kept_->finder.repeat(draft()); }

// Go to line on the current window's sheet.
void EditScreen::jump() { kept_->finder.jump(draft()); }

// Help on F1: a window in this screen's curtains, made anew on every opening, as with the panels,
// at the editor's chapter, with the keys from the settings.
void EditScreen::open_help() {
    kept_->modals->open(std::make_shared<Help>("editor", kept_->settings));
}

// Window → Next: raises the next window.
void EditScreen::next() { kept_->windows->next(); }

// Window → Previous: raises the previous window.
void EditScreen::previous() { kept_->windows->previous(); }

// Window → List...: the same window as the screen list, only with the names of the open files. The
// window gets the texts and gives back a number; it knows neither the windows nor the screen.
void EditScreen::list() {
    std::vector<std::string> these;
    std::size_t shown = 0;

    for (std::size_t which = 0; which < kept_->files.size(); ++which) {
        const std::filesystem::path& where = kept_->files[which]->draft()->where();

        these.push_back(where.empty() ? Lang::instance().get("editwindow", "none")
                                      : talcite::fs::to_string(where.filename()));

        if (kept_->files[which].get() == &kept_->current()) shown = which;
    }

    const auto made = std::make_shared<Roster>(std::move(these), shown);
    const std::weak_ptr<Roster> weak = made;

    made->keep(made->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        if (const std::optional<std::size_t> which = kept->which();
            which.has_value() && *which < kept_->files.size())
            kept_->files[*which]->raise();

        return false;
    }));

    kept_->modals->open(made);
}

// Window → Move: arrow-key mode on the current window (`Grip`) for moving it.
void EditScreen::move() { kept_->gripped(Grip::How::move); }

// Window → Resize: arrow-key mode on the current window (`Grip`) for resizing it.
void EditScreen::resize() { kept_->gripped(Grip::How::resize); }

// Whether the window that has the focus takes the whole screen.
bool EditScreen::full() const { return kept_->current().full(); }

// Window → Fullscreen: a full window takes everything and has no frame; leaving full size places it
// offset in steps, at three quarters of the room, so that two windows do not land exactly on top of
// each other. The size is the window's state, so once placed it stays so until the user moves it.
void EditScreen::fullscreen() {
    FileWindow& one = kept_->current();

    if (!one.full()) {
        one.full(true);

        return;
    }

    const talcite::ui::Size room = kept_->windows->area().size;
    const int step = static_cast<int>(kept_->which(one).value_or(0) % 4) * 2;

    const talcite::ui::Size least = one.least();
    const talcite::ui::Size size{std::max(room.wide * 3 / 4, least.wide), std::max(room.high * 3 / 4, least.high)};

    one.seat({std::min(step, std::max(room.wide - size.wide, 0)), std::min(step / 2, std::max(room.high - size.high, 0))},
             size);
}

}
