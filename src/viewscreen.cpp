#include "twa/viewscreen.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "talcite/feed.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/pixels.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "bars.hpp"
#include "dialogs.hpp"
#include "loading.hpp"
#include "promises.hpp"

namespace twa::ui {

// The viewer as a screen of its own, like mcview in MC: its own root with overlays, the key bar and
// the preview slate. The panels live in another root and the viewer does not know them: F3 and F10
// say `DoneEvent` (the same event the editor sends), and only `Term` knows which screen is visible;
// `Program` ties it together.
//
// The image seam comes in as a constructor argument because only the viewer uses it: the viewer
// decides whether to show a file as an image (only when something can decode it), and it builds the
// `Figure` whose `fetch` the widget calls later with the size it learns when painting.

namespace {

// The action of a bar field is a name, not a function, like the editor's `Deed`. The three bars of
// the viewer speak in the same names, and one place carries them out (`did`).
enum class Deed : std::uint8_t { none, help, leave, pause, previous, next, first };

// A bar field: the key, the text from `Lang` (none means an empty field, like F6 in MC) and the
// action (none means a field with text that stays dead until its action exists).
struct Field {
    talcite::ui::Code key;
    const char* text;
    Deed deed;
};

using talcite::ui::Code;

// While the frame shows there is something to look at but nothing to act on: Help, two Quit, the
// rest empty.
constexpr std::array<Field, 10> at_frame{{{Code::f1, "help", Deed::help},
                                          {Code::f2, nullptr, Deed::none},
                                          {Code::f3, "quit", Deed::leave},
                                          {Code::f4, nullptr, Deed::none},
                                          {Code::f5, nullptr, Deed::none},
                                          {Code::f6, nullptr, Deed::none},
                                          {Code::f7, nullptr, Deed::none},
                                          {Code::f8, nullptr, Deed::none},
                                          {Code::f9, nullptr, Deed::none},
                                          {Code::f10, "quit", Deed::leave}}};

// With an image: `Help Pause Quit  Prev Next First   Quit`. F2 is Space, F5/F6 the arrows, F7 Home;
// these are the slate's keys, so a field sends the slate the very key it already listens to instead
// of stepping through frames again here. With a single frame the slate lets these keys pass and the
// fields do nothing; there is no way to disable them, because the frame count comes from the pool
// after the first paint, while the bar is built on fulfillment.
constexpr std::array<Field, 10> at_image{{{Code::f1, "help", Deed::help},
                                          {Code::f2, "pause", Deed::pause},
                                          {Code::f3, "quit", Deed::leave},
                                          {Code::f4, nullptr, Deed::none},
                                          {Code::f5, "prev", Deed::previous},
                                          {Code::f6, "next", Deed::next},
                                          {Code::f7, "first", Deed::first},
                                          {Code::f8, nullptr, Deed::none},
                                          {Code::f9, nullptr, Deed::none},
                                          {Code::f10, "quit", Deed::leave}}};

// With text, as in MC: `Help UnWrap Quit Hex Goto  Search Raw Format Quit`. F1, F3 and F10 work
// (the last two close the viewer, as in MC); the rest stay idle until their actions exist. The F6
// field is empty in MC and here too.
constexpr std::array<Field, 10> at_text{{{Code::f1, "help", Deed::help},
                                         {Code::f2, "unwrap", Deed::none},
                                         {Code::f3, "quit", Deed::leave},
                                         {Code::f4, "hex", Deed::none},
                                         {Code::f5, "goto", Deed::none},
                                         {Code::f6, nullptr, Deed::none},
                                         {Code::f7, "search", Deed::none},
                                         {Code::f8, "raw", Deed::none},
                                         {Code::f9, "format", Deed::none},
                                         {Code::f10, "quit", Deed::leave}}};

// The one place that carries out an action. The slate's keys go through the root's `dispatch` like
// any other, so the F2 label is then corrected by `handle`.
void did(ViewScreen& one, Deed deed) {
    const auto sent = [&one](talcite::ui::Key key) {
        talcite::ui::KeyEvent what{key};

        (void)one.dispatch(what);
    };

    switch (deed) {
        case Deed::none: return;
        case Deed::help: one.open_help(); return;
        case Deed::leave: one.leave(); return;
        case Deed::pause: sent(talcite::ui::Key{U' '}); return;
        case Deed::previous: sent(talcite::ui::Key{Code::left}); return;
        case Deed::next: sent(talcite::ui::Key{Code::right}); return;
        case Deed::first: sent(talcite::ui::Key{Code::home}); return;
    }
}

// Lays out the key bar. The bar follows the content, not the slate. The preview slate has three
// states (frame, text, image) and three bars, chosen at the moment the content arrives: UnWrap and
// Hex mean nothing with an image, and Pause even less with text. F1 is Help in all three.
void laid(ViewScreen& one, std::span<const Field> fields) {
    talcite::ui::Legend& legend = *one.legend();

    legend.clear();

    for (const Field& field : fields) {
        if (field.text == nullptr) {
            blank(legend, field.key);

            continue;
        }

        if (field.deed == Deed::none) {
            (void)tagged(legend, "preview", field.key, field.text);

            continue;
        }

        (void)lively(legend, "preview", field.key, field.text)
            ->on<talcite::ui::PickEvent>([&one, deed = field.deed](talcite::ui::PickEvent&) {
                did(one, deed);

                return true;
            });
    }
}

// The F2 label with an image follows the animation: Pause while it runs, Play while it stands, like
// UnWrap/Wrap in MC. Called after every key on the screen (`handle`) and when the bar is built.
void relabeled(ViewScreen& one) {
    const Lang& said = Lang::instance();
    const std::vector<std::shared_ptr<talcite::ui::LegendItem>>& items = one.legend()->items();

    if (items.size() < 2 || one.preview()->format() == talcite::Format::none) return;

    items[1]->text(said.get("preview", one.preview()->image()->play() ? "pause" : "play"));
}

// The bar while the slate waits or is empty.
void awaited(ViewScreen& one) { laid(one, at_frame); }

// The bar for an image, with the F2 label matching the animation.
void imaged(ViewScreen& one) {
    laid(one, at_image);

    relabeled(one);
}

// The bar for text.
void previewed(ViewScreen& one) { laid(one, at_text); }

}

// The layout is fixed from the start: overlays, then the legend, then the slate. Only the key bar is
// swapped.
ViewScreen::ViewScreen(talcite::Seam<talcite::ImageProvider> images)
    : images_(std::move(images)), modals_(std::make_shared<talcite::ui::Modals>()),
      legend_(std::make_shared<talcite::ui::Legend>()), preview_(std::make_shared<Preview>()) {
    legend_->content(preview_);

    // The overlays are above everything: a message covers the key bar too, as in MC.
    modals_->content(legend_);

    children().add(modals_);

    awaited(*this);
}

// The skin from the program, the same one the panels wear, at the start and whenever the panels
// report confirmed options (`PreferencesEvent`); also the key bar from the current `Lang`, since the
// language may have changed, and the one that suits the content: the frame bar when the slate waits
// or is empty, the image bar for an image, otherwise the text bar. The viewer's own settings (in MC:
// wrapping, hex) will come here.
void ViewScreen::tune(const talcite::ui::Skin& worn) {
    skin(worn);

    if (preview_->awaiting() || preview_->where().empty()) awaited(*this);
    else if (preview_->format() != talcite::Format::none) imaged(*this);
    else previewed(*this);
}

// F3 on a file, as in MC: the whole screen under the key bar. Only one thing happens synchronously:
// the foretelling. The rest runs on the pool, because `talcite::fs` is asynchronous throughout and a
// network file must not stall the main thread: `fs::open`, the size, the header window. The header
// comes back to the loop as a second foretelling, the same one but better informed: the frame gets
// the length, and for an image the dimensions, before the content arrives.
//
// Whether it is an image is decided here, once, from the header (`guessed`) and not from the name,
// because the seam is here: an image, with the seam bound and no larger than `pictured` (a limit on
// the file's bytes; talcite's `ceiling` limits the pixels), is read whole on the pool and goes to the
// preview as a source (`figured`: the bytes and the seam in a closure, decoding on the widget's
// order). Everything else is text: a `Feed` over `File::read`, so text windows also go through the
// pool, and the header goes with the source as the first window, so the first text frame has lines
// right away.
//
// The same file as the one shown: nothing, F3 on it only has to return to this screen. Another file
// replaces it without asking; the viewer has nothing to lose. A file that cannot be opened: the slate
// stays empty, a message shows, and once it is closed the screen leaves (`DoneEvent`), unless
// another file has come in the meantime.
//
// The promise in `viewing_` is the only guard against late answers. Whoever replaces it (the next
// `view`, `show`) or lets it go (`leave`) cancels it: the old file's continuation does not run and
// the reading on the pool stops. That is why fulfillment and rejection do not ask whether the slate
// still waits for this file; there is no other way for it not to. Cancelling runs the rejection at
// once, on this thread, so the rejection first asks whether it is an interruption (`cancelled`);
// otherwise every leave during reading would end with a "Cannot open" window. For the same reason we
// cancel before the slate foretells the new file. The test: a file that cannot be opened, right
// after it a good one; no message appears.
void ViewScreen::view(std::filesystem::path where) {
    if (preview_->where() == where) return;

    dropped(viewing_);

    preview_->await(where);
    awaited(*this);
    preview_->focus();

    const talcite::Seam<talcite::ImageProvider> images = images_;

    // The hops: the pool (opening, size, a 64 KB header window), the loop (foretelling with the header
    // and the decision whether it is an image), the pool again (reading the whole image; a promise
    // returned from `then` runs where it settles), the loop (fulfillment).
    viewing_.emplace(
        headed(where)
            .here()
            .then([this, where, images](Headed got) {
                preview_->await(where, got.head);

                return loaded(got, images);
            })
            .here()
            .then([this, where](Loaded made) {
                if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                else preview_->show(where, std::move(made.feed), std::move(made.head));

                (preview_->format() != talcite::Format::none ? imaged : previewed)(*this);
            })
            .fail([this, where](const std::exception& why) {
                if (cancelled(why)) return;

                preview_->clear();
                awaited(*this);

                (void)failed(*modals_, filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}))
                    ->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
                        if (!preview_->where().empty()) return false;

                        DoneEvent what;

                        (void)trigger(what);

                        return false;
                    });
            }));

    viewing_->start();
}

