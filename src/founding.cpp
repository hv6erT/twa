#include "founding.hpp"

#include <algorithm>
#include <deque>
#include <string_view>

#include "tal/action.hpp"
#include "tal/key.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "said.hpp"

namespace twa {

namespace {

// How many films and episodes the count keeps for the examples of names.
constexpr std::size_t kept_samples = 60;

// How many examples of names the card shows.
constexpr std::size_t shown_examples = 3;

// How many folders the count reads between two tellings of how far it is.
constexpr std::size_t told_every = 25;

// An entry of `text` in the part `part`.
tal::Entry entry_of(std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; }

}

// The rows of the choices, given whole.
class LibraryChoices::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The choices of a library, in the class "library": what it holds (films and series, music), the
// server whose layout of names it keeps (Jellyfin, Plex, Kodi), whether descriptions go to NFO
// files, and with `certain` whether what is certain is carried without a plan, of music whether
// tidying writes the tags of the release chosen (`retag`), and the threshold of choosing alone
// (off, 70, 80, 90%); each group under its heading, with why where it was guessed. Space, Enter or a pick changes a choice and tells
// `LibraryChosen`.
LibraryChoices::LibraryChoices(bool certain) : certain_(certain), rows_(std::make_shared<Rows>()) {
    add_class("library");
    list_ = &children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 36}, tal::Edge::start}, {std::string{}, tal::Share{1, 10}, tal::Edge::start}});
    list_->heading = false;
    show(library_, {}, {});

    hooks_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();
        chosen(*list_->current);
    }));
    hooks_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        chosen(what.row);
    }));

    // The marks are glyphs, which change with the skin and with letters only.
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        if (glyphs_ != glyph("options.on")) show(library_, holding_why_, server_why_);
    }));
}

// Shows `library`, with `holding_why` and `server_why` beside what it holds and its server, the
// list at least as high as its lines.
void LibraryChoices::show(const Library& library, std::string holding_why, std::string server_why) {
    library_ = library;
    holding_why_ = std::move(holding_why);
    server_why_ = std::move(server_why);
    lines_ = {
        Line{std::nullopt, said::library::holds(), {}},
        Line{Pick::films, said::library::films(), holding_why_, true},
        Line{Pick::music, said::library::music(), {}, true},
        Line{std::nullopt, said::library::server(), said::library::server_hint()},
        Line{Pick::jellyfin, "Jellyfin", server_why_, true},
        Line{Pick::plex, "Plex", {}, true},
        Line{Pick::kodi, "Kodi", {}, true},
        Line{std::nullopt, said::library::description(), {}},
        Line{Pick::nfo, said::library::nfo(), said::library::nfo_hint()},
    };

    if (certain_) {
        lines_.push_back(Line{Pick::certain, said::library::certain(), said::library::certain_hint()});

        if (library_.holding == Holding::music) lines_.push_back(Line{Pick::retag, said::library::retag(), said::library::retag_hint()});

        lines_.push_back(Line{std::nullopt, said::library::choosing(), said::library::choosing_hint()});
        lines_.push_back(Line{Pick::choose_off, said::library::choosing_off(), {}, true});

        for (const Pick one : {Pick::choose70, Pick::choose80, Pick::choose90}) lines_.push_back(Line{one, std::to_string(threshold_of(one)) + "%", {}, true});
    }

    lines_.push_back(Line{std::nullopt, said::library::trash(), said::library::trash_hint()});
    lines_.push_back(Line{Pick::trash7, said::library::days("7"), {}, true});
    lines_.push_back(Line{Pick::trash30, said::library::days("30"), {}, true});
    lines_.push_back(Line{Pick::trash90, said::library::days("90"), {}, true});
    lines_.push_back(Line{Pick::trash_never, said::library::trash_never(), {}, true});

    std::vector<std::vector<tal::Entry>> made;

    glyphs_ = std::string{glyph("options.on")};

    for (const Line& one : lines_) {
        if (!one.pick) {
            made.push_back({entry_of(one.text, "group"), entry_of(one.hint, "hint")});

            continue;
        }

        const std::string mark = std::string{glyph(one.radio ? (picked(*one.pick) ? "options.picked" : "options.unpicked") : (picked(*one.pick) ? "options.on" : "options.off"))} + " ";

        made.push_back({entry_of("  " + mark + one.text), entry_of(one.hint, "hint")});
    }

    const std::size_t at = *list_->current;

    rows_->set(std::move(made));
    list_->share(tal::Share{1, static_cast<int>(lines_.size())});

    if (at == 0 || at >= lines_.size()) list_->current = std::size_t{1};
}

