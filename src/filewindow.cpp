#include "filewindow.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <string>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/skin.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/rewrite.hpp"
#include "messages.hpp"

namespace twa::ui {

namespace {

// The smallest editor window, as in mcedit: two borders and two lines of text vertically, two
// borders and the width of the line status (eight columns) horizontally.
constexpr talcite::ui::Size smallest{2 + 8 + 2, 2 + 2};

// The roles of the window frame, like editframe, editframeactive and editframedrag in MC: a window
// that is not current, the current one, and one in arrow mode. The frame title takes the same role
// with ".title" appended, and the skins put the status line there, since mcedit writes the file
// name on the frame in the color of the status bar.
constexpr const char* plain = "twa.editor.frame";
constexpr const char* active = "twa.editor.frame.active";
constexpr const char* grabbed = "twa.editor.frame.drag";

}

// Actions on the content make sense only when there is content: the file has arrived and nothing
// is pending.
bool held(const Draft& editor) { return !editor.where().empty() && !editor.awaiting(); }

// Arrow mode: Window → Move and Window → Resize from mcedit. An arrow moves the window or changes
// its size by one cell, Enter and Esc end the mode, and everything else is dropped while the mode
// lasts. In mcedit, Esc in this mode reaches the dialog as Quit and closes the editor, and F9 opens
// the menu; here the mode swallows both, and Esc only ends it, since leaving the editor halfway
// through a move is nobody's intent.
//
// The mode is a modal layer, because it is modal: the layer takes the focus, swallows keys and
// mouse, and on closing gives the focus back where it was. A handle on the editor's page cannot do
// that: in talcite the focus gets a key before the handles, so an arrow would move both the window
// and the cursor. The layer has no content, so it paints nothing, not even a shadow, since a shadow
// is cast by a box; only the frame color shows.
//
// The window is held weakly: the layer above it should not outlive it, but if someone closed the
// window from under it, a key must find nothing rather than freed memory.
Grip::Grip(const std::shared_ptr<talcite::ui::Window>& window, How how) : window_(window), how_(how) {}

// An arrow moves or resizes the window by one cell, Enter and Esc end the mode, and every other
// key, arrows with modifiers included, is swallowed.
bool Grip::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Code code = what.key().code();

    if (code == talcite::ui::Code::enter || code == talcite::ui::Code::escape) {
        close();

        return true;
    }

    const std::shared_ptr<talcite::ui::Window> window = window_.lock();

    if (!window || what.mods().shift || what.mods().ctrl || what.mods().alt) return true;

    const int across = code == talcite::ui::Code::left ? -1 : code == talcite::ui::Code::right ? 1 : 0;
    const int down = code == talcite::ui::Code::up ? -1 : code == talcite::ui::Code::down ? 1 : 0;

    if (how_ == How::move)
        window->move(across, down);
    else
        window->resize(across, down);

    return true;
}

// A click anywhere ends the mode, as in mcedit.
bool Grip::handle(talcite::ui::ClickEvent&) {
    close();

    return true;
}

// One window is one file: the window, its frame, the page and the promises that belong to it. The
// promises live here, not in the screen, because two files may be read and written at once, and an
// abandoned promise cuts its chain, so the one it concerns holds it.
//
// The window computes its frame on every frame from what it knows about itself: full or standing,
// current or not, in arrow mode or not, just as the status line is composed on the spot. A
// remembered look would need fixing after every change of the current window, and talcite makes
// such changes too, without twa knowing: a click on the frame of a lower window raises it in
// `talcite::ui::Window::handle`. The look follows mcedit: a full window has no border and no title;
// a standing one has the file name in the title; the current one has a double line and the color
// of editframeactive, the others a single line and editframe, and in arrow mode a double line and
// editframedrag. The double line is whatever the skin gives: where its characters are single, so
// is the line.
//
// The mouse on the frame, also as in mcedit. Dragging by the top line and by the corner is done by
// talcite's window; here are the [*][X] icons in the top line, two cells from the right edge, which
// toggle full size and close, each also catching the cell on either side; a double click on the
// top line, which toggles full size; and a marker in the lower right corner, a single corner in
// the mode's color meaning "grab the size here", while nothing is being dragged. The skin gives the
// icon characters. A press on an icon does not reach talcite's window, because there it would
// start a move. The window announces both actions (`FlipEvent`, `ShutEvent`), and the screen
// performs them.
//
// The window holds its layers weakly, because they hold the window (through the key bar, the stack
// and the window container); a strong pointer would close a cycle and no editor screen would ever
// be freed.
FileWindow::FileWindow(std::shared_ptr<talcite::ui::Modals> modals, talcite::Seam<talcite::Clipboard> clipboard)
    : modals_(modals), frame_(std::make_shared<talcite::ui::Frame>()), draft_(std::make_shared<Draft>(std::move(clipboard))) {
    least(smallest);

    frame_->children().add(draft_);
    children().add(frame_);
}

