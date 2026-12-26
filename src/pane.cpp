#include "pane.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/style.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"

#include "album.hpp"
#include "historycard.hpp"
#include "carried.hpp"
#include "filter.hpp"
#include "info.hpp"
#include "bookcard.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "about.hpp"
#include "tidying.hpp"
#include "tree.hpp"

namespace twa {

namespace {

// The widest a title stands on a strip of cards, and the narrowest it is cut to before the strip
// scrolls instead.
constexpr int widest = 20;
constexpr int narrowest = 8;

// The width of "‹" and "›" with a space on either side.
constexpr int arrow = 3;

// `text` cut to `columns` cells, with "…" where it was cut.
std::string clipped(std::string_view text, int columns, tal::text::Rendering how) {
    if (columns <= 0) return {};

    if (tal::text::width(text, how) <= columns) return std::string{text};

    std::string made;
    int used = 0;

    for (std::string_view one : tal::text::clusters(text, how)) {
        const int wide = tal::text::width(one, how);

        if (used + wide > columns - 1) break;

        made += one;
        used += wide;
    }

    return made + "…";
}

// `words` in the middle of the row `y` of `onto`, a space on either side, in the look `look`.
void draw_centered(tal::Canvas& onto, int y, const std::string& words, const tal::Look& look, tal::text::Rendering how) {
    const std::string said = "  " + clipped(words, onto.size().wide - 6, how) + "  ";

    (void)onto.put({std::max((onto.size().wide - tal::text::width(said, how)) / 2, 0), y}, said, look);
}

}

// The veil over a pane while a pane is being chosen, in the class "target" ("target here" for the
// pane the choice keeps things in; a veil in the skin, the view's letters staying in its look),
// with what choosing the pane does in the middle (the part "words"). Under the pointer it is in
// the state `hover`; taking a card carried, in `drag`. The pane places it only while it has a
// target.
class Pane::Mark : public tal::Node {
public:
    // A veil in the class "target".
    Mark() { set_classes({"target"}); }

protected:
    // The words.
    void paint(tal::Canvas& onto) const override {
        const auto* pane = dynamic_cast<const Pane*>(parent());

        if (pane != nullptr && pane->target()) draw_centered(onto, onto.size().high / 2, pane->target()->words, look("words"), rendering());
    }
};

// A pane, in the class "pane": a frame whose top edge holds the strip of the pane's cards, and
// inside the view of the card it shows. The strip has the pane's number (the part "heading"), the
// cards one after another (the part "card": in the state `mark` the one shown, in `select` one
// carried away), a card of the program after its sign (the part "sign": ◆, unless the kind has one
// of its own), and "+" (the part "add"), each followed by a line of the edge (the part "edge").
// Titles longer than 20 columns are cut, and down to 8 when the cards would not fit otherwise; when
// even then they do not, the strip shows them from the first it scrolled to, with "‹" and "›" (the
// part "more") where more lie beyond, and brings the shown card back into view when it changes. A
// click on a card tells `CardPicked`, the middle button `CloseAsked`, the right one
// `CardMenuAsked`, a click on "+" `CardAsked`, one on "‹" or "›" and the wheel scroll. A card
// pressed and moved more than a cell away is carried (`CardLifted`, then `CardLanded` once it
// lands), the pane's only one too; entries carried off one of its cards landing are told on as
// `EntriesLanded`. A pane without cards shows "Open a card" in the middle, a button that tells
// `OpenAsked`, with `hints` under it (the part "hint"). Over the view the veil of a choice of panes
// (`set_target`); what is dropped on it is told on as dropped on the pane. Along the rows of a view
// that scrolls a list (`View::scroller`), the right edge holds the bar: its thumb (the glyph
// "pane.thumb", in the part "thumb") as `tal::thumb_of` reckons it; a press above or below the
// thumb moves the list a window, the thumb pressed and moved drags it, the wheel turns it. While
// something carried makes the list move (`set_leaning`), "pane.up" over the bar or "pane.down"
// under it (the part "lean"). While carried entries wait over a card of the strip (`set_spring`),
// the card fills from the left (the part "spring").
Pane::Pane() : open_(std::make_shared<tal::Action>(said::panes::open())) {
    add_class("pane");
    set_share(tal::Share{1, 0});
    opener_ = &children().add<tal::Button>(open_);
    mark_ = &children().add<Mark>();

    hooks_.add(open_->on<tal::Run>([this](tal::Run&) {
        OpenAsked asked{*this};

        notify(asked);
    }));

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        answer_bar(what);

        if (!what.taken()) answer_strip(what);
    }));

    hooks_.add(mark_->on<tal::Dropped>([this](tal::Dropped& what) { notify(what); }));
}

