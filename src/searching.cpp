#include "searching.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "mediasaid.hpp"
#include "options.hpp"
#include "said.hpp"

namespace twa {

namespace {

using namespace std::chrono_literals;

// How long the typing rests before the sources are asked.
constexpr auto typing_rest = 400ms;

}

// The releases of an album as the table shows them: the fit, the album with its artist, the year,
// the tracks, the country and the medium, the source.
class AlbumSearchForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<std::string>& one = rows_.at(row);

        return column < one.size() ? tal::Entry{one[column], column == 0 ? "fit" : std::string{}, {}, tal::Elide::end, false} : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<std::string>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<std::string>> rows_;
};

// The window that searches the sources of music for the album `name` (in the class "search"), what
// its tracks say of it in `clues`, asked through `inquiry` (`Inquiry::releases`): the artist and
// the album at the top, the releases in order of what speaks for them (`albums_judged`, by the
// tracks), beside them the tracks of the one under the cursor. Asked at once, once the typing
// rests for 400 ms and on Enter in a field, as `SearchForm` is; "Choose" (Enter in the results)
// tells `AlbumIdentified`, Ctrl+Enter the same with the next item wanted, Alt+R asks for the name
// by hand (`ManualAsked`); found nothing, the window says so, with the ways on.
AlbumSearchForm::AlbumSearchForm(std::string name, AlbumClues clues, std::shared_ptr<Inquiry> inquiry)
    : Form(said::search::title(name)), name_(std::move(name)), clues_(std::move(clues)), inquiry_(std::move(inquiry)), rows_(std::make_shared<Rows>()) {
    add_class("search");

    tal::Row& asking = body().children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::artist_field()).add_class("hint");
    artist_ = &asking.children().add<tal::Field>();
    artist_->share(tal::Share{1, 16});
    artist_->text = clues_.artist;
    (void)asking.children().add<tal::Label>(said::search::album_field()).add_class("hint");
    album_ = &asking.children().add<tal::Field>();
    album_->share(tal::Share{1, 20});
    album_->text = clues_.album;
    sources_ = &body().children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    tal::Row& sides = body().children().add<tal::Row>(2);

    sides.share(tal::Share{1, 0});
    results_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_album(), tal::Share{1, 20}, tal::Edge::start},
                                                                                  {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_tracks(), tal::Share{0, 7}, tal::Edge::start},
                                                                                  {said::search::column_release(), tal::Share{0, 10}, tal::Edge::start},
                                                                                  {said::search::column_source(), tal::Share{0, 11}, tal::Edge::start}});
    results_->share(tal::Share{3, 30});
    about_ = &sides.children().add<tal::Label>();
    about_->wrap = true;
    about_->share(tal::Share{2, 24});
    empty_ = &body().children().add<tal::Label>();
    empty_->wrap = true;
    ways_ = &body().children().add<tal::Row>(2);
    (void)body().children().add<tal::Label>(said::search::album_hint()).add_class("hint");

    pick_ = std::make_shared<tal::Action>(said::search::pick());
    pick_next_ = std::make_shared<tal::Action>(said::search::pick_next(), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    again_ = std::make_shared<tal::Action>(said::search::again());
    leave_ = std::make_shared<tal::Action>(said::search::leave());
    back_ = std::make_shared<tal::Action>(said::search::back());
    answer(pick_);
    answer(pick_next_);
    answer(cancel_);
    answer(manual_);

    heard_.add(pick_->on<tal::Run>([this](tal::Run&) { choose(false); }));
    heard_.add(pick_next_->on<tal::Run>([this](tal::Run&) { choose(true); }));
    heard_.add(manual_->on<tal::Run>([this](tal::Run&) {
        ManualAsked asked;

        notified(asked);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(leave_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(again_->on<tal::Run>([this](tal::Run&) { search(); }));
    heard_.add(back_->on<tal::Run>([this](tal::Run&) {
        answered(false);
        focused();
    }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));

    for (tal::Field* one : {artist_, album_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_) typed();
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            search();
        }));
    }

    heard_.add(results_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+Enter")) return;

        what.take();
        choose(true);
    }));
    heard_.add(results_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        choose(false);
    }));
    heard_.add(results_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(results_->current)) pointed();
    }));

    shown();
    search();
}