// A weak pointer to itself for promise chains: the window holds the promise, so a strong one would
// close a cycle and a closed window would never be freed.
std::weak_ptr<FileWindow> FileWindow::weak() { return std::static_pointer_cast<FileWindow>(shared_from_this()); }

// Loads a file into the window. The editor is resident, so the whole file comes in, but the pool
// reads it, and until then the page shows a frame: first the length (a second announcement, after
// `size()`), so that for a network file it is known how much there is to wait for, then the
// content.
//
// The chain holds the window weakly: the window holds the promise, so a strong pointer would close
// a cycle and a closed window would never be freed. A link that runs surely has its window, since
// a window that is gone takes the promise with it, and a dropped promise is cancelled. The
// message is different: it lives on the layers, not in the window, and the window may be gone by
// the time it closes.
//
// A file that cannot be opened leaves an empty page and a message, and after the message closes
// the window announces `LostEvent`. The screen that registered for it decides whether to take the
// window down or to leave.
void FileWindow::read(std::filesystem::path where) {
    const std::weak_ptr<FileWindow> kept = weak();

    draft_->await(where);

    reading_.emplace(
        talcite::fs::open(where)
            .then([](talcite::fs::File file) {
                return file.size().then(
                    [file](std::uintmax_t whole) { return std::pair{file, static_cast<std::size_t>(whole)}; });
            })
            .here()
            .then([kept, where](std::pair<talcite::fs::File, std::size_t> got) {
                kept.lock()->draft_->await(where, Head{{}, got.second});

                return got.first.read(0, got.second);
            })
            .here()
            .then([kept, where](talcite::Bytes got) { kept.lock()->draft_->show(where, std::move(got)); })
            .recover([kept, where](const std::exception&) {
                const std::shared_ptr<FileWindow> self = kept.lock();

                self->draft_->clear();

                const std::shared_ptr<talcite::ui::Modals> modals = self->modals_.lock();

                if (!modals) return;

                const auto told = failed(*modals, filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}));

                told->keep(told->on<talcite::ui::CloseEvent>([kept](talcite::ui::CloseEvent&) {
                    const std::shared_ptr<FileWindow> gone = kept.lock();

                    if (!gone) return false;

                    LostEvent lost;

                    (void)gone->trigger(lost);

                    return false;
                }));
            }));
}

// Cuts the reading short when the screen leaves: a file that arrives after that must not come back
// onto the page.
void FileWindow::unread() { reading_.reset(); }

