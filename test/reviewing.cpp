#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/skin.hpp"
#include "twa/codecs.hpp"
#include "twa/inquiry.hpp"
#include "twa/match.hpp"
#include "twa/skins.hpp"

#include "approvals.hpp"
#include "planrows.hpp"
#include "recorded.hpp"
#include "review.hpp"
#include "reviewrows.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The review of a plan (review.hpp): what the plan window shows and what the person decides in it,
// without the screen and without the disk. The plans are put together by hand, so that every case
// stands as it is meant; the computation on the pool (`drawn`) is the real one where it matters.

using namespace twa::shelf;
using twa::ui::Decision;
using twa::ui::Refusal;
using twa::ui::Review;
using twa::ui::Section;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// The fake source of the candidates (`film`), by its identifier only: nothing here asks it, but a
// search with it has someone to ask for a poster.
class Atrapa : public Source {
public:
    // The name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    // The identifier the candidates carry.
    [[nodiscard]] std::string_view id() const override { return "atrapa"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Finds nothing.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Has no poster to give.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }
};

// A search with the fake source of the candidates in it.
Search atrapa() {
    Search made;

    made.sources = {talcite::Seam<Source>{std::make_shared<Atrapa>()}};

    return made;
}

// A film candidate of a fake source.
Candidate film(const std::string& title, int year, const std::string& id) {
    Candidate made;
    made.source = "atrapa";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    return made;
}

// A candidate as a source's answer ranks it.
Ranked ranked_as(Candidate one, double score) { return Ranked{std::move(one), score, 1.0}; }

// An item at `from` recognized from its name as `title` and `year`, moving to `to` (no move when
// empty), with its standing and its print.
Placement item(const std::string& from, const std::string& title, std::optional<int> year, const std::string& to, Standing standing) {
    Placement made;
    made.from = pathed(from);
    made.to = to.empty() ? made.from : pathed(to);

    Recognition known;
    known.identity.title = title;
    known.identity.years.from = year;
    known.evidence.push_back(Evidence::name);
    made.recognition = known;

    if (!to.empty()) made.steps.push_back(Moved{made.from, made.to});

    made.standing = standing;
    made.print = "4-" + from;

    return made;
}

// A tidy-up plan of the given items in a film library.
Plan tidying(std::vector<Placement> items) {
    Plan made;
    made.library = Library{pathed("biblioteka"), Layout::jellyfin, Realm::film};
    made.placements = std::move(items);

    return made;
}

// An approval to follow a candidate.
Approval following(const Candidate& one) { return approval_of(one); }

// The review with the plan of its last `redraw` given back as it was, and the items it was for
// marked as following what the review asked: a stand-in for the computation on the pool, enough
// for what the review itself decides.
void echoed(Review& review) {
    std::optional<twa::ui::Redraw> wanted = review.redraw();

    if (!wanted) return;

    Plan made = *wanted->plan;

    for (const Change& one : wanted->changes) {
        Placement& at = made.placements[one.item];

        at.candidates = one.candidates;
        at.chosen = one.chosen;
        at.confirmed = one.confirmed;
        at.approval = one.approval;

        if (one.rivalry) at.rivalry = *one.rivalry;
    }

    OUGHT(review.drawn(wanted->token, std::move(made)));
}

}

// Tidying sorts the items by approval: what waits for it, what is approved and moves, and what is
// approved and in place, which the window hides. An approval taken back counts as none, and an NFO
// with a database id counts as one. Undoing sorts by the plan's standings. The sections stay with
// the plan the review came with, whatever happens to the items later.
// An identity and a candidate in words: an album's artist before the title, and the years, a range
// only when the end differs from the start, with an en dash as on the rest of the screen.
TRIAL("Review: an identity and a candidate name their author and their years") {
    twa::shelf::Identity show;

    show.title = "Lost";
    show.years = {2004, 2010};

    SAME(twa::ui::entitled(show), std::string{"Lost (2004–2010)"});

    show.years = {2004, 2004};

    SAME(twa::ui::entitled(show), std::string{"Lost (2004)"});

    show.years = {};

    SAME(twa::ui::entitled(show), std::string{"Lost"});

    twa::shelf::Candidate album;

    album.card.identity.title = "The Wall";
    album.card.identity.by = "Pink Floyd";
    album.card.identity.years = {1979, 1980};

    SAME(twa::ui::entitled(album), std::string{"Pink Floyd — The Wall (1979–1980)"});
}

TRIAL("Review: sections by approval when tidying, by standing when undoing") {
    Placement guessed = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);
    Placement moving = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);
    Placement lying = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);
    Placement sourced = item("Psy (1992)", "Psy", 1992, "", Standing::tidy);
    Placement revoked = item("Kiler (1997)", "Kiler", 1997, "", Standing::doubtful);

    moving.approval = following(film("Alien", 1979, "348"));
    lying.approval = Approval{Approval::Way::stays};
    sourced.recognition->evidence.push_back(Evidence::ids);
    revoked.recognition->evidence.push_back(Evidence::ids);
    revoked.approval = Approval{Approval::Way::revoked};

    const Review review{tidying({guessed, moving, lying, sourced, revoked})};

    SAME(review.section(0), Section::approve);
    SAME(review.section(1), Section::move);
    SAME(review.section(2), Section::tidy);
    SAME(review.section(3), Section::tidy);
    SAME(review.section(4), Section::approve);
    SAME(review.items(Section::approve), (std::vector<std::size_t>{0, 4}));
    OUGHT(!review.ticked(0));
    OUGHT(review.ticked(1));
    OUGHT(review.ticked(2));
    SAME(review.ticked_many(), std::size_t{1});
    SAME(review.waiting(), std::size_t{2});

    Plan back = tidying({item("a", "", std::nullopt, "b", Standing::certain), item("c", "", std::nullopt, "d", Standing::clashing),
                         item("e", "", std::nullopt, "f", Standing::doubtful), item("g", "", std::nullopt, "", Standing::unknown)});

    back.cause = Cause::undo;

    const Review undoing{back};

    SAME(undoing.section(0), Section::ready);
    SAME(undoing.section(1), Section::clashing);
    SAME(undoing.section(2), Section::ready);
    SAME(undoing.section(3), Section::unknown);
    OUGHT(undoing.ticked(0));
    OUGHT(!undoing.ticked(2));
    OUGHT(!undoing.choosing());
}