// The focus goes to the results when there are any, else to the album, once the window is shown.
void AlbumSearchForm::focused() { standing_ = order_.empty() ? standing(*this, *album_) : standing(*this, *results_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size AlbumSearchForm::measure(tal::Limits room) const {
    const int wide = std::max(72, room.most.wide * 9 / 10);
    const int high = std::max(16, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// What is typed, as the clues of the album: the artist and the album typed, the rest of its tracks;
// with an address typed in place of the album, the album its tracks say.
AlbumClues AlbumSearchForm::clues_now() const {
    AlbumClues made = clues_;

    if (!address_like(*album_->text)) made.album = *album_->text;

    made.artist = *artist_->text;

    return made;
}

// The typing changed: the sources are asked once it rests (`paused`).
void AlbumSearchForm::typed() {
    typed_ = true;
    pauses_.cancel();
    pauses_.run(paused());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> AlbumSearchForm::paused() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`sought`), unless a search is under way: that one is asked once more
// after it ends. Nothing without an album.
void AlbumSearchForm::search() {
    pauses_.cancel();

    if (album_->text->empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    shown();
    searches_.run(sought());
}

// The album typed set to `typed` and searched at once (`search`).
void AlbumSearchForm::search_for(std::string typed) {
    filling_ = true;
    album_->text = std::move(typed);
    filling_ = false;
    search();
}

// Asks the sources the releases of what is typed, again while more was typed meanwhile, weighed by
// the tracks: of the artist and the album, or of the address typed in place of the album (a release
// or a group of releases of MusicBrainz, or a page of another site MusicBrainz links to one, said
// over the results); then keeps the answers in the library and shows them, the focus going to them
// after the first search when nothing was typed before it.
tal::Task<void> AlbumSearchForm::sought() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    std::vector<AlbumRelease> made;
    AlbumClues clues;

    do {
        wanted_ = false;
        clues = clues_now();

        const std::string typed = *album_->text;
        const std::optional<Link> link = link_of(typed);
        AlbumAsked asked{clues.artist, clues.album};

        linked_.clear();

        if (link && link->number.kind == "musicbrainz") {
            asked = AlbumAsked{};
            asked.releases.push_back(link->number.id);
            linked_ = said::search::from_link_release(link->site);
        } else if (link && link->number.kind == "musicbrainz-group") {
            asked = AlbumAsked{};
            asked.groups.push_back(link->number.id);
            linked_ = said::search::from_link_group(link->site);
        } else if (address_like(typed)) {
            asked = AlbumAsked{};
            asked.addresses.push_back(std::string{tal::text::trimmed(typed)});
            linked_ = said::search::from_link_page(site_of(typed));
        }

        try {
            tal::Task<std::vector<AlbumRelease>> asking_now = asking->releases(std::move(asked));

            made = co_await std::move(asking_now);
        } catch (const tal::Trouble&) {
            made.clear();
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->kept();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    found_ = std::move(made);
    judged_ = albums_judged(clues, found_);
    searching_ = false;
    ++searches_made_;
    shown();

    if (order_.empty()) co_return;

    results_->current = 0;

    if (!typed_ && searches_made_ == 1) results_->focus();
}

// Shows the window as it stands: whether the sources are asked, the releases in order of what
// speaks for them, and, found nothing, why and what to do then.
void AlbumSearchForm::shown() {
    std::vector<std::vector<std::string>> made;

    order_.clear();

    for (std::size_t at = 0; at < found_.size(); ++at) order_.push_back(at);

    const auto share = [this](std::size_t at) { return at < judged_.certainties.size() ? judged_.certainties[at] : 0.0; };

    std::stable_sort(order_.begin(), order_.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });

    for (const std::size_t at : order_) {
        const AlbumRelease& one = found_[at];
        const std::string year = one.year ? std::to_string(*one.year) : std::string{"—"};
        const std::string release = one.country + (one.country.empty() || one.medium.empty() ? "" : " · ") + one.medium;

        made.push_back({fit_said(share(at)), one.title + " · " + one.artist, year, std::to_string(one.tracks.size()), release, source_named(one.source)});
    }

    rows_->set(std::move(made));
    sources_->text = searching_ ? said::search::searching() : linked_;
    answered(order_.empty() && !searching_ && searches_made_ > 0);
    pick_->enable(!order_.empty());
    pick_next_->enable(!order_.empty());
    pointed();
}

// Found nothing (`empty`): the window says so, with the ways on; else neither shows.
void AlbumSearchForm::answered(bool empty) {
    while (!ways_->children().empty()) retired_.push_back(ways_->children().remove(*ways_->children().begin()));

    empty_->drop_class("warning");
    empty_->text = empty ? said::search::none() + "\n" + said::search::none_hint() : std::string{};

    if (!empty) return;

    (void)ways_->children().add<tal::Button>(again_);
    (void)ways_->children().add<tal::Button>(manual_);
    (void)ways_->children().add<tal::Button>(leave_);
}

// The tracks of the release under the cursor, one under another; nothing without one.
void AlbumSearchForm::pointed() {
    const std::size_t row = *results_->current;

    if (row >= order_.size()) {
        about_->text = std::string{};

        return;
    }

    const AlbumRelease& one = found_[order_[row]];
    std::string made = one.title + " · " + one.artist;

    for (const Released& track : one.tracks) made += "\n" + std::to_string(track.number) + ". " + track.title + (track.length ? "  " + clocked(*track.length) : std::string{});

    about_->text = made;
}

// Chooses the release under the cursor (`AlbumIdentified`), the next item wanted when `next`;
// nothing without one. Whoever takes it closes the window, or says why it cannot (`refused`).
void AlbumSearchForm::choose(bool next) {
    const std::size_t row = *results_->current;

    if (row >= order_.size()) return;

    AlbumIdentified made{found_[order_[row]], next};
    const std::shared_ptr<tal::Node> kept = shared_from_this();

    notified(made);
}

// Says why the release chosen cannot be taken (`why`), with the ways on: typing the name by hand,
// or back to the results; the window stays open.
void AlbumSearchForm::refused(std::string why) {
    answered(false);
    empty_->text = std::move(why);
    empty_->add_class("warning");
    tal::Button& manual = ways_->children().add<tal::Button>(manual_);

    (void)ways_->children().add<tal::Button>(back_);
    standing_ = standing(*this, manual);
}

}
