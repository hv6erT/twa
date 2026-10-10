#include "twa/preview.hpp"
#include "talcite/fs.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <string>

#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/skin.hpp"
#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::Bytes;
using talcite::View;

// A source in memory that behaves like a file: it gives as much as asked for, from the given byte,
// through a promise, because that is how `File::read` reads; the windows come back through the
// loop.
talcite::Feed fed(std::string said) {
    return [said](std::size_t at, std::size_t most) {
        Bytes made;

        if (at < said.size()) made = talcite::bytes(said.substr(at, most));

        return talcite::Promise<Bytes>{[made](auto resolve, auto) { resolve(made); }};
    };
}

// Turns the loop and paints until the condition becomes true, as `Term` does between frames. Gives
// up after 2000 tries.
template <typename Fn>
bool turned(talcite::Loop& loop, talcite::ui::Root& top, Fn until) {
    for (int tries = 0; tries < 2000; ++tries) {
        (void)top.render({{0, 0}, {40, 8}});

        if (until()) return true;

        (void)loop.bell().wait(std::chrono::milliseconds{5});
        (void)loop.turn();
    }

    return false;
}

// Shows a text through an announcement and a fulfilment and brings it to its first frame with
// lines.
void texted(talcite::Loop& loop, talcite::ui::Root& top, twa::ui::Preview& one, const std::string& where,
            const std::string& text) {
    one.await(where);
    one.show(where, fed(text), twa::ui::Head{{}, text.size()});

    ought(turned(loop, top, [&] { return one.viewer()->lines().has_value() || !read(top.render({{0, 0}, {40, 8}}), 1).empty(); }));
}

// A red 4x2 PNG and a 3x3 GIF with three frames of 100 ms each: the smallest files the decoder
// accepts, made once and pasted in as bytes so the trial does not read the disk.
const std::array<unsigned char, 73> reddish{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xf0, 0xca, 0xea, 0x34, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xfc, 0xcf, 0x80, 0x00, 0x4c, 0x48, 0x6c, 0x06, 0x00, 0x19, 0x35, 0x01, 0x03, 0xf3, 0x2e, 0xe4, 0x9d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
const std::array<unsigned char, 153> spinning{0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45, 0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2e, 0x30, 0x03, 0x01, 0x00, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x0a, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x0a, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x3b};

// The embedded bytes as `Bytes`.
template <std::size_t N>
Bytes pictured(const std::array<unsigned char, N>& given) {
    Bytes made(N);

    for (std::size_t at = 0; at < N; ++at) made[at] = static_cast<std::byte>(given[at]);

    return made;
}

// The stb decoder, as in the program. The seam travels with the bytes to the slate, and the widget
// decodes on the pool, to the size it learns when painting.
talcite::Seam<talcite::ImageProvider> imaging() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// An image source as the screen brings it: the bytes and the seam in a closure. The preview does not
// decide whether this is an image; whoever calls `show` with a figure has decided.
template <std::size_t N>
talcite::Figure figure(const std::array<unsigned char, N>& given) {
    return talcite::figured(pictured(given), imaging());
}

// Turns and paints until the image widget has its frames, as `texted` does for text.
bool pictured(talcite::Loop& loop, talcite::ui::Root& top, const twa::ui::Preview& one) {
    return turned(loop, top, [&one] { return !one.image()->busy() && one.image()->frames() > 0; });
}

}

// --- Announcement and fulfilment ---------------------------------------------------------------

// Before an announcement the slate is empty. The announcement puts up a frame with the file name and
// says the file is loading; a fulfilment with text replaces the frame with lines, after a turn of
// the loop, because the windows come back through it.
TRIAL("Preview: empty before the announcement, a frame after it, lines after the fulfilment") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    ought(!one->awaiting());

    one->await("/dom/plik.txt");

    ought(one->awaiting());
    same(one->format(), talcite::Format::none);
    same(talcite::fs::to_string(one->where()), std::string{"/dom/plik.txt"});

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{"plik.txt   loading…"});
    ought(read(made, 1).find("plik.txt") != std::string::npos);

    const std::string text = "pierwszy\ndrugi\ntrzeci\n";

    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    ought(turned(loop, top, [&] { return read(top.render({{0, 0}, {40, 8}}), 1) == "pierwszy"; }));

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 2), std::string{"drugi"});
    same(read(made, 3), std::string{"trzeci"});
}

