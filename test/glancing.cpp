#include "twa/viewscreen.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/time.hpp"
#include "talcite/picture.hpp"
#include "talcite/pixels.hpp"
#include "talcite/seam.hpp"
#include "talcite/shape.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/viewer.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "image.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

using talcite::Snapshot;
using twa::ui::ViewScreen;

namespace {

namespace stdfs = std::filesystem;

// A folder holding plik.txt (with "abc"), fresh on every call.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-podglad");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// Turns the loop and paints until the preview gets its content: the file is read in the background,
// and until then the page shows a placeholder frame. Painting is part of the waiting, since it is
// what asks the spool for lines. The widget decodes a picture after the first painting, and text is
// recognized by the spool having counted its lines. The wait is a condition on the loop's bell,
// with a deadline on a stopwatch: the pool rings when something arrives, so the test wakes up then
// rather than every ten milliseconds, and it counts time, not attempts.
bool viewed(talcite::Loop& loop, ViewScreen& one) {
    const talcite::Stopwatch clock;

    while (clock.spent() < std::chrono::seconds{10}) {
        (void)loop.turn();
        (void)one.render({{0, 0}, {80, 24}});

        if (!one.preview()->awaiting()) {
            // A picture: frames arrive from the pool after the first painting; the widget decodes
            // it.
            if (one.preview()->format() != talcite::Format::none) {
                if (!one.preview()->image()->busy() && one.preview()->image()->frames() > 0) return true;
            } else if (one.preview()->viewer()->lines().has_value()) {
                return true;
            }
        }

        (void)loop.bell().wait(std::chrono::milliseconds{10});
    }

    return false;
}

// The label of the key bar item `which`, or a placeholder when there is no such item.
std::string labeled(const ViewScreen& one, std::size_t which) {
    const auto& items = one.keybar()->items();

    return which < items.size() ? items[which]->text() : std::string{"<none>"};
}

// Whether the key bar item `which` exists and is enabled.
bool abled(const ViewScreen& one, std::size_t which) {
    const auto& items = one.keybar()->items();

    return which < items.size() && items[which]->enabled();
}

// How many times the screen said it is leaving, listened to the way `Program` listens.
struct Heard {
    int done = 0;
    twa::ui::Hooks hooks;

    // Starts counting the `DoneEvent`s of the screen.
    explicit Heard(ViewScreen& one) {
        hooks.push_back(one.on<twa::ui::DoneEvent>([this](twa::ui::DoneEvent&) {
            ++done;

            return true;
        }));
    }
};

// A decoder that waits for permission: between the header and the pixels there is then a moment in
// which the frame should show the dimensions; a real decoder on one pixel would be too fast to
// catch.
class Slow : public talcite::ImageProvider {
public:
    std::atomic<bool> released{false};
    int frames = 1;
    std::chrono::milliseconds after{100};

    // The decoder's name.
    [[nodiscard]] std::string_view name() const override { return "slow"; }