// Space on an item waiting for approval approves what its row shows: the candidate the plan follows
// because it decides, or, without one, the guess from the name, as a candidate made by hand. The row
// is computed anew, and until then the item is busy. Space again takes such an approval back. A
// decision taken in the decision window stays when the tick goes, and ticks again with Space.
TRIAL("Review: Space approves what the row shows, and takes back only what it gave") {
    Placement decided = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);

    decided.candidates = {ranked_as(film("Heat", 1995, "949"), 0.97), ranked_as(film("Heat", 1986, "11134"), 0.6)};
    decided.chosen = 0;

    const Placement guessed = item("Rejs.avi", "Rejs", std::nullopt, "Rejs/Rejs.avi", Standing::doubtful);

    Review review{tidying({decided, guessed})};

    SAME(review.tick(0), Refusal::none);
    OUGHT(review.ticked(0));
    OUGHT(review.decision(0).has_value());
    SAME(review.decision(0)->follows->id, std::string{"949"});
    OUGHT(review.decision(0)->spaced);
    OUGHT(review.pending(0));
    SAME(review.refusal(0), Refusal::busy);
    OUGHT(!review.settled());

    echoed(review);

    OUGHT(!review.pending(0));
    SAME(review.plan().placements[0].approval, std::optional{following(film("Heat", 1995, "949"))});
    OUGHT(review.plan().placements[0].confirmed);

    SAME(review.tick(1), Refusal::none);
    SAME(review.decision(1)->follows->source, std::string{handmade_source});
    SAME(review.decision(1)->follows->card.identity.title, std::string{"Rejs"});

    echoed(review);

    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    OUGHT(!review.decision(0).has_value());
    OUGHT(review.pending(0));

    echoed(review);

    OUGHT(!review.plan().placements[0].approval.has_value());
    OUGHT(!review.plan().placements[0].confirmed);
    SAME(review.plan().placements[0].chosen, std::optional<std::size_t>{0});

    Decision chosen;
    chosen.follows = film("Heat", 1986, "11134");

    review.decide(0, chosen);

    OUGHT(review.ticked(0));

    echoed(review);

    SAME(review.plan().placements[0].chosen, std::optional<std::size_t>{1});

    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    OUGHT(review.decision(0).has_value());
    SAME(review.tick(0), Refusal::none);
    OUGHT(review.ticked(0));
    SAME(review.decision(0)->follows->id, std::string{"11134"});
}

// A tick goes on only where it can mean something: an item with nothing known about it has nothing
// to approve, a taken place is a clash, another version of the film at its place waits for the
// person's answer first, and that answer approves what the row shows, as a decision of the window.
// A tick comes off always. `+` and `-` go over a section and leave out what cannot be ticked.
TRIAL("Review: Space refuses what cannot be done, + and - leave it out") {
    Placement unknown;
    unknown.from = pathed("VID_0042.mp4");
    unknown.standing = Standing::unknown;
    unknown.print = "4-x";

    Placement clashing = item("Heat.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::clashing);
    Placement rival = item("Dzien.swira.mkv", "Dzień świra", 2002, "Dzień świra (2002)/Dzień świra (2002) - 1080p.mkv", Standing::doubtful);
    const Placement plain = item("Rejs.avi", "Rejs", 1970, "Rejs (1970)/Rejs (1970).avi", Standing::doubtful);

    rival.rival = pathed("Dzień świra (2002)/Dzień świra (2002).avi");

    Review review{tidying({unknown, clashing, rival, plain})};

    SAME(review.tick(0), Refusal::nothing);
    SAME(review.tick(1), Refusal::taken);
    SAME(review.tick(2), Refusal::version);
    OUGHT(!review.ticked(0));
    OUGHT(!review.ticked(1));
    OUGHT(!review.ticked(2));

    SAME(review.tick_all(Section::approve, true), std::size_t{1});
    OUGHT(review.ticked(3));

    review.versioned(2, Rivalry::version);

    OUGHT(review.ticked(2));
    SAME(review.rivalry(2), std::optional{Rivalry::version});
    OUGHT(review.decision(2).has_value());
    OUGHT(!review.decision(2)->spaced);

    echoed(review);

    SAME(review.tick_all(Section::approve, false), std::size_t{2});
    OUGHT(!review.ticked(2));
    OUGHT(!review.ticked(3));
    OUGHT(review.decision(2).has_value());
    OUGHT(!review.decision(3).has_value());
}

// An answer of the sources reaches only the item it was asked for, in the turn it was asked in,
// while the item still waits: after Abort an answer of that turn finds nobody, and neither does an
// answer for a path the plan does not have. An answer taken gives the item its candidates, and an
// item without the person's decision follows the one that decides; the answer's troubles join the
// review's, once per source and reason.
TRIAL("Review: an answer reaches only its item, its turn, and only while the item waits") {
    Review review{tidying({item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful),
                           item("Rejs.avi", "Rejs", std::nullopt, "Rejs/Rejs.avi", Standing::doubtful)})};

    review.asked(0, 1, Identity{});
    review.asked(1, 1, Identity{});

    Answer heat;
    heat.from = pathed("Heat.1995.mkv");
    heat.candidates = {ranked_as(film("Heat", 1995, "949"), 0.97)};
    heat.hitches = {Hitch{"atrapa", SourceTrouble::Why::broken, "boom"}, Hitch{"atrapa", SourceTrouble::Why::broken, "again"}};

    OUGHT(!review.answered(heat, 2));
    OUGHT(review.answered(heat, 1));
    OUGHT(!review.answered(heat, 1));
    SAME(review.asking(0), twa::ui::Asking::answered);
    SAME(review.offered(0).size(), std::size_t{1});
    SAME(review.hitches().size(), std::size_t{1});
    OUGHT(review.pending(0));

    SAME(review.aborted(1), (std::vector<std::size_t>{1}));
    SAME(review.asking(1), twa::ui::Asking::aborted);

    Answer late;
    late.from = pathed("Rejs.avi");
    late.candidates = {ranked_as(film("Rejs", 1970, "1"), 0.98)};

    OUGHT(!review.answered(late, 1));
    OUGHT(review.offered(1).empty());

    Answer stranger;
    stranger.from = pathed("Seksmisja.avi");

    OUGHT(!review.answered(stranger, 1));

    review.asked(1, 2, Identity{});

    OUGHT(review.answered(late, 2));

    echoed(review);

    SAME(review.plan().placements[0].chosen, std::optional<std::size_t>{0});
    OUGHT(!review.plan().placements[0].confirmed);
    SAME(review.plan().hitches.size(), std::size_t{1});
}

// One computation at a time: while one is on its way the review asks for no other, it takes only
// that one's result, and what changed meanwhile stays pending for the next. A failed computation
// lets its items go, so the window does not ask the same thing over and over.
TRIAL("Review: one computation at a time, only its own result, changes meanwhile wait") {
    Review review{tidying({item("a.mkv", "A", 2001, "A (2001)/A (2001).mkv", Standing::doubtful),
                           item("b.mkv", "B", 2002, "B (2002)/B (2002).mkv", Standing::doubtful)})};

    OUGHT(!review.redraw().has_value());

    (void)review.tick(0);

    std::optional<twa::ui::Redraw> first = review.redraw();

    OUGHT(first.has_value());
    SAME(first->changes.size(), std::size_t{1});
    OUGHT(!review.redraw().has_value());

    (void)review.tick(1);

    OUGHT(!review.drawn(first->token + 1, *first->plan));
    OUGHT(review.drawn(first->token, *first->plan));
    OUGHT(!review.pending(0));
    OUGHT(review.pending(1));

    std::optional<twa::ui::Redraw> second = review.redraw();

    OUGHT(second.has_value());
    SAME(second->changes.size(), std::size_t{1});
    SAME(second->changes.front().item, std::size_t{1});

    review.undrawn(second->token);

    OUGHT(review.settled());
    OUGHT(!review.redraw().has_value());
}