// The threshold of choosing alone that the choice `one` sets: 70, 80 or 90; 0 (off) for the rest.
int LibraryChoices::threshold_of(Pick one) {
    if (one == Pick::choose70) return choosing_thresholds[1];

    if (one == Pick::choose80) return choosing_thresholds[2];

    return one == Pick::choose90 ? choosing_thresholds[3] : choosing_thresholds[0];
}

// Whether the choice `one` is on.
bool LibraryChoices::picked(Pick one) const {
    switch (one) {
        case Pick::films: return library_.holding == Holding::films;
        case Pick::music: return library_.holding == Holding::music;
        case Pick::jellyfin: return library_.server == Server::jellyfin;
        case Pick::plex: return library_.server == Server::plex;
        case Pick::kodi: return library_.server == Server::kodi;
        case Pick::nfo: return library_.nfo;
        case Pick::certain: return library_.certain;
        case Pick::retag: return library_.retag;
        case Pick::choose_off:
        case Pick::choose70:
        case Pick::choose80:
        case Pick::choose90: return library_.choosing == threshold_of(one);
        case Pick::trash7: return library_.trash_days == 7;
        case Pick::trash30: return library_.trash_days == 30;
        case Pick::trash90: return library_.trash_days == 90;
        case Pick::trash_never: return library_.trash_days == 0;
    }

    return false;
}

// The choice on `row` taken: a kind or a server chosen, a box turned over; a heading does nothing.
void LibraryChoices::chosen(std::size_t row) {
    if (row >= lines_.size() || !lines_[row].pick) return;

    Library made = library_;

    switch (*lines_[row].pick) {
        case Pick::films: made.holding = Holding::films; break;
        case Pick::music: made.holding = Holding::music; break;
        case Pick::jellyfin: made.server = Server::jellyfin; break;
        case Pick::plex: made.server = Server::plex; break;
        case Pick::kodi: made.server = Server::kodi; break;
        case Pick::nfo: made.nfo = !made.nfo; break;
        case Pick::certain: made.certain = !made.certain; break;
        case Pick::retag: made.retag = !made.retag; break;
        case Pick::choose_off:
        case Pick::choose70:
        case Pick::choose80:
        case Pick::choose90: made.choosing = threshold_of(*lines_[row].pick); break;
        case Pick::trash7: made.trash_days = 7; break;
        case Pick::trash30: made.trash_days = 30; break;
        case Pick::trash90: made.trash_days = 90; break;
        case Pick::trash_never: made.trash_days = 0; break;
    }

    show(made, holding_why_, server_why_);

    LibraryChosen telling{made};

    notified(telling);
}

// The card that founds a library at `root` of `files`: it reads what `.twa` there says, then counts
// the films, the sound and the NFO files under it, a folder at a time, guessing what the library
// holds from that until a choice is made.
FoundingCard::FoundingCard(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) { reads_.run(looked()); }

// Its reading and founding end with it.
FoundingCard::~FoundingCard() {
    works_.cancel();
    reads_.cancel();
}

// "New library: <folder>".
std::string FoundingCard::title() const { return said::library::new_title(root_.name().empty() ? root_.text() : std::string{root_.name()}); }

// A view of the card for a pane.
std::shared_ptr<View> FoundingCard::viewed() { return std::make_shared<FoundingView>(std::static_pointer_cast<FoundingCard>(shared_from_this())); }

// The choices `given`, made by hand: the guess no longer changes them.
void FoundingCard::library(Library given) {
    chosen_ = true;
    library_ = given;
    restated();
}

