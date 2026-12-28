#include "folder.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <string_view>
#include <utility>

#include "tal/archive.hpp"
#include "tal/layout.hpp"
#include "tal/menu.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "archiving.hpp"
#include "carried.hpp"
#include "folderparts.hpp"
#include "folderrows.hpp"
#include "options.hpp"
#include "renameline.hpp"
#include "said.hpp"
#include "spinner.hpp"
#include "synctext.hpp"

namespace twa {

using namespace std::chrono_literals;

namespace {

// How often the view of this computer reads the volumes again.
constexpr auto measuring = 2s;

// A column that takes the focus, so that the keys come to the view of a notice without answers.
class Notice : public tal::Column {
public:
    Notice() : tal::Column(1) { set_focusable(true); }
};

// Takes the children of `one` out of it, kept alive in what comes back: one of them may be
// telling an event that led here, so they go only at the next change.
std::vector<std::shared_ptr<tal::Node>> emptied(tal::Node& one) {
    std::vector<std::shared_ptr<tal::Node>> made;

    while (!one.children().empty()) made.push_back(one.children().remove(*one.children().begin()));

    return made;
}

// The width of the line of a packing under which its second button says "Password…" alone.
constexpr int lock_wide = 72;

// The place of the format of `one` among those it may be packed in.
std::size_t format_at(const Packing& one) {
    return static_cast<std::size_t>(std::find(one.formats.begin(), one.formats.end(), one.format) - one.formats.begin());
}

// The signs of the switches of the filter's options: a mask, an expression, case, marks,
// inverted, folders stay, in depth, conditions.
constexpr std::array<std::string_view, 8> signs{"*?", ".*", "Aa", "ąa", "!", "▤", "⤓", "⋯"};

// Which switches give up their place in a narrow card, the highest first (`tal::Share::yields`):
// that folders stay, then inverted, marks, the conditions and the depth, then the ways of matching
// and case. Their keys work all the same.
constexpr std::array<int, 8> yielding{1, 1, 1, 3, 4, 5, 2, 2};

// The width of a card under which what becomes of an entry sent is said in a word.
constexpr int narrow_below = 44;

// The width of a card under which the filter's conditions take a row each.
constexpr int conditions_whole = 72;

}

// A view of a folder card, in the class "folder-view": a table of its rows over a row of state, the
// path of the folder (`Crumbs`) at its left and how many entries there are at its right; what the
// card says of the network in place of the table (`show_notice`), where Esc gives up a share being
// connected to or one that failed. The cursor and the marks are the card's, so every view of the
// card shows the same; the table moving its cursor moves the card's. Enter or a double click on a
// folder (or "..") goes there; a click on a column's title sorts by it, again the other way (not in
// this computer, whose columns are those of volumes); letters typed within a second of each other
// move the cursor to the next name starting with them. A read that takes over 150 ms shows a
// spinner and the button "Stop" in the row of state, and a read that fails the trouble there.
FolderView::FolderView(std::shared_ptr<FolderCard> card)
    : View(card), stopping_(std::make_shared<tal::Action>(said::folder::stop())), restoring_(std::make_shared<tal::Action>(said::folder::restore())),
      emptying_(std::make_shared<tal::Action>(said::folder::empty_trash())), unpacking_(std::make_shared<tal::Action>(said::archive::unpack())) {
    add_class("folder-view");

    column_ = &children().add<tal::Column>();
    column_->set_share(tal::Share{1, 0});
    banner_ = &column_->children().add<tal::Column>();
    banner_->add_class("banner");
    table_ = &column_->children().add<Grid>(*this);
    table_->set_share(tal::Share{1, 0});
    bar_ = &column_->children().add<tal::Row>(1);
    crumbs_ = &bar_->children().add<Crumbs>(*this);
    crumbs_->set_share(tal::Share{1, 0});
    ordered_ = &bar_->children().add<tal::Label>();
    ordered_->add_class("status");
    status_ = &bar_->children().add<tal::Label>();
    status_->elide = tal::Elide::end;
    status_->add_class("status");

    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        retired_ = Retired{};
        folder().set_narrow(area().size.wide < narrow_below);

        if (!refocus_) return;

        refocus_ = false;
        focus_in();
    }));

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::escape} || table_->editor() != nullptr) return;

        if (noticing_ && *noticing_ != Reaching::Stage::offline) {
            what.take();
            folder().give_up_reach();
        }
    }));

    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (folder().comparison() == nullptr) folder().pick(what.row);
    }));

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            if (folder().comparison() != nullptr && table_->focused()) take_comparing_key(what);
        },
        tal::Phase::capture));

    hooks_.add(table_->on<tal::Sorted>([this](tal::Sorted& what) {
        what.take();

        if (folder().computer()) return;

        const std::vector<Order> orders = folder().sortable();

        if (what.column >= orders.size()) return;

        const Order by = orders[what.column];
        const Sorting now = folder().sorting();

        folder().sort(Sorting{by, by == now.by && !now.down});
    }));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();
        const tal::Mods mods = what.key.mods();

        if (what.key == tal::Key{tal::Code::escape} && !folder().filter().empty()) {
            what.take();
            folder().filter(Filter{{}, folder().filter().how()});

            return;
        }

        if (letter == 0 || letter == U' ' || mods.ctrl || mods.alt) return;

        what.take();
        jump_to_typed(letter);
    }));

    hooks_.add(stopping_->on<tal::Run>([this](tal::Run&) { folder().stop(); }));
    hooks_.add(restoring_->on<tal::Run>([this](tal::Run&) { folder().restore_chosen(); }));
    hooks_.add(emptying_->on<tal::Run>([this](tal::Run&) { folder().ask_emptying(); }));
    hooks_.add(unpacking_->on<tal::Run>([this](tal::Run&) { folder().ask_unpacking(); }));

    hooks_.add(card->rows()->on<tal::Changes>([this](tal::Changes&) {
        if (tal::Document* in = document(); in != nullptr && in->carried() != nullptr) in->follow_shift();
    }));

    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) folder().set_cursor(*table_->current);
    }));

    hooks_.add(card->on<Retitled>([this](Retitled&) {
        if (line_ != nullptr) close_filter(true);
    }));
    hooks_.add(card->on<Moved>([this](Moved&) {
        sync_cursor();

        if ((folder().sending() || folder().renaming()) && folder().narrow()) show_count();
    }));
    hooks_.add(card->on<RenamingChanged>([this](RenamingChanged&) { sync_renaming(); }));
    hooks_.add(card->on<SendingChanged>([this](SendingChanged&) { sync_sending(); }));
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (folder().sending()) take_viewing_key(what);
        else if (folder().renaming()) take_renaming_key(what);
    }));
    hooks_.add(card->on<Remarked>([this](Remarked&) { sync_marks(); }));
    hooks_.add(card->on<Restated>([this](Restated&) { show_state(); }));
    hooks_.add(card->on<NamingBegun>([this](NamingBegun& what) { begin_naming(what); }));
    hooks_.add(card->on<NamingChanged>([this](NamingChanged&) { show_flaw(); }));
    hooks_.add(card->on<NamingEnded>([this](NamingEnded&) {
        typing_ = tal::Hook{};
        table_->unedit();
    }));
    hooks_.add(table_->on<tal::Entered>([this](tal::Entered& what) {
        what.take();
        folder().take_entered(what.text, what.left);
    }));
    hooks_.add(table_->on<tal::Abandoned>([this](tal::Abandoned& what) {
        what.take();
        folder().abandon();
    }));

    show_headings();
    sync_marks();
    sync_cursor();
    show_state();

    if (folder().sending()) sync_sending();
    else if (folder().renaming()) sync_renaming();
}

// The card began giving a name on the spot (`FolderCard::rename`, `make_folder`): its row's name
// is edited in the table, the column of names, as `what` says; each change of the text goes to the
// card (`FolderCard::take_typed`), Enter or the focus leaving to `FolderCard::take_entered`, Esc to
// `FolderCard::abandon`.
void FolderView::begin_naming(const NamingBegun& what) {
    const std::optional<Naming>& naming = folder().naming();

    if (!naming || naming->row >= table_->extent()) return;

    table_->edit(naming->row, signed_kinds() || folder().recognition() != nullptr ? 1 : 0, what.text, what.cursor, what.hint);

    tal::Field* field = table_->editor();

    if (field == nullptr) return;

    typing_ = field->on<tal::Changed>([this, field](tal::Changed& changed) {
        if (changed.of(field->text)) folder().take_typed(*field->text);
    });
}

// The field of the name in the look of a wrong one (class "wrong") while the card finds a flaw in
// it.
void FolderView::show_flaw() {
    tal::Field* field = table_->editor();
    const std::optional<Naming>& naming = folder().naming();

    if (field == nullptr) return;

    if (naming && !naming->flaw.empty()) field->add_class("wrong");
    else field->drop_class("wrong");
}

// The card shown.
FolderCard& FolderView::folder() const { return static_cast<FolderCard&>(card()); }

// A switch of the line of the filter shown as `sign`, in the class "switch": the sign between two
// spaces, a capsule lit by the sheet when on (class "on"). It takes no focus, which stays in the
// field; a click tells `Switched`.
FilterSwitch::FilterSwitch(std::string sign) : sign_(std::move(sign)) {
    set_classes({"switch"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        what.take();

        Switched made;

        notify(made);
    }));
}