// Holds the cards of `deck` (none missing, else std::invalid_argument; none at all leaves the pane
// empty) in place of those it held, showing the one numbered `shown` (the last for a number past
// them).
void Pane::hold(Deck deck) {
    if (std::find(deck.cards.begin(), deck.cards.end(), nullptr) != deck.cards.end()) throw std::invalid_argument{"twa::Pane::hold: a card missing"};

    cards_ = std::move(deck.cards);
    shown_ = cards_.empty() ? 0 : std::min(deck.shown, cards_.size() - 1);
    first_ = 0;
    reveal_ = true;
    listen();
    set_view();
}

// The place of `one` among the pane's cards, or none for a card not there.
std::optional<std::size_t> Pane::place_of(const Card& one) const {
    for (std::size_t at = 0; at < cards_.size(); ++at)
        if (cards_[at].get() == &one) return at;

    return std::nullopt;
}

// Puts `card` at the place `at` among the cards (past them, at the end), leaving the shown card
// shown.
void Pane::put(std::shared_ptr<Card> card, std::size_t at) {
    if (card == nullptr) return;

    at = std::min(at, cards_.size());

    if (!cards_.empty() && at <= shown_) ++shown_;

    cards_.insert(cards_.begin() + static_cast<std::ptrdiff_t>(at), std::move(card));
    listen();

    if (view_ == nullptr) set_view();

    relayout();
}

// Takes `one` away and gives it; the pane then shows the card that stood before it (after it, for
// the first) when it showed `one`, and nothing when it was the only one. A card not here is not
// given.
std::shared_ptr<Card> Pane::take(const Card& one) {
    const std::optional<std::size_t> at = place_of(one);

    if (!at) return nullptr;

    std::shared_ptr<Card> made = std::move(cards_[*at]);

    cards_.erase(cards_.begin() + static_cast<std::ptrdiff_t>(*at));

    if (*at < shown_) {
        --shown_;
    } else if (*at == shown_) {
        shown_ = *at > 0 ? *at - 1 : 0;
        reveal_ = true;
        set_view();
    }

    listen();
    relayout();

    return made;
}

// Shows `one`, one of the pane's cards (another does nothing), the strip scrolling to it.
void Pane::show(const Card& one) {
    const std::optional<std::size_t> at = place_of(one);

    if (!at) return;

    shown_ = *at;
    reveal_ = true;
    set_view();
}

// The card shown, or none while the pane holds none.
Card* Pane::card() const { return cards_.empty() ? nullptr : cards_[shown_].get(); }

// The focus into the view of the card shown, or onto "Open a card" while there is none.
void Pane::focus_in() {
    if (view_ != nullptr) {
        view_->focus_in();
    } else {
        opener_->focus();
    }
}

// The pane in the language spoken now: "Open a card", the titles on the strip, and the view of the
// card shown made again from the card, which keeps its state.
void Pane::reword() {
    open_->set_text(said::panes::open());

    if (view_ != nullptr) {
        (void)children().remove(*view_);
        view_ = nullptr;
        set_view();
    }

    relayout();
}

// Remembers `one` as the folder the last card of the pane showed, which "Open a card" starts from.
void Pane::set_last_folder(tal::Path one) { last_folder_ = std::move(one); }

// Writes the pane's number `one` in its top edge.
void Pane::set_number(std::size_t one) {
    if (one == number_) return;

    number_ = one;
    relayout();
}

// Marks the pane as the one the commands act on (the state `current`, which the skin shows), or
// not.
void Pane::set_active(bool on) { set_state(tal::State::current, on); }

// Shows the veil of a choice of panes, with `one`'s words (and in the class "here" when it keeps
// things here), or none.
void Pane::set_target(std::optional<Target> one) {
    target_ = std::move(one);
    mark_->set_classes(target_ && target_->here ? std::vector<std::string>{"target", "here"} : std::vector<std::string>{"target"});
    relayout();
}

