#include "itemforms.hpp"

#include <algorithm>
#include <string>
#include <vector>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

// As the picture held fits in a thumbnail of 16 cells by 11, or in the room if smaller; nothing
// before one is held.
tal::Size PosterPicture::measure(tal::Limits room) const {
    tal::Limits bounded = room;

    bounded.most = tal::Size{std::min(most_wide, room.most.wide), std::min(most_high, room.most.high)};

    return tal::Image::measure(bounded);
}

// The picture in the head of a card (a poster, a cover), in the class "head-picture": a poster with
// an empty line above it and one below, apart from the strip of the pane and from what goes under
// the head. While it holds no picture, nothing; but for an item that has a picture of its own (a
// film, an album, a track: `vacant`), an empty frame of its shape with "no cover" in it (`framed`).
HeadPicture::HeadPicture() { add_class("head-picture"); }

// Whether it shows the empty frame: it holds no picture and its item wants one.
bool HeadPicture::framed() const { return !held() && *vacant != Cover::none; }

// As big as the picture held and the two empty lines, at most `tallest` rows high; the frame as big
// as a poster (narrower when lower), or as high as a square cover (`square_high`), or as the room
// allows.
tal::Size HeadPicture::measure(tal::Limits room) const {
    tal::Limits inner = room;

    inner.most.high = std::clamp(*tallest, 0, std::max(room.most.high - 2, 0));

    tal::Size made = PosterPicture::measure(inner);

    if (framed()) {
        const int high = std::min(*vacant == Cover::poster ? most_high : square_high, inner.most.high);
        const int wide = *vacant == Cover::poster ? (most_wide * high + most_high - 1) / most_high : most_wide;

        made = tal::Size{std::min(wide, inner.most.wide), high};
    }

    if (made.wide > 0 && made.high > 0) made.high += 2;

    return made;
}

// The picture fitted to the room between the two empty lines; it is painted in the middle.
void HeadPicture::arrange(tal::Area inside) { PosterPicture::arrange(tal::Area{inside.at, tal::Size{inside.size.wide, std::max(inside.size.high - 2, 0)}}); }

// The picture held; else the empty frame (the part "frame") with "no cover" in its middle (the part
// "empty"), its words a line each when they do not fit across.
void HeadPicture::paint(tal::Canvas& onto) const {
    if (!framed()) {
        PosterPicture::paint(onto);

        return;
    }

    const tal::Size size = onto.size();

    if (size.wide < 2 || size.high < 2) return;

    const tal::Look frame = look("frame");
    const tal::Look empty = look("empty");
    std::string across;

    for (int x = 1; x + 1 < size.wide; ++x) across += glyph("line.thin.across");

    (void)onto.put({0, 0}, std::string{glyph("line.thin.upper.left")} + across + std::string{glyph("line.thin.upper.right")}, frame);
    (void)onto.put({0, size.high - 1}, std::string{glyph("line.thin.lower.left")} + across + std::string{glyph("line.thin.lower.right")}, frame);

    for (int y = 1; y + 1 < size.high; ++y) {
        (void)onto.put({0, y}, glyph("line.thin.upright"), frame);
        (void)onto.put({size.wide - 1, y}, glyph("line.thin.upright"), frame);
    }

    const std::string said = said::item::no_cover();
    std::vector<std::string> lines;

    if (tal::text::width(said) <= size.wide - 2) {
        lines.push_back(said);
    } else {
        std::size_t from = 0;

        while (from <= said.size()) {
            const std::size_t space = std::min(said.find(' ', from), said.size());

            if (space > from) lines.push_back(said.substr(from, space - from));

            from = space + 1;
        }
    }

    const int top = (size.high - static_cast<int>(lines.size())) / 2;

    for (std::size_t at = 0; at < lines.size(); ++at) {
        const int wide = tal::text::width(lines[at]);

        (void)onto.put({std::max((size.wide - wide) / 2, 1), top + static_cast<int>(at)}, lines[at], empty);
    }
}

// A thumbnail of a poster: a mosaic of 16 cells by 11, the shape of a poster.
class PosterForm::Thumb : public tal::Image {
protected:
    // As big as a thumbnail, or as the room allows.
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{std::min(thumb_wide, room.most.wide), std::min(thumb_high, room.most.high)}; }

private:
    static constexpr int thumb_wide = PosterPicture::most_wide;
    static constexpr int thumb_high = PosterPicture::most_high;
};