// The sign between two spaces.
tal::Size FilterSwitch::measure(tal::Limits room) const {
    (void)room;

    return tal::Size{tal::text::width(sign_, rendering()) + 2, 1};
}

// The sign between two spaces, in its look.
void FilterSwitch::paint(tal::Canvas& onto) const { (void)onto.put({0, 0}, " " + sign_ + " ", look()); }

// Opens the line of the filter (class "filter") just over the row of state, or goes back to it: the
// sign "⌕", the field with the card's filter, how many entries it lets through of how many (class
// "count"; in depth, how many it found), and the switches of its options (`FilterSwitch`), lit when
// on: "*?" a mask, ".*" an expression, "Aa" case, "ąa" marks, "!" inverted, "▤" folders stay, "⤓"
// in depth (`FolderCard::filter`). The options are the card's filter's, or `how` when it has none.
// Each letter typed filters at once (`apply_filter`); the keys `keys` (in the order of the
// switches), or a click, switch an option; ↑ and ↓ move the cursor; Enter closes the line, the
// filter staying; Esc takes the filter away as well. In a narrow card the count, then switches
// (`yielding`) give up their place, never the field. A sending or a renaming by the line of the
// card ends. The focus goes to the field once it is laid out.
void FolderView::open_filter(Filtering how, FilterKeys keys) {
    keys_ = keys;

    if (folder().sending()) folder().end_sending();

    if (folder().renaming()) folder().end_renaming();

    if (line_ != nullptr) {
        field_->focus();

        return;
    }

    how_ = folder().filter().empty() ? how : folder().filter().how();
    line_ = &static_cast<tal::Row&>(column_->children().insert(before_bar(), std::make_shared<tal::Row>(1)));
    line_->add_class("filter");
    (void)line_->children().add<tal::Label>(said::filter::sign());
    field_ = &line_->children().add<tal::Field>(folder().filter().text());
    field_->set_share(tal::Share{1, 8});
    count_ = &line_->children().add<tal::Label>();
    count_->add_class("count");
    count_->set_share(tal::Share{0, 0, 6});
    switches_.clear();

    for (std::size_t which = 0; which < signs.size(); ++which) {
        FilterSwitch& made = line_->children().add<FilterSwitch>(std::string{signs[which]});

        made.set_share(tal::Share{0, 0, yielding[which]});
        switches_.push_back(&made);
        line_hooks_.add(made.on<Switched>([this, which](Switched&) { toggle_option(which); }));
    }

    line_hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) apply_filter();
    }));
    line_hooks_.add(field_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false)) field_->focus();
    }));
    line_hooks_.add(line_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_line_key(what); }));

    if (how_.conditioned) open_conditions();

    light_switches();
    show_count();
    focusing_ = true;
}

// A key in the line of the filter or of its conditions: Enter closes them, the filter staying, Esc
// takes the filter away as well; ↑ and ↓ move the cursor; Tab and Shift+Tab go round the fields
// of the filter and of its conditions; the keys of the switches switch their options.
void FolderView::take_line_key(tal::KeyEvent& what) {
    const tal::Mods mods = what.key.mods();
    const std::size_t many = folder().rows()->rows();

    if (what.key == tal::Key{tal::Code::enter} || what.key == tal::Key{tal::Code::escape}) {
        what.take();
        close_filter(what.key.code() == tal::Code::enter);

        return;
    }

    if (mods == tal::Mods{} && (what.key.code() == tal::Code::up || what.key.code() == tal::Code::down) && many != 0) {
        what.take();
        folder().set_cursor(what.key.code() == tal::Code::up ? (folder().cursor() == 0 ? 0 : folder().cursor() - 1) : std::min(folder().cursor() + 1, many - 1));

        return;
    }

    if (conditions_ != nullptr && what.key.code() == tal::Code::tab && (mods == tal::Mods{} || mods == tal::Mods{.shift = true})) {
        const std::array<tal::Field*, 6> round{field_, terms_[0], terms_[1], terms_[2], terms_[3], terms_[4]};
        const auto at = std::find_if(round.begin(), round.end(), [](const tal::Field* one) { return one->focused(); });
        const std::size_t now = at == round.end() ? 0 : static_cast<std::size_t>(at - round.begin());

        what.take();
        round[(now + (mods.shift ? round.size() - 1 : 1)) % round.size()]->focus();

        return;
    }

    for (std::size_t which = 0; which < keys_.size(); ++which)
        if (keys_[which] && tal::alike(*keys_[which], what.key)) {
            what.take();
            toggle_option(which);

            return;
        }
}

// Opens the line of the filter's conditions under its line, over the row of state (class "filter"):
// "Contains" with the field of the content, "Size" with its fields from and to, "Changed" with its
// fields from and to, each holding what the card's filter has; in a narrow card each condition has
// a row of its own. Each change filters at once (`apply_filter`); the keys are those of the line of
// the filter (`take_line_key`).
void FolderView::open_conditions() {
    if (conditions_ != nullptr || line_ == nullptr) return;

    const Conditions& had = folder().filter().conditions();
    const std::array<const std::string*, 5> texts{&had.content, &had.least, &had.most, &had.since, &had.until};
    const std::array<std::string, 5> before{said::filter::contains(), said::filter::sized(), "–", said::filter::changed(), "–"};

    conditions_ = &static_cast<tal::Column&>(column_->children().insert(before_bar(), std::make_shared<tal::Column>()));

    tal::Row* row = nullptr;
    const bool whole = area().size.wide >= conditions_whole;

    for (std::size_t which = 0; which < terms_.size(); ++which) {
        if (row == nullptr || (!whole && (which == 1 || which == 3))) {
            row = &conditions_->children().add<tal::Row>(1);
            row->add_class("filter");
        }

        (void)row->children().add<tal::Label>(before[which]);
        terms_[which] = &row->children().add<tal::Field>(*texts[which]);
        terms_[which]->set_share(which == 0 ? tal::Share{2, 8} : tal::Share{1, 6});

        tal::Field* field = terms_[which];

        line_hooks_.add(field->on<tal::Changed>([this, field](tal::Changed& what) {
            if (what.of(field->text)) apply_filter();
        }));
    }

    line_hooks_.add(conditions_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_line_key(what); }));
}

// Closes the line of the filter's conditions; the focus goes back to the filter's field when the
// line of the filter stays.
void FolderView::close_conditions() {
    if (conditions_ == nullptr) return;

    terms_ = {};
    (void)column_->children().remove(*std::exchange(conditions_, nullptr));

    if (field_ != nullptr) field_->focus();
}

// The conditions as the fields of their line give them; none while it is closed.
Conditions FolderView::conditions_given() const {
    if (conditions_ == nullptr) return {};

    return Conditions{*terms_[0]->text, *terms_[1]->text, *terms_[2]->text, *terms_[3]->text, *terms_[4]->text};
}

// The filter as the field, its conditions (`conditions_given`) and the options give it, for the
// card at once; an expression that does not compile, or a bound that cannot be read, turns its
// field red (class "wrong") and says why in the row of state, the card keeping the filter it had.
void FolderView::apply_filter() {
    Filter made{*field_->text, how_, conditions_given()};
    const Unreadable unread = made.unreadable();
    std::string why;

    field_->drop_class("wrong");

    for (tal::Field* one : terms_)
        if (one != nullptr) one->drop_class("wrong");

    if (const auto fault = made.fault()) {
        field_->add_class("wrong");
        why = fault_said(*fault);
    } else if (const auto content = made.content_fault(); content && terms_[0] != nullptr) {
        terms_[0]->add_class("wrong");
        why = fault_said(*content);
    } else if (unread != Unreadable::none && terms_[0] != nullptr) {
        terms_[static_cast<std::size_t>(unread)]->add_class("wrong");
        why = unread == Unreadable::least || unread == Unreadable::most ? said::filter::size_unread() : said::filter::date_unread();
    }

    if (!why.empty()) {
        status_->text = why;

        return;
    }

    folder().filter(std::move(made));
}

// Closes the line of the filter, the filter staying when `keep`, else taken away; the focus goes
// to the table.
void FolderView::close_filter(bool keep) {
    if (!keep) folder().filter(Filter{{}, how_});

    close_conditions();
    line_hooks_ = tal::Hooks{};
    switches_.clear();
    field_ = nullptr;
    count_ = nullptr;
    (void)column_->children().remove(*std::exchange(line_, nullptr));
    show_count();
    table_->focus();
}

// Switches the option `which` (as `signs` orders them): a mask and an expression each turn the
// other off, and both off is plain text. The filter follows at once.
void FolderView::toggle_option(std::size_t which) {
    switch (which) {
        case 0: how_.matching = how_.matching == Matching::mask ? Matching::text : Matching::mask; break;
        case 1: how_.matching = how_.matching == Matching::pattern ? Matching::text : Matching::pattern; break;
        case 2: how_.cased = !how_.cased; break;
        case 3: how_.unmarked = !how_.unmarked; break;
        case 4: how_.inverted = !how_.inverted; break;
        case 5: how_.folders = !how_.folders; break;
        case 6: how_.deep = !how_.deep; break;
        default:
            how_.conditioned = !how_.conditioned;

            if (how_.conditioned) open_conditions();
            else close_conditions();

            break;
    }

    light_switches();
    apply_filter();

    if (field_ != nullptr) field_->focus();
}