    // Waits for `released`, then hands out `frames` white 1x1 frames, each lasting `after`.
    std::string decode(const talcite::Bytes&, const talcite::Taking& each) override {
        while (!released.load()) std::this_thread::sleep_for(std::chrono::milliseconds{1});

        const talcite::Bytes canvas(4, std::byte{0xff});

        for (int which = 0; which < frames; ++which)
            if (!each(canvas, {1, 1}, after)) break;

        return {};
    }
};

// Writes a complete 1x1 PNG that a real decoder accepts.
void pictured(const stdfs::path& where) {
    std::ofstream out{where, std::ios::binary};

    const unsigned char png[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
                                 0x0c, 0x49, 0x44, 0x41, 0x54, 0x08, 0xd7, 0x63, 0xf8, 0xcf, 0xc0, 0x00,
                                 0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xdd, 0x8d, 0xb0, 0x00, 0x00, 0x00,
                                 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    out.write(reinterpret_cast<const char*>(png), sizeof png);
}

// Writes only a PNG header with the given dimensions (big-endian bytes), for the test decoder,
// which takes no pixels from the file.
void headed(const stdfs::path& where, unsigned char wide_high, unsigned char wide_low, unsigned char high_high,
            unsigned char high_low) {
    std::ofstream out{where, std::ios::binary};

    const unsigned char png[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, wide_high, wide_low, 0x00, 0x00, high_high,
                                 high_low, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00,
                                 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    out.write(reinterpret_cast<const char*>(png), sizeof png);
}

}

// --- Text, output, leaving -----------------------------------------------------------------------

TRIAL("Preview: view reads in the background, shows text with the MC bar, F10 and F3 send DoneEvent") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");

    // Until the file arrives, the page waits with a frame and holds the focus itself.
    OUGHT(one.preview()->awaiting());
    OUGHT(one.preview()->focused());

    Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(read(made, 0).starts_with("plik.txt   loading"));

    OUGHT(viewed(loop, one));

    made = one.render({{0, 0}, {80, 24}});

    // The status line with the file name at the top, the content under it, the preview's key bar at
    // the bottom.
    OUGHT(read(made, 0).starts_with("plik.txt   1/"));
    SAME(read(made, 1), std::string{"abc"});
    OUGHT(read(made, 23).find("UnWrap") != std::string::npos);
    OUGHT(read(made, 23).find("Hex") != std::string::npos);
    OUGHT(one.preview()->viewer()->focused());
    SAME(one.preview()->where(), where / "plik.txt");

    // The same file a second time does nothing: neither a frame nor a new read.
    one.view(where / "plik.txt");

    OUGHT(!one.preview()->awaiting());

    // Tab has nowhere to go here and does not move the focus.
    (void)pressed(one, talcite::ui::Code::tab);

    OUGHT(one.preview()->viewer()->focused());

    // F10 leaves: the content is released, `DoneEvent` once.
    OUGHT(pressed(one, talcite::ui::Code::f10));

    SAME(heard.done, 1);
    SAME(talcite::fs::to_string(one.preview()->where()), std::string{""});

    // And once more, this time with F3.
    one.view(where / "plik.txt");

    OUGHT(viewed(loop, one));
    OUGHT(pressed(one, talcite::ui::Code::f3));

    SAME(heard.done, 2);
    SAME(talcite::fs::to_string(one.preview()->where()), std::string{""});
}

// The mouse wheel over the text moves it three rows a notch, as in a list: the event goes from the
// screen's root to the viewer under the mouse, past the status line and the frame of the page.
TRIAL("Preview: the mouse wheel over the text scrolls it") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream output{where / "dlugi.txt"};

        for (int at = 0; at < 100; ++at) output << "wiersz " << at << "\n";
    }

    ViewScreen one;

    one.view(where / "dlugi.txt");

    // The wait is for the first rows on the screen, as a person sees them.
    OUGHT(awaited(loop, [&one] {
        return !one.preview()->awaiting() && read(one.render({{0, 0}, {80, 24}}), 1) == "wiersz 0";
    }));

    talcite::ui::WheelEvent down{{5, 5}, -1};

    OUGHT(one.dispatch(down));
    SAME(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"wiersz 3"});

    talcite::ui::WheelEvent up{{5, 5}, 1};

    OUGHT(one.dispatch(up));
    SAME(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"wiersz 0"});
}

// Another file replaces the shown one without asking, since the preview has nothing to lose.
TRIAL("Preview: view of another file replaces the shown one") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");
    OUGHT(viewed(loop, one));

    one.view(where / "drugi.txt");

    OUGHT(one.preview()->awaiting());
    OUGHT(viewed(loop, one));
    SAME(one.preview()->where(), where / "drugi.txt");
    SAME(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"def"});
    SAME(heard.done, 0);
}