// A computation that failed leaves its item with a plan older than what its row decides: nothing of
// it is carried out, nor counted, its tick cannot go on again, and its row and pane say why; the
// next change of the item asks again, and once computed it is as any other.
TRIAL("Review: an item whose computation failed is not carried out until it is computed anew") {
    Review review{tidying({item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful)})};

    Decision first;
    first.follows = film("Heat", 1995, "949");

    review.decide(0, first);

    std::optional<twa::ui::Redraw> wanted = review.redraw();

    OUGHT(wanted.has_value());

    if (!wanted) return;

    review.undrawn(wanted->token);

    OUGHT(review.settled());
    OUGHT(review.unplanned(0));
    OUGHT(review.ticked(0));
    SAME(review.ticked_many(), std::size_t{0});
    OUGHT(review.chosen(false, std::nullopt).placements.empty());
    SAME(twa::ui::refusal_said(Refusal::unplanned), std::string{"Its plan could not be computed: Enter decides it again."});

    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    SAME(review.tick(0), Refusal::unplanned);
    OUGHT(!review.ticked(0));

    Decision made;
    made.follows = film("Gorączka", 1995, "949");

    review.decide(0, made);

    OUGHT(review.pending(0));
    OUGHT(!review.unplanned(0));

    echoed(review);

    OUGHT(!review.unplanned(0));
    SAME(review.ticked_many(), std::size_t{1});
    SAME(review.chosen(false, std::nullopt).placements.size(), std::size_t{1});
}

// The first line of the pane says where a guess came from when the person approved it, by Space
// or by Keep the guess, and "entered by hand" only for what the person typed. A dropped item the
// library already holds at its place says so on its row, and Space can still approve it.
TRIAL("Review: a guess approved says where it came from, and a dropped film already there says so") {
    Placement heat = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);

    Review review{tidying({heat})};

    Decision kept;
    kept.follows = handmade(heat.recognition->identity);

    review.decide(0, kept);

    SAME(twa::ui::about_of(review, 0), std::string{"Heat (1995) · recognized from the file name, approved"});

    Identity typed = heat.recognition->identity;

    typed.title = "Gorączka";

    Decision entered;
    entered.follows = handmade(typed);

    review.decide(0, entered);

    SAME(twa::ui::about_of(review, 0), std::string{"Gorączka (1995) — entered by hand"});

    Placement there = item("/pobrane/Heat.1995.mkv", "Heat", 1995, "", Standing::doubtful);

    there.to = pathed("Heat (1995)");
    there.present = true;

    Plan dropping = tidying({there});

    dropping.cause = Cause::drop;

    Review dropped{dropping};

    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    OUGHT(twa::ui::item_row(dropped, 0, skin, 0)[4].text.find("already there: Heat (1995)") != std::string::npos);
    SAME(dropped.refusal(0), Refusal::none);
}

// The plan to carry out: every ticked item, as certain; an item the person decided about ends with
// its approval at the place it goes to; an approved item that only moves carries no new approval; a
// tidy item unticked carries only its approval taken back; an item without a print is carried out
// without an approval, since there is nothing to keep it under.
TRIAL("Review: the plan to carry out, with approvals where the person decided") {
    Placement decided = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);

    decided.candidates = {ranked_as(film("Heat", 1995, "949"), 0.97)};
    decided.chosen = 0;

    Placement moving = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);

    moving.approval = following(film("Alien", 1979, "348"));

    Placement lying = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    lying.approval = Approval{Approval::Way::stays};

    Placement printless = item("Rejs.avi", "Rejs", 1970, "Rejs (1970)/Rejs (1970).avi", Standing::doubtful);

    printless.print.reset();

    Review review{tidying({decided, moving, lying, printless})};

    (void)review.tick(0);
    (void)review.tick(2);
    (void)review.tick(3);

    echoed(review);

    const Plan carried = review.chosen(false, std::nullopt);

    SAME(carried.placements.size(), std::size_t{4});

    for (const Placement& one : carried.placements) SAME(one.standing, Standing::certain);

    const auto* approved = std::get_if<Approved>(&carried.placements[0].steps.back());

    OUGHT(approved != nullptr);
    SAME(approved->print, std::string{"4-Heat.1995.mkv"});
    SAME(approved->at, pathed("Heat (1995)/Heat (1995).mkv"));
    SAME(approved->after, std::optional{following(film("Heat", 1995, "949"))});

    OUGHT(std::holds_alternative<Moved>(carried.placements[1].steps.back()));

    const auto* taken = std::get_if<Approved>(&carried.placements[2].steps.back());

    OUGHT(taken != nullptr);
    SAME(taken->after, std::optional{Approval{Approval::Way::revoked}});

    OUGHT(std::none_of(carried.placements[3].steps.begin(), carried.placements[3].steps.end(),
                       [](const Step& one) { return std::holds_alternative<Approved>(one); }));
}

// A dropped item made of several files pointed at one by one says so on its row: how many files,
// before the first, and the season when its episodes share one, with how many episodes. A folder
// dropped in, and a single file, go by their own names.
TRIAL("Review: a dropped item of several files says how many on its row, and the season they share") {
    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    Identity show;
    show.kind = Kind::series;
    show.title = "1670";
    show.years.from = 2023;

    const auto episode = [&show](const std::string& from, int season, int number) {
        Identity seasoned;
        seasoned.kind = Kind::season;
        seasoned.number = season;
        seasoned.parent = std::make_shared<const Identity>(show);

        Identity made;
        made.kind = Kind::episode;
        made.number = number;
        made.parent = std::make_shared<const Identity>(std::move(seasoned));

        return Part{.from = pathed(from), .identity = std::move(made)};
    };

    const auto series = [&show](const std::string& from, std::vector<Part> parts) {
        Placement made;
        made.from = pathed(from);
        made.recognition = Recognition{};
        made.recognition->identity = show;
        made.recognition->evidence = {Evidence::name};
        made.standing = Standing::doubtful;
        made.parts = std::move(parts);

        return made;
    };

    Plan plan = tidying({series("/pobrane/1670 S02E05.mkv", {episode("/pobrane/1670 S02E05.mkv", 2, 5), episode("/pobrane/1670 S02E06.mkv", 2, 6)}),
                         series("/pobrane/1670 S02E07.mkv", {episode("/pobrane/1670 S02E07.mkv", 2, 7), episode("/pobrane/1670 S03E01.mkv", 3, 1)}),
                         series("/pobrane/Sezon 2", {episode("/pobrane/Sezon 2/a.mkv", 2, 1), episode("/pobrane/Sezon 2/b.mkv", 2, 2)}),
                         series("/pobrane/1670 S02E08.mkv", {episode("/pobrane/1670 S02E08.mkv", 2, 8)})});

    plan.cause = Cause::drop;

    const Review review{plan};

    const auto cells = [&review, &skin](std::size_t item) { return twa::ui::item_row(review, item, skin, 0); };

    OUGHT(cells(0)[3].text.starts_with("2 files: "));
    OUGHT(cells(0)[4].text.starts_with("1670 (2023) · season 2 · 2 episodes"));
    OUGHT(cells(1)[3].text.starts_with("2 files: "));
    OUGHT(cells(1)[4].text.starts_with("1670 (2023) · 2 episodes"));
    OUGHT(!cells(2)[3].text.starts_with("2 files"));
    OUGHT(cells(2)[4].text.find("2 episodes") == std::string::npos);
    OUGHT(!cells(3)[3].text.starts_with("1 file"));

    OUGHT(twa::ui::assembled(plan, plan.placements[0]) && twa::ui::assembled(plan, plan.placements[1]));
    OUGHT(!twa::ui::assembled(plan, plan.placements[2]) && !twa::ui::assembled(plan, plan.placements[3]));

    plan.cause = Cause::tidy;

    OUGHT(!twa::ui::assembled(plan, plan.placements[0]));
}