// The switches lit as the options are.
void FolderView::light_switches() {
    const std::array<bool, 8> on{how_.matching == Matching::mask, how_.matching == Matching::pattern, how_.cased, how_.unmarked, how_.inverted, how_.folders, how_.deep, how_.conditioned};

    for (std::size_t which = 0; which < switches_.size(); ++which) {
        if (on[which]) {
            switches_[which]->add_class("on");
        } else {
            switches_[which]->drop_class("on");
        }
    }
}

// The place in the column of the view just over the row of state, where the lines go.
std::size_t FolderView::before_bar() const {
    std::size_t at = 0;

    for (const tal::Node& one : column_->children()) {
        if (&one == bar_) return at;

        ++at;
    }

    return at;
}

// The line of the sending as the card's sending stands (`FolderCard::sending`): opened when it
// begins, closed when it ends, else shown anew (`show_sending`).
void FolderView::sync_sending() {
    if (!folder().sending()) {
        if (sending_ != nullptr) close_sending();

        return;
    }

    if (sending_ == nullptr) open_sending();

    show_sending();
}

// The line of the renaming as the card's renaming stands (`FolderCard::renaming`): opened in the
// place of the filter's when it begins, the filter's line hidden meanwhile, closed when it ends
// (the filter's back, or the focus on the table), else shown anew (`RenameLine::show`).
void FolderView::sync_renaming() {
    if (folder().renaming() && renaming_ == nullptr) {
        if (line_ != nullptr) {
            filter_hidden_ = true;
            close_filter(true);
        }

        renaming_ = &static_cast<RenameLine&>(column_->children().insert(before_bar(), std::make_shared<RenameLine>(std::static_pointer_cast<FolderCard>(folder().shared_from_this()), area().size.wide)));
        show_headings();
    } else if (folder().renaming()) {
        renaming_->show();
    } else if (renaming_ != nullptr) {
        retire({}, {column_->children().remove(*std::exchange(renaming_, nullptr))});
        table_->focus();

        if (std::exchange(filter_hidden_, false)) open_filter(how_, keys_);
    }

    show_count();
}

// A key among the rows while the card renames: Tab goes back to the line, Esc ends the renaming.
void FolderView::take_renaming_key(tal::KeyEvent& what) {
    if (what.key == tal::Key{tal::Code::tab}) {
        what.take();
        renaming_->mask().focus();
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        folder().end_renaming();
    }
}

// A key among the differences of the folders compared: Enter (Ctrl+Enter too) synchronizes them, or
// compares them again when that was stopped, the space bar turns where the difference under the
// cursor goes (`FolderCard::turn_course`), Tab goes to the line, and Esc stops the comparison under
// way, or ends it.
void FolderView::take_comparing_key(tal::KeyEvent& what) {
    const bool entered = what.key == tal::Key{tal::Code::enter} || what.key == tal::Key{tal::Code::enter, tal::Mods{.ctrl = true}};

    if (entered && folder().comparison()->stopped()) {
        what.take();
        folder().compare_again();
    } else if (entered) {
        what.take();
        folder().give_sending();
    } else if (what.key == tal::Key{U' '}) {
        what.take();
        folder().turn_course(folder().cursor());
    } else if (what.key == tal::Key{tal::Code::tab}) {
        what.take();
        target_->focus();
    } else if (what.key == tal::Key{tal::Code::escape} && folder().comparison()->going()) {
        what.take();
        folder().stop();
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        folder().end_sending();
    }
}

// Opens the line of the sending in the place of the filter's (class "filter" and "sending"), the
// filter's line hidden meanwhile: the sign of what is done (`sending_sign`), "to", the field of the
// target, "▾", which drops down the folders offered (`drop_offers`), the button that does it and
// the switch "⋯" of the row of options. A comparison of folders says what it compares with instead
// of "to". A packing has the name of the archive in the field and the choice of its format
// (`add_format`) instead of "to", "▾" and "⋯", and a second button, "Pack with a password…"
// (`FolderCard::ask_lock`). The field guesses the names of folders as they are typed, as the window
// of a copy did; what is typed goes to the card a moment later (`FolderCard::send_to`). The keys
// are the line's (`take_send_key`); the focus goes to the field once it is laid out.
void FolderView::open_sending() {
    const Sending& one = *folder().sending();

    if (line_ != nullptr) {
        filter_hidden_ = true;
        close_filter(true);
    }

    sending_ = &static_cast<tal::Row&>(column_->children().insert(before_bar(), std::make_shared<tal::Row>(1)));
    sending_->set_classes({"filter", "sending"});
    (void)sending_->children().add<tal::Label>(one.packing || one.what == Sent::compare ? sending_sign(one.what) : sending_sign(one.what) + " " + said::sending::to());
    target_ = &sending_->children().add<tal::Field>(line_text(one));
    target_->set_share(tal::Share{1, 8});
    target_->cursor = target_->text->size();

    if (one.packing) add_format(*one.packing);
    else add_drop();

    giving_ = std::make_shared<tal::Action>(sending_verb(one.what));
    sending_->children().add<tal::Button>(giving_).add_class("primary");

    if (one.packing) {
        locking_ = std::make_shared<tal::Action>(said::archive::lock());
        (void)sending_->children().add<tal::Button>(locking_);
        sending_hooks_.add(sending_->on<tal::Arranged>([this](tal::Arranged&) {
            const std::string said = sending_->area().size.wide < lock_wide ? said::archive::lock_narrow() : said::archive::lock();

            if (locking_->text() != said) locking_->set_text(said);
        }));
        sending_hooks_.add(locking_->on<tal::Run>([this](tal::Run&) { folder().ask_lock(); }));
    }

    if (!one.packing) {
        more_ = &sending_->children().add<FilterSwitch>(std::string{signs[7]});
        more_->set_share(tal::Share{0, 0, 1});
        sending_hooks_.add(more_->on<Switched>([this](Switched&) {
            if (folder().sending()) folder().open_sending_options(!folder().sending()->options);
        }));
    }

    sending_hooks_.add(giving_->on<tal::Run>([this](tal::Run&) { folder().give_sending(); }));
    sending_hooks_.add(target_->on<tal::Changed>([this](tal::Changed& what) {
        if (!what.of(target_->text) || !folder().sending() || *target_->text == line_text(*folder().sending())) return;

        if (folder().sending()->packing) folder().name_archive(*target_->text);
        else folder().send_to(*target_->text, true);
    }));
    sending_hooks_.add(target_->on<tal::Guessing>([this](tal::Guessing& what_typed) {
        const std::string& typed = what_typed.text;
        const std::size_t slash = typed.find_last_of("/\\");

        if (slash == std::string::npos) return;

        std::string parent = typed.substr(0, slash + 1);

        if (const std::optional<Sending>& one_sent = folder().sending(); one_sent && one_sent->packing) {
            parent = folder_typed(Packing{typed}, one_sent->home).text();

            if (parent.back() != '/' && parent.back() != '\\') parent += '/';
        }

        const std::string start = typed.substr(slash + 1);
        const auto names = folders_.find(parent);

        if (names == folders_.end()) {
            folders_[parent];
            lists_.run(list_folders(tal::Path{parent}));

            return;
        }

        for (const std::string& name : names->second)
            if (name.size() > start.size() && name.compare(0, start.size(), start) == 0) {
                what_typed.ahead = name.substr(start.size());

                return;
            }
    }));
    sending_hooks_.add(target_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false)) target_->focus();
    }));
    sending_hooks_.add(sending_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_send_key(what); }));

    focusing_ = true;
}

// Adds "▾" to the line of the sending: a click drops down the folders offered (`drop_offers`).
void FolderView::add_drop() {
    tal::Label& drop = sending_->children().add<tal::Label>("▾");

    drop.add_class("drop-mark");
    drop.set_share(tal::Share{0, 0, 2});
    sending_hooks_.add(drop.on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        what.take();
        drop_offers();
    }));
}

// Adds the choice of the format of `one` to the line of the sending, each format by its ending; the
// one chosen goes to the card (`FolderCard::choose_format`).
void FolderView::add_format(const Packing& one) {
    std::vector<std::string> endings;

    for (const tal::archive::Format format : one.formats) endings.emplace_back(format_ending(format));

    format_ = &sending_->children().add<tal::Select>(std::move(endings), format_at(one));
    sending_hooks_.add(format_->on<tal::Changed>([this](tal::Changed& what) {
        if (const std::optional<Sending>& sent = folder().sending(); what.of(format_->chosen) && sent && sent->packing && *format_->chosen < sent->packing->formats.size())
            folder().choose_format(sent->packing->formats[*format_->chosen]);
    }));
}

// Whether the focus is in the line of the sending or its options.
bool FolderView::typing_target() const {
    const std::vector<tal::Node*> stops = sending_stops();

    return std::any_of(stops.begin(), stops.end(), [](const tal::Node* one) { return one->focused(); });
}