// Shows content from memory, the output of a command, under the given title. The same path as
// `view`: foretelling and fulfillment one after the other, since the content is in hand; the frame
// never paints. Bytes are a value, not a source: the viewer counts lines when they are handed over
// and nothing goes through the pool. Every output is shown, even under the same title, since it is
// a new run of the command.
void ViewScreen::show(std::string title, talcite::Bytes what) {
    dropped(viewing_);

    preview_->announce(title);
    preview_->show(talcite::fs::from_string(title), std::move(what));

    previewed(*this);
    preview_->focus();
}

// F3 and F10: lets go of the content (the preview holds an open file) and sends `DoneEvent`. The
// screen does not take itself off a list, since it does not know it is on one. The viewer has
// nothing to ask about, so it always leaves: it never sends `StayEvent`.
void ViewScreen::leave() {
    dropped(viewing_);
    preview_->clear();
    awaited(*this);

    DoneEvent what;

    (void)trigger(what);
}

// Help under F1: a window in this screen's overlays, a new one on every opening, as with the panels,
// naming the panel keys the program gave (`shortcuts`).
void ViewScreen::open_help() { modals_->open(std::make_shared<Help>(std::string_view{}, shortcuts_)); }

// A key with an image may have paused or resumed the animation, so the F2 label follows the state.
// This is done here and not in an `on<>` handler: the slate takes Space with a handler, and a handler
// that takes a key closes the way for the handlers above; the root's `handle` still gets the key,
// because no widget took it.
bool ViewScreen::handle(talcite::ui::KeyEvent& what) {
    relabeled(*this);

    return Root::handle(what);
}

}
