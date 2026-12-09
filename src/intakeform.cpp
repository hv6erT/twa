#include "intakeform.hpp"

#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "forms.hpp"
#include "said.hpp"
#include "seeking.hpp"

// The window of what comes into a library (`Intake`): the items in groups at the left, the one
// under the cursor in detail at the right (`ItemPane`), how many go in and what stays behind at the
// foot.
namespace twa {

namespace {

// The library at `root` by its name, or its path when it has none.
std::string library_name(const tal::Path& root) { return root.name().empty() ? root.text() : std::string{root.name()}; }

}

// The sign of the item `item` of `intake` where it stands (`Intake::bound`): ⠸ while it waits to be
// known (`Intake::waiting`), ✔ coming in, or in its place under review, ⇄ meeting what is there, ?
// to be decided, ✗ blocked, ↷ of the other library, – junk or a file on its own; under review, to be
// put right: → out of its place, ! for anything else.
std::string bound_sign(const Intake& intake, std::size_t item) {
    const Intake::Item& one = intake.items()[item];

    if (intake.waiting(item)) return "⠸";

    switch (intake.bound(item)) {
        case Bound::coming:
            if (one.flaws.empty()) return "✔";

            return std::find(one.flaws.begin(), one.flaws.end(), Flaw::misplaced) != one.flaws.end() ? "→" : "!";
        case Bound::clash: return "⇄";
        case Bound::deciding: return "?";
        case Bound::fine:
            if (one.kept == Kept::none) return "✔";

            break;
        case Bound::out: break;
    }

    return one.kept == Kept::blocked ? "✗" : one.kept == Kept::kind ? "↷" : "–";
}

// The lines of the list: a group, or an item (its box, its sign, its name).
class IntakeForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the lines there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        if (made == rows_) return;

        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The window of the entries `intake` weighs, in the class "intake", titled with the library they go
// into. Under the title where they come from and whether they are copied or moved, and while they
// are weighed, "⠸" and how far it got. At the left the items in groups (coming in, there already,
// to be decided, not going in; under review last those in their place, faint), each with its box
// (■ in, □ not, none for one that cannot go in or is in its place), its sign (`bound_sign`) and its
// name (crossed when it does not go in). At the right the item under
// the cursor (`ItemPane`). At the foot how many go in and how many files stay behind, "Cancel" and
// "Carry in N" (Ctrl+Enter), and the line of the keys where the focus is (`keyed`). Space turns the
// item in or out, Enter (as Ctrl+F) or Tab goes to its search (`asked`), Esc there comes back, a
// result chosen names it (`chosen`), Alt+R asks for its name by hand in the pane (`name_offered`,
// `named`), PgUp and PgDn scroll the pane; the window closes as "Carry in" starts (`Intake::run`).
IntakeForm::IntakeForm(std::shared_ptr<Intake> intake)
    : Form(intake->reviewing() ? said::review::title(library_name(intake->root())) : said::intake::title(library_name(intake->root()))), intake_(std::move(intake)), rows_(std::make_shared<Rows>()) {
    add_class("intake");

    tal::Row& top = body().children().add<tal::Row>(2);

    from_ = &top.children().add<tal::Label>();
    busy_ = &top.children().add<tal::Label>();
    busy_->add_class("busy");
    busy_->elide = tal::Elide::end;
    busy_->share(tal::Share{1, 0});

    tal::Label& sieve = top.children().add<tal::Label>(said::intake::sieve());

    sieve.add_class("hint");
    (void)body().children().add<tal::Rule>();

    tal::Row& sides = body().children().add<tal::Row>(1);

    sides.share(tal::Share{1, 0});
    list_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{1, 20}}});
    list_->heading = false;
    list_->share(tal::Share{2, 28});
    (void)sides.children().add<tal::Rule>(tal::Axis::vertical);
    pane_ = &sides.children().add<ItemPane>(intake_);
    pane_->share(tal::Share{3, 36});
    (void)body().children().add<tal::Rule>();

    tal::Row& foot = body().children().add<tal::Row>(2);

    summary_ = &foot.children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    summary_->share(tal::Share{1, 10});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    go_ = std::make_shared<tal::Action>(said::intake::go("0"), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    (void)foot.children().add<tal::Button>(cancel_);
    foot.children().add<tal::Button>(go_).primary = true;

    keys_ = &body().children().add<tal::Label>();
    keys_->add_class("hint");
    keys_->elide = tal::Elide::end;

    for (const auto& [how, action] : pane_->settles()) bind(action);

    bind(go_);
    bind(cancel_);
    bind(manual_);
    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (intake_->running() || intake_->recognizing() || intake_->chosen() == 0) return;

        intake_->run();
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(pane_->on<PaneScrolled>([this](PaneScrolled&) { keyed(); }));
    heard_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current)) stepped(*list_->current);
    }));
    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (const std::optional<std::size_t> at = item()) asked(*at);
    }));
    heard_.add(list_->on<tal::Focused>([this](tal::Focused&) { keyed(); }));
    heard_.add(pane_->on<PaneFocused>([this](PaneFocused&) { keyed(); }));
    heard_.add(pane_->on<PaneLeft>([this](PaneLeft&) { list_->focus(); }));
    heard_.add(pane_->on<WorkChosen>([this](WorkChosen& what) { chosen(std::move(what.known), what.next); }));
    heard_.add(pane_->on<ReleaseChosen>([this](ReleaseChosen& what) { released(what.release, what.next); }));
    heard_.add(manual_->on<tal::Run>([this](tal::Run&) {
        const std::optional<std::size_t> at = item();

        if (at && intake_->items()[*at].kept == Kept::none) pane_->naming(name_offered(*at));
    }));
    heard_.add(pane_->on<NameGiven>([this](NameGiven& what) { named(what.text); }));
    heard_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const std::optional<std::size_t> at = item();
        const char32_t letter = what.key.letter();

        if (what.key == *tal::Key::from_string("Ctrl+F")) {
            what.take();

            if (at) asked(*at);

            return;
        }

        if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{}) {
            what.take();

            if (at && !pane_->pick(static_cast<std::size_t>(letter - U'1'))) intake_->pick(*at, static_cast<std::size_t>(letter - U'1'));

            return;
        }

        if (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown}) {
            what.take();
            pane_->paged(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);

            return;
        }

        if (what.key == tal::Key{tal::Code::tab} && pane_->sought()) {
            what.take();

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        if (at) intake_->toggle(*at);
    }));
    changed_ = intake_->on<IntakeChanged>([this](IntakeChanged&) { shown(); });
    shown();
}