// Where an item goes, as the pane says it: a new NFO goes unsaid, since every item going to its
// place gets one; an NFO already there that gets filled in is named, and a series counts them.
TRIAL("Review: the pane leaves a new NFO unsaid and names one that gets filled in") {
    Placement fresh = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain);

    fresh.approval = following(film("Heat", 1995, "949"));
    fresh.steps.push_back(Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true});

    Placement kept = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);

    kept.approval = following(film("Alien", 1979, "348"));
    kept.steps.push_back(Wrote{pathed("Alien (1979)/Alien (1979).nfo"), false});

    Identity show;
    show.kind = Kind::series;
    show.title = "1670";

    Placement series = item("1670", "1670", 2023, "1670 (2023)", Standing::certain);

    series.recognition->identity = show;
    series.approval = following(film("Heat", 1995, "949"));

    for (const int number : {1, 2, 3}) {
        Identity season;
        season.kind = Kind::season;
        season.number = 1;
        season.parent = std::make_shared<const Identity>(show);

        Identity episode;
        episode.kind = Kind::episode;
        episode.number = number;
        episode.parent = std::make_shared<const Identity>(std::move(season));

        series.parts.push_back(Part{.from = pathed("1670/S01E0" + std::to_string(number) + ".mkv"), .identity = std::move(episode)});
        series.steps.push_back(Wrote{pathed("1670 (2023)/Season 01/1670 S01E0" + std::to_string(number) + ".nfo"), number != 1});
    }

    const Review review{tidying({fresh, kept, series})};

    OUGHT(twa::ui::fate_of(review, 0).find("NFO") == std::string::npos);
    OUGHT(twa::ui::fate_of(review, 1).find("NFO gets filled in: Alien (1979).nfo") != std::string::npos);
    OUGHT(twa::ui::fate_of(review, 2).find("NFO filled in: 1") != std::string::npos);
    OUGHT(twa::ui::fate_of(review, 2).find("new") == std::string::npos);

    // The files under an unfolded item leave the new NFO out as well, when tidying up and dropping
    // in; a history, which says what was done, keeps it.
    const auto files = [](const Placement& one, Cause cause, bool written) {
        std::string made;

        for (const talcite::ui::DiffRow& row : twa::ui::rowed(one, cause, written))
            made += (row.left ? row.left->text : std::string{}) + " > " + (row.right ? row.right->text : std::string{}) + " | ";

        return made;
    };

    OUGHT(files(fresh, Cause::tidy, false).find(".nfo") == std::string::npos);
    OUGHT(files(fresh, Cause::tidy, true).find("Heat (1995).nfo") != std::string::npos);
    OUGHT(files(kept, Cause::tidy, false).find(".nfo") == std::string::npos);

    Placement brought = item("/pobrane/Heat.1995.mkv", "Heat", 1995, "", Standing::certain);

    brought.to = pathed("Heat (1995)");
    brought.steps = {Brought{pathed("/pobrane/Heat.1995.mkv"), pathed("Heat (1995)/Heat (1995).mkv")}, Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}};

    OUGHT(files(brought, Cause::drop, false).find(".nfo") == std::string::npos);
    OUGHT(files(brought, Cause::drop, true).find("Heat (1995).nfo") != std::string::npos);
    OUGHT(files(brought, Cause::drop, false).find("Heat (1995).mkv") != std::string::npos);

    Plan dropping = tidying({brought});

    dropping.cause = Cause::drop;

    const Review dropped{dropping};

    SAME(twa::ui::files_of(dropped, 0).size(), std::size_t{1});

    // The history window says what was done, the new NFO among it: of a tidy-up and of a drop.
    const auto recorded = [](Cause cause, std::vector<Step> steps) {
        Entry entry;
        entry.cause = cause;
        entry.steps = std::move(steps);
        entry.starts.push_back(0);

        std::string made;

        for (const talcite::ui::DiffRow& row : twa::ui::Recorded{entry}.files(0)) made += (row.right ? row.right->text : std::string{}) + " | ";

        return made;
    };

    OUGHT(recorded(Cause::tidy, {Moved{pathed("Heat.1995.mkv"), pathed("Heat (1995)/Heat (1995).mkv")}, Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}})
              .find("Heat (1995).nfo") != std::string::npos);
    OUGHT(recorded(Cause::drop, {Brought{pathed("/pobrane/Heat.1995.mkv"), pathed("Heat (1995)/Heat (1995).mkv")}, Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}})
              .find("Heat (1995).nfo") != std::string::npos);
}

// A folder of the library meets what lies in it and what holds it, whole names compared, and the
// whole library meets everything. Tidying up a folder, only its items count as certain or waiting,
// and only they go when the certain ones go by themselves, with the clashes at places in it.
TRIAL("Plan: a folder meets what lies in it and what holds it; only its items count and go alone") {
    OUGHT(meets(pathed("Kolekcja/Heat.mkv"), pathed("Kolekcja")));
    OUGHT(meets(pathed("Seriale"), pathed("Seriale/1670 (2023)/Season 02")));
    OUGHT(meets(pathed("Kolekcja"), pathed("Kolekcja")));
    OUGHT(meets(pathed("Heat.mkv"), stdfs::path{}));
    OUGHT(!meets(pathed("Kolekcja 2/Heat.mkv"), pathed("Kolekcja")));
    OUGHT(!meets(pathed("Seriale/Friends (1994)"), pathed("Seriale/1670 (2023)")));

    Placement sure = item("Kolekcja/Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain);
    Placement elsewhere = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);
    Placement holder = item("Kolekcja", "Kolekcja", std::nullopt, "", Standing::tidy);
    Placement doubt = item("Kolekcja/Ronin.mkv", "Ronin", 1998, "Ronin (1998)/Ronin (1998).mkv", Standing::doubtful);
    Placement other = item("Lalka.mkv", "Lalka", 1968, "Lalka (1968)/Lalka (1968).mkv", Standing::unknown);

    Plan plan = tidying({sure, elsewhere, holder, doubt, other});

    plan.clashes = {Clash{pathed("Kolekcja/Ronin (1998)"), {pathed("Kolekcja/Ronin.mkv")}}, Clash{pathed("Lalka (1968)"), {pathed("Lalka.mkv")}}};

    SAME(certain(plan), std::size_t{2});
    SAME(undecided(plan), std::size_t{2});

    plan.scope = pathed("Kolekcja");

    SAME(certain(plan), std::size_t{1});
    SAME(undecided(plan), std::size_t{1});

    const Plan going = narrowed(plan);

    SAME(going.placements.size(), std::size_t{3});
    SAME(going.placements[0].from, pathed("Kolekcja/Heat.1995.mkv"));
    SAME(going.placements[1].from, pathed("Kolekcja"));
    SAME(going.placements[2].from, pathed("Kolekcja/Ronin.mkv"));
    SAME(going.clashes.size(), std::size_t{1});
    SAME(going.clashes.front().at, pathed("Kolekcja/Ronin (1998)"));
    SAME(going.scope, pathed("Kolekcja"));

    plan.scope.clear();

    SAME(narrowed(plan).placements.size(), std::size_t{5});
}