// Whether the pane takes entries carried over it (to copy or move them to its folder).
void Pane::set_receiving(bool on) { receiving_ = on; }

// What is said at the end of the strip (in the part "aimed") when the folder the pane shows is the
// target of a sending by the line of a card elsewhere, or what that card compares its folder with;
// nothing when it is neither.
void Pane::set_sent_here(std::string said) {
    if (sent_here_ == said) return;

    sent_here_ = std::move(said);
    repaint();
}

// Which way the list of the view moves under something carried: down (true), up, or none; the
// arrow at that end of the bar shows it.
void Pane::set_leaning(std::optional<bool> down) {
    if (down == leaning_) return;

    leaning_ = down;
    repaint();
}

// How far the wait over a card of the strip has gone, 0 to 1, entries carried over it (the card
// filled that far from the left in the part "spring"); none for no wait.
void Pane::set_spring(std::optional<Spring> one) {
    if (one == spring_) return;

    spring_ = one;
    repaint();
}

// The lines under "Open a card" while the pane holds no card.
void Pane::set_hints(std::vector<std::string> lines) {
    if (lines == hints_) return;

    hints_ = std::move(lines);
    relayout();
}

// The card of the pane's own that is carried away, or none; it shows so on the strip.
void Pane::set_holding(const Card* one) {
    holding_ = one;
    repaint();
}

// A card lifted off the strip landed, or its carrying was given up: tells `CardLanded`.
void Pane::tell_landed() {
    CardLanded told;

    notify(told);
}

// What a card carried over the strip would do there (`aim_at`), shown on it: the gap it would go
// into marked ▌ (the part "slot"); none off the strip.
void Pane::aim(std::optional<Aim> one) {
    if (one == aim_) return;

    aim_ = one;
    repaint();
}

// What the card `carried` brought to `screen`, a spot of the screen, would do on the strip: go into
// the gap past the cards whose middle lies before the spot (the first gap on a strip without cards;
// none where it stands already, the gaps on either side of it). None off the strip.
std::optional<Pane::Aim> Pane::aim_at(tal::Spot screen, const Card& carried) const {
    const std::optional<tal::Spot> here = local(screen);

    if (!here || here->y != 0) return std::nullopt;

    Aim made;
    std::optional<std::size_t> slot;

    if (cards_.empty()) slot = 0;

    for (const Piece& one : pieces(area().size.wide)) {
        if (one.kind != Piece::Kind::card) continue;

        if (!slot) slot = one.card;

        if (one.x + one.wide / 2 < here->x) slot = one.card + 1;
    }

    const std::optional<std::size_t> at = place_of(carried);

    if (slot && at && (*slot == *at || *slot == *at + 1)) slot.reset();

    made.slot = slot;

    return made;
}

// The node that takes what is carried over the pane: the veil of a choice while it shows (which is
// lit so), else the pane.
tal::Node& Pane::taker() { return target_ ? static_cast<tal::Node&>(*mark_) : *this; }

// The card of the strip under `screen`, a spot of the screen; none off the cards.
std::optional<std::size_t> Pane::card_at(tal::Spot screen) const {
    const std::optional<Piece> piece = piece_at(screen);

    if (!piece || piece->kind != Piece::Kind::card) return std::nullopt;

    return piece->card;
}

// Whether `screen` lies on "+".
bool Pane::adding_at(tal::Spot screen) const {
    const std::optional<Piece> piece = piece_at(screen);

    return piece && piece->kind == Piece::Kind::add;
}

// The size the view wants.
tal::Size Pane::measure(tal::Limits room) const { return view_ != nullptr ? view_->measured(room) : tal::Size{0, 0}; }

