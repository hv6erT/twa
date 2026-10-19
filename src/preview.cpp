#include "twa/preview.hpp"

#include <optional>
#include <string>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/pixels.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

namespace {

// The status line of text, as in MC's mcview_display_status: the file name (the last component,
// as in MC; the path is in the terminal title and in the panel), then line/lines, byte/size and the
// percentage. The number of lines is known only once the spool has reached the end; until then it
// shows a question mark (MC puts `+` there). Without a document the line holds only the name.
std::string stated(const std::string& name, const talcite::ui::Viewer& one) {

    const std::optional<std::size_t> first = one.first();

    if (!first.has_value()) return name;

    std::string made = std::to_string(*first + 1) + "/";

    const std::optional<std::size_t> lines = one.lines();

    made += lines.has_value() ? std::to_string(*lines) : std::string{"?"};

    const std::optional<std::size_t> at = one.at();
    const std::optional<std::size_t> whole = one.whole();

    if (at.has_value() && whole.has_value()) {
        made += "  " + std::to_string(*at) + "/" + std::to_string(*whole);

        const std::size_t percent = *whole == 0 ? 100 : *at * 100 / *whole;

        made += "  " + std::to_string(percent) + "%";
    }

    return name + "   " + made;
}

// The name of an image format as the status line shows it; empty for no format.
[[nodiscard]] const char* name_of(talcite::Format kind) {
    switch (kind) {
        case talcite::Format::gif: return "GIF";
        case talcite::Format::png: return "PNG";
        case talcite::Format::jpeg: return "JPEG";
        case talcite::Format::bmp: return "BMP";
        case talcite::Format::none: break;
    }

    return "";
}
// The status line of an image: name, format and size in pixels; for an animation also frame/frames
// and a word when it is paused.
std::string stated(const std::string& name, const talcite::ui::Image& one) {
    const Lang& said = Lang::instance();

    std::string made = name + "   " + name_of(one.format()) + " " +
                       std::to_string(one.size().wide) + "x" + std::to_string(one.size().high);

    if (one.frames() > 1) {
        made += "  " + filled(said.get("preview", "frames"), {std::to_string(one.still() + 1), std::to_string(one.frames())});

        if (!one.play()) made += "  " + said.get("preview", "paused");
    }

    return made;
}

}

// The viewer, as F3 in MC: the status line on top, the content below. The shape, the fields, the
// foretelling and the closing come from `Slate`, shared with the editor; what stays here is what
// the status line says and that there are three kinds of content: the two the text viewer knows,
// plus an image. The preview does no I/O, does no decoding and does not decide whether a file is an
// image. Bytes are a value: `Viewer` counts lines when they are handed over and nothing goes through
// the pool; that is how command output comes in. `Feed` is a source of text and `Figure` a source of
// an image; both give promises that settle on the pool and come back through the loop. Whoever calls
// `show(Figure)` has decided it is an image and brings a source with the seam in its closure
// (`figured`); the preview does not know the seam at all.
//
// An image takes no focus (it has nothing to answer keys with), so with an image the slate takes
// focus and listens: Space pauses and resumes the animation, Left/Right step a frame back and forward
// (pausing, since a step in a running animation would make no sense), Home goes to the first frame.
// With text the focus goes to the viewer. Which content is shown is not a separate state: the box
// tells it (`content()`), and the image format comes from the widget.
//
// This constructor starts the preview with an empty text viewer.
Preview::Preview() : Preview(std::make_shared<talcite::ui::Viewer>()) {}

// The delegated constructor: the same pointer goes up to the slate and into our own field of the
// right type. Otherwise we would have to either downcast what the slate holds or add the content with
// a separate call after construction, with an invariant kept only by the order of calls. It also sets
// the roles and the keys that drive an animation.
Preview::Preview(std::shared_ptr<talcite::ui::Viewer> viewer)
    : Slate(viewer), viewer_(std::move(viewer)), image_(std::make_shared<talcite::ui::Image>()) {
    status()->role("twa.status");
    viewer_->role("twa.viewer");
    image_->role("twa.image");

    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (content() != image_.get() || image_->frames() < 2) return false;

        const talcite::ui::Code code = what.key().code();
        const std::size_t last = image_->frames() - 1;

        if (what.key().letter() == U' ') {
            image_->play(!image_->play());

            return true;
        }

        if (code == talcite::ui::Code::right || code == talcite::ui::Code::left) {
            const std::size_t now = image_->still();

            image_->play(false);
            image_->still(code == talcite::ui::Code::right ? (now == last ? 0 : now + 1)
                                                            : (now == 0 ? last : now - 1));

            return true;
        }

        if (code == talcite::ui::Code::home) {
            image_->play(false);
            image_->still(0);

            return true;
        }

        return false;
    }));
}

// Text given as bytes, for the path the slate is waiting for.
void Preview::show(std::filesystem::path where, talcite::Bytes what) {
    if (!expects(where)) return;

    viewer_->hold(std::move(what));

    content(viewer_);
}

// A source of text, with what is known about the file: the length and the first bytes, the same ones
// that went to `await`, warm up the spool, so the first frame has lines right away instead of
// nothing until the first window arrives from the pool. A network file takes a moment to load; we
// already have the header and there is no point reading it twice.
void Preview::show(std::filesystem::path where, talcite::Feed feed, Head head) {
    if (!expects(where)) return;

    viewer_->hold(std::move(feed), head.whole, std::move(head.bytes));

    content(viewer_);
}

// A source of an image: the widget orders the pixels itself, on the pool, at the size it learns when
// painting. An image whose source has refused stays an empty image with the format from the header,
// not text: the widget shows what it can, and the refusal comes later, once the key bar is in place.
void Preview::show(std::filesystem::path where, talcite::Figure figure) {
    if (!expects(where)) return;

    image_->hold(std::move(figure));
    image_->play(true);

    content(image_);
}

// The foretelling: between `await` and `show` the frame says "1920x1080", what the header tells
// before the pixels arrive from the pool. A header without dimensions (text, a JPEG whose dimensions
// lie behind EXIF blocks longer than the window) gets what every slate gets: the length.
std::string Preview::foretold(const Head& head) const {
    if (const std::optional<talcite::ui::Size> shape = talcite::size_of(head.bytes); shape.has_value())
        return std::to_string(shape->wide) + "x" + std::to_string(shape->high);

    return Slate::foretold(head);
}

// The format of the image shown, or none when the content is not an image.
talcite::Format Preview::format() const { return content() == image_.get() ? image_->format() : talcite::Format::none; }

// The slate itself holds focus while waiting and while it shows an image.
bool Preview::focusable() const { return Slate::focusable() || content() == image_.get(); }

// With text shown, focus goes to the viewer.
void Preview::entered() { viewer_->focus(); }

// Lets go of the content: `Feed` holds an open file, an image source holds the whole file in its
// closure, the widget holds frames; a closed slate must hold none of it, and the foretelling of a new
// file starts from nothing too.
void Preview::emptied() {
    viewer_->hold(talcite::Bytes{});
    image_->clear();
}

// The status line is built on every frame: windows of text come from the loop without an event and
// an animation frame changes with a clock; either way only painting knows that something changed.
std::string Preview::says(int) const {
    if (awaiting()) return title() + "   " + Lang::instance().get("preview", "loading");

    const std::string made = content() == image_.get() ? stated(title(), *image_) : stated(title(), *viewer_);

    // The tip after an action stands after what is said of the file.
    return tipped().has_value() ? made + "   " + *tipped() : made;
}

}
