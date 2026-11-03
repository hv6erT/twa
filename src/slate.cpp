#include "twa/slate.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/fs.hpp"
#include "talcite/root.hpp"
#include "talcite/shape.hpp"
#include "twa/layout.hpp"
#include "twa/sizes.hpp"
#include "tips.hpp"

namespace twa::ui {

// A full-screen slate shown instead of the panels: the part shared by the preview and the editor.
// Both have the same base, the same shape `Column{Strip{status}, content}`, the same fields, the
// same `wants` and the same release of the content on close. They differ in three things only: the
// type of the content, the names of the roles and what the status line says, and only those are
// left to the subclasses.
//
// The screen benefits most: instead of asking two objects whether they are the one on the screen,
// it holds a single pointer to the open slate. The branching would only grow otherwise: the Left
// and Right menus already list Quick view, Info and Tree, which wait for their content.
//
// The content comes in through the constructor, not through a separate call after it, so that the
// invariant is held by construction and not by the order of calls. A subclass creates its widget in
// a delegating constructor and passes the same pointer twice: once up to the slate, once to its own
// field of the proper type. The content stands in a box that fills the room (`holder_`), and a
// subclass can swap it (`content`) instead of creating it anew: the preview has three kinds of
// content and switches between them on every fulfilment.
//
// Every content arrives the same way: an announcement, then a fulfilment. `await(where, head)` puts
// in the box a frame with the file name and what the file's header tells (its length, and the
// dimensions for an image preview), and the slate takes the focus itself so that keys do not fall
// through to what lies below; meanwhile the file is read on the pool. The fulfilment is `show`: the
// version with bytes is shared and virtual, so the screen can call it through the base class, and
// the preview adds its own sources. Each counts only for the path the slate is waiting for
// (`expects`): a result for a file already closed or replaced by another must not get in, which is
// why `show` without `await` does nothing. Content handed over directly goes the same way, `await`
// and `show` one right after the other, so the frame is never painted. `clear()` ends the waiting.
//
// Focus: while the frame is shown, the slate holds it (`focusable()`); otherwise the subclass says
// whether it takes the focus itself (the image) or hands it to the content (`entered()`: the
// viewer, the editor). Swapping the content moves the focus with it, so whatever replaced the frame
// is at hand at once.
//
// The status line of both slates has one role, `twa.status`, as in Midnight Commander, where the
// full-screen viewer and editor set the same status bar color. They differ there only in the
// windowed editor, where the status line is part of the frame and takes the editor frame color;
// twa has no windowed mode.
//
// The slate gives itself no role at all: `Node::paint` does not fill the assigned rectangle with the
// node's own style, so nobody would read it. Midnight Commander knows no container color either:
// the content paints with the viewer's or the editor's normal color, and the editor background
// color is the desktop under the editor windows, which again belongs to the windowed mode.
Slate::Slate(const std::shared_ptr<talcite::ui::Node>& inside)
    : status_(std::make_shared<talcite::ui::Span>("")),
      holder_(std::make_shared<talcite::ui::Box>()),
      frame_(std::make_shared<talcite::ui::Frame>()),
      inside_(inside) {
    const auto column = std::make_shared<talcite::ui::Column>();
    const auto strip = std::make_shared<Strip>();

    strip->children().add(status_);
    holder_->children().add(inside);
    frame_->role("twa.viewer");

    column->children().add(strip);
    column->children().add(holder_);

    children().add(column);
}

// Announces a file. Whatever was shown goes at once, since the slate must never show an old file
// under a new name, and in its place comes the frame with what is known about the file
// (`foretold`). Called twice for the same file, it is one announcement, better informed: the screen
// calls it with an empty head at the moment of choice, before reading anything, and again with the
// header once that comes back from the pool. The second call removes nothing and only adds the
// caption. Otherwise the frame would flash empty between the two, and `emptied()` would release
// nothing.
void Slate::await(std::filesystem::path where, Head head) {
    std::string title = talcite::fs::to_string(where.filename());

    awaited(std::move(where), std::move(title), std::move(head));
}

// Announces content without a file, such as the output of a command, under a bare title. The title
// is then also the key of the fulfilment (`show` with the path made from the same text), and the
// frame shows the whole title, so "Run tests/unit" is not cut down to "unit". It has its own name
// rather than being a second `await`: an overload on a path and on a string is ambiguous for every
// literal and silently catches a `std::string` passed where a file was meant.
void Slate::announce(std::string title, Head head) {
    std::filesystem::path where = talcite::fs::from_string(title);

    awaited(std::move(where), std::move(title), std::move(head));
}

// The common part of `await` and `announce`. For a new path it drops the old content (`emptied()`)
// and puts up the frame with the title; for the awaited path it only refreshes the caption.
void Slate::awaited(std::filesystem::path where, std::string title, Head head) {
    if (!expects(where)) {
        stands(std::move(where));

        title_ = std::move(title);

        emptied();

        frame_->title(title_);
        frame_->children().clear();

        content(frame_);
    }

    inscribed(foretold(head));
}

// What the frame says before the content arrives: by default the file's length, because a file on
// the network takes a while to load and the user should know how much is coming. Neither the bytes
// nor zero bytes mean anything here: nothing has been read yet. The preview overrides this with the
// dimensions of an image.
std::string Slate::foretold(const Head& head) const { return head.whole > 0 ? spoken(head.whole) : std::string{}; }

// The guard of every `show`: true only when the slate is waiting, and for this very file. A result
// for a file already closed or replaced by another must not get in.
bool Slate::expects(const std::filesystem::path& where) const { return awaiting() && where == where_; }

// The caption in the middle of the frame: what is known about the content before it arrives (the
// image's dimensions, the file's length). `Span` centers it horizontally, and a spacer box that
// wants half of the free room centers it vertically; an empty caption empties the frame. There is
// one frame for the whole life of the slate, so it is touched only while waiting; after the
// fulfilment nobody sees it anyway.
void Slate::inscribed(std::string what) {
    frame_->children().clear();

    if (what.empty()) return;

    const auto column = std::make_shared<talcite::ui::Column>();
    const auto above = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, std::max(room.high - 1, 0) / 2}; });
    const auto said = std::make_shared<talcite::ui::Span>(std::move(what));

    said->justify(talcite::ui::Justify::center);

    column->children().add(above);
    column->children().add(said);

    frame_->children().add(column);
}