// The field of the line of the sending and the choices beside it and in its options, in the order
// Tab goes through them.
std::vector<tal::Node*> FolderView::sending_stops() const {
    std::vector<tal::Node*> made{target_, format_, clashing_, direction_, likeness_, alike_};

    std::erase(made, nullptr);

    return made;
}

// Closes the line of the sending (and its options); the filter's line comes back when it was open,
// the focus going there, else to the table.
void FolderView::close_sending() {
    std::vector<std::shared_ptr<tal::Node>> gone;

    sending_hooks_ = tal::Hooks{};
    lists_.cancel();
    folders_.clear();

    if (sending_options_ != nullptr) gone.push_back(column_->children().remove(*std::exchange(sending_options_, nullptr)));

    gone.push_back(column_->children().remove(*std::exchange(sending_, nullptr)));
    std::vector<std::shared_ptr<tal::Action>> answers{std::exchange(giving_, nullptr)};

    if (locking_ != nullptr) answers.push_back(std::exchange(locking_, nullptr));

    retire(std::move(answers), std::move(gone));
    target_ = nullptr;
    more_ = nullptr;
    clashing_ = nullptr;
    format_ = nullptr;
    direction_ = nullptr;
    likeness_ = nullptr;
    alike_ = nullptr;
    compared_shown_ = false;
    table_->focus();

    if (std::exchange(filter_hidden_, false)) open_filter(how_, keys_);

    show_count();
}

// The line of the sending as the card's sending stands: the target it was given elsewhere (a pane
// pointed at, the window of the folders, the folder shown while the card shows the target) in the
// field, the button enabled unless something keeps the sending from going (`blocked`), the switch
// "⋯" lit with its row of options open: "When already there" and its choice (`Clashing`), which has
// the focus once it is laid out (← and → choose, the space bar drops the list down). While the card
// shows the target the focus is on the table, and back on the field after.
void FolderView::show_sending() {
    const Sending& one = *folder().sending();

    if (*target_->text != line_text(one)) {
        target_->text = line_text(one);
        target_->cursor = target_->text->size();
    }

    giving_->enable(folder().givable());

    if (locking_ != nullptr) locking_->enable(folder().givable() && lockable(one));

    if (one.packing && *format_->chosen != format_at(*one.packing)) format_->chosen = format_at(*one.packing);

    if (more_ != nullptr && one.options) more_->add_class("on");
    else if (more_ != nullptr) more_->drop_class("on");

    if (one.options && sending_options_ == nullptr) {
        sending_options_ = &static_cast<tal::Row&>(column_->children().insert(before_bar(), std::make_shared<tal::Row>(1)));
        sending_options_->set_classes({"filter", "sending"});

        if (one.what == Sent::compare) {
            add_comparing_options(one);
        } else {
            (void)sending_options_->children().add<tal::Label>(said::sending::clashing());
            clashing_ = &sending_options_->children().add<tal::Select>(clashing_said(), static_cast<std::size_t>(one.clashing));
            sending_hooks_.add(clashing_->on<tal::Changed>([this](tal::Changed& what) {
                if (what.of(clashing_->chosen)) folder().set_clashing(static_cast<Clashing>(*clashing_->chosen));
            }));
        }

        tal::Select* first = direction_ != nullptr ? direction_ : clashing_;

        sending_hooks_.add(first->on<tal::Arranged>([this, first](tal::Arranged&) {
            if (std::exchange(choosing_, false)) first->focus();
        }));
        sending_hooks_.add(sending_options_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_send_key(what); }));
        choosing_ = true;
    } else if (!one.options && sending_options_ != nullptr) {
        clashing_ = nullptr;
        direction_ = nullptr;
        likeness_ = nullptr;
        alike_ = nullptr;
        retire({}, {column_->children().remove(*std::exchange(sending_options_, nullptr))});

        if (folder().comparison() != nullptr) table_->focus();
        else target_->focus();
    }

    if (clashing_ != nullptr && *clashing_->chosen != static_cast<std::size_t>(one.clashing)) clashing_->chosen = static_cast<std::size_t>(one.clashing);

    if (one.what == Sent::compare) show_comparing();

    if (one.viewing) {
        filter_hidden_ = false;
        table_->focus();
    } else if (std::exchange(viewing_, false)) {
        target_->focus();
    }

    viewing_ = one.viewing;
    show_count();
}

// Adds to the row of options the choices of a comparison of folders: the direction, by what files
// of one size are compared, and whether what is alike shows. Where the row is too narrow for all of
// them, their labels give up their places first.
void FolderView::add_comparing_options(const Sending& one) {
    const auto choice = [this](std::string label, std::vector<std::string> options, std::size_t chosen) {
        sending_options_->children().add<tal::Label>(std::move(label)).set_share(tal::Share{0, 0, 2});

        return &sending_options_->children().add<tal::Select>(std::move(options), chosen);
    };

    direction_ = choice(said::syncing::direction(), directions_said(), static_cast<std::size_t>(one.direction));
    likeness_ = choice(said::syncing::likeness(), likenesses_said(), static_cast<std::size_t>(one.likeness));
    alike_ = choice(said::syncing::alike(), {said::syncing::hidden(), said::syncing::shown()}, one.alike ? 1 : 0);
    alike_->set_share(tal::Share{0, 0, 1});

    sending_hooks_.add(direction_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(direction_->chosen)) folder().set_direction(static_cast<Direction>(*direction_->chosen));
    }));
    sending_hooks_.add(likeness_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(likeness_->chosen)) folder().set_likeness(static_cast<Likeness>(*likeness_->chosen));
    }));
    sending_hooks_.add(alike_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(alike_->chosen)) folder().show_alike(*alike_->chosen == 1);
    }));
}

// Once the folder pointed at is compared, the focus goes to the differences, unless its path is
// still being typed.
void FolderView::show_comparing() {
    const bool compared = folder().comparison() != nullptr;

    if (compared && !compared_shown_ && !folder().sending()->typed) {
        focusing_ = false;
        table_->focus();
    }

    compared_shown_ = compared;
}

// A key in the line of the sending or of its options: Enter (Ctrl+Enter too) gives the sending, Esc
// ends it; in the field ↓ drops down the folders offered and Tab shows the target in the card
// (`FolderCard::view_target`), when it is a folder, or of a packing goes between the name and the
// format; Tab in the options goes back to the field, and Shift+Tab goes between them; Ctrl+↑ and
// Ctrl+↓ move the cursor; F3 asks for the window of the folders, and Alt+P of a packing for that of
// its password; the key of the options (as for the filter's conditions) opens or closes their row.
void FolderView::take_send_key(tal::KeyEvent& what) {
    const tal::Mods mods = what.key.mods();
    const tal::Code code = what.key.code();
    const std::size_t many = folder().rows()->rows();
    const std::optional<Sending>& one = folder().sending();

    if (!one) return;

    const std::vector<tal::Node*> stops = sending_stops();
    const auto stop = std::find_if(stops.begin(), stops.end(), [](const tal::Node* each) { return each->focused(); });

    if (one->what == Sent::compare && what.key == tal::Key{tal::Code::enter}) {
        what.take();

        if (folder().comparison() != nullptr) table_->focus();
        else folder().send_to(*target_->text);
    } else if (code == tal::Code::enter && (mods == tal::Mods{} || mods == tal::Mods{.ctrl = true})) {
        what.take();
        folder().give_sending();
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        folder().end_sending();
    } else if (what.key == tal::Key{tal::Code::down} && target_->focused()) {
        what.take();
        drop_offers();
    } else if (mods == tal::Mods{.ctrl = true} && (code == tal::Code::up || code == tal::Code::down) && many != 0) {
        what.take();
        folder().set_cursor(code == tal::Code::up ? (folder().cursor() == 0 ? 0 : folder().cursor() - 1) : std::min(folder().cursor() + 1, many - 1));
    } else if (one->what == Sent::compare && what.key == tal::Key{tal::Code::tab} && target_->focused()) {
        what.take();

        if (folder().comparison() != nullptr) table_->focus();
    } else if (one->what == Sent::compare && code == tal::Code::tab && stop != stops.end()) {
        what.take();

        const auto from = static_cast<std::size_t>(stop - stops.begin());

        stops[(from + (mods.shift ? stops.size() - 1 : 1)) % stops.size()]->focus();
    } else if (what.key == tal::Key{tal::Code::tab, tal::Mods{.shift = true}} || (what.key == tal::Key{tal::Code::tab} && !target_->focused())) {
        what.take();

        if (target_->focused() && format_ != nullptr) format_->focus();
        else if (target_->focused() && clashing_ != nullptr) clashing_->focus();
        else target_->focus();
    } else if (what.key == tal::Key{tal::Code::tab} && format_ != nullptr) {
        what.take();
        format_->focus();
    } else if (what.key == tal::Key{tal::Code::tab}) {
        what.take();
        folder().view_target(true);
    } else if (what.key == tal::Key{tal::Code::f3}) {
        what.take();
        folder().browse_target();
    } else if (locking_ != nullptr && what.key == tal::Key{U'p', tal::Mods{.alt = true}}) {
        what.take();
        folder().ask_lock();
    } else if (one->options_key && tal::alike(*one->options_key, what.key)) {
        what.take();
        folder().open_sending_options(!one->options);
    }
}