// The output of a handbook command: a title and bytes, without the disk; the content is there at
// once, with the text bar.
TRIAL("Preview: show displays bytes under a title, without reading the disk") {
    ViewScreen one;
    Heard heard{one};

    const std::string said = "hello\nExit code: 3\n";

    one.show("Echo file", talcite::bytes(said));

    OUGHT(!one.preview()->awaiting());
    OUGHT(one.preview()->viewer()->focused());

    const Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(read(made, 0).starts_with("Echo file"));
    SAME(read(made, 1), std::string{"hello"});
    SAME(read(made, 2), std::string{"Exit code: 3"});
    SAME(labeled(one, 1), std::string{"UnWrap"});

    // A second run under the same title is shown again, as it is new output.
    const talcite::Bytes other = talcite::bytes("again\n");

    one.show("Echo file", other);

    SAME(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"again"});

    // The title is text, not a path: a slash in a command name does not cut it to the last
    // component.
    one.show("Run tests/unit", other);

    SAME(one.preview()->title(), std::string{"Run tests/unit"});
    OUGHT(read(one.render({{0, 0}, {80, 24}}), 0).starts_with("Run tests/unit"));

    // Leaving releases the content together with the title, as an empty page has nothing to be
    // named after.
    OUGHT(pressed(one, talcite::ui::Code::f10));
    SAME(heard.done, 1);
    OUGHT(one.preview()->title().empty());
}

// Opening goes through the pool, so the page waits with a frame first; the refusal comes back on a
// turn of the loop: an empty page, a message, and after the message is closed the screen leaves,
// since an empty preview has nothing to show.
TRIAL("Preview: a file that cannot be opened gives a message, then DoneEvent") {
    talcite::Loop loop;

    ViewScreen one;
    Heard heard{one};

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");

    OUGHT(one.preview()->awaiting());

    OUGHT(awaited(loop, [&] { return one.modals()->current() != nullptr; }));
    OUGHT(!one.preview()->awaiting());
    SAME(talcite::fs::to_string(one.preview()->where()), std::string{""});
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot open"));
    SAME(heard.done, 0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(one.modals()->current() == nullptr);
    SAME(heard.done, 1);

    // The message is up, and meanwhile a good file arrives (from the screen list one can go back to
    // the panels and press F3): closing the message no longer sends the screen away.
    const stdfs::path where = nook();

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");

    OUGHT(awaited(loop, [&] { return one.modals()->current() != nullptr; }));

    one.view(where / "plik.txt");

    OUGHT(viewed(loop, one));

    one.modals()->current()->close();

    OUGHT(one.modals()->current() == nullptr);
    SAME(heard.done, 1);
    SAME(one.preview()->where(), where / "plik.txt");
}

// A late answer about a file nobody is viewing any more does not arrive at all: the promise in the
// preview is replaced, and the chain's observers in talcite are weak. A bad file followed at once
// by a good one gives neither a message nor leaving; a good one followed at once by command output
// keeps the text bar, which the late file does not reset.
TRIAL("Preview: the next file cuts off the answer for the previous one") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");
    one.view(where / "plik.txt");

    OUGHT(viewed(loop, one));

    settled(loop, 30);

    OUGHT(one.modals()->current() == nullptr);
    SAME(heard.done, 0);
    SAME(one.preview()->where(), where / "plik.txt");
}

// Leaving during a read cancels the read, and that is not a failure: there is no "Cannot open"
// dialog, and the late file does not come back to the page.
TRIAL("Preview: leaving during a read reports no error") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");

    OUGHT(one.preview()->awaiting());

    one.leave();

    SAME(heard.done, 1);
    OUGHT(one.modals()->current() == nullptr);

    settled(loop, 30);

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.preview()->where().empty());
}

// The `view` chain turn by turn. `Loop::turn` takes a snapshot of the queue, so every hop onto the
// loop is a separate turn, and a frame painted right after it shows the state between hops, with no
// slow disk needed. After the first hop (the header) the frame shows the file's length; after the
// second (fulfillment) the frame goes away and the lines are in the same frame, from the header
// that went with the source as its first window. Without the head this frame would be empty,
// because window zero would come back from the pool one turn later.
TRIAL("Preview: text shows its length in the frame after the header, lines in the frame where it goes") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream out{where / "dlugi.txt"};

        for (int line = 0; line < 400; ++line) out << "wiersz " << line << "\n";
    }

    ViewScreen one;

    one.view(where / "dlugi.txt");

    OUGHT(one.preview()->awaiting());
    SAME(one.preview()->where(), where / "dlugi.txt");

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(!anywhere(shown, "KB"));

    bool sized = false;
    bool landed = false;

    for (int tries = 0; tries < 500 && !landed; ++tries) {
        if (loop.turn() == 0) {
            (void)loop.bell().wait(std::chrono::milliseconds{5});

            continue;
        }

        shown = one.render({{0, 0}, {80, 24}});

        if (one.preview()->awaiting()) {
            // Between hops: the frame with the length (400 lines of 10 to 11 bytes is 4.x KB).
            if (anywhere(shown, "KB")) sized = true;

            continue;
        }

        landed = true;
    }

    OUGHT(sized);
    OUGHT(landed);

    // The same frame in which the placeholder went away: the lines are already there.
    OUGHT(!anywhere(shown, "KB"));
    SAME(read(shown, 1), std::string{"wiersz 0"});
    SAME(read(shown, 2), std::string{"wiersz 1"});
}