// The item under the cursor, or none.
std::optional<std::size_t> IntakeForm::item() const {
    const std::size_t row = *list_->current;

    return row < items_of_.size() ? items_of_[row] : std::nullopt;
}

// The cursor on the item `item`.
void IntakeForm::point(std::size_t item) {
    const auto found = std::find(items_of_.begin(), items_of_.end(), std::optional<std::size_t>{item});

    if (found != items_of_.end()) list_->current = static_cast<std::size_t>(found - items_of_.begin());
}

// The item `item` under the cursor, the address or title `typed` searched for it at once in its
// pane (a link given in the card of the item), the focus there, not on the list as the window opens.
void IntakeForm::sought(std::size_t item, std::string typed) {
    standing_focus_ = tal::Hook{};
    point(item);
    pane_->sought(std::move(typed));
}

// Enter or Ctrl+F on the item `item`: the focus to the title (the album) of its search in the
// pane; for an item the pane does not seek (without a source, or the albums of an artist) its
// name is asked by hand in the pane (`ItemPane::naming`); nothing for one that does not go in.
void IntakeForm::asked(std::size_t item) {
    if (intake_->items()[item].kept != Kept::none || pane_->sought()) return;

    pane_->naming(name_offered(item));
}

// The name of the item `item` to start from by hand: what is typed in its search ("Title (Year)"),
// else what is known of it, of an album with its artist ("Artist - Album (Year)").
std::string IntakeForm::name_offered(std::size_t item) const {
    const Intake::Item& one = intake_->items()[item];

    if (const WorkSeeking* seeking = pane_->seeking()) return seeking->title() + (seeking->year().empty() ? std::string{} : " (" + seeking->year() + ")");

    if (one.known.name.title.empty()) return {};

    const bool artist = intake_->library().holding == Holding::music && !one.known.artist.empty() && one.known.artist != various_artists;

    return (artist ? one.known.artist + " - " : std::string{}) + titled_of(one.known.name);
}