// A head with the source warms up the spool: the first frame after the fulfilment has lines without
// a turn of the loop. The screen has already read these bytes as the header, so a network file does
// not show emptiness until the first window arrives. Without a head the frame is empty, as above.
TRIAL("Preview: a head with the source gives lines in the first frame, without a turn of the loop") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    const std::string text = "pierwszy\ndrugi\ntrzeci\n";
    const Bytes head = talcite::bytes(text.substr(0, 9));

    one->await("/dom/plik.txt", twa::ui::Head{head, text.size()});
    one->show("/dom/plik.txt", fed(text), twa::ui::Head{head, text.size()});

    const View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"pierwszy"});
    ought(one->viewer()->at().has_value());
    (void)loop;
}

// A fulfilment counts only for the path the slate is waiting for: nothing without an announcement,
// nothing for another path, nothing after `clear()`. A result for a closed file must not reach the
// slate.
TRIAL("Preview: a fulfilment without an announcement, for another path or after clear is ignored") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    const std::string text = "abc\n";

    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{""});

    one->await("/dom/inny.txt");
    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(one->awaiting());

    one->show("/dom/inny.txt", figure(reddish));

    ought(!one->awaiting());
    same(one->format(), talcite::Format::png);

    one->await("/dom/trzeci.txt");
    one->clear();

    ought(!one->awaiting());
    same(talcite::fs::to_string(one->where()), std::string{""});

    one->show("/dom/trzeci.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{""});
    same(*one->viewer()->whole(), std::size_t{0});
}

// --- Text ----------------------------------------------------------------------------------------

// The name on the left, then line/lines, byte/size and the percentage. The line count is a question
// mark until the spool has gone through the whole document, even a short one, because the end is
// known only by reading past it (Midnight Commander shows a + there); the byte and the size are
// known at once.
TRIAL("Preview: the status line tells where we are") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    texted(loop, top, *one, "/dom/plik.txt", "pierwszy\ndrugi\ntrzeci\n");

    const View made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).starts_with("plik.txt   1/"));
    ought(read(made, 0).ends_with("0/22  0%"));
}

TRIAL("Preview: the status line follows scrolling") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    std::string text;

    for (int which = 0; which < 50; ++which) text += "wiersz " + std::to_string(which) + "\n";

    texted(loop, top, *one, "/dom/dlugi.txt", text);

    one->focus();

    ought(one->viewer()->focused());

    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

    ought(top.dispatch(down));

    const View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"wiersz 1"});
    ought(read(made, 0).starts_with("dlugi.txt   2/"));
}

TRIAL("Preview: clear releases the source and clears the status line") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    int asked = 0;

    one->await("/dom/plik.txt");
    one->show(
        "/dom/plik.txt",
        [&asked](std::size_t, std::size_t) {
            ++asked;

            return talcite::Promise<Bytes>{[](auto resolve, auto) { resolve(talcite::bytes("abc\n")); }};
        },
        twa::ui::Head{{}, 4});

    ought(turned(loop, top, [&] { return read(top.render({{0, 0}, {40, 8}}), 1) == "abc"; }));
    ought(asked > 0);

    one->clear();

    const int was = asked;

    const View made = top.render({{0, 0}, {40, 8}});

    same(asked, was);
    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    same(talcite::fs::to_string(one->where()), std::string{""});
}

TRIAL("Preview: roles: twa.status on the status line, twa.viewer on the content") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    talcite::Style head{};
    talcite::Style body{};

    head.foreground = talcite::Color{false, 10, 20, 30};
    body.foreground = talcite::Color{false, 40, 50, 60};

    top.skin(talcite::ui::Skin{{{"twa.status", head}, {"twa.viewer", body}}});

    texted(loop, top, *one, "/dom/plik.txt", "abc\n");

    const View made = top.render({{0, 0}, {40, 8}});

    same(made.at({0, 0}).style.foreground.red, static_cast<std::uint8_t>(10));
    same(made.at({0, 1}).style.foreground.red, static_cast<std::uint8_t>(40));
}

// --- Image ---------------------------------------------------------------------------------------

// An image from bytes with a seam: the format and the size from the header appear in the status line
// at once, the frames after being ordered on the pool; the focus stays on the slate (the image does
// not take it), and the next text swaps the content back and hands the focus to the viewer.
TRIAL("Preview: an image from bytes with a seam shows format and size in the status line, focus on the slate") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 8}});

    ought(!one->focusable());

    one->await("/dom/obraz.png");

    // The frame takes the focus like an image: keys must not fall below the slate while the file
    // loads.
    ought(one->focusable());

    one->show("/dom/obraz.png", figure(reddish));

    ought(!one->awaiting());
    same(one->format(), talcite::Format::png);
    ought(one->focusable());

    View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{"obraz.png   PNG 4x2"});
    ought(one->image()->busy());

    ought(pictured(loop, top, *one));
    same(one->image()->frames(), std::size_t{1});
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{"obraz.png   PNG 4x2"});

    one->focus();

    same(top.focused_node(), static_cast<talcite::ui::Node*>(one.get()));

    texted(loop, top, *one, "/dom/plik.txt", "abc\n");

    same(one->format(), talcite::Format::none);
    ought(!one->focusable());

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"abc"});

    one->focus();

    same(top.focused_node(), static_cast<talcite::ui::Node*>(one->viewer().get()));

    one->clear();

    same(one->format(), talcite::Format::none);
    ought(!one->image()->held());

    // A source without a provider: the image is empty but still an image, with the format from the
    // header for the status line and the focus on the slate, as for every image. The caller decided
    // that it is an image, not the preview.
    one->await("/dom/obraz.png");
    one->show("/dom/obraz.png", talcite::figured(pictured(reddish), {}));

    same(one->format(), talcite::Format::png);
    ought(!one->image()->held());
    ought(one->focusable());
    (void)loop;
}

