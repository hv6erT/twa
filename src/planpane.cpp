#include "planpane.hpp"

#include <algorithm>
#include <exception>
#include <set>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/column.hpp"
#include "talcite/image.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"

#include "dialogs.hpp"
#include "pictures.hpp"

// The pane under the plan window's list tells about the line at the cursor: what the item is and
// how that is known, the direction and the outline of its candidate (fetched from the source only
// when the cursor stops on a candidate among the choices, so walking over ready items costs no
// questions), and what becomes of the item. On a screen of at least 30 rows, when the plan can
// have pictures, the candidate's poster stands at the left, fetched the same way. What was fetched
// stays for as long as the window, and a candidate whose poster cannot be had is not asked again.
// When a candidate's details come, the pane says so with a `DetailedEvent`: the candidate's row in
// the list shows its direction too.
namespace twa::ui {

namespace {

// The rows of the pane for the outline of a candidate.
constexpr int outline_rows = 2;

// The poster stands in the pane only on a screen of at least this many rows, and then within this
// room, as much of it as its shape takes; the pane grows to its height, and the outline gets the
// rows beside it.
constexpr int poster_screen = 30;
constexpr talcite::ui::Size thumbnail{12, 8};

// The candidate whose details belong in the pane: the one under the cursor among the choices, or
// the one the item under the cursor follows (also on its other choices: none of them, another
// title, a version).
const shelf::Candidate* outlined_one(const Looks& looks, const twa::ui::Line& line) {
    if (line.kind == Kind::group || line.kind == Kind::library || line.kind == Kind::layout) return nullptr;

    if (line.kind == Kind::choice && line.index < looks.choices.size())
        if (const Choice choice = looks.choices[line.index]; choice.pick == Pick::candidate)
            return &looks.decisions.offered(line.item)[choice.index].candidate;

    const shelf::Placement& one = looks.decisions.plan().placements[line.item];

    if (one.chosen && *one.chosen < one.candidates.size()) return &one.candidates[*one.chosen].candidate;

    return nullptr;
}

}

// The pane's state: its lines, the poster, and what it fetched. `shown` is the candidate the pane
// tells about now, by key, so that an answer that comes late is shown only if the cursor still asks
// for it. Alive while the pane is: an answer that reaches the loop after the window closed finds it
// expired and touches nothing.
struct PlanPane::Kept {
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;
    bool pictorial = false;

    std::shared_ptr<talcite::ui::Span> about;
    std::shared_ptr<talcite::ui::Span> story;
    std::shared_ptr<talcite::ui::Span> outcome;
    std::shared_ptr<talcite::ui::Image> poster;

    std::optional<std::string> shown;

    std::map<std::string, shelf::Candidate> details;
    std::optional<std::string> fetching;
    std::optional<talcite::Promise<void>> detailing;

    std::map<std::string, talcite::Figure> figures;
    std::set<std::string> figureless;
    std::optional<std::string> painting;
    std::optional<talcite::Promise<void>> picturing;

    std::shared_ptr<int> life = std::make_shared<int>(0);
};

// The pane: the poster at the left, when there is one, beside the item, the outline and the
// outcome, which take the rest of the width. An empty image asks for no room. The outline takes its
// rows always, so the window does not jump as the cursor goes from a candidate with a long outline
// to an item without one; beside a poster it gets the rows the poster leaves.
PlanPane::PlanPane(std::optional<shelf::Search> search, talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Row(1), kept_(std::make_unique<Kept>()) {
    Kept& kept = *kept_;

    kept.search = std::move(search);
    kept.images = std::move(images);

    kept.about = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.about->role("twa.hint");
    kept.story = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.story->role("twa.hint");
    kept.story->wrapped(true);
    kept.outcome = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.outcome->role("twa.hint");
    kept.poster = std::make_shared<talcite::ui::Image>();
    kept.poster->role("twa.image");

    const PlanPane* mine = this;

    const auto telling = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::min(mine->rows() - 2, room.high)};
    });

    telling->children().add(kept.story);

    const talcite::ui::Image* poster = kept.poster.get();

    const auto framed = std::make_shared<talcite::ui::Box>([poster](talcite::ui::Size room) {
        return poster->wants({std::min(thumbnail.wide, room.wide), std::min(thumbnail.high, room.high)});
    });

    framed->children().add(kept.poster);

    const auto words = std::make_shared<talcite::ui::Column>();

    words->children().add(kept.about);
    words->children().add(telling);
    words->children().add(kept.outcome);

    children().add(framed);
    children().add(words);
}

PlanPane::~PlanPane() = default;

// Whether the plan can have pictures at all: a decoder, and some candidate with a poster.
void PlanPane::pictorial(bool given) { kept_->pictorial = given; }

// The rows of the pane: the item, the outline and the outcome, or the poster's height when it has
// room.
int PlanPane::rows() const { return roomy() ? thumbnail.high : 2 + outline_rows; }

// The details of candidates fetched so far, by key.
const std::map<std::string, shelf::Candidate>& PlanPane::details() const { return kept_->details; }