// The view over the whole inside (or, without one, "Open a card" in the middle with the hints under
// it), the veil over it while it shows; the strip scrolled to the shown card when that changed.
void Pane::arrange(tal::Area inside) {
    const tal::Area none{inside.at, {0, 0}};

    if (!cards_.empty()) {
        const Fit fit = fitted(area().size.wide);

        if (fit.whole) {
            first_ = 0;
        } else {
            first_ = std::min(first_, furthest(fit));

            if (reveal_) {
                first_ = std::min(first_, shown_);

                while (first_ < shown_ && last_from(fit, first_) < shown_) ++first_;
            }
        }

        reveal_ = false;
    }

    if (view_ != nullptr) view_->place(inside);

    const tal::Size button = opener_->measured(tal::Limits{{0, 0}, inside.size});
    const int below = hints_.empty() ? 0 : static_cast<int>(hints_.size()) + 1;
    const tal::Spot middle{inside.at.x + std::max((inside.size.wide - button.wide) / 2, 0), inside.at.y + std::max((inside.size.high - button.high - below) / 2, 0)};

    opener_->place(view_ == nullptr ? tal::Area{middle, button} : none);
    mark_->place(target_ ? inside : none);
    hinted_at_ = middle.y + button.high + 1 - inside.at.y;
}

// The strip in the top edge: the number, the pieces in their looks, a line of the edge after each,
// and the gap a card carried over it would go into.
void Pane::outline(tal::Canvas& box) const {
    const int wide = box.size().wide;

    if (wide < 4) return;

    (void)box.put({1, 0}, std::to_string(number_), look("heading"));

    const std::vector<Piece> all = pieces(wide);
    const tal::Look edge = look("edge");

    for (const Piece& one : all) {
        if (one.kind == Piece::Kind::add) {
            (void)box.put({one.x, 0}, one.text, look("add"));

            continue;
        }

        if (one.kind != Piece::Kind::card) {
            (void)box.put({one.x, 0}, one.text, look("more"));
            (void)box.put({one.x + one.wide, 0}, "│", edge);

            continue;
        }

        const Card& card = *cards_[one.card];
        tal::States states = this->states();

        states.set(tal::State::mark, one.card == shown_);
        states.set(tal::State::select, &card == holding_);

        const tal::Look plain = look("card", states);
        int x = one.x + box.put({one.x, 0}, " ", plain);

        if (card.programmed()) {
            x += box.put({x, 0}, card.sign(), look("sign", states));
            x += box.put({x, 0}, " ", plain);
        }

        x += box.put({x, 0}, one.text, plain);
        (void)box.put({x, 0}, " ", plain);
        (void)box.put({one.x + one.wide, 0}, "│", edge);

        if (spring_ && spring_->card == one.card) {
            const int filled = static_cast<int>(spring_->done * one.wide + 0.5);

            box.shade(tal::Area{{one.x, 0}, {filled, 1}}, look("spring", states));
        }
    }

    // The target of a sending by the line of a card in another pane: said at the end of the strip.
    if (!sent_here_.empty()) {
        const std::string said = " " + sent_here_ + " ";
        const int needed = tal::text::width(said, rendering());

        if (wide > needed + 4) (void)box.put({wide - 1 - needed, 0}, said, look("aimed"));
    }

    if (const std::optional<Track> along = track()) {
        const tal::List* list = view_->scroller();
        const tal::Look edge_look = look("lean");

        if (const std::optional<tal::Thumb> thumb = tal::thumb_of(*list, along->high)) {
            const tal::Look grip = look("thumb");
            const std::string_view mark = glyph("pane.thumb");

            for (int y = thumb->from; y < thumb->from + thumb->length; ++y) (void)box.put({wide - 1, along->y + y}, mark, grip);
        }

        if (leaning_ && !*leaning_) (void)box.put({wide - 1, along->y - 1}, glyph("pane.up"), edge_look);

        if (leaning_ && *leaning_) (void)box.put({wide - 1, along->y + along->high}, glyph("pane.down"), edge_look);
    }

    if (!aim_ || !aim_->slot) return;

    if (cards_.empty()) (void)box.put({fitted(wide).start - 1, 0}, "▌", look("slot"));

    for (const Piece& one : all) {
        if (one.kind != Piece::Kind::card) continue;

        if (one.card == *aim_->slot) (void)box.put({one.x - 1, 0}, "▌", look("slot"));

        if (one.card + 1 == *aim_->slot) (void)box.put({one.x + one.wide, 0}, "▌", look("slot"));
    }
}

