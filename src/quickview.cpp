#include "twa/quickview.hpp"

#include <exception>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "loading.hpp"
#include "promises.hpp"
#include "sheets.hpp"

namespace twa::ui {

// The quick view, like Quick view in Midnight Commander: it takes the place of the other panel and
// shows what is under the cursor of the active one. It does not know the panel: it gets `Pointed`, a
// copy of what is under the cursor, every time the panel says the cursor may have moved
// (`PointedEvent`).
//
// Three kinds of content share one box: the preview sheet (the same `Preview` as under F3, read the
// same way, through `headed` and `loaded`), the sheet of a shelf item (the poster above the card,
// since a film on the shelf is shown by its card rather than its video bytes), and an empty space
// with a caption (a folder, `..`, a place under This computer, a file that cannot be opened). The
// frame carries the name of what is being looked at.
//
// The latest cursor position wins: each new `look` cancels the reading for the previous one
// (`dropped`), so scrolling quickly through a list does not leave a queue of files on the pool that
// nobody is looking at any more.
QuickView::QuickView(talcite::Seam<talcite::ImageProvider> images)
    : images_(std::move(images)), holder_(std::make_shared<talcite::ui::Box>()),
      preview_(std::make_shared<Preview>()), sheet_(std::make_shared<talcite::ui::Column>()),
      poster_(std::make_shared<talcite::ui::Image>()), card_(std::make_shared<talcite::ui::Viewer>()),
      empty_(std::make_shared<talcite::ui::Span>("")) {
    role("twa.panel");
    card_->role("twa.viewer");
    card_->wrapped(true);
    poster_->role("twa.image");
    empty_->justify(talcite::ui::Justify::center);

    // The poster takes the upper half when there is one; otherwise the card has all the room.
    const auto above = std::make_shared<talcite::ui::Box>([this](talcite::ui::Size room) {
        return postered_ ? talcite::ui::Size{room.wide, room.high / 2} : talcite::ui::Size{room.wide, 0};
    });

    above->children().add(poster_);
    sheet_->children().add(above);
    sheet_->children().add(card_);

    children().add(holder_);

    hold(empty_);
}

// Cancels any reading still under way.
QuickView::~QuickView() { dropped(loading_); }

// Puts `inside` into the box in place of what was there, unless it is already shown.
void QuickView::hold(const std::shared_ptr<talcite::ui::Node>& inside) {
    if (holder_->children().many() > 0 && holder_->children()[0] == inside) return;

    holder_->children().clear();
    holder_->children().add(inside);
}

// Whether the box shows the sheet of a shelf item.
bool QuickView::carded() const { return holder_->children().many() > 0 && holder_->children()[0] == sheet_; }

// Whether the box shows the empty space with a caption.
bool QuickView::blank() const { return holder_->children().many() > 0 && holder_->children()[0] == empty_; }

// A shelf item gets its sheet, an ordinary file the preview sheet, everything else the empty space
// with its name. The same file as a moment ago is not read a second time (the panel also sends
// `PointedEvent` for a lens result and for sizing, while the cursor stays put); the sheet, on the
// other hand, is compared by its text, since the card may have changed.
void QuickView::look(const Pointed& what) {
    if (what.item.has_value()) {
        shelved(*what.item);

        return;
    }

    if (!what.entry.has_value() || what.upward) {
        emptied({});

        return;
    }

    const talcite::fs::Entry& one = *what.entry;

    if (one.reach == talcite::fs::Kind::file) {
        filed(one.where);

        return;
    }

    emptied(talcite::fs::to_string(one.where.filename()));
}

// Cancels any reading and shows the empty space titled `title` with the caption `said`.
void QuickView::emptied(std::string title, std::string said) {
    dropped(loading_);

    where_.clear();
    sheet_text_.clear();
    preview_->clear();

    this->title(std::move(title));
    empty_->text(std::move(said));

    hold(empty_);
}

// An ordinary file, read the way F3 reads it: the announcement (name and size in the sheet's frame),
// the head, the choice between image and text, then the content. A file that cannot be opened is not
// reported in a window as under F3: the view follows the cursor, so windows would pop up from mere
// scrolling. A caption in the middle says it instead.
void QuickView::filed(const std::filesystem::path& where) {
    if (where == where_ && !carded()) return;

    dropped(loading_);

    where_ = where;
    sheet_text_.clear();

    title(talcite::fs::to_string(where.filename()));
    preview_->await(where);
    hold(preview_);

    loading_.emplace(headed(where)
                         .here()
                         .then([this, where](Headed got) {
                             preview_->await(where, got.head);

                             return loaded(got, images_);
                         })
                         .here()
                         .then([this, where](Loaded made) {
                             if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                             else preview_->show(where, std::move(made.feed), std::move(made.head));
                         })
                         .fail([this, where](const std::exception& why) {
                             if (cancelled(why)) return;

                             emptied(talcite::fs::to_string(where.filename()),
                                     filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}));

                             where_ = where;
                         }));

    loading_->start();
}

// A shelf item: the poster and the card. The poster is read on the pool (the whole file, with the
// same limit as F3); without the image seam or without a poster the card takes all the room.
void QuickView::shelved(const shelf::Item& item) {
    std::string text = sheet(item);

    if (item.path == where_ && carded() && text == sheet_text_) return;

    const bool same = item.path == where_ && carded();

    where_ = item.path;
    sheet_text_ = std::move(text);

    title(talcite::fs::to_string(item.path.filename()));
    card_->hold(talcite::bytes(sheet_text_));
    hold(sheet_);

    if (same) return;

    dropped(loading_);
    preview_->clear();
    poster_->clear();

    postered_ = !item.poster.empty() && images_.bound();

    if (!postered_) return;

    loading_.emplace(drawn(item.poster, images_)
                         .here()
                         .then([this](talcite::Figure figure) {
                             poster_->hold(std::move(figure));
                             poster_->play(true);
                         })
                         .fail([this](const std::exception& why) {
                             if (cancelled(why)) return;

                             postered_ = false;
                         }));

    loading_->start();
}

// Tab from the active panel moves the focus here, to whatever can be scrolled.
void QuickView::enter() {
    if (root() == nullptr) return;

    if (carded()) card_->focus();
    else if (!blank()) preview_->focus();
}

}