// The name `text` typed by hand for the item under the cursor: it goes in under it (`Intake::name`),
// marked as named by hand, the pane back to its search and the focus to the list; or the pane says
// what a name wants.
void IntakeForm::named(const std::string& text) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    if (!intake_->name(*at, text)) {
        pane_->name_refused(intake_->library().holding == Holding::music ? said::search::manual_unparsed_music() : said::search::manual_unparsed());

        return;
    }

    (void)pane_->named_back();
    list_->focus();
}

// The item under the cursor named as `made` (a result chosen in its pane): a series chosen for a
// file whose name does not say its episode, while files of the batch are such, pairs them with its
// episodes in the pane (`ItemPane::paired`), the focus going there; anything else names the item
// (`Intake::identify`), and with `next` the cursor goes to the next item still to be decided, the
// focus to its search.
void IntakeForm::chosen(Recognized made, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    if (made.form() == twa::Form::series && !made.name.numbered() && made.consulted && made.consulted->best() != nullptr && !intake_->unnumbered(*at).empty()) {
        pane_->paired(std::move(made));

        return;
    }

    intake_->identify(*at, std::move(made));

    if (next) onward(*at);
}

// The item under the cursor named by the release `release` (chosen in its pane): an album names
// its folder and its tracks by it (`Intake::release_chosen`), or the pane says why it cannot; a
// track alone is named "Artist - Album (Year)" (`Intake::name`). With `next` the cursor goes on as
// for a work (`onward`).
void IntakeForm::released(const AlbumRelease& release, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    if (intake_->items()[*at].foldered) {
        std::string why = intake_->release_chosen(*at, release);

        if (!why.empty()) {
            pane_->refused(std::move(why));

            return;
        }
    } else {
        const std::optional<int> year = release.first_year ? release.first_year : release.year;

        (void)intake_->name(*at, release.artist + " - " + release.title + (year ? " (" + std::to_string(*year) + ")" : std::string{}), false);
    }

    if (next) onward(*at);
}

// The cursor to the next item after `item` still to be decided, the focus to its search.
void IntakeForm::onward(std::size_t item) {
    if (const std::optional<std::size_t> later = intake_->next_open(item)) {
        point(*later);
        (void)pane_->sought();
    }
}