// The hints under "Open a card" while there is no view, each in the middle of its row, a row
// below the button.
void Pane::paint(tal::Canvas& onto) const {
    if (view_ != nullptr || hints_.empty()) return;

    const tal::Look hinted = look("hint");
    int y = hinted_at_;

    for (const std::string& one : hints_) {
        const int wide = tal::text::width(one, rendering());

        (void)onto.put({std::max((onto.size().wide - wide) / 2, 0), y++}, one, hinted);
    }
}

// How the cards fit a strip `wide` cells long: where the first stands (past the corner, the number
// and a cell of the edge), how much room they have before "+" and a cell of the edge before the
// other corner, the width titles are cut to (20, less while they do not fit, 8 at least), whether
// all of them fit, and each one's width with its spaces (and the sign).
Pane::Fit Pane::fitted(int wide) const {
    const tal::text::Rendering how = rendering();
    Fit made;

    made.start = 2 + tal::text::width(std::to_string(number_), how);
    made.room = wide - made.start - 4;

    for (made.cap = widest;; --made.cap) {
        int sum = 0;

        made.wide.clear();

        for (const std::shared_ptr<Card>& one : cards_) {
            made.wide.push_back(2 + (one->programmed() ? tal::text::width(one->sign(), how) + 1 : 0) + std::min(tal::text::width(one->title(), how), made.cap));
            sum += made.wide.back() + 1;
        }

        made.whole = sum <= made.room;

        if (made.whole || made.cap == narrowest) break;
    }

    return made;
}

// The last card a strip shows from the card `first` on, as `fit` measured them: past "‹" when there
// are cards before it, as many as fit before "›" (none needed after the last card).
std::size_t Pane::last_from(const Fit& fit, std::size_t first) const {
    const std::size_t many = fit.wide.size();

    if (fit.whole) return many - 1;

    int used = first > 0 ? arrow + 1 : 0;
    std::size_t at = first;

    while (at < many && used + fit.wide[at] + 1 + (at + 1 < many ? arrow + 1 : 0) <= fit.room) used += fit.wide[at++] + 1;

    return at > first ? at - 1 : first;
}

// The furthest card a strip as `fit` measured it starts from: one past the first from which the
// last card shows, which leaves a little room after it; 0 for a strip that shows every card.
std::size_t Pane::furthest(const Fit& fit) const {
    const std::size_t many = fit.wide.size();

    if (fit.whole || many == 0) return 0;

    std::size_t first = 0;

    while (last_from(fit, first) + 1 < many) ++first;

    return std::min(first + 1, many - 1);
}

// The pieces of the strip in a frame `wide` cells long, each at its column: "‹" when it shows the
// cards from a later one than the first, the cards it shows, "›" when some lie after them, then "+"
// where there is room for it (right after the number, without cards).
std::vector<Pane::Piece> Pane::pieces(int wide) const {
    std::vector<Piece> made;

    if (wide < 8) return made;

    const Fit fit = fitted(wide);

    if (cards_.empty()) {
        made.push_back(Piece{Piece::Kind::add, 0, fit.start, 3, " + "});

        return made;
    }

    const tal::text::Rendering how = rendering();
    const std::size_t first = fit.whole ? 0 : std::min(first_, cards_.size() - 1);
    const std::size_t last = last_from(fit, first);
    int x = fit.start;

    if (first > 0) {
        made.push_back(Piece{Piece::Kind::earlier, 0, x, arrow, " ‹ "});
        x += arrow + 1;
    }

    for (std::size_t at = first; at <= last; ++at) {
        made.push_back(Piece{Piece::Kind::card, at, x, fit.wide[at], clipped(cards_[at]->title(), fit.cap, how)});
        x += fit.wide[at] + 1;
    }

    if (last + 1 < cards_.size()) {
        made.push_back(Piece{Piece::Kind::later, 0, x, arrow, " › "});
        x += arrow + 1;
    }

    if (x + 3 <= wide - 1) made.push_back(Piece{Piece::Kind::add, 0, x, 3, " + "});

    return made;
}

// The piece of the strip under `screen`, a spot of the screen; none off the pieces.
std::optional<Pane::Piece> Pane::piece_at(tal::Spot screen) const {
    const std::optional<tal::Spot> here = local(screen);

    if (!here || here->y != 0) return std::nullopt;

    for (Piece& one : pieces(area().size.wide))
        if (here->x >= one.x && here->x < one.x + one.wide) return std::move(one);

    return std::nullopt;
}