// Saves the edited file, entirely through the pool: `Editor::save` hands over chunks by promise,
// one after another, the drain writes them through `Rewrite`, and an empty chunk at the end, the
// editor's way of saying "that is all", closes the file (`Rewrite::seal`). The editor clears its
// journal only after this last promise is fulfilled, so "clean" means "on disk, under the right
// name".
//
// The editor is busy from the moment F2 is pressed, not from the opening of the file:
// `Editor::save` is called at once, and the first chunk opens the file when it comes for it;
// otherwise a second F2 between the first and the opening would start a second save. An empty
// document has only the final chunk, so opening and closing go together and the file comes out
// empty.
//
// How we write is set by the `editor.save` setting; the screen, which knows the settings, passes
// the way (`Rewrite::way_of`): beside and rename, in place, or, by default, beside unless the
// rename would break a hard link or change the owner. `Rewrite` follows a symbolic link to its
// target, the target's permissions carry over to the new file, and the name of the file beside is
// random.
//
// The window announces the result: after a successful save `SavedEvent`, the same event `Program`
// listens to so that the panels reread the folder; after an error a message and `UnsavedEvent`.
// Whoever waits for the save (the screen on "save and close") registers for both.
void FileWindow::write(Rewrite::Way way) {
    if (!held(*draft_) || draft_->editor()->busy()) return;

    const std::weak_ptr<FileWindow> kept = weak();
    const std::filesystem::path where = draft_->where();

    const Rewrite rewrite{where, way};
    const auto opened = std::make_shared<bool>(false);

    saving_.emplace(
        draft_->editor()
            ->save([rewrite, opened](talcite::Bytes got) -> talcite::Promise<void> {
                auto next = [rewrite, got = std::move(got)]() mutable {
                    return got.empty() ? rewrite.seal() : rewrite.write(std::move(got));
                };

                if (*opened) return next();

                *opened = true;

                return rewrite.open().then(std::move(next));
            })
            .here()
            .then([kept, where] {
                const std::shared_ptr<FileWindow> self = kept.lock();

                if (!self) return;

                SavedEvent saved{where};

                (void)self->trigger(saved);
            })
            .recover([kept, where](const std::exception&) {
                const std::shared_ptr<FileWindow> self = kept.lock();

                if (!self) return;

                if (const std::shared_ptr<talcite::ui::Modals> modals = self->modals_.lock())
                    (void)failed(*modals, filled(Lang::instance().get("error", "save"), {talcite::fs::to_string(where)}));

                UnsavedEvent unsaved;

                (void)self->trigger(unsaved);
            })
            // A save that failed or was given up leaves nothing beside the file; a sealed one has
            // nothing left to drop.
            .finally([rewrite] { rewrite.drop(); }));
}

// Paints the window with its frame set from its present state, and on a standing window the
// [*][X] icons and the resize marker in the corner.
talcite::View FileWindow::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    const bool whole = full();

    frame_->top(!whole);
    frame_->bottom(!whole);
    frame_->left(!whole);
    frame_->right(!whole);

    frame_->title(whole ? std::string{} : talcite::fs::to_string(draft_->where().filename()));

    // Arrow mode always runs on the current window, because it is modal, so the line stays double
    // and only the color changes.
    const bool now = current();

    const bool drag = gripped_ || dragged();
    const char* role = drag ? grabbed : now ? active : plain;

    frame_->role(role);
    frame_->border(now ? talcite::ui::Border::twin : talcite::ui::Border::thin);

    talcite::View made = talcite::ui::Window::paint(given, seen);

    if (whole) return made;

    const talcite::ui::Skin& look = skin();
    const talcite::Style tone = look.style(role);

    const auto put = [&made, seen](int x, int y, char32_t what, const talcite::Style& how) {
        const talcite::ui::Spot at{x - seen.at.x, y - seen.at.y};

        if (at.x < 0 || at.y < 0 || at.x >= seen.size.wide || at.y >= seen.size.high) return;

        made.put(at, what, how);
    };

    const int from = given.wide - 8;
    const std::u32string icons{U'[', look.glyph("twa.editor.window.full"), U']', U'[',
                               look.glyph("twa.editor.window.close"), U']'};

    for (std::size_t at = 0; at < icons.size(); ++at) put(from + static_cast<int>(at), 0, icons[at], tone);

    if (!drag)
        put(given.wide - 1, given.high - 1, look.glyph("talcite.line.thin.lower.right"),
            look.style(grabbed));

    return made;
}

// A press on an icon only raises the window; the action comes with the click, as in mcedit.
bool FileWindow::handle(talcite::ui::MouseEvent& what) {
    if (what.press() == talcite::ui::Press::down && what.button() == talcite::ui::Mouse::left &&
        iconed(what.where()) != Icon::none) {
        raise();

        return true;
    }

    return talcite::ui::Window::handle(what);
}

// A left click on an icon performs it; any other click goes to talcite's window.
bool FileWindow::handle(talcite::ui::ClickEvent& what) {
    if (what.button() == talcite::ui::Mouse::left && acted(iconed(what.where()))) return true;

    return talcite::ui::Window::handle(what);
}

// A double click on an icon is a second click on it, as in mcedit; elsewhere on the top line it
// toggles full size.
bool FileWindow::handle(talcite::ui::DoubleClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left) return false;

    if (acted(iconed(what.where()))) return true;

    const std::optional<talcite::ui::Area> here = screen_area();

    if (!here || what.where().y != here->at.y) return false;

    raise();

    FlipEvent flipped;

    (void)trigger(flipped);

    return true;
}