// A key among the rows while the card sends: Esc ends the sending; while the card shows its target,
// Tab goes back to the folder the sending began in and Ctrl+Enter gives the sending, Enter,
// Backspace and the arrows going about the target as in any folder, the target following; in the
// folder it began in, Tab goes back to the line.
void FolderView::take_viewing_key(tal::KeyEvent& what) {
    if (!folder().sending()->viewing && what.key == tal::Key{tal::Code::tab}) {
        what.take();
        target_->focus();
    } else if (what.key == tal::Key{tal::Code::tab}) {
        what.take();
        folder().view_target(false);
    } else if (what.key == tal::Key{tal::Code::enter, tal::Mods{.ctrl = true}}) {
        what.take();
        folder().give_sending();
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        folder().end_sending();
    }
}

// The list of the folders offered for the sending, under its field (`Sending::offered`, each
// after its mark): a choice sends there. Esc or a press outside closes it with the target as it
// was.
void FolderView::drop_offers() {
    if (target_ == nullptr || !folder().sending() || folder().sending()->offered.empty()) return;

    auto list = std::make_shared<tal::Window>(std::string{}, tal::Modal::yes);
    tal::Menu& menu = list->children().add<tal::Menu>();
    const std::weak_ptr<tal::Window> held = list;

    list->add_class("popup");
    list->add_class("offers");

    for (const Offer& one : folder().sending()->offered) {
        auto made = std::make_shared<tal::Action>(one.mark + "  " + one.path);
        const std::string path = one.path;

        menu.add(made);
        list->bind(made);
        sending_hooks_.add(made->on<tal::Run>([this, path, held](tal::Run&) {
            folder().send_to(path);

            if (const std::shared_ptr<tal::Window> open = held.lock()) open->close();

            if (target_ != nullptr) target_->focus();
        }));
    }

    drop_above(*target_, std::move(list), static_cast<int>(folder().sending()->offered.size()));
}

// Reads the names of the folders in `folder_read` for the guesses of the field of the target,
// which asks again once they are there; a folder that cannot be read has none.
tal::Task<void> FolderView::list_folders(tal::Path folder_read) {
    std::vector<std::string> names;

    try {
        tal::Task<std::vector<tal::fs::Entry>> listing = folder().files()->list(folder_read);
        const std::vector<tal::fs::Entry> all = co_await std::move(listing);

        for (const tal::fs::Entry& one : all)
            if (keep_folder_cards(one)) names.emplace_back(one.where.name());
    } catch (const tal::Trouble&) {
    }

    std::sort(names.begin(), names.end());

    std::string key = folder_read.text();

    if (!key.empty() && key.back() != '/' && key.back() != '\\') key += '/';

    for (auto& [parent, kept] : folders_)
        if (tal::Path{parent} == folder_read) kept = names;

    folders_[key] = std::move(names);

    if (target_ != nullptr) target_->text = std::string{*target_->text};
}

// The focus goes to the table, or to the first answer of a notice (to the notice, without one).
void FolderView::focus_in() {
    if (!noticing_) {
        table_->focus();

        return;
    }

    for (tal::Node& one : notice_->children())
        if (auto* row = dynamic_cast<tal::Row*>(&one); row != nullptr && !row->children().empty()) {
            (*row->children().begin()).focus();

            return;
        }

    notice_->focus();
}

// The table of the rows.
tal::Table& FolderView::table() const { return *table_; }

// Whether the table signs each entry's kind: in a plain folder, not in this computer or a library.
bool FolderView::signed_kinds() const { return folder().recognition() == nullptr; }

// The text of the row of state.
const std::string& FolderView::status() const { return *status_->text; }

// The row of the card under `screen`, a spot of the screen; none off the rows.
std::optional<std::size_t> FolderView::row_at(tal::Spot screen) const { return table_->row_at(screen); }

// Whether `screen`, a spot of the screen, lies on the titles of the columns of a folder that may
// choose its columns (not this computer, not a library of films).
bool FolderView::headed_at(tal::Spot screen) const {
    const std::optional<tal::Spot> here = table_->local(screen);

    if (!here || !*table_->heading || folder().computer() || folder().recognition() != nullptr) return false;

    return here->y == 0 && here->x >= 0 && here->x < table_->area().size.wide;
}

// Shows `row` lit as the folder entries carried over it would go into (green); none for no row.
void FolderView::aim(std::optional<std::size_t> row) { table_->aim(row); }

// The row lit as where carried entries would go, or none.
std::optional<std::size_t> FolderView::aimed() const { return table_->aimed(); }

// Which way the table moves under something carried at `screen`, a spot of the screen: down
// (true), up, or none (`Grid::leaning_at`).
std::optional<bool> FolderView::leaning_at(tal::Spot screen) const { return table_->leaning_at(screen); }

// Entries carried over the row of a folder (or "..") go into that folder
// (`FolderCard::destination`) when they may (`EntriesCarried::fit`) and the queue does not work on
// it (`FolderCard::encloses`); the row opens after a wait. Carried elsewhere over the view, they go
// into the folder it shows when that takes them (`FolderCard::takes`).
Welcome FolderView::welcome(const tal::Carried& load, tal::Spot screen) const {
    const auto* entries = dynamic_cast<const EntriesCarried*>(&load);

    if (entries == nullptr || entries->entries.empty()) return Welcome{};

    if (const std::optional<Landing> landed = landing(*entries, screen)) {
        if (!landed->fits) return Welcome{};

        Welcome made = welcome_into(landed->folder);

        made.row = landed->row;
        made.opens = true;

        return made;
    }

    return folder().takes(*entries) ? welcome_into(folder().folder()) : Welcome{};
}

// Entries dropped on the view go into the folder of the row they fell on, or the one shown.
void FolderView::receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) {
    const auto* entries = dynamic_cast<const EntriesCarried*>(&load);

    if (entries == nullptr) return;

    std::optional<Landing> landed = landing(*entries, screen);

    folder().deliver(*entries, landed ? std::move(landed->folder) : folder().folder(), screen, mods);
}

// The row of a folder (or "..") under `screen`, in a view of the same files as `load`, the folder
// it stands for and whether that takes the entries; none elsewhere.
std::optional<FolderView::Landing> FolderView::landing(const EntriesCarried& load, tal::Spot screen) const {
    if (folder().files().shared() != load.files.shared()) return std::nullopt;

    const std::optional<std::size_t> row = row_at(screen);
    std::optional<tal::Path> into = row ? folder().destination(*row) : std::nullopt;

    if (!into) return std::nullopt;

    const bool fits = load.fit(*into) && !folder().encloses(*into);

    return Landing{*row, std::move(*into), fits};
}

// Goes into the folder of `row`, over which entries waited to the end (`FolderCard::pick`).
void FolderView::open(std::size_t row) { folder().pick(row); }

// How much of the wait over the row aimed at has passed, 0 to 1 (`Grid::set_spring`).
void FolderView::set_spring(double done) { table_->set_spring(done); }

// The table, whose bar the pane draws.
tal::List* FolderView::scroller() const { return table_; }

// Where the rows of the table stand on the screen.
std::optional<tal::Area> FolderView::scrolled_rows() const { return table_->rows_area(); }

// The entries of `row` carried away with the mouse, as the card gives them; the card hears when
// the carrying ends (`FolderCard::tell_landed`).
void FolderView::lift(std::size_t row) {
    std::vector<tal::fs::Entry> chosen = folder().lift(row);

    if (chosen.empty()) return;

    table_->carry(std::make_shared<EntriesCarried>(folder().files(), std::move(chosen), std::static_pointer_cast<FolderCard>(folder().shared_from_this())));
}

// A letter typed: with the letters typed before it within a second, the start of a name the card
// puts the cursor on.
void FolderView::jump_to_typed(char32_t letter) {
    const tal::Document* in = document();
    const auto now = in != nullptr ? in->now() : std::chrono::steady_clock::time_point{};

    if (now - typed_at_ > 1s) typed_.clear();

    tal::text::append_utf8(typed_, letter);
    typed_at_ = now;
    folder().search(typed_);
}

// The table's cursor where the card's is.
void FolderView::sync_cursor() {
    if (*table_->current != folder().cursor()) table_->current = folder().cursor();
}

// The table's marks as the card's, and the row of state.
void FolderView::sync_marks() {
    table_->unmark();

    for (std::size_t row : folder().marks()) table_->mark(row, true);

    show_count();
}

// The read, the trouble and the order of the card shown: a read under way shows the spinner after
// 150 ms (once the view is in a document), one ended takes the spinner and the button away; in
// this computer the volumes are measured again every two seconds (`FolderCard::measure`); the
// titles of the columns show the order; what the card says of the network shows (`show_notice`).
void FolderView::show_state() {
    show_headings();
    show_order();
    show_notice();
    show_banner();
    crumbs_->set(folder().shown_folder());

    if (folder().working()) {
        if (!spinner_.waiting()) {
            spin_ = 0;

            if (tal::Document* in = document()) {
                spun_since_ = in->now();
                spinner_ = in->after(150ms, [this](tal::Timer& again) {
                    turn_spinner();
                    again.restart(100ms);
                });
            }
        }

        return;
    }

    spinner_ = tal::Timer{};

    if (!folder().computer()) {
        measuring_ = tal::Timer{};
    } else if (!measuring_.waiting()) {
        if (tal::Document* in = document()) {
            measuring_ = in->after(measuring, [this](tal::Timer& again) {
                folder().measure();
                again.restart(measuring);
            });
        }
    }

    if (stop_ != nullptr) {
        (void)bar_->children().remove(*stop_);
        stop_ = nullptr;
    }

    show_trash_buttons();
    show_unpack_button();

    if (!folder().trouble().empty()) {
        status_->text = folder().trouble();

        return;
    }

    show_count();
}

