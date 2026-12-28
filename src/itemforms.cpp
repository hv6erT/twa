#include "itemforms.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "said.hpp"
#include "spinner.hpp"
#include "card.hpp"

namespace twa {

using namespace std::chrono_literals;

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
// film, an album, a track: `vacant`), a frame of its shape (`framed`) that says what is the matter:
// the picture is on its way (`set_loading`), it is not there, or it could not be read (`failed`).
HeadPicture::HeadPicture() { add_class("head-picture"); }

// Whether it shows the frame: it holds no picture and its item wants one.
bool HeadPicture::framed() const { return !held() && *vacant != Cover::none; }

// Whether the picture is on its way (`on`), as its owner knows: while it is, the frame stays empty
// for 300 ms, so that a quick disk does not flash, then a spinner turns in it, a frame every tenth
// of a second (`turn_spinner`). The room of the frame is kept all along, so nothing moves. Out of a
// document the wait starts once the picture is laid out in one.
void HeadPicture::set_loading(bool on) {
    if (on == loading_) return;

    loading_ = on;
    spin_ = 0;
    spinner_ = tal::Timer{};

    start_spinner();
    repaint();
}

// The wait for the spinner, while loading in a document and not yet waiting nor turning.
void HeadPicture::start_spinner() {
    if (!loading_ || spin_ > 0 || spinner_.waiting()) return;

    if (tal::Document* in = document()) {
        spinner_ = in->after(300ms, [this](tal::Timer& again) {
            turn_spinner();
            again.restart(100ms);
        });
    }
}

// The next frame of the spinner, painted only while the frame is shown.
void HeadPicture::turn_spinner() {
    ++spin_;

    if (framed()) repaint();
}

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

// The picture fitted to the room between the two empty lines; it is painted in the middle. A
// picture loading since before it was in a document starts its wait now.
void HeadPicture::arrange(tal::Area inside) {
    PosterPicture::arrange(tal::Area{inside.at, tal::Size{inside.size.wide, std::max(inside.size.high - 2, 0)}});
    start_spinner();
}

// The picture held; else the frame (the part "frame") with what is the matter in its middle, its
// words a line each when they do not fit across: while loading, nothing in its first 300 ms, not
// even the frame, then the spinner (the part "spin") over "loading…"; "unreadable cover" (the part
// "warn") for a picture that failed; else "no cover" (the part "empty").
void HeadPicture::paint(tal::Canvas& onto) const {
    if (!framed()) {
        PosterPicture::paint(onto);

        return;
    }

    const tal::Size size = onto.size();

    if (size.wide < 2 || size.high < 2) return;

    if (loading_ && spin_ == 0) return;

    const tal::Look frame = look("frame");
    std::string across;

    for (int x = 1; x + 1 < size.wide; ++x) across += glyph("line.thin.across");

    (void)onto.put({0, 0}, std::string{glyph("line.thin.upper.left")} + across + std::string{glyph("line.thin.upper.right")}, frame);
    (void)onto.put({0, size.high - 1}, std::string{glyph("line.thin.lower.left")} + across + std::string{glyph("line.thin.lower.right")}, frame);

    for (int y = 1; y + 1 < size.high; ++y) {
        (void)onto.put({0, y}, glyph("line.thin.upright"), frame);
        (void)onto.put({size.wide - 1, y}, glyph("line.thin.upright"), frame);
    }

    const std::string said = loading_ ? said::item::loading_cover() : failed() ? said::item::unreadable_cover() : said::item::no_cover();
    const tal::Look spin = look("spin");
    const tal::Look written = look(!loading_ && failed() ? "warn" : "empty");
    std::vector<std::string> lines;

    if (loading_) lines.emplace_back(spinner_frame(spin_ - 1));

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

        const tal::Look& in = loading_ && at == 0 ? spin : written;

        (void)onto.put({std::max((size.wide - wide) / 2, 1), top + static_cast<int>(at)}, lines[at], in);
    }
}

}