// Up to three films or episodes counted, each as it lies now and where the layout of the server
// chosen puts it, those that would move first (an episode with nowhere to go left out); for music
// none, as its names come from tags.
std::vector<std::pair<std::string, std::string>> FoundingCard::examples() const {
    std::vector<std::pair<std::string, std::string>> moving;
    std::vector<std::pair<std::string, std::string>> staying;

    if (library_.holding == Holding::music) return moving;

    const int year = this_year(tal::Port<tal::Clock>{});

    for (const tal::Path& one : census_.samples) {
        const std::string now = under(root_, one);
        const std::string after = marks_kept(placed(named(one, year), library_.server, one.extension()), now);

        if (after.empty()) continue;

        (now == after ? staying : moving).emplace_back(now, after);
    }

    for (std::pair<std::string, std::string>& one : staying) {
        if (moving.size() >= shown_examples) break;

        moving.push_back(std::move(one));
    }

    if (moving.size() > shown_examples) moving.resize(shown_examples);

    return moving;
}

// Founds the library as chosen: setting aside the `.twa` of the old twa first, which the button
// of that card says it does; the card asks to be closed once it is done (`CloseAsked`), or says
// why it was not.
void FoundingCard::found() {
    if (founding_ || shelf_.found == Found::library) return;

    founding_ = true;
    trouble_.clear();
    restated();
    works_.run(founding());
}

// Asks to close the card (`CloseAsked`); the count stops with it.
void FoundingCard::cancel() {
    CloseAsked asked{*this};

    told(asked);
}

// What `.twa` at the root says, then the count.
tal::Task<void> FoundingCard::looked() {
    tal::Task<Shelf> reading = shelf_at(files_, root_);

    shelf_ = co_await std::move(reading);

    if (shelf_.found == Found::library) library_ = shelf_.library;

    restated();

    tal::Task<void> counting = counted();

    co_await std::move(counting);
}

// Counts the folders, films, sound and NFO files under the root, folder after folder, `.twa` and
// what is hidden aside; a folder that cannot be read is passed by. The guess of what the library
// holds follows the count until a choice is made by hand.
tal::Task<void> FoundingCard::counted() {
    std::deque<tal::Path> waiting{root_};

    while (!waiting.empty()) {
        const tal::Path here = std::move(waiting.front());
        std::vector<tal::fs::Entry> found;

        waiting.pop_front();

        try {
            tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(here);

            found = co_await std::move(listing);
        } catch (const tal::Trouble&) {
        }

        std::sort(found.begin(), found.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.text() < other.where.text(); });

        for (const tal::fs::Entry& one : found) {
            const std::string_view name = one.where.name();

            if (name.starts_with(".")) continue;

            if (one.type == tal::fs::Type::folder) {
                waiting.push_back(one.where);
            } else if (video(name)) {
                ++census_.videos;

                if (census_.samples.size() < kept_samples) census_.samples.push_back(one.where);
            } else if (sound(name)) {
                ++census_.sounds;
            } else if (tal::text::lowered(one.where.extension()) == "nfo") {
                ++census_.nfos;
            }
        }

        ++census_.folders;

        if (!chosen_ && shelf_.found != Found::library) library_.holding = guessed(census_);

        if (census_.folders % told_every == 0) restated();
    }

    counting_ = false;
    restated();
}

// Sets the old `.twa` aside when there is one, founds the library and asks to close the card; a
// trouble on the way stays on the card.
tal::Task<void> FoundingCard::founding() {
    try {
        if (shelf_.found == Found::old) {
            tal::Task<tal::Path> moving = set_aside(files_, root_);

            (void)co_await std::move(moving);
        }

        tal::Task<void> making = founded(files_, root_, library_);

        co_await std::move(making);
    } catch (const tal::Trouble& why) {
        trouble_ = why.what();
    }

    founding_ = false;

    if (trouble_.empty()) {
        cancel();

        co_return;
    }

    restated();
}

// The views are told the card changed (`Restated`).
void FoundingCard::restated() {
    Restated made;

    told(made);
}