// Tidying up a folder (`Plan::scope`): the review starts narrowed to it. In view is what lies in
// the folder, what holds it (a series around its season), and another version coming to the same
// place with one of those, leader or follower, since the two go only together; the rest of the
// library is out of view, uncounted and not carried out, ticked or not, nor is a tidy item outside
// taken back. Widened, everything is in view and counts; narrowed again, the same as before. A plan
// without a folder is never narrowed.
TRIAL("Review: narrowed to a folder, only what meets it is in view, counted and carried out") {
    Placement inside = item("Kolekcja/Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain);

    inside.approval = following(film("Heat", 1995, "949"));

    Placement outside = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);

    outside.approval = following(film("Alien", 1979, "348"));

    Placement holder = item("Kolekcja", "Kolekcja", std::nullopt, "", Standing::tidy);

    holder.approval = Approval{Approval::Way::stays};

    Placement away = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    away.approval = Approval{Approval::Way::stays};

    Placement waiting = item("Kolekcja/Ronin.mkv", "Ronin", 1998, "Ronin (1998)/Ronin (1998).mkv", Standing::doubtful);
    Placement elsewhere = item("Lalka.mkv", "Lalka", 1968, "Lalka (1968)/Lalka (1968).mkv", Standing::doubtful);

    // Two versions of Solaris coming to the same place: the leader lies outside, the follower in
    // the folder.
    Placement leader = item("Solaris.2160p.mkv", "Solaris", 1972, "Solaris (1972)/Solaris (1972).mkv", Standing::certain);

    leader.approval = following(film("Solaris", 1972, "593"));

    Placement follower = item("Kolekcja/Solaris.720p.mkv", "Solaris", 1972, "Solaris (1972)/Solaris (1972) - 720p.mkv", Standing::certain);

    follower.approval = following(film("Solaris", 1972, "593"));
    follower.rival = pathed("Solaris (1972)/Solaris (1972).mkv");
    follower.coming = Coming{leader.from, pathed("Solaris (1972)/Solaris (1972).mkv")};

    // Two versions of Stalker the other way round: the leader in the folder, the follower outside.
    Placement first = item("Kolekcja/Stalker.2160p.mkv", "Stalker", 1979, "Stalker (1979)/Stalker (1979).mkv", Standing::certain);

    first.approval = following(film("Stalker", 1979, "1398"));

    Placement second = item("Stalker.720p.mkv", "Stalker", 1979, "Stalker (1979)/Stalker (1979) - 720p.mkv", Standing::certain);

    second.approval = following(film("Stalker", 1979, "1398"));
    second.rival = pathed("Stalker (1979)/Stalker (1979).mkv");
    second.coming = Coming{first.from, pathed("Stalker (1979)/Stalker (1979).mkv")};

    Plan plan = tidying({inside, outside, holder, away, waiting, elsewhere, leader, follower, first, second});

    plan.scope = pathed("Kolekcja/Heat.1995.mkv").parent_path();

    Review review{plan};

    OUGHT(review.narrowed());
    OUGHT(review.within(0) && !review.within(1) && review.within(2) && !review.within(3));
    OUGHT(review.within(4) && !review.within(5) && review.within(6) && review.within(7));
    OUGHT(review.within(8) && review.within(9));
    OUGHT(review.items(Section::move) == std::vector<std::size_t>{0, 6, 7, 8, 9});
    OUGHT(review.items(Section::tidy) == std::vector<std::size_t>{2});
    OUGHT(review.items(Section::approve) == std::vector<std::size_t>{4});
    SAME(review.waiting(), std::size_t{1});
    SAME(review.ticked_many(), std::size_t{3});

    // The tidy item in view, unticked, counts as its approval taken back.
    (void)review.tick(2);

    SAME(review.ticked_many(), std::size_t{4});

    review.narrow(false);

    OUGHT(!review.narrowed());
    OUGHT(review.within(1) && review.within(3) && review.within(5));
    OUGHT(review.items(Section::move) == std::vector<std::size_t>{0, 1, 6, 7, 8, 9});
    OUGHT(review.items(Section::tidy) == std::vector<std::size_t>{2, 3});
    SAME(review.waiting(), std::size_t{2});
    SAME(review.ticked_many(), std::size_t{5});

    // Unticked while in view, the tidy item outside is not taken back once out of view again.
    (void)review.tick(3);

    SAME(review.ticked_many(), std::size_t{6});

    review.narrow(true);

    OUGHT(review.narrowed());
    OUGHT(review.items(Section::tidy) == std::vector<std::size_t>{2});
    SAME(review.ticked_many(), std::size_t{4});

    const Plan carried = review.chosen(false, std::nullopt);

    std::vector<stdfs::path> went;

    for (const Placement& one : carried.placements) went.push_back(one.from);

    std::sort(went.begin(), went.end());

    OUGHT(went == std::vector<stdfs::path>{pathed("Kolekcja"), pathed("Kolekcja/Heat.1995.mkv"),
                                           pathed("Kolekcja/Stalker.2160p.mkv"), pathed("Solaris.2160p.mkv")});

    // Widened, the window over the plan drawn anew stays wide; a plan without a folder knows no
    // narrowing.
    review.narrow(false);

    OUGHT(review.resumed().widened);

    Review again{plan};

    OUGHT(!again.resumed().widened);

    again.resume(review.resumed());

    OUGHT(!again.narrowed());

    plan.scope.clear();

    Review whole{plan};

    OUGHT(!whole.narrowed());
    OUGHT(!whole.resumed().widened);
    SAME(whole.ticked_many(), std::size_t{4});
}

