#include "itemforms.hpp"

#include <algorithm>
#include <string>
#include <vector>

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

}