// The focus goes to the list once the window is shown.
void IntakeForm::focused() { standing_focus_ = twa::standing(*this, *list_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size IntakeForm::measure(tal::Limits room) const {
    const int wide = std::max(80, room.most.wide * 9 / 10);
    const int high = std::max(20, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// The list, the foot and the detail as the intake stands: the items by group in their order, the
// cursor staying on the item it was on.
void IntakeForm::shown() {
    const Intake& intake = *intake_;
    const std::optional<std::size_t> was = item();
    const std::string from = intake.from().name().empty() ? intake.from().text() : std::string{intake.from().name()};
    std::vector<std::vector<tal::Entry>> made;
    std::vector<std::optional<std::size_t>> items;

    for (const Bound group : {Bound::coming, Bound::clash, Bound::deciding, Bound::out, Bound::fine}) {
        bool headed = false;

        for (std::size_t at = 0; at < intake.items().size(); ++at) {
            if (intake.bound(at) != group) continue;

            if (group == Bound::fine && (intake.items()[at].container || intake.items()[at].kept != Kept::none)) continue;

            if (!headed) {
                std::string named;

                switch (group) {
                    case Bound::coming: named = intake.reviewing() ? said::review::fix() : said::intake::coming(); break;
                    case Bound::clash: named = said::intake::clashing(); break;
                    case Bound::deciding: named = said::intake::deciding(); break;
                    case Bound::out: named = said::intake::out(); break;
                    case Bound::fine: named = said::review::fine(); break;
                }

                made.push_back({tal::Entry{"── " + named + " ──", "group", {}, tal::Elide::end, true}});
                items.push_back(std::nullopt);
                headed = true;
            }

            const Intake::Item& one = intake.items()[at];
            const std::string sign = bound_sign(intake, at);
            const std::string sign_part = sign == "⠸" ? "busy" : sign == "!" ? "clash" : sign == "→" ? "decide" : group == Bound::coming || group == Bound::fine ? "ok" : group == Bound::clash ? "clash" : group == Bound::deciding ? "decide" : one.kept == Kept::blocked ? "bad" : "out";
            const std::string named_as = named_of(one, false);
            const bool placed = group == Bound::fine;
            const bool boxed = !placed && (one.kept == Kept::none || (intake.reviewing() && !one.flaws.empty()));
            const std::string faint = placed ? "out" : one.chosen ? std::string{} : "off";

            made.push_back({tal::Entry{!boxed ? " " : one.chosen ? "■" : "□", {}, {}, tal::Elide::none, false},
                            tal::Entry{sign, sign_part, {}, tal::Elide::none, false},
                            tal::Entry{named_as, {}, faint.empty() ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, named_as.size(), faint, {}}}, tal::Elide::end, false}});
            items.push_back(at);
        }
    }

    items_of_ = std::move(items);
    rows_->set(std::move(made));

    if (was) point(*was);
    else if (*list_->current < items_of_.size() && !items_of_[*list_->current] && *list_->current + 1 < items_of_.size()) list_->current = *list_->current + 1;

    if (intake.reviewing()) {
        from_->text = intake.surveying() ? said::review::surveying(std::to_string(intake.reviewed())) : said::review::deviating(std::to_string(intake.deviating()), std::to_string(intake.reviewed()));
        summary_->text = said::review::summary(std::to_string(intake.chosen()), std::to_string(intake.trashed()), std::to_string(intake.added()));
        go_->text(said::review::go(std::to_string(intake.chosen())));
    } else {
        from_->text = intake.kind() == Operation::Kind::move ? said::intake::from_moving(intake.from().text()) : said::intake::from_copying(intake.from().text());
        summary_->text = intake.kind() == Operation::Kind::move ? said::intake::summary_moving(std::to_string(intake.chosen()), std::to_string(intake.discarded()), from, std::to_string(intake.left()), std::to_string(intake.added()))
                                                                : said::intake::summary(std::to_string(intake.chosen()), from, std::to_string(intake.junk()), std::to_string(intake.blocked()), std::to_string(intake.added()));
        go_->text(said::intake::go(std::to_string(intake.chosen())));
    }

    std::size_t waiting = 0;

    for (std::size_t at = 0; at < intake.items().size(); ++at) waiting += intake.waiting(at) ? 1U : 0U;

    const std::size_t all = intake.items().size();

    if (!intake.recognizing()) busy_->text = std::string{};
    else if (waiting == 0 || all == 0) busy_->text = "⠸ " + said::incoming::recognizing();
    else busy_->text = said::intake::recognizing_of(std::to_string(all - waiting + 1), std::to_string(all));

    go_->enable(!intake.recognizing() && intake.chosen() > 0);
    detailed();
}

// The cursor came to the line `row`: past a group, to the item after it (before it, when it came
// up), and the item in detail.
void IntakeForm::stepped(std::size_t row) {
    const bool up = row < last_row_;

    last_row_ = row;

    if (row < items_of_.size() && !items_of_[row]) {
        if (up && row > 0) list_->current = row - 1;
        else if (row + 1 < items_of_.size()) list_->current = row + 1;

        return;
    }

    detailed();
}


// The item under the cursor in the pane, and the keys it takes.
void IntakeForm::detailed() {
    pane_->shown(item());
    keyed();
}

// The line of the keys where the focus is. In the name by hand: Enter that sets it, Esc back to the
// results (to the items without a search). In the fields of the search: Enter that searches,
// Ctrl+F the kind (not of an album), Tab onward, Alt+R by hand. In the results (the releases): the
// cursor, Enter that chooses, Ctrl+Enter that chooses and goes on, a digit, Tab and Alt+R. In the
// episodes: the cursor, ← →, Alt+← →, digits, Space, Alt+N. In the list of the items, as the item
// under the cursor takes them: the cursor, Enter that searches and Space that turns it in or out
// (for one that can go in), a digit that picks a result (when the pane lists them), the letters of
// a clash, PgUp and PgDn while the pane scrolls, Ctrl+Enter and Esc.
void IntakeForm::keyed() {
    const Intake& intake = *intake_;
    const std::optional<std::size_t> at = item();
    const Intake::Item* one = at ? &intake.items()[*at] : nullptr;
    const ItemPane::Part part = pane_->focused();
    std::vector<std::string> parts;

    if (part == ItemPane::Part::manual) {
        parts = {said::intake::keys_name()};
    } else if (part == ItemPane::Part::seek) {
        parts = {said::intake::keys_seek(), said::intake::keys_tab(), said::intake::keys_manual()};

        if (pane_->album() == nullptr) parts.insert(parts.begin() + 1, said::intake::keys_kind());
    } else if (part == ItemPane::Part::episodes) {
        parts = {said::intake::keys_file(), said::intake::keys_step(), said::intake::keys_season(), said::intake::keys_digits(), said::intake::keys_skip(), said::intake::keys_numbered()};
    } else if (part == ItemPane::Part::results) {
        parts = {pane_->album() != nullptr ? said::intake::keys_release() : said::intake::keys_result(), said::intake::keys_choose(), said::intake::keys_choose_next(), said::intake::keys_pick(), said::intake::keys_tab(), said::intake::keys_manual()};
    } else {
        parts.push_back(said::intake::keys_items());

        if (one != nullptr && one->kept == Kept::none) parts.push_back(said::intake::keys_search());

        if (one != nullptr && (one->kept == Kept::none || (intake.reviewing() && !one->flaws.empty()))) parts.push_back(said::intake::keys_toggle());

        if (pane_->picking()) parts.push_back(said::intake::keys_pick());

        if (std::any_of(pane_->settles().begin(), pane_->settles().end(), [](const auto& settle) { return settle.second->enabled(); })) {
            std::string letters;

            for (const auto& [how, action] : pane_->settles()) {
                if (!action->enabled()) continue;

                if (!letters.empty()) letters += "/";

                letters += action->text().substr(0, action->text().find(' '));
            }

            parts.push_back(said::intake::keys_clash(letters));
        }
    }

    if (part == ItemPane::Part::other && pane_->scrolls()) parts.push_back(said::intake::keys_page());

    if (part == ItemPane::Part::other) {
        parts.push_back(intake.reviewing() ? said::review::keys_go() : said::intake::keys_go());
        parts.push_back(said::intake::keys_close());
    } else if (part == ItemPane::Part::manual && (pane_->seeking() != nullptr || pane_->album() != nullptr)) {
        parts.push_back(said::intake::keys_return());
    } else {
        parts.push_back(said::intake::keys_back());
    }

    std::string made;

    for (const std::string& piece : parts) made += (made.empty() ? "" : " · ") + piece;

    keys_->text = made;
}

}