// Dropping in works as tidying does: what waits for approval starts unticked and stays outside, and
// a tick approves what its row shows, so the item goes to its place; taking the tick off takes that
// approval back. Neither another version of a film the library has without an answer nor a copy of
// one can be ticked. Only the decision window brings an item in as it is (`brought`): a decision
// of its own, which takes the place of the one before and asks the pool for the plan with the
// item brought (`Change::brought`); like any decision of the window it stays when the tick goes,
// and Space ticks it again. A clash it runs into takes the tick off, not the decision. Only when
// dropping.
TRIAL("Review: dropping in, Space approves what the row shows, and as it is comes only from a decision") {
    Placement lands = item("/pobrane/Heat.1995.mkv", "Heat", 1995, "Filmy/Heat.1995.mkv", Standing::doubtful);
    Placement rival = item("/pobrane/Alien.mkv", "Alien", 1979, "Filmy/Alien.mkv", Standing::doubtful);
    Placement twin = item("/pobrane/Ran.mkv", "Ran", 1985, "", Standing::tidy);
    Placement taken = item("/pobrane/Lalka.mkv", "Lalka", 1968, "Filmy/Lalka.mkv", Standing::clashing);
    Placement plain = item("/pobrane/Rejs.avi", "Rejs", 1970, "Filmy/Rejs.avi", Standing::doubtful);

    rival.rival = pathed("Alien (1979)/Alien (1979).mkv");
    twin.twin = pathed("Ran (1985)/Ran (1985).mkv");
    twin.steps.clear();

    Plan dropping = tidying({lands, rival, twin, taken, plain});

    dropping.cause = Cause::drop;

    Review review{dropping};

    for (std::size_t at = 0; at < 5; ++at) {
        SAME(review.section(at), Section::approve);
        OUGHT(!review.ticked(at));
    }

    SAME(review.waiting(), std::size_t{5});
    SAME(review.tick(1), Refusal::version);
    SAME(review.tick(2), Refusal::nothing);
    SAME(review.tick(3), Refusal::taken);

    SAME(review.tick(0), Refusal::none);
    OUGHT(review.ticked(0));
    OUGHT(review.decision(0).has_value() && review.decision(0)->spaced && review.decision(0)->follows.has_value());
    OUGHT(review.pending(0));

    if (review.decision(0) && review.decision(0)->follows) SAME(review.decision(0)->follows->card.identity.title, std::string{"Heat"});

    echoed(review);

    // Brought in as it is: the approval goes, and the plan is asked for the item brought.
    SAME(review.brought(0), Refusal::none);
    OUGHT(review.ticked(0));
    OUGHT(review.decision(0).has_value() && review.decision(0)->brought && !review.decision(0)->follows);
    OUGHT(review.pending(0));
    SAME(review.proposal(0), std::optional{lands.recognition->identity});

    std::optional<twa::ui::Redraw> wanted = review.redraw();

    OUGHT(wanted.has_value() && wanted->changes.size() == 1 && wanted->changes.front().brought && !wanted->changes.front().approval);

    if (wanted) OUGHT(review.drawn(wanted->token, *wanted->plan));

    // Its tick goes and comes back as for any decision of the window.
    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    OUGHT(review.decision(0).has_value() && review.decision(0)->brought);
    OUGHT(!review.pending(0));

    SAME(review.tick(0), Refusal::none);
    OUGHT(review.ticked(0));
    OUGHT(review.decision(0).has_value() && review.decision(0)->brought);

    // A thing nothing is known about can only come in as it is, and Space ticks it again then.
    plain.recognition.reset();

    Plan unknown = tidying({plain});

    unknown.cause = Cause::drop;

    Review nameless{unknown};

    SAME(nameless.tick(0), Refusal::nothing);
    SAME(nameless.brought(0), Refusal::none);
    OUGHT(nameless.ticked(0));

    echoed(nameless);

    SAME(nameless.tick(0), Refusal::none);
    OUGHT(!nameless.ticked(0));
    SAME(nameless.tick(0), Refusal::none);
    OUGHT(nameless.ticked(0));

    // A clash the item runs into once brought takes the tick off, not the decision.
    SAME(review.brought(3), Refusal::none);
    OUGHT(review.ticked(3));

    wanted = review.redraw();

    OUGHT(wanted.has_value());

    if (wanted) {
        Plan made = *wanted->plan;

        made.placements[3].standing = Standing::clashing;

        OUGHT(review.drawn(wanted->token, std::move(made)));
    }

    OUGHT(!review.ticked(3));
    OUGHT(review.decision(3).has_value() && review.decision(3)->brought);
    SAME(review.tick(3), Refusal::taken);

    SAME(review.brought(2), Refusal::nothing);
    OUGHT(!review.ticked(2));

    Review tidy{tidying({lands})};

    SAME(tidy.brought(0), Refusal::nothing);
    OUGHT(!tidy.ticked(0));
}

// An item proposing the candidate, which decides: the plan follows it, as after an answer.
Placement proposing(Placement made, const Candidate& one, double score) {
    made.candidates = {ranked_as(one, score)};
    made.chosen = 0;

    return made;
}

// Dropping in, what the sources recognize with high confidence is ticked as Space would tick it
// (`assured`), approving what its row shows: a candidate the plan proposes, its row saying high
// confidence. At once when nothing is asked about the item, else once its answer is in and its row
// computed, and when the asking is given up. Never an item the person ticked, unticked or decided
// about, never one a tick could not go on (a clash, another version without an answer), never a
// guess from the name or an item that waits for a choice, and never when tidying. An item ticked so
// and unticked by the person stays so.
TRIAL("Review: dropping in, what is recognized with high confidence is ticked, never against the person") {
    const Candidate heat = film("Heat", 1995, "949");

    Placement sure = proposing(item("/pobrane/Heat.1995.mkv", "Heat", 1995, "Filmy/Heat.1995.mkv", Standing::doubtful), heat, 0.97);
    Placement guess = item("/pobrane/Rejs.1970.avi", "Rejs", 1970, "Filmy/Rejs.avi", Standing::doubtful);
    Placement rival = proposing(item("/pobrane/Alien.mkv", "Alien", 1979, "Filmy/Alien.mkv", Standing::doubtful),
                                film("Alien", 1979, "348"), 0.97);
    Placement taken = proposing(item("/pobrane/Lalka.mkv", "Lalka", 1968, "Filmy/Lalka.mkv", Standing::clashing),
                                film("Lalka", 1968, "77"), 0.97);
    Placement asked = item("/pobrane/Ran.mkv", "Ran", 1985, "Filmy/Ran.mkv", Standing::doubtful);
    Placement quiet = item("/pobrane/Seksmisja.avi", "Seksmisja", 1983, "Filmy/Seksmisja.avi", Standing::doubtful);
    Placement aborted = proposing(item("/pobrane/Vabank.avi", "Vabank", 1981, "Filmy/Vabank.avi", Standing::doubtful),
                                  film("Vabank", 1981, "5"), 0.97);
    Placement choice = item("/pobrane/Pan.Tadeusz.avi", "Pan Tadeusz", std::nullopt, "Filmy/Pan.Tadeusz.avi", Standing::doubtful);

    rival.rival = pathed("Alien (1979)/Alien (1979).mkv");
    choice.candidates = {ranked_as(film("Pan Tadeusz", 1999, "1"), 0.9), ranked_as(film("Pan Tadeusz", 1928, "2"), 0.9)};

    Plan dropping = tidying({sure, guess, rival, taken, asked, quiet, aborted, choice});

    dropping.cause = Cause::drop;

    Review review{dropping};

    // The window asks the sources about two items first; the review alone ticks nothing yet.
    review.asked(4, 1, Identity{});
    review.asked(6, 1, Identity{});

    for (std::size_t at = 0; at < 8; ++at) OUGHT(!review.ticked(at));

    // The person speaks about the quiet item before the sources say anything of it: ticked, then
    // unticked again.
    SAME(review.tick(5), Refusal::none);
    SAME(review.tick(5), Refusal::none);
    OUGHT(!review.ticked(5));

    SAME(review.assured(), std::size_t{1});
    OUGHT(review.ticked(0));
    OUGHT(review.decision(0).has_value() && review.decision(0)->spaced && review.decision(0)->follows.has_value());
    OUGHT(review.pending(0));

    if (review.decision(0) && review.decision(0)->follows) SAME(review.decision(0)->follows->id, std::string{"949"});

    for (const std::size_t at : {1, 2, 3, 4, 5, 6, 7}) OUGHT(!review.ticked(at));

    SAME(review.refusal(2), Refusal::version);
    SAME(review.refusal(3), Refusal::taken);

    // The answer about Ran decides: ticked once its row is computed, not before.
    Answer ran;
    ran.from = pathed("/pobrane/Ran.mkv");
    ran.candidates = {ranked_as(film("Ran", 1985, "11645"), 0.98)};

    OUGHT(review.answered(ran, 1));
    SAME(review.assured(), std::size_t{0});
    OUGHT(!review.ticked(4));

    // The plan now proposes a sure candidate for the quiet item too; the person's word about it
    // stands.
    std::optional<twa::ui::Redraw> wanted = review.redraw();

    OUGHT(wanted.has_value());

    if (wanted) {
        Plan made = *wanted->plan;

        for (const Change& one : wanted->changes) {
            made.placements[one.item].candidates = one.candidates;
            made.placements[one.item].chosen = one.chosen;
        }

        made.placements[5] = proposing(made.placements[5], film("Seksmisja", 1983, "8"), 0.97);

        OUGHT(review.drawn(wanted->token, std::move(made)));
    }

    OUGHT(review.ticked(4));
    OUGHT(review.decision(4).has_value() && review.decision(4)->spaced);
    OUGHT(!review.ticked(5));

    // Giving up the asking of Vabank, whose plan already proposes a sure candidate, ticks it.
    SAME(review.aborted(1), (std::vector<std::size_t>{6}));
    OUGHT(review.ticked(6));

    // Unticked by the person, an item ticked so stays unticked through every computation.
    echoed(review);

    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    OUGHT(!review.decision(0).has_value());

    echoed(review);

    SAME(review.assured(), std::size_t{0});
    OUGHT(!review.ticked(0));
    OUGHT(!review.ticked(1));
    OUGHT(!review.ticked(7));

    // Space refused on an item being computed says nothing about it: once computed, a sure item is
    // still ticked by the window.
    Review busy{dropping};

    SAME(busy.tick(5), Refusal::none);
    SAME(busy.tick(5), Refusal::none);

    echoed(busy);

    busy.asked(7, 1, Identity{});

    Answer tadeusz;
    tadeusz.from = pathed("/pobrane/Pan.Tadeusz.avi");
    tadeusz.candidates = {ranked_as(film("Pan Tadeusz", 1999, "1"), 0.98)};

    OUGHT(busy.answered(tadeusz, 1));
    OUGHT(busy.pending(7));
    SAME(busy.tick(7), Refusal::busy);

    std::optional<twa::ui::Redraw> later = busy.redraw();

    OUGHT(later.has_value());

    if (later) {
        Plan made = *later->plan;

        for (const Change& one : later->changes) {
            made.placements[one.item].candidates = one.candidates;
            made.placements[one.item].chosen = one.chosen;
        }

        OUGHT(busy.drawn(later->token, std::move(made)));
    }

    OUGHT(busy.ticked(7));

    // Tidying ticks nothing by itself, however sure.
    Review tidy{tidying({sure})};

    SAME(tidy.assured(), std::size_t{0});
    OUGHT(!tidy.ticked(0));
}