// What the card says of a share or a folder of the network, in place of the table (in the class
// "notice"): connecting, with what the system's window asks and that Esc gives it up; failed, with
// why and "Try again", "Another login" and "Back"; unavailable, with why, that the card comes back
// by itself (the folder read again every 10 s while it is shown) and "Connect again", "This
// computer" and "Close". The focus, when it was in the view, goes to the first answer (or the
// notice) and back to the table after, once they are laid out.
void FolderView::show_notice() {
    const Reaching& now = folder().reaching();
    const std::optional<Reaching::Stage> stage = now.stage == Reaching::Stage::none ? std::nullopt : std::optional<Reaching::Stage>{now.stage};

    if (stage == noticing_ && stage != Reaching::Stage::failed) return;

    const tal::Document* in = document();
    bool focused = refocus_;

    for (const tal::Node* at = in != nullptr ? in->focused() : nullptr; at != nullptr && !focused; at = at->parent()) focused = at == this;

    retrying_ = tal::Timer{};
    notice_hooks_ = tal::Hooks{};
    if (notice_ == nullptr) {
        notice_ = std::make_shared<Notice>();
        notice_->add_class("notice");
        notice_->set_share(tal::Share{1, 0});
    }

    retire(std::move(answers_), emptied(*notice_));
    answers_.clear();

    if (!stage) {
        if (noticing_) {
            (void)column_->children().remove(*notice_);
            (void)column_->children().insert(1, std::move(parked_));
        }

        noticing_ = std::nullopt;
        refocus_ = focused;

        return;
    }

    if (!noticing_) parked_ = column_->children().remove(*table_);

    if (!noticing_) (void)column_->children().insert(1, notice_);

    noticing_ = stage;

    const auto line = [this](std::string text, std::string_view part = {}) {
        tal::Label& made = notice_->children().add<tal::Label>(std::move(text));

        made.wrap = true;

        if (!part.empty()) made.add_class(std::string{part});
    };
    const auto answer = [this](std::string text) {
        answers_.push_back(std::make_shared<tal::Action>(std::move(text)));

        return answers_.back();
    };
    const std::string where = now.address;
    std::vector<std::shared_ptr<tal::Action>> offered;

    switch (*stage) {
        case Reaching::Stage::none: break;
        case Reaching::Stage::asking:
            line(said::network::connecting(where), "heading");
            line(said::network::asks_twa());
            line(said::network::stops(), "hint");
            break;
        case Reaching::Stage::connecting:
            line(said::network::connecting(where), "heading");
            line(said::network::asks());
            line(said::network::stops(), "hint");
            break;
        case Reaching::Stage::failed: {
            line(said::network::unconnected(where), "heading");
            line(trouble_of(now));

            offered = {answer(said::network::retry()), answer(said::network::relogin()), answer(said::network::back())};
            notice_hooks_.add(offered[0]->on<tal::Run>([this](tal::Run&) { folder().retry(); }));
            notice_hooks_.add(offered[1]->on<tal::Run>([this](tal::Run&) { folder().relogin(); }));
            notice_hooks_.add(offered[2]->on<tal::Run>([this](tal::Run&) { folder().give_up_reach(); }));
            break;
        }
        case Reaching::Stage::offline:
            line(said::network::unavailable(where), "heading");
            line(said::network::offline());
            offered = {answer(said::network::reconnect()), answer(said::folder::computer()), answer(said::network::close())};
            notice_hooks_.add(offered[0]->on<tal::Run>([this](tal::Run&) { folder().retry(); }));
            notice_hooks_.add(offered[1]->on<tal::Run>([this](tal::Run&) { folder().go(tal::Path{}); }));
            notice_hooks_.add(offered[2]->on<tal::Run>([this](tal::Run&) {
                folder().close();
            }));

            if (tal::Document* document_in = document())
                retrying_ = document_in->after(10s, [this](tal::Timer& again) {
                    if (!folder().reading()) folder().retry();

                    again.restart(10s);
                });

            break;
    }

    if (!offered.empty()) {
        tal::Row& row = notice_->children().add<tal::Row>(2);

        for (const std::shared_ptr<tal::Action>& one : offered) (void)row.children().add<tal::Button>(one);
    }

    refocus_ = focused;
}

// Keeps `answers` and `nodes`, taken out of a notice or the banner, until the view is laid out
// again: an event that led to their going may still be told by one of them.
void FolderView::retire(std::vector<std::shared_ptr<tal::Action>> answers, std::vector<std::shared_ptr<tal::Node>> nodes) {
    for (std::shared_ptr<tal::Action>& one : answers) retired_.answers.push_back(std::move(one));

    for (std::shared_ptr<tal::Node>& one : nodes) retired_.nodes.push_back(std::move(one));
}

// Over the table, while things lie in the library's trash past its days (`FolderCard::aged`): how
// many, how long and how large, that what goes cannot come back, and "Erase for good" and
// "Later"; while they are erased, that alone. Nothing otherwise.
template <typename L>
void FolderView::show_aged_banner(const L& line) {
    const std::optional<Aged>& aged = folder().aged();

    if (!aged) return;

    if (folder().erasing()) {
        line(said::aged::erasing(), "hint");

        return;
    }

    const std::size_t many = aged->entries.size();
    line("!  " + said::aged::said(said::aged::count(many, std::to_string(many)), std::to_string(aged->days), tal::text::size(aged->bytes)), "heading");
    line("   " + said::aged::hint());

    offers_ = {std::make_shared<tal::Action>(said::aged::erase()), std::make_shared<tal::Action>(said::aged::later())};
    banner_hooks_.add(offers_[0]->on<tal::Run>([this](tal::Run&) { folder().erase_aged(); }));
    banner_hooks_.add(offers_[1]->on<tal::Run>([this](tal::Run&) { folder().spare_aged(); }));

    tal::Row& row = banner_->children().add<tal::Row>(4);

    (void)row.children().add<tal::Node>().set_share(tal::Share{1, 0});

    for (const std::shared_ptr<tal::Action>& one : offers_) (void)row.children().add<tal::Button>(one);
}

// Over the table, while a tidying of the library, or a coming in, stopped short
// (`FolderCard::interrupted`): when and after how many steps, why, that the files are whole, and
// "Finish N", "Undo N" and "Later" (the queue then does it); while the card shows the target of a
// sending, what comes there. Nothing otherwise.
void FolderView::show_banner() {
    const TidyLog* log = folder().interrupted();

    banner_hooks_ = tal::Hooks{};
    retire(std::move(offers_), emptied(*banner_));
    offers_.clear();

    const auto line = [this](std::string text, std::string_view part = {}) {
        tal::Label& made = banner_->children().add<tal::Label>(std::move(text));

        made.wrap = true;

        if (!part.empty()) made.add_class(std::string{part});
    };

    // Showing the target of a sending: what comes, each with what becomes of it, the rest counted.
    if (const std::optional<Sending>& sending = folder().sending(); sending && sending->viewing) {
        constexpr std::size_t shown = 8;
        const std::vector<Outcome>& outcomes = folder().outcomes();

        for (std::size_t at = 0; at < sending->entries.size() && at < shown; ++at) {
            const std::string name = at < sending->names.size() ? sending->names[at] : std::string{sending->entries[at].where.name()};
            const Outcome outcome = at < outcomes.size() ? outcomes[at] : Outcome{};

            line(sending_sign(sending->what) + " " + name + (outcome.said.empty() ? std::string{} : " · " + outcome.said), outcome.tone == Tone::plain ? "" : "hint");
        }

        if (sending->entries.size() > shown) {
            const std::size_t rest = sending->entries.size() - shown;

            line(sending_sign(sending->what) + " … " + said::sending::holds(rest, std::to_string(rest)), "hint");
        }

        return;
    }

    if (log == nullptr) {
        show_aged_banner(line);

        return;
    }

    const std::size_t done = log->done();
    const std::size_t rest = log->steps.size() - done;

    const std::string when = tal::text::date(log->when, tal::text::Style::stamp);
    const std::string all = std::to_string(log->steps.size());

    if (log->shelving) line("!  " + said::incoming::interrupted(when, std::to_string(done), all, log->trouble), "heading");
    else line("!  " + said::tidy::interrupted(when, std::to_string(done), all, log->trouble), "heading");
    line("   " + said::tidy::whole());

    offers_ = {std::make_shared<tal::Action>(said::tidy::finish(std::to_string(rest))), std::make_shared<tal::Action>(said::tidy::take_back(std::to_string(done))),
               std::make_shared<tal::Action>(said::tidy::later())};
    banner_hooks_.add(offers_[0]->on<tal::Run>([this](tal::Run&) { folder().resume(); }));
    banner_hooks_.add(offers_[1]->on<tal::Run>([this](tal::Run&) { folder().take_back(); }));
    banner_hooks_.add(offers_[2]->on<tal::Run>([this](tal::Run&) { folder().postpone(); }));

    tal::Row& row = banner_->children().add<tal::Row>(4);

    (void)row.children().add<tal::Node>().set_share(tal::Share{1, 0});

    for (const std::shared_ptr<tal::Action>& one : offers_) (void)row.children().add<tal::Button>(one);
}