// --- Pictures ------------------------------------------------------------------------------------

// A picture is recognized by its header, not by its name: a .txt file with PNG bytes opens as a
// picture, and a .png file with text as text. Without the image seam everything is text.
TRIAL("Preview: a picture by the file header, and text without the image seam") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    pictured(where / "zdjecie.txt");

    std::ofstream{where / "obraz.png"} << "to nie obraz";

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

    one.view(where / "zdjecie.txt");

    OUGHT(one.preview()->awaiting());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "zdjecie.txt   loading"));
    OUGHT(viewed(loop, one));
    SAME(one.preview()->format(), talcite::Format::png);
    OUGHT(one.preview()->focused());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "zdjecie.txt   PNG 1x1"));

    one.view(where / "obraz.png");

    OUGHT(viewed(loop, one));
    SAME(one.preview()->format(), talcite::Format::none);
    OUGHT(one.preview()->viewer()->focused());

    OUGHT(awaited(loop, [&] { return anywhere(one.render({{0, 0}, {80, 24}}), "to nie obraz"); }));

    // A file larger than the picture limit (32 MB) with a PNG header is text, though the seam is
    // there: nobody reads the whole of it into memory. The file is sparse, so it takes no disk
    // space.
    pictured(where / "wielki.png");
    stdfs::resize_file(where / "wielki.png", (32u << 20) + 1);

    one.view(where / "wielki.png");

    OUGHT(awaited(loop, [&] { return !one.preview()->awaiting(); }));
    SAME(one.preview()->format(), talcite::Format::none);
    OUGHT(one.preview()->viewer()->focused());

    ViewScreen blind;

    blind.view(where / "zdjecie.txt");

    OUGHT(viewed(loop, blind));
    SAME(blind.preview()->format(), talcite::Format::none);
    OUGHT(blind.preview()->viewer()->focused());
}