// The mark of a row follows its tick: what is ticked and settled is certain when it moves and in
// order when it does not, the same unticked waits, since it then stays as it lies; while the pool
// computes an item, its mark says so. A dropped item waiting unticked shows its verdict, the same
// brought in as it is is certain, and a dropped copy of a film the library holds is in order, since
// nothing comes.
TRIAL("Review: the mark of a row follows its tick, and a dropped copy is in order") {
    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    const auto marked = [&skin](const Review& review, std::size_t item) { return twa::ui::item_row(review, item, skin, 0)[2].role; };

    Placement guessed = item("Rejs.avi", "Rejs", 1970, "Rejs (1970)/Rejs (1970).avi", Standing::doubtful);
    Placement moving = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain);
    Placement lying = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    moving.approval = following(film("Heat", 1995, "949"));
    lying.approval = following(film("Ran", 1985, "11645"));

    Review review{tidying({guessed, moving, lying})};

    SAME(marked(review, 0), std::string{"twa.state.doubtful"});
    SAME(marked(review, 1), std::string{"twa.state.certain"});
    SAME(marked(review, 2), std::string{"twa.state.tidy"});

    SAME(review.tick(0), Refusal::none);

    SAME(marked(review, 0), std::string{"twa.state.pending"});

    echoed(review);

    SAME(marked(review, 0), std::string{"twa.state.certain"});

    for (const std::size_t at : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
        if (review.pending(at)) echoed(review);

        SAME(review.tick(at), Refusal::none);

        echoed(review);

        SAME(marked(review, at), std::string{"twa.state.doubtful"});
    }

    Placement lands = item("/pobrane/Heat.1995.mkv", "Heat", 1995, "Filmy/Heat.1995.mkv", Standing::doubtful);
    Placement twin = item("/pobrane/Ran.mkv", "Ran", 1985, "", Standing::tidy);

    twin.twin = pathed("Ran (1985)/Ran (1985).mkv");
    twin.steps.clear();

    Plan dropping = tidying({lands, twin});

    dropping.cause = Cause::drop;

    Review dropped{dropping};

    SAME(marked(dropped, 0), std::string{"twa.state.doubtful"});
    SAME(marked(dropped, 1), std::string{"twa.state.tidy"});

    SAME(dropped.brought(0), Refusal::none);

    SAME(marked(dropped, 0), std::string{"twa.state.pending"});

    echoed(dropped);

    SAME(marked(dropped, 0), std::string{"twa.state.certain"});

    SAME(dropped.tick(0), Refusal::none);

    SAME(marked(dropped, 0), std::string{"twa.state.doubtful"});
}

// Skip on another version unticks the item and forgets the answer about it, so that the next tick
// asks again. The plan computed anew without an answer keeps none either (`drawn` puts the plain
// default back), so a Replace forgotten in the window cannot send the old file to the trash later.
TRIAL("Review: Skip forgets the answer about another version, in the window and in the plan") {
    Placement rival = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::doubtful);

    rival.rival = pathed("Alien (1979)/Alien.old.mkv");
    rival.approval = following(film("Alien", 1979, "348"));

    Review review{tidying({rival})};

    SAME(review.section(0), Section::move);
    OUGHT(!review.ticked(0));
    SAME(review.tick(0), Refusal::version);

    review.versioned(0, Rivalry::replace);

    OUGHT(review.ticked(0));
    OUGHT(review.rivalry(0) == std::optional{Rivalry::replace});

    echoed(review);

    review.skipped(0);

    OUGHT(!review.ticked(0));
    OUGHT(!review.rivalry(0).has_value());
    OUGHT(review.pending(0));

    echoed(review);

    SAME(review.tick(0), Refusal::version);

    const stdfs::path root = nooked("twa-przeglad-pominiecie");

    std::error_code why;

    stdfs::create_directories(root, why);

    std::ofstream{root / "Alien.1979.mkv"} << "film";

    Plan made = planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Xml{talcite::adapters::pugixml::codec()}).get();

    SAME(made.placements.size(), std::size_t{1});

    if (made.placements.size() != 1) return;

    made.placements.front().rivalry = Rivalry::replace;

    Change forgotten;
    forgotten.candidates = made.placements.front().candidates;
    forgotten.chosen = made.placements.front().chosen;

    Change answered = forgotten;
    answered.rivalry = Rivalry::replace;

    OUGHT(drawn(made, {forgotten}, Search{}, twa::codecs::json()).get().placements.front().rivalry == Rivalry::version);
    OUGHT(drawn(made, {answered}, Search{}, twa::codecs::json()).get().placements.front().rivalry == Rivalry::replace);
}