// The window of the posters of `item` from `source` (in the class "posters"): what it is asking at
// first, then four thumbnails a page, each with its language and size, the one chosen marked, and
// where the poster chosen goes (`kept_as`); the same for the covers of an album (`cover`). ← →
// choose (paging when the choice leaves the page, `PostersPaged`), PgDn and PgUp page on and back,
// Enter or "Keep" tells `PosterChosen`.
PosterForm::PosterForm(std::string item, std::string source, std::string kept_as, bool cover)
    : Form(cover ? said::item::covers_title(item) : said::item::posters_title(item)), source_(std::move(source)), cover_(cover) {
    add_class("posters");

    hint_ = &body().children().add<tal::Label>(cover_ ? said::item::covers_asking(source_) : said::item::posters_asking(source_));
    hint_->add_class("hint");

    tal::Row& row = body().children().add<tal::Row>(2);

    for (std::size_t at = 0; at < on_page; ++at) {
        tal::Column& slot = row.children().add<tal::Column>();

        thumbs_.push_back(&slot.children().add<Thumb>());
        captions_.push_back(&slot.children().add<tal::Label>());
    }

    note_ = &body().children().add<tal::Label>(cover_ ? said::item::covers_where(kept_as) : said::item::posters_where(kept_as));
    note_->wrap = true;
    keep_ = std::make_shared<tal::Action>(said::item::posters_keep(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(keep_);
    answer(cancel_);

    heard_.add(keep_->on<tal::Run>([this](tal::Run&) {
        if (posters_.empty()) return;

        PosterChosen chosen{chosen_};

        notified(chosen);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key.mods() != tal::Mods{} || posters_.empty()) return;

        switch (what.key.code()) {
            case tal::Code::left: choose(chosen_ == 0 ? 0 : chosen_ - 1); break;
            case tal::Code::right: choose(chosen_ + 1); break;
            case tal::Code::pagedown: choose(first_ + on_page); break;
            case tal::Code::pageup: choose(first_ >= on_page ? first_ - on_page : 0); break;
            default: return;
        }

        what.take();
    }));
}

// The sources are silent: no network, or no key (for covers: the source off).
void PosterForm::silent() { hint_->text = cover_ ? said::item::covers_silent() : said::item::posters_silent(); }

// The source has no posters of the item, or no covers of the album.
void PosterForm::none() { hint_->text = cover_ ? said::item::covers_none(source_) : said::item::posters_none(source_); }

// Shows `posters`, the first chosen; their thumbnails come later (`pictured`).
void PosterForm::offered(std::vector<Poster> posters) {
    posters_ = std::move(posters);
    pictures_.assign(posters_.size(), tal::Bytes{});
    chosen_ = 0;
    first_ = 0;

    if (posters_.empty()) none();
    else shown();
}

// The thumbnail of the poster `which` came: kept, and shown when it is on the page.
void PosterForm::pictured(std::size_t which, tal::Bytes picture) {
    if (which >= pictures_.size()) return;

    pictures_[which] = std::move(picture);

    if (which >= first_ && which < first_ + on_page) shown();
}

// Says why the poster chosen was not kept; the window stays open.
void PosterForm::refused(std::string why) { note_->text = std::move(why); }

// Chooses the poster `which` (the last one past the end); a choice on another page shows that page
// and tells `PostersPaged`.
void PosterForm::choose(std::size_t which) {
    if (posters_.empty()) return;

    chosen_ = std::min(which, posters_.size() - 1);

    const std::size_t page = chosen_ / on_page * on_page;
    const bool paged = page != first_;

    first_ = page;
    shown();

    if (!paged) return;

    PostersPaged told_on{first_};

    notified(told_on);
}

// The page as it stands: each thumbnail held, or none yet, under it its language ("—" for one
// without words) and size, "▸ " before the one chosen; the hint says which of how many.
void PosterForm::shown() {
    for (std::size_t at = 0; at < on_page; ++at) {
        const std::size_t which = first_ + at;

        if (which >= posters_.size()) {
            thumbs_[at]->clear();
            captions_[at]->text = std::string{};

            continue;
        }

        const Poster& one = posters_[which];

        if (pictures_[which].empty()) thumbs_[at]->clear();
        else thumbs_[at]->hold(pictures_[which]);

        captions_[at]->text = std::string{which == chosen_ ? "▸ " : "  "} + (one.language.empty() ? std::string{"—"} : one.language) + " · " + std::to_string(one.wide) + "×" + std::to_string(one.high);
    }

    hint_->text = said::item::posters_hint(source_, std::to_string(chosen_ + 1), std::to_string(posters_.size()));
}

// The window of the description of `item` from the sources (in the class "filling"): what it asks
// at first, then each field that changes as "name: now → from the source"; "Write NFO" (Enter)
// tells `FillAccepted` once there is something to write.
FillForm::FillForm(std::string item) : Form(said::item::fill_title(item)) {
    add_class("filling");

    note_ = &body().children().add<tal::Label>(said::item::fill_asking());
    note_->wrap = true;
    rows_ = &body().children().add<tal::Column>();
    keep_ = std::make_shared<tal::Action>(said::item::fill_keep(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(keep_);
    answer(cancel_);

    heard_.add(keep_->on<tal::Run>([this](tal::Run&) {
        if (!offered_) return;

        FillAccepted accepted;

        notified(accepted);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// The sources are silent: no network, or no key.
void FillForm::silent() { note_->text = said::item::posters_silent(); }

// The sources know no details of the item.
void FillForm::none() { note_->text = said::item::fill_none(); }

// The description agrees with the source already.
void FillForm::same() { note_->text = said::item::fill_same(); }

// Shows `lines`, the fields that change, to be written once accepted.
void FillForm::offered(std::vector<std::string> lines) {
    lines_ = std::move(lines);
    offered_ = !lines_.empty();
    note_->text = std::string{};
    rows_->children().clear();

    for (const std::string& one : lines_) {
        tal::Label& line = rows_->children().add<tal::Label>(one);

        line.elide = tal::Elide::end;
    }
}

}