// Which icon lies under the pointer. Full size needs no check: a full window has no frame, so the
// content takes all the mouse, and only what hit the frame of a standing window gets here.
FileWindow::Icon FileWindow::iconed(talcite::ui::Spot where) const {
    const std::optional<talcite::ui::Area> here = screen_area();

    if (!here || where.y != here->at.y) return Icon::none;

    const int x = where.x - here->at.x;
    const int close = here->size.wide - 4;
    const int state = close - 3;

    if (x >= close - 1 && x <= close + 1) return Icon::close;

    if (x >= state - 1 && x <= state + 1) return Icon::full;

    return Icon::none;
}

// Raises the window and announces the icon's action: `ShutEvent` for close, `FlipEvent` for full
// size. Returns false when there is no icon.
bool FileWindow::acted(Icon which) {
    if (which == Icon::none) return false;

    raise();

    if (which == Icon::close) {
        ShutEvent shut;

        (void)trigger(shut);
    } else {
        FlipEvent flipped;

        (void)trigger(flipped);
    }

    return true;
}

// The icons of a full window in the menu bar line, as in mcedit (edit_draw_window_icons and
// edit_dialog_mouse_callback): a full window has no frame, so its [*][X] stand in the last six
// columns of the bar, in the color of the status bar. We show the icons of the topmost full window
// (mcedit draws them for every full one and the top one wins), even when a standing window is
// above it. A click raises that window; the first three cells toggle full size, the last three
// close it. Without a full window we paint nothing and take nothing.
//
// The screen stands it in the top right corner with two floats (`Top{Right{icons}}` in the stack
// over the menu bar), which let the mouse through their empty margins, so the menu bar gets the
// mouse everywhere except these six cells.
// MC acts here on the press and on the frame icons on the click; here both places act on the
// click, and a double click is a second click, just as on the frame.
WindowIcons::WindowIcons(std::shared_ptr<talcite::ui::Windows> windows) : windows_(std::move(windows)) {}

// Six cells of one line, within the room.
talcite::ui::Size WindowIcons::wants(talcite::ui::Size room) const { return {std::min(6, room.wide), std::min(1, room.high)}; }

// Paints [*][X] in the status bar color when a full window exists, and an empty strip otherwise.
talcite::View WindowIcons::paint(talcite::ui::Size, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (shown() == nullptr) return made;

    const talcite::ui::Skin& look = skin();
    const talcite::Style tone = look.style("twa.status");
    const std::u32string icons{U'[', look.glyph("twa.editor.window.full"), U']', U'[',
                               look.glyph("twa.editor.window.close"), U']'};

    for (int x = 0; x < static_cast<int>(icons.size()); ++x) {
        const talcite::ui::Spot at{x - seen.at.x, -seen.at.y};

        if (at.x >= 0 && at.y >= 0 && at.x < seen.size.wide && at.y < seen.size.high)
            made.put(at, icons[static_cast<std::size_t>(x)], tone);
    }

    return made;
}

// A click acts on the topmost full window.
bool WindowIcons::handle(talcite::ui::ClickEvent& what) { return acted(what.where(), what.button()); }

// A double click is a second click.
bool WindowIcons::handle(talcite::ui::DoubleClickEvent& what) { return acted(what.where(), what.button()); }

// The topmost full window in stacking order, or null when there is none.
talcite::ui::Window* WindowIcons::shown() const {
    for (std::size_t at = windows_->children().many(); at > 0; --at)
        if (auto* one = dynamic_cast<talcite::ui::Window*>(windows_->children()[at - 1].get());
            one != nullptr && one->full())
            return one;

    return nullptr;
}

// Raises the topmost full window and announces a toggle of full size for the first three cells or
// a close for the rest. Only the left button counts; returns whether the click was taken.
bool WindowIcons::acted(talcite::ui::Spot where, talcite::ui::Mouse button) {
    talcite::ui::Window* one = shown();
    const std::optional<talcite::ui::Area> here = screen_area();

    if (one == nullptr || button != talcite::ui::Mouse::left || !here) return false;

    one->raise();

    // The icon announces what the person wants about the window it has just raised, just like the
    // icons on the frame of a standing window.
    if (where.x - here->at.x <= 2) {
        FlipEvent flipped;

        (void)trigger(flipped);
    } else {
        ShutEvent shut;

        (void)trigger(shut);
    }

    return true;
}


}