// The computation on the pool (`drawn`): an item that follows an approved candidate goes to that
// candidate's place, approved, and the clashes of the whole plan are settled anew; one that stays
// keeps its place, with no step at all.
TRIAL("Review: computed on the pool, a decision moves the item and settles the plan") {
    const stdfs::path root = nooked("twa-przeglad-liczenie");

    std::error_code why;

    stdfs::create_directories(root, why);

    std::ofstream{root / "solaris.mkv"} << "film";
    std::ofstream{root / "Lalka.mkv"} << "lalka";

    Plan made = planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Xml{talcite::adapters::pugixml::codec()}).get();

    Review review{made};

    const std::optional<std::size_t> solaris = review.item_of(pathed("solaris.mkv"));
    const std::optional<std::size_t> lalka = review.item_of(pathed("Lalka.mkv"));

    OUGHT(solaris.has_value());
    OUGHT(lalka.has_value());

    Decision chosen;
    chosen.follows = film("Solaris", 1972, "593");

    review.decide(*solaris, chosen);

    Decision stays;
    stays.stays = true;

    review.decide(*lalka, stays);

    std::optional<twa::ui::Redraw> wanted = review.redraw();

    OUGHT(wanted.has_value());

    Plan computed = drawn(wanted->plan, wanted->changes, Search{}, twa::codecs::json()).get();

    OUGHT(review.drawn(wanted->token, std::move(computed)));

    const Placement& one = review.plan().placements[*solaris];

    SAME(one.to, pathed("Solaris (1972)"));
    SAME(one.standing, Standing::certain);
    OUGHT(approved(one));

    const Placement& two = review.plan().placements[*lalka];

    OUGHT(two.steps.empty());
    SAME(two.standing, Standing::tidy);
    OUGHT(approved(two));
}

// An item approved and in place, decided anew in the window, is carried out as decided, with its new
// approval; unticked, it carries only its approval taken back, whatever was decided about it.
TRIAL("Review: a tidy item decided anew is carried out as decided, unticked it is taken back") {
    Placement lying = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    lying.approval = following(film("Ran", 1985, "11645"));

    Review review{tidying({lying})};

    OUGHT(review.ticked(0));
    SAME(review.ticked_many(), std::size_t{0});

    Decision other;
    other.follows = film("Ran", 1985, "999");

    review.decide(0, other);

    SAME(review.ticked_many(), std::size_t{1});

    echoed(review);

    Plan carried = review.chosen(false, std::nullopt);

    SAME(carried.placements.size(), std::size_t{1});

    const auto* anew = std::get_if<Approved>(&carried.placements.front().steps.back());

    OUGHT(anew != nullptr);
    OUGHT(anew != nullptr && anew->after == std::optional{following(film("Ran", 1985, "999"))});

    SAME(review.tick(0), Refusal::none);
    OUGHT(!review.ticked(0));
    SAME(review.ticked_many(), std::size_t{1});

    carried = review.chosen(false, std::nullopt);

    SAME(carried.placements.size(), std::size_t{1});

    const auto* taken = std::get_if<Approved>(&carried.placements.front().steps.back());

    OUGHT(taken != nullptr);
    OUGHT(taken != nullptr && taken->after == std::optional{Approval{Approval::Way::revoked}});
}

// A description by hand is an entry by hand with the whole card: it takes the place of the same
// entry without a description in the item's list, and it is the description of the NFO, since no
// source has one to give. A poster comes only for what is approved or decided: a drop brings an
// item it does not know as it is, without one. It comes when asked for (`pictured`, the options'
// metadata.pictures) and when the search has the source of the poster address to ask.
TRIAL("Review: a description by hand describes the NFO, a poster only for what is approved") {
    Placement guessed = item("Rejs.avi", "Rejs", 1970, "Rejs (1970)/Rejs (1970).avi", Standing::doubtful);

    const Candidate plain = handmade(guessed.recognition->identity);

    guessed.candidates = {ranked_as(plain, 1.0)};

    Review review{tidying({guessed})};

    Candidate full = plain;

    full.card.description.set(Trait::plot, Value{std::string{"Rejs statkiem po Wiśle."}});

    Decision described;
    described.follows = full;

    review.decide(0, described);

    echoed(review);

    SAME(review.plan().placements.front().candidates.size(), std::size_t{1});

    const Plan carried = review.chosen(false, std::nullopt);

    SAME(carried.placements.size(), std::size_t{1});
    OUGHT(carried.placements.front().described.has_value());
    SAME(carried.placements.front().described, std::optional{full.card});

    Candidate pictured = film("Heat", 1995, "949");

    pictured.poster = "https://obrazy.test/heat.jpg";

    Placement lands = item("/pobrane/Heat.1995.mkv", "Heat", 1995, "Filmy/Heat.1995.mkv", Standing::doubtful);

    lands.candidates = {ranked_as(pictured, 0.97)};
    lands.chosen = 0;

    Plan dropping = tidying({lands});

    dropping.cause = Cause::drop;

    Review dropped{dropping};

    OUGHT(!dropped.ticked(0));
    OUGHT(dropped.chosen(true, atrapa()).placements.empty());

    SAME(dropped.brought(0), Refusal::none);

    echoed(dropped);

    OUGHT(!dropped.chosen(true, atrapa()).placements.front().pictured);

    Decision approving;
    approving.follows = pictured;

    dropped.decide(0, approving);

    echoed(dropped);

    OUGHT(dropped.chosen(true, atrapa()).placements.front().pictured);
    OUGHT(!dropped.chosen(false, atrapa()).placements.front().pictured);

    // The poster address is the fake source's: a search without it has nobody to ask.
    OUGHT(!dropped.chosen(true, Search{}).placements.front().pictured);
}

// A clash cannot be carried out, so it is never ticked: not an approved item whose place is taken
// when the plan comes, nor one that the plan computed anew turns into a clash. A single question
// given up leaves its item unasked, but only in the turn it was asked in.
TRIAL("Review: a clash is never ticked, and a question given up leaves its item unasked") {
    Placement moving = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::clashing);

    moving.approval = following(film("Alien", 1979, "348"));

    Placement guessed = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);

    Review review{tidying({moving, guessed})};

    SAME(review.section(0), Section::move);
    OUGHT(!review.ticked(0));

    SAME(review.tick(1), Refusal::none);
    OUGHT(review.ticked(1));

    std::optional<twa::ui::Redraw> wanted = review.redraw();

    OUGHT(wanted.has_value());

    if (!wanted) return;

    Plan made = *wanted->plan;

    made.placements[1].standing = Standing::clashing;

    OUGHT(review.drawn(wanted->token, std::move(made)));
    OUGHT(!review.ticked(1));

    review.asked(1, 7, guessed.recognition->identity);

    OUGHT(!review.abandoned(1, 6));
    OUGHT(review.abandoned(1, 7));
    SAME(review.asking(1), twa::ui::Asking::aborted);
    OUGHT(!review.abandoned(1, 7));
}