// Before the pixels arrive, the frame says how large the picture is: the dimensions from the header
// go to the loop before decoding. The decoder in this test waits for permission, so the moment of
// "frame with dimensions" lasts until we see it; after permission the picture comes in and the text
// disappears together with the frame. The bar follows the content: Help and two Quit at the frame,
// frame controls at a picture, the MC bar at text.
TRIAL("Preview: dimensions in the frame before the pixels arrive; the bar follows the content") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    headed(where / "zdjecie.png", 0x02, 0x80, 0x01, 0x60);

    const auto slow = std::make_shared<Slow>();

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{slow}};

    one.view(where / "zdjecie.png");

    OUGHT(one.preview()->awaiting());

    Snapshot shown;

    (void)awaited(loop, [&] {
        shown = one.render({{0, 0}, {80, 24}});

        return anywhere(shown, "640x352");
    });

    OUGHT(anywhere(shown, "640x352"));
    OUGHT(one.preview()->awaiting());
    OUGHT(anywhere(shown, "zdjecie.png   loading"));

    // The bar at the frame: Help, two Quit, the rest empty and disabled.
    SAME(labeled(one, 0), std::string{"Help"});
    OUGHT(abled(one, 0));
    SAME(labeled(one, 1), std::string{});
    OUGHT(!abled(one, 1));
    SAME(labeled(one, 2), std::string{"Quit"});
    SAME(labeled(one, 4), std::string{});
    SAME(labeled(one, 9), std::string{"Quit"});
    OUGHT(abled(one, 9));

    slow->released.store(true);

    OUGHT(viewed(loop, one));
    SAME(one.preview()->format(), talcite::Format::png);

    shown = one.render({{0, 0}, {80, 24}});

    // The dimensions stay in the status line (from the header), and leave the frame together with
    // it.
    OUGHT(!one.preview()->awaiting());
    OUGHT(anywhere(shown, "zdjecie.png   PNG 640x352"));

    bool inscribed = false;

    for (int y = 2; y < 22; ++y)
        if (read(shown, y).find("640x352") != std::string::npos) inscribed = true;

    OUGHT(!inscribed);

    // The bar at a picture: Pause, Prev, Next, First; with one frame they have no effect.
    SAME(labeled(one, 0), std::string{"Help"});
    OUGHT(abled(one, 0));
    SAME(labeled(one, 1), std::string{"Pause"});
    OUGHT(abled(one, 1));
    SAME(labeled(one, 2), std::string{"Quit"});
    OUGHT(abled(one, 2));
    SAME(labeled(one, 4), std::string{"Prev"});
    OUGHT(abled(one, 4));

    one.keybar()->items()[5]->pick();

    SAME(one.preview()->image()->still(), std::size_t{0});
    OUGHT(one.preview()->image()->play());
    SAME(labeled(one, 5), std::string{"Next"});
    SAME(labeled(one, 6), std::string{"First"});
    SAME(labeled(one, 3), std::string{});
    SAME(labeled(one, 9), std::string{"Quit"});
    OUGHT(abled(one, 9));

    // Text: the bar as in MC, with UnWrap and Hex; while the frame is up, it is not there yet.
    one.view(where / "plik.txt");

    SAME(labeled(one, 1), std::string{});
    OUGHT(viewed(loop, one));
    SAME(labeled(one, 0), std::string{"Help"});
    OUGHT(abled(one, 0));
    SAME(labeled(one, 1), std::string{"UnWrap"});
    SAME(labeled(one, 2), std::string{"Quit"});
    OUGHT(abled(one, 2));
    SAME(labeled(one, 3), std::string{"Hex"});
    OUGHT(abled(one, 9));
}

// With an animation the F2, F5, F6 and F7 items work: F2 is the space bar and its label follows the
// state (Pause while playing, Play while stopped), also after a key on the page; F5 and F6 step and
// stop, F7 returns to the first frame.
TRIAL("Preview: the bar at an animation, F2 switches its label with the state, F5/F6/F7 step") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    headed(where / "anim.png", 0x00, 0x01, 0x00, 0x01);

    const auto slow = std::make_shared<Slow>();

    // Frames of an hour each: `still()` on a playing animation computes the frame from the clock,
    // and the test must not depend on how long loading took. With short frames, a slow machine
    // would let F6 find another frame than the first.
    slow->frames = 3;
    slow->after = std::chrono::hours{1};
    slow->released.store(true);

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{slow}};

    one.view(where / "anim.png");

    OUGHT(viewed(loop, one));
    SAME(one.preview()->image()->frames(), std::size_t{3});
    OUGHT(one.preview()->image()->play());
    SAME(labeled(one, 1), std::string{"Pause"});
    OUGHT(abled(one, 1));
    OUGHT(abled(one, 4));

    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    OUGHT(one.dispatch(space));
    OUGHT(!one.preview()->image()->play());
    SAME(labeled(one, 1), std::string{"Play"});

    one.keybar()->items()[1]->pick();

    OUGHT(one.preview()->image()->play());
    SAME(labeled(one, 1), std::string{"Pause"});

    one.keybar()->items()[5]->pick();

    OUGHT(!one.preview()->image()->play());
    SAME(one.preview()->image()->still(), std::size_t{1});
    SAME(labeled(one, 1), std::string{"Play"});

    one.keybar()->items()[5]->pick();

    SAME(one.preview()->image()->still(), std::size_t{2});

    one.keybar()->items()[4]->pick();

    SAME(one.preview()->image()->still(), std::size_t{1});

    one.keybar()->items()[6]->pick();

    SAME(one.preview()->image()->still(), std::size_t{0});

    // F3 and F10 from the bar at a picture leave.
    Heard heard{one};

    one.keybar()->items()[9]->pick();

    SAME(heard.done, 1);
    SAME(talcite::fs::to_string(one.preview()->where()), std::string{""});
}