// The spinner's next frame in the row of state, with the folder being read (past its first entries,
// with how many came; while the memory's list shows, when it was read and how long the read goes;
// in a search in depth, how many folders were read, how many entries were found and the folder
// read now, under the card's; while two folders are compared, what was found) and the button
// "Stop".
void FolderView::turn_spinner() {
    if (!folder().working()) return;

    const std::string_view frame = spinner_frame(spin_);
    const std::size_t many = folder().count();
    const tal::Document* in = document();
    const auto seconds = in != nullptr ? std::chrono::duration_cast<std::chrono::seconds>(in->now() - spun_since_).count() : 0;

    ++spin_;

    if (const FolderComparison* comparison = folder().comparison(); comparison != nullptr && comparison->going())
        status_->text = std::string{frame} + " " + said::syncing::comparing() + (comparison->differences().empty() && comparison->alike().empty() ? std::string{} : " " + sum_text(*comparison));
    else if (const std::optional<Delve>& delve = folder().delve(); delve && delve->going && !folder().reading() && !folder().listing_more())
        status_->text = std::string{frame} + " " + said::filter::searching() + " " + said::filter::folders(delve->folders, std::to_string(delve->folders)) + " · " +
                        said::filter::hits(many, std::to_string(many)) + (delve->at.empty() || delve->at.same(folder().folder()) ? std::string{} : " · " + under(folder().folder(), delve->at));
    else if (const std::optional<std::chrono::system_clock::time_point> taken = folder().recalled_taken(); taken && folder().reading())
        status_->text = std::string{frame} + " " + said::folder::recalled(tal::text::date(*taken, tal::text::Style::stamp), std::to_string(seconds));
    else
        status_->text = std::string{frame} + " " +
                        (folder().reading() ? said::folder::reading(folder().wanted().text()) : said::folder::listing_more(many, folder().wanted().text(), std::to_string(many)));

    if (stop_ == nullptr) stop_ = &bar_->children().add<tal::Button>(stopping_);
}

// In the trash, "Restore" and "Empty the trash" at the end of the row of state, which keep their
// place in a narrow pane; elsewhere none.
void FolderView::show_trash_buttons() {
    const bool wanted = folder().in_trash();

    if (wanted == (restore_ != nullptr)) return;

    // The buttons keep their place in a narrow pane: the order and the count give way first.
    ordered_->set_share(wanted ? tal::Share{0, 0, 2} : tal::Share{});
    status_->set_share(wanted ? tal::Share{0, 0, 1} : tal::Share{});

    if (wanted) {
        restore_ = &bar_->children().add<tal::Button>(restoring_);
        empty_ = &bar_->children().add<tal::Button>(emptying_);

        return;
    }

    (void)bar_->children().remove(*restore_);
    (void)bar_->children().remove(*empty_);
    restore_ = nullptr;
    empty_ = nullptr;
}

// The row of state: how many entries the folder holds (volumes, in this computer), with a filter
// how many of how many it shows, or how many of those shown are marked and their size (folders with
// what they hold, once weighed); then the room left on the volume, once the card knows it, or in
// the trash how much it holds (and how much those marked, folders with all they hold; in the trash
// of a library how many lie there past its days), or after a search what was searched (in depth or
// in the folder), how many entries it found and their size (files alone), with the folders it could
// not read, or in an archive how much its folder holds unpacked, what it takes packed (when the
// archive tells it) and how many members cannot be unpacked; while sending, how many go and how
// much, how many are already there or cannot go, and the room in the target (in a narrow card, what
// becomes of the entry under the cursor, said wholly); while renaming in a narrow card, the name
// the entry under the cursor has and what is wrong with the new one, or what is wrong with the
// rules; while two folders are compared, what goes where (`sum_text`), or why they cannot be.
void FolderView::show_count() {
    if (folder().working() && stop_ != nullptr) return;

    const std::size_t many = folder().count();
    const std::vector<tal::fs::Entry> chosen = folder().marked();

    if (folder().computer()) {
        const std::size_t favourites = folder().placed(Place::Kind::favourite);
        const std::size_t frequent = folder().placed(Place::Kind::frequent);
        std::string said;

        if (favourites > 0) said += said::computer::favourites_count(favourites, std::to_string(favourites)) + " · ";

        if (frequent > 0) said += said::computer::frequent_count(frequent, std::to_string(frequent)) + " · ";

        status_->text = said + said::folder::volumes(many, std::to_string(many));

        return;
    }

    if (const std::optional<Sending>& sending = folder().sending(); sending && sending->what == Sent::compare) {
        const FolderComparison* comparison = folder().comparison();

        if (comparison == nullptr) status_->text = sending->target.empty() ? said::syncing::point() : unfit_text(sending->there);
        else status_->text = comparison->trouble().empty() ? sum_text(*comparison) : comparison->trouble();

        return;
    }

    if (const std::optional<Sending>& sending = folder().sending(); sending && !sending->viewing) {
        const std::vector<Outcome>& outcomes = folder().outcomes();
        const std::optional<tal::fs::Entry> under = folder().current();
        std::string said = summed(*sending, outcomes);

        if (folder().target_room() && folder().givable()) said += " · " + said::sending::free(tal::text::size(*folder().target_room()));

        if (folder().narrow() && under && !sending->packing)
            for (std::size_t at = 0; at < sending->entries.size() && at < outcomes.size(); ++at)
                if (sending->entries[at].where.same(under->where) && !outcomes[at].said.empty()) said = outcomes[at].said;

        status_->text = said;

        return;
    }

    if (const std::optional<Renaming>& renaming = folder().renaming(); renaming && folder().narrow()) {
        const std::string fault = renaming_fault(*renaming);
        const std::optional<tal::fs::Entry> under = folder().current();
        std::string said = fault.empty() ? renaming_summed(*renaming, folder().new_names()) : fault;

        for (std::size_t at = 0; fault.empty() && under && at < renaming->entries.size() && at < folder().new_names().size(); ++at)
            if (renaming->entries[at].where.same(under->where)) {
                const std::string& flaw = folder().new_names()[at].flaw;

                said = std::string{under->where.name()} + (flaw.empty() ? std::string{} : " · " + flaw);
            }

        status_->text = said;

        return;
    }

    if (count_ != nullptr) count_->text = folder().delve() ? said::filter::hits(many, std::to_string(many)) : said::folder::counted(std::to_string(many), std::to_string(folder().total()));

    const std::string room = folder().room() ? " · " + said::folder::room(tal::text::size(*folder().room())) : std::string{};

    if (chosen.empty()) {
        std::string held = folder().in_trash() ? " · " + tal::text::size(folder().binned_size()) : room;

        if (folder().in_archive()) {
            const std::uint64_t packed = folder().packed_size();
            const std::size_t refused = folder().refused_count();

            held = " · " + tal::text::size(folder().unpacked_size()) + (packed > 0 ? " " + said::archive::packed_total(tal::text::size(packed)) : std::string{}) +
                   (refused > 0 ? " · " + said::archive::refused_count(std::to_string(refused)) : std::string{});
        }

        if (const std::size_t aged = folder().aged_count(); aged > 0) held += " · " + said::folder::aged(aged, std::to_string(aged), std::to_string(folder().aged_days()));

        if (const std::optional<Delve>& delve = folder().delve()) {
            const Filter& by = folder().filter();
            const std::string sought = !by.text().empty() ? by.text() : !by.conditions().content.empty() ? by.conditions().content : said::filter::conditioned();

            status_->text = (by.how().deep ? said::filter::delved(sought) : said::filter::sought(sought)) + " " + said::filter::hits(many, std::to_string(many)) + " · " +
                            tal::text::size(folder().found_size()) +
                            (delve->unreadable > 0 ? " · " + said::filter::unreadable(delve->unreadable, std::to_string(delve->unreadable)) : std::string{});

            return;
        }

        status_->text = (folder().filter().empty() || line_ != nullptr ? said::folder::summary(many, std::to_string(many))
                                                                       : said::folder::filtered(folder().filter().text(), std::to_string(many), std::to_string(folder().total()))) +
                        held;

        return;
    }

    std::uint64_t bytes = 0;

    for (const tal::fs::Entry& one : chosen) {
        const std::optional<std::optional<std::uint64_t>> weight = folder().weight(one);

        if (!keep_folder_cards(one) || folder().in_trash()) bytes += one.size;
        else if (weight && *weight) bytes += **weight;
    }

    status_->text = said::folder::marked(std::to_string(chosen.size()), std::to_string(many), tal::text::size(bytes)) + room;
}