// Between the announcement and the fulfilment the frame tells what the header says about the file,
// in the middle of the frame: the dimensions for an image, the length for anything else. An
// announcement with a header for the same file releases nothing and only adds the caption; for
// another file it is a new announcement. The fulfilment removes the frame together with the caption,
// and the next announcement without a header starts with an empty frame.
TRIAL("Preview: await with a header writes the dimensions or the length in the frame, gone after show") {
    // The image header comes back through `here()`, which needs the thread's loop, as in the
    // program.
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 8}});

    // A 640x480 PNG header: the signature and IHDR, as much as `shaped` needs.
    const std::array<unsigned char, 24> heading{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                                0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x02, 0x80, 0x00, 0x00, 0x01, 0xe0};

    one->await("/dom/obraz.png");
    one->await("/dom/obraz.png", twa::ui::Head{pictured(heading), 900000});

    ought(one->awaiting());

    View made = top.render({{0, 0}, {40, 8}});

    ought(anywhere(made, "640x480"));
    ought(!anywhere(made, "KB"));
    same(read(made, 0), std::string{"obraz.png   loading…"});

    // In the middle: the frame takes lines 1 to 7 and the caption stands in its middle, not under the
    // title.
    ought(read(made, 2).find("640x480") == std::string::npos);
    ought(read(made, 4).find("640x480") != std::string::npos);

    one->show("/dom/obraz.png", figure(reddish));

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), "640x480"));

    // Text: a header without dimensions, so the length, which tells how much is coming.
    one->await("/dom/plik.txt", twa::ui::Head{Bytes{std::byte{'a'}, std::byte{'b'}}, 12345});

    made = top.render({{0, 0}, {40, 8}});

    ought(anywhere(made, "12.1 KB"));
    same(read(made, 0), std::string{"plik.txt   loading…"});

    // An announcement for another file without a header: an empty frame.
    one->await("/dom/drugi.png");

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), "12.1 KB"));

    // Without a length and without dimensions there is nothing to write: zero bytes means
    // "nothing has been read".
    one->await("/dom/drugi.png", twa::ui::Head{});

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), " B"));
}

// Animation: the frames are computed after the first paint; Space pauses and resumes, the arrows
// step with a pause and wrap around, Home goes back to the first frame. With a single frame the keys
// mean nothing and pass on.
TRIAL("Preview: animation: Space pauses, the arrows step with a pause") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    one->await("/dom/ruch.gif");
    one->show("/dom/ruch.gif", figure(spinning));
    one->focus();

    ought(pictured(loop, top, *one));

    same(one->image()->frames(), std::size_t{3});
    ought(one->image()->play());

    pressed(top, U' ');

    ought(!one->image()->play());

    View made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).find("GIF 3x3") != std::string::npos);
    ought(read(made, 0).find("/3") != std::string::npos);
    ought(read(made, 0).find("paused") != std::string::npos);

    one->image()->still(0);

    pressed(top, talcite::ui::Code::right);

    same(one->image()->still(), std::size_t{1});

    pressed(top, talcite::ui::Code::right);
    pressed(top, talcite::ui::Code::right);

    same(one->image()->still(), std::size_t{0});

    pressed(top, talcite::ui::Code::left);

    same(one->image()->still(), std::size_t{2});

    pressed(top, talcite::ui::Code::home);

    same(one->image()->still(), std::size_t{0});

    made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).find("1/3") != std::string::npos);

    pressed(top, U' ');

    ought(one->image()->play());

    // An arrow on a running animation pauses it and makes a step.
    pressed(top, talcite::ui::Code::right);

    ought(!one->image()->play());

    // A still image: the keys are not its own.
    one->await("/dom/obraz.png");
    one->show("/dom/obraz.png", figure(reddish));
    one->focus();

    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    ought(!top.dispatch(space));
}