// The view of founding a library, in the class "founding": its heading, what `.twa` there says
// (the old twa's, set aside on founding; a library already, whose settings are in the options; a
// broken one, written anew), the choices, the examples of names and the buttons "Found" (or "Set
// aside and found") and "Cancel". ↓ off the last choice goes to the buttons, ↑ back, ← → between
// them.
FoundingView::FoundingView(std::shared_ptr<FoundingCard> card) : View(card) {
    add_class("founding");

    tal::Column& column = children().add<tal::Column>();

    heading_ = &column.children().add<tal::Label>();
    heading_->add_class("heading");
    note_ = &column.children().add<tal::Label>();
    note_->wrap = true;
    choices_ = &column.children().add<LibraryChoices>(false);
    examples_heading_ = &column.children().add<tal::Label>(said::library::examples());
    examples_heading_->add_class("heading");
    examples_ = &column.children().add<tal::Column>();
    hint_ = &column.children().add<tal::Label>(said::library::founding_hint());
    hint_->add_class("hint");
    hint_->wrap = true;

    tal::Row& buttons = column.children().add<tal::Row>(2);

    found_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::library::found()));
    found_->primary = true;
    cancel_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::library::cancel()));
    shown();

    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(choices_->on<LibraryChosen>([this](LibraryChosen& what) { founding_card().library(what.library); }));
    hooks_.add(found_->action().on<tal::Run>([this](tal::Run&) { founding_card().found(); }));
    hooks_.add(cancel_->action().on<tal::Run>([this](tal::Run&) { founding_card().cancel(); }));
    hooks_.add(choices_->list().on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::down} || *choices_->list().current + 1 < choices_->list().model().rows()) return;

        what.take();
        found_->focus();
    }));

    for (tal::Button* one : {found_, cancel_})
        hooks_.add(one->on<tal::KeyEvent>([this, one](tal::KeyEvent& what) {
            const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

            if (code == tal::Code::up) choices_->list().focus();
            else if (code == tal::Code::left || code == tal::Code::right) (one == found_ ? cancel_ : found_)->focus();
            else return;

            what.take();
        }));
}

// The focus goes to the choices.
void FoundingView::focus_in() { choices_->list().focus(); }

// The card it shows.
FoundingCard& FoundingView::founding_card() const { return static_cast<FoundingCard&>(card()); }

// Shows the card as it stands: the heading, the note of what is there or of the count, the
// choices with why, the examples, the button that founds (disabled for a library already, or
// while founding) and a trouble when founding failed.
void FoundingView::shown() {
    const FoundingCard& card = founding_card();
    const Census& census = card.census();
    const Shelf& shelf = card.shelf();

    heading_->text = said::library::new_heading(card.root().text());

    std::string note;

    if (shelf.found == Found::old) note = said::library::old();
    else if (shelf.found == Found::library) note = said::library::already();
    else if (shelf.found == Found::broken) note = shelf.trouble + " " + said::library::rewritten_on_founding();

    if (!card.trouble().empty()) note = said::library::unfounded(card.trouble());

    note_->text = note;

    const std::string counted = said::library::counted(std::to_string(census.videos), std::to_string(census.sounds), std::to_string(census.nfos));
    const std::string holding_why = card.counting() ? said::library::counting(std::to_string(census.folders)) + " · " + counted : counted;
    const std::string server_why = census.nfos > 0 ? said::library::nfo_seen() : said::library::server_default();

    choices_->show(card.library(), holding_why, server_why);
    examples_->children().clear();

    const std::vector<std::pair<std::string, std::string>> examples = card.examples();

    if (examples.empty()) {
        examples_->children().add<tal::Label>(card.library().holding == Holding::music ? said::library::music_later() : said::library::no_films()).add_class("hint");
    }

    for (const auto& [now, after] : examples) {
        examples_->children().add<tal::Label>("  " + now).add_class("hint");
        examples_->children().add<tal::Label>((now == after ? "  ✔ " : "  → ") + after);
    }

    found_->action().text(shelf.found == Found::old ? said::library::set_aside_and_found() : said::library::found());
    found_->action().enable(shelf.found != Found::library && !card.busy());
}

}