// Puts in the view of the card shown, in place of the view there was (unless it is that card's);
// with no card, no view.
void Pane::set_view() {
    if (cards_.empty()) {
        if (view_ != nullptr) (void)children().remove(*view_);

        view_ = nullptr;
        follow_list();
        relayout();

        return;
    }

    Card& card = *cards_[shown_];

    if (view_ == nullptr || &view_->card() != &card) {
        if (view_ != nullptr) (void)children().remove(*view_);

        view_ = &static_cast<View&>(children().insert(0, card.viewed()));
        view_->set_share(tal::Share{1, 0});
        follow_list();
    }

    relayout();
}

// Hears the cards: a new title is laid out on the strip again, which scrolls to the shown card;
// entries carried off a card landing, a card asking to be closed, a file asked to be opened, a
// filter given, an option asked to be changed, an operation of the queue asked about, changes of
// properties asked to be saved, saved, a link given for an item, their files asked to be checked
// and their checks looked up, their releases and their reports asked for, the card or the trash of
// a side of a comparison asked for, their values asked for, a place of a tree opened or pinned, a
// licence, a place of the network and the window "Go to" asked for are told on, and so are a
// tidying done, a title, a login and a place forgotten asked for, and what goes to the journal
// (`EntriesLanded`, `CloseAsked`, `FileOpenAsked`, `Filtered`, `OptionAsked`, `TaskAsked`,
// `SaveAsked`, `LinkGiven`, `CheckAsked`, `ChecksAsked`, `ReleasesAsked`, `ReportAsked`,
// `SideShowAsked`, `SideTrashAsked`, `SaveEnded`, `ValuesAsked`, `TreeOpened`, `TreePinned`,
// `AboutAsked`, `PlaceAsked`, `GoAsked`, `FinishAsked`, `LoginAsked`, `PlaceForgetAsked`,
// `Journaled`, `RevertAsked`, `ReturnAsked`), tags of a book asked to be written (`TaggingAsked`),
// entries of the trash asked to be given back and the
// trash asked to be emptied (`RestoreAsked`, `TrashEmptyAsked`), entries of an archive asked to be
// unpacked (`UnpackAsked`), the password of an archive asked for (`PasswordAsked`), a card that
// follows asking for one of another kind (`RefitAsked`), and the line of a sending changed, given
// or asking for the window of the folders or of a password (`SendingChanged`, `SendingGiven`,
// `TargetBrowseAsked`, `LockAsked`), or that of a renaming changed or given (`RenamingChanged`,
// `RenamingGiven`), and the rights of an administrator for a writing of the card itself
// (`RightsAsked`).
void Pane::listen() {
    heard_.clear();

    for (const std::shared_ptr<Card>& one : cards_) {
        heard_.push_back(one->on<Retitled>([this](Retitled&) {
            reveal_ = true;
            relayout();
        }));
        heard_.push_back(one->on<EntriesLanded>([this](EntriesLanded& what) { notify(what); }));
        heard_.push_back(one->on<CloseAsked>([this](CloseAsked& what) { notify(what); }));
        heard_.push_back(one->on<FileOpenAsked>([this](FileOpenAsked& what) { notify(what); }));
        heard_.push_back(one->on<Filtered>([this](Filtered& what) { notify(what); }));
        heard_.push_back(one->on<OptionAsked>([this](OptionAsked& what) { notify(what); }));
        heard_.push_back(one->on<TaskAsked>([this](TaskAsked& what) { notify(what); }));
        heard_.push_back(one->on<SaveAsked>([this](SaveAsked& what) { notify(what); }));
        heard_.push_back(one->on<LinkGiven>([this](LinkGiven& what) { notify(what); }));
        heard_.push_back(one->on<CheckAsked>([this](CheckAsked& what) { notify(what); }));
        heard_.push_back(one->on<ChecksAsked>([this](ChecksAsked& what) { notify(what); }));
        heard_.push_back(one->on<ReleasesAsked>([this](ReleasesAsked& what) { notify(what); }));
        heard_.push_back(one->on<ReportAsked>([this](ReportAsked& what) { notify(what); }));
        heard_.push_back(one->on<SideShowAsked>([this](SideShowAsked& what) { notify(what); }));
        heard_.push_back(one->on<SideTrashAsked>([this](SideTrashAsked& what) { notify(what); }));
        heard_.push_back(one->on<SaveEnded>([this](SaveEnded& what) { notify(what); }));
        heard_.push_back(one->on<ValuesAsked>([this](ValuesAsked& what) { notify(what); }));
        heard_.push_back(one->on<TreeOpened>([this](TreeOpened& what) { notify(what); }));
        heard_.push_back(one->on<TreePinned>([this](TreePinned& what) { notify(what); }));
        heard_.push_back(one->on<AboutAsked>([this](AboutAsked& what) { notify(what); }));
        heard_.push_back(one->on<PlaceAsked>([this](PlaceAsked& what) { notify(what); }));
        heard_.push_back(one->on<GoAsked>([this](GoAsked& what) { notify(what); }));
        heard_.push_back(one->on<FinishAsked>([this](FinishAsked& what) { notify(what); }));
        heard_.push_back(one->on<LoginAsked>([this](LoginAsked& what) { notify(what); }));
        heard_.push_back(one->on<PlaceForgetAsked>([this](PlaceForgetAsked& what) { notify(what); }));
        heard_.push_back(one->on<ReturnAsked>([this](ReturnAsked& what) { notify(what); }));
        heard_.push_back(one->on<RefitAsked>([this](RefitAsked& what) { notify(what); }));
        heard_.push_back(one->on<Journaled>([this](Journaled& what) { notify(what); }));
        heard_.push_back(one->on<TaggingAsked>([this](TaggingAsked& what) { notify(what); }));
        heard_.push_back(one->on<RevertAsked>([this](RevertAsked& what) { notify(what); }));
        heard_.push_back(one->on<RestoreAsked>([this](RestoreAsked& what) { notify(what); }));
        heard_.push_back(one->on<TrashEmptyAsked>([this](TrashEmptyAsked& what) { notify(what); }));
        heard_.push_back(one->on<UnpackAsked>([this](UnpackAsked& what) { notify(what); }));
        heard_.push_back(one->on<PasswordAsked>([this](PasswordAsked& what) { notify(what); }));
        heard_.push_back(one->on<SendingChanged>([this](SendingChanged& what) { notify(what); }));
        heard_.push_back(one->on<RenamingChanged>([this](RenamingChanged& what) { notify(what); }));
        heard_.push_back(one->on<RenamingGiven>([this](RenamingGiven& what) { notify(what); }));
        heard_.push_back(one->on<SendingGiven>([this](SendingGiven& what) { notify(what); }));
        heard_.push_back(one->on<TargetBrowseAsked>([this](TargetBrowseAsked& what) { notify(what); }));
        heard_.push_back(one->on<LockAsked>([this](LockAsked& what) { notify(what); }));
        heard_.push_back(one->on<RightsAsked>([this](RightsAsked& what) { notify(what); }));
    }
}