// After an action the status line says for a while what was done and under which key, as the hint
// line does on the panels: F2 at an animation pauses it and says so, F5 steps a frame back.
TRIAL("Preview: the status line says what an action did and under which key") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    headed(where / "anim.png", 0x00, 0x01, 0x00, 0x01);

    const auto slow = std::make_shared<Slow>();

    slow->frames = 3;
    slow->after = std::chrono::hours{1};
    slow->released.store(true);

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{slow}};

    one.view(where / "anim.png");

    OUGHT(viewed(loop, one));
    OUGHT(one.preview()->image()->play());

    one.keybar()->items()[1]->pick();

    OUGHT(!one.preview()->image()->play());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Pause or play: animation paused · F2"));

    one.keybar()->items()[4]->pick();

    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Previous frame · F5"));
}

// --- Help and settings ---------------------------------------------------------------------------

// F1 is help in each of the three bars; the skin is applied by `tune`, which `Program` calls when
// the screen is born and when the panels report confirmed options, with the skin the panels wear.
TRIAL("Preview: F1 opens help, tune applies the skin from the program") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;

    // At the frame and at text.
    one.view(where / "plik.txt");

    // F1 opens the help at the viewer's chapter.
    OUGHT(pressed(one, talcite::ui::Code::f1));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    SAME(dynamic_cast<twa::ui::Help&>(*one.modals()->current()).shown(), std::string{"viewer"});
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(viewed(loop, one));

    OUGHT(pressed(one, talcite::ui::Code::f1));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    OUGHT(pressed(one, talcite::ui::Code::escape));

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-podglad.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    OUGHT(one.skin().style("talcite.normal").foreground.transparent);

    // The program gives the skin, the same one the panels wear; the preview does not read it.
    one.tune(twa::skins::read("proba-podglad").get());

    const talcite::Style got = one.skin().style("talcite.normal");

    OUGHT(!got.foreground.transparent);
    SAME(static_cast<int>(got.foreground.red), 255);

    std::filesystem::remove(twa::skins::where() / "proba-podglad.json", why);
}

// Language live: `tune` builds the key bar from the current `Lang`, the one that fits the content:
// the frame bar while the page waits or is empty, the picture bar at a picture, otherwise text.
TRIAL("Preview: tune builds the key bar from the current language, the one that fits the content") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    pictured(where / "zdjecie.png");

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"preview":{"help":"Pomoc","unwrap":"Zawiń","prev":"Wstecz"}})";

    const auto spoke = [&loop](const char* code) { SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{}); };

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

    // The page waits: the frame bar, although the path is already there.
    one.view(where / "plik.txt");

    OUGHT(one.preview()->awaiting());

    one.tune(one.skin());

    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "UnWrap"));

    OUGHT(viewed(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "UnWrap"));

    spoke("xx-PL");

    one.tune(one.skin());

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Pomoc"));
    OUGHT(anywhere(shown, "Zawiń"));
    OUGHT(!anywhere(shown, "Wstecz"));

    one.view(where / "zdjecie.png");

    OUGHT(viewed(loop, one));
    SAME(one.preview()->format(), talcite::Format::png);

    spoke("en-US");

    one.tune(one.skin());

    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Prev"));
    OUGHT(!anywhere(shown, "Wstecz"));
    OUGHT(!anywhere(shown, "UnWrap"));

    // An empty page: the frame bar.
    spoke("xx-PL");

    one.leave();

    spoke("en-US");

    one.tune(one.skin());

    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Help"));
    OUGHT(!anywhere(shown, "Pomoc"));
    OUGHT(!anywhere(shown, "UnWrap"));
    OUGHT(!anywhere(shown, "Prev"));

    std::filesystem::remove(twa::Lang::where() / "xx-PL.json", why);
}