// Tells about the line at the cursor, or about nothing. `widening` says every source is being
// asked about the opened item, which the outline line says meanwhile.
void PlanPane::told(const Looks& looks, const std::optional<twa::ui::Line>& line, bool widening) {
    Kept& kept = *kept_;

    if (!line) {
        kept.shown.reset();
        kept.about->text(" ");
        kept.story->text(" ");
        kept.outcome->text(" ");
        kept.poster->clear();

        return;
    }

    kept.about->text(about_of(looks, *line));
    kept.outcome->text(outcome_of(looks, *line));

    if (line->kind == Kind::group || line->kind == Kind::library || line->kind == Kind::layout) {
        kept.shown.reset();
        kept.story->text(" ");
        kept.poster->clear();

        return;
    }

    const shelf::Candidate* one = outlined_one(looks, *line);

    kept.shown = one != nullptr ? std::optional<std::string>{keyed(*one)} : std::nullopt;

    outlined_now(one, line->kind == Kind::choice, widening);
    pictured_now(one, line->kind == Kind::choice);
}

// A sentence in the first line of the pane: a search under way, a problem, where a report lies.
void PlanPane::said(std::string text) { kept_->about->text(std::move(text)); }

// Whether the pane has room for a poster: the plan can have pictures, and the screen is tall
// enough. The screen, not the room a question about the size brings, because the window is asked
// with smaller rooms when it paints, and the pane must keep its height between the two.
bool PlanPane::roomy() const {
    if (!kept_->pictorial) return false;

    const talcite::ui::Root* top = root();

    return top != nullptr && top->area().size.high >= poster_screen;
}

// The details of the candidate: from the pane's memory at once, and without it, for a candidate
// among the choices, a question to the candidate's source. The answer is shown if the pane still
// tells about that candidate; otherwise it waits in the memory for the cursor to come back.
void PlanPane::outlined_now(const shelf::Candidate* one, bool choice, bool widening) {
    Kept& kept = *kept_;
    const Lang& said = Lang::instance();

    // What the person entered by hand has no source to tell more.
    if (one == nullptr || !kept.search || shelf::handmade(*one)) {
        kept.story->text(widening ? said.get("candidates", "widening") : std::string{" "});

        return;
    }

    const std::string key = keyed(*one);

    if (const auto at = kept.details.find(key); at != kept.details.end()) {
        kept.story->text(outlined(at->second, *kept.search, said));

        return;
    }

    if (kept.search->sources.empty() || !choice) {
        kept.story->text(" ");

        return;
    }

    kept.story->text(said.get("candidates", "fetching"));

    if (kept.fetching == key) return;

    kept.fetching = key;

    kept.detailing.emplace(shelf::detailed(*kept.search, *one)
                               .here()
                               .then([this, alive = std::weak_ptr<int>{kept.life}, key](shelf::Candidate got) {
                                   if (alive.expired()) return;

                                   Kept& mine = *kept_;

                                   mine.details[key] = std::move(got);
                                   mine.fetching.reset();

                                   if (mine.shown == key) mine.story->text(outlined(mine.details[key], *mine.search, Lang::instance()));

                                   DetailedEvent what;

                                   (void)trigger(what);
                               })
                               .recover([this, alive = std::weak_ptr<int>{kept.life}, key](const std::exception& why) {
                                   if (alive.expired()) return;

                                   Kept& mine = *kept_;

                                   mine.fetching.reset();

                                   if (mine.shown == key) mine.story->text(troubled(why, Lang::instance()));
                               }));
}

// The poster of the candidate, as the details: from the pane's memory at once, and without it, for
// a candidate among the choices, a question to its source; the pool checks and decodes the bytes.
// The poster shows if the pane still tells about that candidate. One that cannot be had leaves the
// room empty: the details beside it say what the candidate is.
void PlanPane::pictured_now(const shelf::Candidate* one, bool choice) {
    Kept& kept = *kept_;

    if (one == nullptr || !roomy() || shelf::handmade(*one)) {
        kept.poster->clear();

        return;
    }

    const std::string key = keyed(*one);

    if (const auto at = kept.figures.find(key); at != kept.figures.end()) {
        kept.poster->hold(at->second);

        return;
    }

    kept.poster->clear();

    if (!choice || kept.painting == key || kept.figureless.contains(key) || !shelf::picturable(*kept.search, *one)) return;

    kept.painting = key;

    const talcite::Seam<talcite::ImageProvider> seam = kept.images;

    kept.picturing.emplace(shelf::posted(*kept.search, *one)
                               .then([seam](talcite::Bytes got) {
                                   (void)shelf::proven(got, seam);

                                   return talcite::figured(std::move(got), seam);
                               })
                               .here()
                               .then([this, alive = std::weak_ptr<int>{kept.life}, key](talcite::Figure figure) {
                                   if (alive.expired()) return;

                                   Kept& mine = *kept_;

                                   mine.figures.emplace(key, std::move(figure));

                                   if (mine.painting == key) mine.painting.reset();

                                   if (mine.shown == key && roomy()) mine.poster->hold(mine.figures.at(key));
                               })
                               .recover([this, alive = std::weak_ptr<int>{kept.life}, key](const std::exception&) {
                                   if (alive.expired()) return;

                                   Kept& mine = *kept_;

                                   mine.figureless.insert(key);

                                   if (mine.painting == key) mine.painting.reset();
                               }));
}

}
