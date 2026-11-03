#include "stocks.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/grid.hpp"
#include "talcite/root.hpp"
#include "talcite/row.hpp"
#include "twa/lang.hpp"
#include "text.hpp"

// Local bases of the sources that keep one (the IMDb data sets): their state on the Metadata page
// of the options, and the progress of a build at the right end of the hint line. The build itself
// is the screen's (`Panels::restock`); these nodes only read it, frame by frame, from `Restocks`,
// which the screen fills while a build runs and empties when it ends, and from the build's
// `Stocking`, which the pool writes.
//
// The page lists every source with a base, under a heading like the groups of settings and in their
// grid: what the base holds and from when, the advice to refresh an old one in a color of its own,
// a note on what the download costs, and one button that downloads the base, refreshes it, or stops
// the build under way. Like Edit... on the Libraries page, the button goes through the screen, so
// it raises a `StockEvent`; the options window remembers the source and closes as after OK, and the
// screen starts or stops the build. A base older than `stale` days gets a sentence that a refresh
// is advised: IMDb renews its data sets every day, but a month changes little in a film library.
namespace twa::ui {

namespace {

constexpr int stale = 30;

// The width of the bar in the hint line, as for file operations.
constexpr int barred = 16;

// A count with its thousands set apart by a no-break space, so that 123456 reads as 123 456 and
// never breaks across lines.
std::string grouped(std::uint64_t many) {
    const std::string digits = std::to_string(many);

    std::string made;

    for (std::size_t at = 0; at < digits.size(); ++at) {
        if (at > 0 && (digits.size() - at) % 3 == 0) made += "\xc2\xa0";

        made += digits[at];
    }

    return made;
}

// Whether the build under way is the source's own.
bool running(const Restocks& restocks, const std::string& id) { return restocks.now.has_value() && restocks.now->id == id; }

}

// The sentence of a build under way: which source, which step, which part of how many.
std::string underway(const Restock& one) {
    const Lang& said = Lang::instance();

    const shelf::Stocking& progress = *one.progress;

    const std::string part = std::to_string(progress.part());
    const std::string parts = std::to_string(progress.parts());

    switch (progress.step()) {
        case shelf::Stocking::Step::fetching: return filled(said.get("stock", "fetching"), {one.name, part, parts});
        case shelf::Stocking::Step::reading: return filled(said.get("stock", "reading"), {one.name, part, parts});
        case shelf::Stocking::Step::writing: break;
    }

    return filled(said.get("stock", "writing"), {one.name});
}

// The page part with a heading and, for every source with a base, its state, the advice for an old
// one, its note and its button, past the margin of the settings and no wider than their grid.
Stocks::Stocks(std::vector<Stocked> stocked, std::shared_ptr<const Restocks> restocks)
    : restocks_(std::move(restocks)), rows_(std::make_shared<talcite::ui::Column>()) {
    const Lang& said = Lang::instance();

    rows_->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    rows_->children().add(std::make_shared<Heading>(said.get("settings", "metadata", "stocks")));

    for (Stocked& one : stocked) {
        const auto note = std::make_shared<talcite::ui::Span>(said.get("stock", "notes", one.id));

        Line line{std::move(one), std::make_shared<talcite::ui::Span>(std::string{}), std::make_shared<talcite::ui::Span>(std::string{}),
                  note, std::make_shared<talcite::ui::Button>(std::string{})};

        line.state->wrapped(true);
        line.advice->wrapped(true);
        line.advice->role("twa.setting.advice");
        line.note->wrapped(true);
        line.note->role("twa.hint");

        const auto row = std::make_shared<talcite::ui::Row>();

        row->children().add(line.button);

        const auto lines = std::make_shared<talcite::ui::Column>();

        lines->children().add(line.state);
        lines->children().add(line.advice);
        lines->children().add(line.note);
        lines->children().add(row);

        const auto gridded = std::make_shared<talcite::ui::Box>([lines](talcite::ui::Size room) {
            const int wide = std::min(room.wide, settings_wide - 1);

            return talcite::ui::Size{wide, lines->wants({wide, room.high}).high};
        });

        gridded->children().add(lines);

        const auto margined = std::make_shared<talcite::ui::Row>();

        margined->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
        margined->children().add(gridded);

        rows_->children().add(margined);

        keep(line.button->on<talcite::ui::PickEvent>([this, id = line.stocked.id](talcite::ui::PickEvent&) {
            StockEvent asked{id};

            (void)trigger(asked);

            return true;
        }));

        lines_.push_back(std::move(line));
    }

    children().add(rows_);

    refreshed();
}

// A base is no setting: nothing to write.
void Stocks::apply(Settings&) const {}

// Nor anything to bring back.
void Stocks::revert(const Settings&) {}

// The state of a source's base, read on the pool after the page was built.
void Stocks::stated(const std::string& id, shelf::Stock stock) {
    for (Line& one : lines_) {
        if (one.stocked.id != id) continue;

        one.stocked.stock = std::move(stock);
        one.stocked.known = true;
    }

    refreshed();
}

// A beat of the screen's schedule every 100 ms while a build runs, so its progress moves on the
// page: each beat brings a frame, whose layout reads the build anew. The beat ends itself once no
// build runs, also when the page is not drawn meanwhile.
void Stocks::beating() {
    if (!restocks_->now.has_value()) {
        beat_.stop();

        return;
    }

    if (beat_.active()) return;

    if (talcite::ui::Root* const top = root())
        beat_ = top->schedule().every(std::chrono::milliseconds{100}, [this] {
            if (!restocks_->now.has_value()) beat_.stop();
        });
}

// Reads the build under way before every frame.
void Stocks::layout(talcite::ui::Size given) {
    beating();
    refreshed();

    Knob::layout(given);
}

// The state and the button of every source: the build under way with its share and Stop; else the
// base with its date, its size and its region, and Refresh, with the advice to refresh an old one;
// else that there is none yet, and Download. Each line is composed first and set once, so a line
// that says the same as before does not announce a change.
void Stocks::refreshed() {
    const Lang& said = Lang::instance();

    for (Line& one : lines_) {
        const Stocked& stocked = one.stocked;

        std::string state;
        std::string advice;
        std::string button;

        if (!stocked.known) {
            state = filled(said.get("stock", "unknown"), {stocked.name});
            button = said.get("stock", "download");
        } else if (running(*restocks_, stocked.id)) {
            const auto percent = static_cast<int>(std::floor(std::clamp(restocks_->now->progress->share(), 0.0, 1.0) * 100.0));

            state = underway(*restocks_->now) + " · " + std::to_string(percent) + "%";
            button = said.get("stock", "stop");
        } else if (!stocked.stock.made) {
            state = filled(said.get("stock", "none"), {stocked.name});
            button = said.get("stock", "download");
        } else {
            const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(*stocked.stock.made);

            state = filled(said.counted(stocked.stock.entries, "stock", "made"),
                           {stocked.name, dated(std::chrono::year_month_day{day}), grouped(stocked.stock.entries)});

            if (!stocked.stock.region.empty()) state += " · " + filled(said.get("stock", "region"), {stocked.stock.region});

            // The advice is a sentence of its own, on its own line.
            if (std::chrono::system_clock::now() - *stocked.stock.made > std::chrono::days{stale})
                advice = filled(said.counted(stale, "stock", "old"), {std::to_string(stale)});

            button = said.get("stock", "refresh");
        }

        // The state is still being read: the button waits for it, since it could say Download for
        // a base that is there.
        one.button->enabled(stocked.known);
        one.state->text(std::move(state));
        one.advice->text(std::move(advice));
        one.button->text(std::move(button));
    }
}

// The hint line's part for a build: text and bar, like that of file operations.
Restocking::Restocking(std::shared_ptr<const Restocks> restocks)
    : restocks_(std::move(restocks)), text_(std::make_shared<talcite::ui::Span>(std::string{})),
      bar_(std::make_shared<talcite::ui::Gauge>(barred)) {
    text_->role("twa.hint");

    children().add(text_);
    children().add(bar_);
}

// The text and the bar.
int Restocking::capacity() const { return 2; }

// Nothing while no build runs; otherwise the text, a space and the bar.
talcite::ui::Size Restocking::wants(talcite::ui::Size room) const {
    if (!restocks_->now.has_value() || room.high <= 0) return {};

    return {std::min(room.wide, talcite::measured(underway(*restocks_->now)).wide + 1 + barred), 1};
}

// A beat of the screen's schedule every 100 ms while a build runs: each beat brings a frame, whose
// layout reads the build anew. A row without a build takes no room and is not drawn, so the beat
// ends itself once no build runs.
void Restocking::beating() {
    if (!restocks_->now.has_value()) {
        beat_.stop();

        return;
    }

    if (beat_.active()) return;

    if (talcite::ui::Root* const top = root())
        beat_ = top->schedule().every(std::chrono::milliseconds{100}, [this] {
            if (!restocks_->now.has_value()) beat_.stop();
        });
}

// Reads the build on every frame. When the row is too narrow for both, the bar keeps its place at
// the right and the text gives way on the left.
void Restocking::layout(talcite::ui::Size given) {
    beating();

    const std::array<std::shared_ptr<talcite::ui::Node>, 2> parts{text_, bar_};

    if (!restocks_->now.has_value() || given.wide <= 0 || given.high <= 0) {
        for (const std::shared_ptr<talcite::ui::Node>& one : parts) one->arrange({});

        return;
    }

    text_->text(underway(*restocks_->now));
    bar_->part(std::clamp(restocks_->now->progress->share(), 0.0, 1.0));

    const int bar = std::min(barred, given.wide);
    const int text = std::max(0, given.wide - bar - 1);

    const std::array<talcite::ui::Area, 2> put{{{{0, 0}, {text, 1}}, {{given.wide - bar, 0}, {bar, 1}}}};

    for (std::size_t which = 0; which < 2; ++which) parts[which]->arrange(put[which]);
}

// The text and the bar where the layout put them; nothing while no build runs.
void Restocking::paint(talcite::Canvas& onto) const {
    for (const std::shared_ptr<talcite::ui::Node>& one : children()) one->render(onto);
}

}
