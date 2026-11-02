#include "posterpage.hpp"

#include <utility>

#include "talcite/view.hpp"

// A page of text with a poster in its upper left corner, the way a book sets a plate into its
// text: the poster stands one cell in from the corner and goes with the text when it is scrolled,
// in both directions. The page does not know the poster: whoever writes the text leaves room for
// it, beside it (`text_column`) and above what comes under it (`poster_rows`). That room depends
// on the width the page gets and on whether there is a poster at all, both known only when the
// page is drawn, so the page announces it (`RoomEvent`) whenever it changes, before it draws the
// text, and the writer writes the text anew for it in the same frame (as the description of the
// candidates is laid out again for a new width).
namespace twa::ui {

namespace {

// The cells between the corner and the poster, and between the poster and the text beside it.
constexpr int margin = 1;
constexpr int gap = 2;

// The room for the poster: in a wide page, and in a narrow one; a page narrower still has none.
constexpr talcite::ui::Size wide_poster{20, 14};
constexpr talcite::ui::Size narrow_poster{12, 8};
constexpr int wide_page = 60;
constexpr int narrow_page = 30;

}

// The column where the text beside the poster begins; without a poster, the first one.
int text_column(const Room& room) { return room.poster.wide > 0 ? margin + room.poster.wide + gap : 0; }

// How many lines the poster takes from the top of the page, its margin included; nothing without
// a poster.
int poster_rows(const Room& room) { return room.poster.high > 0 ? margin + room.poster.high : 0; }

// The page under the poster, the page last: of two children under the mouse the root picks the
// last one, so the wheel and the clicks over the poster go to the page.
PosterPage::PosterPage(std::shared_ptr<talcite::ui::Viewer> page, std::shared_ptr<talcite::ui::Image> poster)
    : page_(std::move(page)), poster_(std::move(poster)) {
    children().add(poster_);
    children().add(page_);
}

// As much as the page wants.
talcite::ui::Size PosterPage::wants(talcite::ui::Size room) const { return page_->wants(room); }

// The poster's size in cells for a page of the given size, as the picture fits into the room of
// its width class; nothing without a picture.
talcite::ui::Size PosterPage::placed(talcite::ui::Size given) const {
    if (!poster_->held() || given.wide < narrow_page) return {};

    return poster_->wants(given.wide >= wide_page ? wide_poster : narrow_poster);
}

// The room first, announced when it changed, then the text over the whole page and the poster
// over its corner, shifted by as much as the text is scrolled. A poster scrolled out of the
// window is still given its rectangle, empty, so that it does not remember where it stood.
talcite::View PosterPage::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    const Room now{given.wide, placed(given)};

    if (now != room_) {
        room_ = now;

        (void)trigger(RoomEvent{room_});
    }

    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    const talcite::ui::Area whole{{0, 0}, given};
    const talcite::ui::Area part = talcite::ui::Area::crossed(seen, whole);

    made.draw(page_->render(whole, part - whole.at), part.at - seen.at);

    const int top = static_cast<int>(page_->first().value_or(0));
    const int left = static_cast<int>(page_->left());
    const talcite::ui::Area where{{margin - left, margin - top}, room_.poster};
    const talcite::ui::Area piece = talcite::ui::Area::crossed(seen, where);

    made.draw(poster_->render(where, piece - where.at), piece.at - seen.at);

    return made;
}

}