// Whether the slate is still waiting, that is, whether the frame is the content.
bool Slate::awaiting() const { return content() == frame_.get(); }

// The slate itself takes the focus only while the frame is shown.
bool Slate::focusable() const { return awaiting(); }

// Focuses the slate while waiting; otherwise the subclass decides where the focus goes (`entered()`).
void Slate::focus() {
    if (focusable()) Node::focus();
    else entered();
}

// Swaps the content. The box holds exactly one child, and `Children::add` refuses a node that
// already has a parent, so the old child is taken off first. The focus follows the content.
void Slate::content(const std::shared_ptr<talcite::ui::Node>& inside) {
    if (content() == inside.get()) return;

    const bool had = focused() || (holder_->children().many() > 0 && holder_->children()[0]->focused());

    holder_->children().clear();
    holder_->children().add(inside);

    if (had && root() != nullptr) focus();
}

// The current content, or null when the box is empty.
talcite::ui::Node* Slate::content() const {
    return holder_->children().many() > 0 ? holder_->children()[0].get() : nullptr;
}

// Sets the path apart from the content, but both calls stand next to each other in a subclass's
// `show` and nowhere else. That is why this is `protected` and not a public setter, which would
// leave a gap between a new path and old content.
void Slate::stands(std::filesystem::path given) {
    if (where_ == given) return;

    where_ = std::move(given);

    changed();
}

// Closing releases the content: the preview holds an open file through `Feed`, the editor the whole
// document. The status line is cleared here and not at the next paint, because a closed slate leaves
// the tree and is not painted again.
void Slate::clear() {
    where_.clear();
    title_.clear();

    status_->text({});
    content(inside_);

    tip_.reset();
    tipping_.stop();

    emptied();
}

// A tip in the status line for a while: what was done and under which key (`tip_of`). It stands
// after what the slate says of its file (`tipped`, read by `says`) until it runs out or the next
// tip takes its place; a slate outside the tree has no time to count it in and shows none.
void Slate::tip(std::string text) {
    talcite::ui::Root* const top = root();

    if (top == nullptr) return;

    tip_ = std::move(text);

    tipping_ = top->schedule().after(tip_lasting, [this] {
        tip_.reset();

        changed();
    });
}

// Takes all the room it is given. The default `Node::wants` asks the first child, but the slate has
// to fill the whole screen under the key bar.
talcite::ui::Size Slate::wants(talcite::ui::Size room) const { return room; }

// The status line is composed on every frame, because only here is the assigned width known, and
// the editor needs it to push the name and the position to opposite edges.
//
// There is one moment for it, and composing on the spot is cheap for both subclasses: the editor's
// `line()` and `column()` answer from what its spool and page remember about the cursor's line
// instead of reading the line, and the viewer's position is the start of its top row, which the
// page keeps.
void Slate::layout(talcite::ui::Size given) {
    if (!where_.empty()) status_->text(says(given.wide));

    Node::layout(given);
}

}