// In an archive, "Unpack…" at the end of the row of state, which keeps its place in a narrow pane;
// elsewhere none.
void FolderView::show_unpack_button() {
    const bool wanted = folder().in_archive();

    if (wanted == (unpack_ != nullptr)) return;

    if (wanted) {
        ordered_->set_share(tal::Share{0, 0, 2});
        status_->set_share(tal::Share{0, 0, 1});
        unpack_ = &bar_->children().add<tal::Button>(unpacking_);

        return;
    }

    // Into the trash from an archive, the trash's buttons have set the shares already.
    if (!folder().in_trash()) {
        ordered_->set_share(tal::Share{});
        status_->set_share(tal::Share{});
    }

    (void)bar_->children().remove(*unpack_);
    unpack_ = nullptr;
}

// The titles of the columns, the one the rows are sorted by with an arrow of the way; in this
// computer, those of volumes; in a library of films, the state, the name and what the recognition
// gives (the title, the year, the length); in the trash, the name, where an entry was, when it was
// thrown away and the size; in an archive, the name, the size, what it takes packed, the day of the
// change and why a member cannot be unpacked; while sending, the name and what becomes of it; while
// two folders are compared, the place of each difference, what it is here, where it goes and what
// it is there. In a narrow pane the columns give up their place from the right, the name keeping 16
// at least: attributes, created, modified, then size (used, size, then label; the length, the year,
// then the title; where it was, when, then the size; why, what it takes packed, the day, then the
// size).
void FolderView::show_headings() {
    if (folder().computer()) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{{}, tal::Share{0, 1}, tal::Edge::start},
            tal::Heading{said::folder::name(), tal::Share{1, 12}, tal::Edge::start},
            tal::Heading{said::folder::where(), tal::Share{1, 16, 1}, tal::Edge::start},
            tal::Heading{said::folder::free(), tal::Share{0, 9, 2}, tal::Edge::end},
            tal::Heading{said::folder::size(), tal::Share{0, 9, 3}, tal::Edge::end},
        };

        return;
    }

    const Sorting sorting = folder().sorting();
    const Columns shown = folder().columns();
    const auto titled = [sorting](std::string title, Order by) { return sorting.by == by ? title + (sorting.down ? " ↓" : " ↑") : title; };

    if (folder().recognition() != nullptr && folder().recognition()->library().holding == Holding::music) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{titled(said::shelf::album(), Order::title), tal::Share{1, 20, 1}, tal::Edge::start},
            tal::Heading{titled(said::shelf::year(), Order::year), tal::Share{0, 6, 2}, tal::Edge::start},
            tal::Heading{titled(said::shelf::count(), Order::extent), tal::Share{0, 11, 3}, tal::Edge::end},
            tal::Heading{titled(said::shelf::format(), Order::format), tal::Share{0, 9, 4}, tal::Edge::start},
        };

        return;
    }

    if (folder().recognition() != nullptr && of_books(folder().recognition()->library().holding)) {
        const bool recorded = folder().recognition()->library().holding == Holding::audiobooks;

        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{titled(said::shelf::book(), Order::title), tal::Share{1, 20, 1}, tal::Edge::start},
            tal::Heading{titled(said::shelf::series(), Order::series), tal::Share{0, 14, 4}, tal::Edge::start},
            recorded ? tal::Heading{titled(said::shelf::narrator(), Order::narrator), tal::Share{0, 14, 3}, tal::Edge::start} : tal::Heading{titled(said::shelf::year(), Order::year), tal::Share{0, 6, 3}, tal::Edge::start},
            tal::Heading{titled(recorded ? said::shelf::length() : said::shelf::files(), Order::extent), tal::Share{0, 10, 2}, tal::Edge::end},
            tal::Heading{titled(said::shelf::format(), Order::format), tal::Share{0, 11, 5}, tal::Edge::start},
        };

        return;
    }

    if (folder().recognition() != nullptr && folder().recognition()->library().holding == Holding::comics) {
        const bool shelves = folder().folder().same(folder().recognition()->root());

        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{titled(shelves ? said::comics::column() : said::shelf::title(), Order::title), tal::Share{1, 16, 1}, tal::Edge::start},
            tal::Heading{titled(said::comics::number(), Order::series), tal::Share{0, 6, 3}, tal::Edge::end},
            tal::Heading{titled(said::shelf::year(), Order::year), tal::Share{0, 6, 4}, tal::Edge::start},
            tal::Heading{titled(said::comics::extent(), Order::extent), tal::Share{0, shelves ? 22 : 10, 2}, tal::Edge::end},
            tal::Heading{titled(said::shelf::format(), Order::format), tal::Share{0, 9, 5}, tal::Edge::start},
        };

        return;
    }

    if (folder().recognition() != nullptr && folder().recognition()->library().holding == Holding::memories) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{titled(said::shelf::taken(), Order::title), tal::Share{1, 16, 1}, tal::Edge::start},
            tal::Heading{titled(said::shelf::extent(), Order::extent), tal::Share{0, 14, 2}, tal::Edge::end},
            tal::Heading{titled(said::shelf::format(), Order::format), tal::Share{0, 9, 3}, tal::Edge::start},
        };

        return;
    }

    if (folder().recognition() != nullptr) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{titled(said::shelf::title(), Order::title), tal::Share{1, 16, 1}, tal::Edge::start},
            tal::Heading{titled(said::shelf::year(), Order::year), tal::Share{0, 9, 2}, tal::Edge::start},
            tal::Heading{titled(said::shelf::length(), Order::extent), tal::Share{0, 8, 3}, tal::Edge::end},
        };

        return;
    }

    if (shown.compared || shown.compared_narrow) {
        std::vector<tal::Heading> compared{tal::Heading{{}, tal::Share{0, 1}, tal::Edge::start}, tal::Heading{said::folder::name(), tal::Share{1, 16}, tal::Edge::start}};

        if (shown.compared) {
            compared.push_back(tal::Heading{{}, tal::Share{0, 10, 2}, tal::Edge::end});
            compared.push_back(tal::Heading{said::syncing::column_here(), tal::Share{0, 9}, tal::Edge::end});
        }

        compared.push_back(tal::Heading{{}, tal::Share{0, 1}, tal::Edge::start});

        if (shown.compared) compared.push_back(tal::Heading{{}, tal::Share{0, 10, 1}, tal::Edge::end});

        compared.push_back(shown.compared ? tal::Heading{said::syncing::column_there(), tal::Share{0, 9}, tal::Edge::end} : tal::Heading{said::syncing::column_there(), tal::Share{1, 14}, tal::Edge::start});
        table_->columns = std::move(compared);

        return;
    }

    std::vector<tal::Heading> made{tal::Heading{{}, tal::Share{0, 1}, tal::Edge::start},
                                   tal::Heading{shown.renamed ? said::renaming::column() : titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start}};

    if (shown.origin) made.push_back(tal::Heading{titled(folder().delve() ? said::filter::place() : said::folder::origin(), Order::origin), tal::Share{1, 12, 3}, tal::Edge::start});

    if (shown.hit) made.push_back(tal::Heading{said::filter::hit(), tal::Share{2, 16}, tal::Edge::start});

    if (shown.outcome) {
        const bool packing = folder().sending() && folder().sending()->packing;

        made.push_back(tal::Heading{folder().renaming() ? said::renaming::column() : packing ? said::sending::column_packed() : said::sending::column(), folder().narrow() ? tal::Share{0, packing ? 10 : 9} : tal::Share{1, 16}, tal::Edge::start});
    }

    if (shown.thrown) made.push_back(tal::Heading{titled(said::folder::thrown(), Order::thrown), tal::Share{0, 17, 2}, tal::Edge::end});

    if (shown.size) made.push_back(tal::Heading{titled(said::folder::size(), Order::size), tal::Share{0, folder().listing().bytes ? 15 : 10, 1}, tal::Edge::end});

    if (shown.packed) made.push_back(tal::Heading{said::archive::packed(), tal::Share{0, folder().listing().bytes ? 15 : 10, 3}, tal::Edge::end});

    if (shown.modified) made.push_back(tal::Heading{titled(said::folder::modified(), Order::modified), tal::Share{0, 12, 2}, tal::Edge::end});

    if (shown.created) made.push_back(tal::Heading{titled(said::folder::created(), Order::created), tal::Share{0, 12, 3}, tal::Edge::end});

    if (shown.attributes) made.push_back(tal::Heading{said::folder::attributes(), tal::Share{0, 10, 4}, tal::Edge::start});

    if (shown.note) made.push_back(tal::Heading{said::archive::note(), tal::Share{1, 14, 4}, tal::Edge::start});

    table_->columns = std::move(made);
}

// What the path bar says of the order when it is not that of the options (`FolderCard::usual`),
// before the count: the title of its column with the arrow of its way, the order of this card.
void FolderView::show_order() {
    const Sorting now = folder().sorting();
    const std::optional<Holding> library = folder().recognition() != nullptr ? std::optional<Holding>{folder().recognition()->library().holding} : std::nullopt;

    ordered_->text = folder().computer() || now == folder().usual() ? std::string{} : said::folder::ordered(order_title(now.by, library) + (now.down ? " ↓" : " ↑")) + " ·";
}

}