// Scrolls the strip `by` cards (back when negative), no further than `furthest`.
void Pane::scroll(int by) {
    if (cards_.empty()) return;

    const auto most = static_cast<long long>(furthest(fitted(area().size.wide)));
    const long long now = std::clamp(static_cast<long long>(first_) + by, 0LL, most);

    first_ = static_cast<std::size_t>(now);
    repaint();
}

// Where the bar stands on the right edge, counted from the pane's corner: the rows of the list the
// view scrolls; none without one, or while it is not placed.
std::optional<Pane::Track> Pane::track() const {
    if (view_ == nullptr || view_->scroller() == nullptr) return std::nullopt;

    const std::optional<tal::Area> rows = view_->scrolled_rows();
    const std::optional<tal::Spot> here = rows ? local(rows->at) : std::nullopt;

    if (!here || rows->size.high <= 0) return std::nullopt;

    return Track{here->y, rows->size.high};
}

// What the mouse did on the bar (see the constructor): taken when it acted there.
void Pane::answer_bar(tal::MouseEvent& what) {
    tal::List* list = view_ != nullptr ? view_->scroller() : nullptr;
    const std::optional<Track> along = track();
    const std::optional<tal::Spot> here = local(what.screen);

    if (list == nullptr || !along || !here) {
        grip_.reset();

        return;
    }

    const int y = here->y - along->y;

    if (grip_) {
        if (what.press == tal::Press::up) {
            grip_.reset();
            what.take();
        } else if (what.press == tal::Press::move) {
            what.take();
            list->set_top(tal::top_at(*list, along->high, y - *grip_));
        }

        return;
    }

    if (here->x != area().size.wide - 1 || y < 0 || y >= along->high) return;

    if (what.press == tal::Press::wheel) {
        if (what.axis != tal::Axis::vertical || what.steps == 0) return;

        what.take();

        const long long to = static_cast<long long>(list->top()) - 3LL * what.steps;

        list->set_top(static_cast<std::size_t>(std::max(to, 0LL)));

        return;
    }

    if (what.press != tal::Press::down || what.button != tal::MouseButton::left) return;

    const std::optional<tal::Thumb> thumb = tal::thumb_of(*list, along->high);

    if (!thumb) return;

    what.take();

    const std::size_t window = std::max<std::size_t>(list->window(), 1);

    if (y < thumb->from) {
        list->set_top(list->top() > window ? list->top() - window : 0);
    } else if (y >= thumb->from + thumb->length) {
        list->set_top(list->top() + window);
    } else {
        grip_ = y - thumb->from;
        capture();
    }
}

