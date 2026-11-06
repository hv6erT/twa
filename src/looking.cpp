#include "looking.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/lang.hpp"

#include "pacing.hpp"

namespace twa::ui {

namespace {

// The width of the bar beside a looking: narrower than that of the queue, since it has no share to
// show, so the sentence of the hint line beside it keeps room for a refusal (`looking.busy`).
constexpr int barred = 10;

// The parts in the order they stand in, from the left: the library's looking, then the drop's.
constexpr std::array<Work, 2> order{Work::library, Work::drop};

}

// The looking a cancel or a part stands for. The queue has no looking; asking for it is a mistake
// of the caller, and it gets the library's.
Lookout& Lookouts::of(Work which) { return which == Work::drop ? drop : library; }

// The same, for reading.
const Lookout& Lookouts::of(Work which) const { return which == Work::drop ? drop : library; }

// The hint line's part for the lookings in the background: for each one that runs, its sentence,
// a bar without a share (`Gauge::busy`), since a plan does not know beforehand how many items it
// will find, and Cancel, which stops that looking. The parts are its children, so they take their
// colors from the skin like those of the queue.
Looking::Looking(std::shared_ptr<const Lookouts> lookouts) : lookouts_(std::move(lookouts)) {
    for (std::size_t at = 0; at < order.size(); ++at) {
        Part& one = parts_[at];

        one.which = order[at];
        one.text = std::make_shared<talcite::ui::Span>(std::string{});
        one.bar = std::make_shared<talcite::ui::Gauge>(barred);
        one.cancel = std::make_shared<talcite::ui::Span>(std::string{});

        one.text->role("twa.hint");
        one.cancel->role("twa.hint.button");

        children().add(one.text);
        children().add(one.bar);
        children().add(one.cancel);
    }
}

// The text, the bar and Cancel of each looking.
int Looking::capacity() const { return 6; }

// The label of Cancel, in brackets, as a button reads; the same as beside the queue's bar.
std::string Looking::cancelled() { return "[" + Lang::instance().get("queue", "cancel") + "]"; }

// What one running looking asks for: its sentence, a space, the bar, a space and Cancel.
int Looking::asked(const Lookout& one) {
    return talcite::measured(one.said).wide + 1 + barred + 1 + talcite::measured(cancelled()).wide;
}

// Nothing while nothing is looked through; otherwise the running lookings two cells apart.
talcite::ui::Size Looking::wants(talcite::ui::Size room) const {
    if (room.high <= 0) return {};

    int wide = 0;

    for (const Work which : order)
        if (const Lookout& one = lookouts_->of(which); one.active) wide += (wide > 0 ? 2 : 0) + asked(one);

    return {std::min(wide, room.wide), wide > 0 ? 1 : 0};
}

// A beat of the screen's schedule every 100 ms while something is looked through: each beat brings
// a frame, whose layout reads the lookings anew. It also ends the bars' own movement once nothing
// is: a part with nothing to say is not drawn, so its drawing cannot stop it.
void Looking::beating() {
    const auto idle = [this] { return !lookouts_->library.active && !lookouts_->drop.active; };

    if (idle()) {
        beat_.stop();

        for (Part& one : parts_) one.bar->busy(false);

        return;
    }

    if (beat_.active()) return;

    if (talcite::ui::Root* const top = root())
        beat_ = top->schedule().every(progress_beat, [this, idle] {
            if (!idle()) return;

            beat_.stop();

            for (Part& one : parts_) one.bar->busy(false);
        });
}

// Reads the lookings on every frame and lays out those that run from the left. When the row is too
// narrow, the sentences give way first, the leftmost one first; when even the bars and the Cancels
// do not fit, the leftmost lookings go.
void Looking::layout(talcite::ui::Size given) {
    beating();

    for (const std::shared_ptr<talcite::ui::Node>& one : children()) one->arrange({});

    if (given.wide <= 0 || given.high <= 0) return;

    const int cancel = talcite::measured(cancelled()).wide;

    std::array<int, 2> texts{};
    std::array<bool, 2> shown{};
    int whole = 0;

    for (std::size_t at = 0; at < parts_.size(); ++at) {
        const Lookout& one = lookouts_->of(parts_[at].which);

        parts_[at].bar->busy(one.active);

        if (!one.active) continue;

        shown[at] = true;
        texts[at] = talcite::measured(one.said).wide;
        whole += (whole > 0 ? 2 : 0) + asked(one);
    }

    for (std::size_t at = 0; at < parts_.size() && whole > given.wide; ++at) {
        const int cut = std::min(whole - given.wide, texts[at]);

        texts[at] -= cut;
        whole -= cut;
    }

    for (std::size_t at = 0; at < parts_.size() && whole > given.wide; ++at) {
        if (!shown[at]) continue;

        shown[at] = false;
        whole -= texts[at] + 1 + barred + 1 + cancel;

        const bool more = std::any_of(shown.begin(), shown.end(), [](bool each) { return each; });

        if (more) whole -= 2;
    }

    int x = 0;

    for (std::size_t at = 0; at < parts_.size(); ++at) {
        if (!shown[at]) continue;

        Part& one = parts_[at];

        one.text->text(lookouts_->of(one.which).said);
        one.cancel->text(cancelled());

        const std::array<talcite::ui::Area, 3> put{{{{x, 0}, {texts[at], 1}},
                                                   {{x + texts[at] + 1, 0}, {barred, 1}},
                                                   {{x + texts[at] + 1 + barred + 1, 0}, {cancel, 1}}}};
        const std::array<std::shared_ptr<talcite::ui::Node>, 3> pieces{one.text, one.bar, one.cancel};

        for (std::size_t which = 0; which < 3; ++which) pieces[which]->arrange(put[which]);

        x += texts[at] + 1 + barred + 1 + cancel + 2;
    }
}

// The lookings shown, where the layout put them.
void Looking::paint(talcite::Canvas& onto) const {
    for (const std::shared_ptr<talcite::ui::Node>& one : children()) one->render(onto);
}

// A click on the Cancel of a running looking says so to the screen (`CancelEvent`), which holds the
// lookings; this part only reads them. A Cancel whose looking has ended meanwhile is not drawn any
// more, whatever place it last had.
bool Looking::handle(talcite::ui::ClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left) return false;

    for (const Part& one : parts_) {
        if (!lookouts_->of(one.which).active) continue;

        const talcite::ui::Spot at = one.cancel->local(what.where());
        const talcite::ui::Size size = one.cancel->area().size;

        if (at.x < 0 || at.y < 0 || at.x >= size.wide || at.y >= size.high) continue;

        CancelEvent told{one.which};

        (void)trigger(told);

        return true;
    }

    return false;
}

}