// Listens to the list the view scrolls, whose moves and changes paint the bar again.
void Pane::follow_list() {
    followed_ = tal::Hooks{};

    tal::List* list = view_ != nullptr ? view_->scroller() : nullptr;

    if (list == nullptr) return;

    followed_.add(list->on<tal::Scrolled>([this](tal::Scrolled&) { repaint(); }));
    followed_.add(list->model().on<tal::Changes>([this](tal::Changes&) { repaint(); }));
}

// What the mouse did on the strip: a press on a card holds it until the release, and a move more
// than a cell away carries it; the wheel scrolls; a click acts on the piece under it (see the
// constructor).
void Pane::answer_strip(tal::MouseEvent& what) {
    if (what.press == tal::Press::up) {
        pressed_.reset();

        return;
    }

    if (what.press == tal::Press::move) {
        if (!pressed_ || (std::abs(what.screen.x - pressed_->at.x) <= 1 && std::abs(what.screen.y - pressed_->at.y) <= 1)) return;

        const std::shared_ptr<Card> card = pressed_->card.lock();

        pressed_.reset();

        if (card == nullptr || !place_of(*card)) return;

        what.take();

        CardLifted lifted{*card};

        notify(lifted);
        start_carrying(std::make_shared<CardCarried>(card, std::static_pointer_cast<Pane>(shared_from_this())));

        return;
    }

    const std::optional<tal::Spot> here = local(what.screen);

    if (!here || here->y != 0) return;

    if (what.press == tal::Press::wheel) {
        if (what.steps == 0) return;

        what.take();
        scroll(what.steps > 0 ? 1 : -1);

        return;
    }

    const std::optional<Piece> piece = piece_at(what.screen);

    if (what.press == tal::Press::down) {
        pressed_.reset();

        if (piece && piece->kind == Piece::Kind::card && what.button == tal::MouseButton::left) {
            pressed_ = Hold{cards_[piece->card], what.screen};
            capture();
            what.take();
        }

        return;
    }

    if (what.press != tal::Press::click || !piece) return;

    if (what.button == tal::MouseButton::middle && piece->kind == Piece::Kind::card) {
        what.take();

        CloseAsked asked{*cards_[piece->card]};

        notify(asked);

        return;
    }

    if (what.button == tal::MouseButton::right && piece->kind == Piece::Kind::card) {
        what.take();

        CardMenuAsked asked{*cards_[piece->card], what.screen};

        notify(asked);

        return;
    }

    if (what.button != tal::MouseButton::left) return;

    what.take();

    switch (piece->kind) {
        case Piece::Kind::card: {
            CardPicked picked{*cards_[piece->card]};

            notify(picked);

            break;
        }
        case Piece::Kind::earlier: scroll(-1); break;
        case Piece::Kind::later: scroll(1); break;
        case Piece::Kind::add: {
            CardAsked asked{*this};

            notify(asked);

            break;
        }
    }
}

}
