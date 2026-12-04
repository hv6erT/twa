#include "album.hpp"

#include <cmath>
#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "info.hpp"
#include "item.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The largest cover read from the disk or a file for the picture of the card.
constexpr std::size_t cover_bytes = std::size_t{8} << 20;

// The name of the cover of an album, which every server reads.
constexpr std::string_view cover_name = "cover.jpg";

// `seconds` as "m:ss".
std::string clocked(std::optional<std::chrono::seconds> seconds) {
    if (!seconds) return {};

    const long long all = seconds->count();
    char made[32];

    (void)std::snprintf(made, sizeof made, "%lld:%02lld", all / 60, all % 60);

    return made;
}

// The number of `one` two digits wide ("01"), its disc before it when `discs` ("2-01"); blank
// without a number.
std::string numbered(const Track& one, bool discs) {
    if (!one.number) return "  ";

    char made[32];

    if (discs) (void)std::snprintf(made, sizeof made, "%d-%02d", one.disc.value_or(1), *one.number);
    else (void)std::snprintf(made, sizeof made, "%02d", *one.number);

    return made;
}

// The title `one` is shown by: its tag, else the name of its file.
std::string titled(const Track& one) { return one.title.empty() ? std::string{one.where.stem()} : one.title; }

// What the standing `one` of an album means, as for an item of films ("in place"); an album read
// never waits (`album_recognized`).
std::string standing_word(Standing one) {
    switch (one) {
        case Standing::placed: return said::item::placed();
        case Standing::moving: return said::item::moving();
        case Standing::deciding: return said::item::deciding();
        default: return said::item::unknown();
    }
}

// "1996", or "2011, first 1979" for a reissue; "—" without a year.
std::string year_said_of(const AlbumRelease& one) {
    if (!one.year) return one.first_year ? std::to_string(*one.first_year) : std::string{"—"};

    if (one.first_year && *one.first_year != *one.year) return said::album::reissue(std::to_string(*one.year), std::to_string(*one.first_year));

    return std::to_string(*one.year);
}

// `share` as a percent: "97%".
std::string percent(double share) { return std::to_string(std::lround(share * 100.0)) + "%"; }

// The number `value` as an edit writes it; nought takes it away.
std::uint32_t written_number(const std::optional<int>& value) { return value && *value > 0 ? static_cast<std::uint32_t>(*value) : 0U; }

}

// What writing the tags of `after` over those of `now` changes: each field that differs, an empty
// text or a nought taking one away; the date given as the year (the date as the file has it kept
// when the year stays).
tal::meta::Edit tags_edit(const Track& now, const Track& after) {
    tal::meta::Edit made;
    const auto text = [](std::optional<std::string>& into, const std::string& was, const std::string& is) {
        if (was != is) into = is;
    };
    const auto number = [](std::optional<std::uint32_t>& into, const std::optional<int>& was, const std::optional<int>& is) {
        if (written_number(was) != written_number(is)) into = written_number(is);
    };

    text(made.title, now.title, after.title);
    text(made.artist, now.artist, after.artist);
    text(made.album_artist, now.album_artist, after.album_artist);
    text(made.album, now.album, after.album);
    text(made.recording_id, now.recording_id, after.recording_id);
    text(made.release_id, now.release_id, after.release_id);

    if (now.year != after.year) made.date = after.year ? std::to_string(*after.year) : std::string{};

    number(made.track, now.number, after.number);
    number(made.tracks, now.numbers, after.numbers);
    number(made.disc, now.disc, after.disc);
    number(made.discs, now.discs, after.discs);

    return made;
}

// The tags of `now` that `after` (`tags_edit`) changes, as they are: what writes them back.
tal::meta::Edit tags_before(const Track& now, const tal::meta::Edit& after) {
    tal::meta::Edit made;

    if (after.title) made.title = now.title;

    if (after.artist) made.artist = now.artist;

    if (after.album_artist) made.album_artist = now.album_artist;

    if (after.album) made.album = now.album;

    if (after.recording_id) made.recording_id = now.recording_id;

    if (after.release_id) made.release_id = now.release_id;

    if (after.date) made.date = now.date.empty() && now.year ? std::to_string(*now.year) : now.date;

    if (after.track) made.track = written_number(now.number);

    if (after.tracks) made.tracks = written_number(now.numbers);

    if (after.disc) made.disc = written_number(now.disc);

    if (after.discs) made.discs = written_number(now.discs);

    return made;
}

// An album card on `files`, asking `sources` (those that know albums answer); it shows nothing
// until it follows a folder card or is shown an album.
AlbumCard::AlbumCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources) : files_(std::move(files)) { consult(std::move(sources)); }

// Stops the look-ups and the writing before the rest goes.
AlbumCard::~AlbumCard() {
    looks_.cancel();
    writes_.cancel();
}

// An album card out of its record in a layout: its id and the card it follows.
std::shared_ptr<AlbumCard> AlbumCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<AlbumCard>(std::move(files));

    made->named_from(record);
    made->followed_from(record);

    return made;
}

// The sign of the album in the strip of its pane: ♫.
std::string AlbumCard::sign() const { return "♫"; }

// "Album" with the arrow to the pane followed; else "Album: " and the name of its folder.
std::string AlbumCard::title() const {
    if (!source_id().empty() || !folder_) return arrowed(said::album::title());

    return said::album::title() + ": " + std::string{folder_->name()};
}

// The card as the layout keeps it: its kind and id and the card followed.
tal::json::Value AlbumCard::saved() const {
    tal::json::Value made = recorded();

    followed_into(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> AlbumCard::viewed() { return std::make_shared<AlbumView>(std::static_pointer_cast<AlbumCard>(shared_from_this())); }

// The numbers the cover is asked by: the release chosen, then its group.
std::vector<Identity> AlbumCard::identities() const {
    std::vector<Identity> made;

    if (picked_ && *picked_ < releases_.size()) {
        made.push_back(Identity{"musicbrainz", releases_[*picked_].id});

        if (!releases_[*picked_].group_id.empty()) made.push_back(Identity{"musicbrainz-group", releases_[*picked_].group_id});
    } else if (!tracks_.empty() && !tracks_.front().release_id.empty()) {
        made.push_back(Identity{"musicbrainz", tracks_.front().release_id});
    }

    return made;
}

// The tracks as their tags would be written: as the release chosen gives them (`retagged`), each
// with the title typed for it in its row.
std::vector<Track> AlbumCard::planned() const {
    std::vector<Track> made = picked_ && *picked_ < releases_.size() ? retagged(tracks_, releases_[*picked_]) : tracks_;

    for (const auto& [at, title] : typed_)
        if (at < made.size()) made[at].title = title;

    return made;
}

// How many tracks writing the tags would change.
std::size_t AlbumCard::changes() const {
    const std::vector<Track> after = planned();
    std::size_t made = 0;

    for (std::size_t at = 0; at < tracks_.size(); ++at)
        if (tags_edit(tracks_[at], after[at]) != tal::meta::Edit{}) ++made;

    return made;
}

// Asks `sources` from now on, in their order; the album shown is asked again.
void AlbumCard::consult(std::vector<std::shared_ptr<Source>> sources) {
    std::vector<std::string> ids;
    std::vector<std::string> before;

    for (const auto& one : sources) ids.emplace_back(one->id());

    for (const auto& one : sources_) before.emplace_back(one->id());

    if (ids == before && (inquiry_ != nullptr || sources.empty())) return;

    sources_ = std::move(sources);
    inquiry_.reset();

    if (stage_ == Stage::ready) looks_.run(asked(generation_, false));
}

// Chooses the release `release` for the tags; again, chooses none.
void AlbumCard::pick(std::size_t release) {
    if (release >= releases_.size() || stage_ == Stage::writing) return;

    picked_ = picked_ == release ? std::nullopt : std::optional<std::size_t>{release};
    restated();
}

// The title `title` for the track `track`, over the one the release gives.
void AlbumCard::retitle(std::size_t track, std::string title) {
    if (track >= tracks_.size() || stage_ == Stage::writing) return;

    typed_[track] = std::move(title);
    restated();
}

// Writes the tags of every track they change, in the background (`writing`).
void AlbumCard::write() {
    if (stage_ != Stage::ready) return;

    if (changes() == 0) return;

    stage_ = Stage::writing;
    written_ = 0;
    restated();
    writes_.run(writing(planned()));
}

// Asks the sources again, past the answer kept.
void AlbumCard::ask_again() {
    if (stage_ == Stage::ready && !asking_) looks_.run(asked(generation_, true));
}

// Asks for the window of the covers (`CoverAsked`).
void AlbumCard::ask_cover() {
    if (!folder_ || stage_ == Stage::none || stage_ == Stage::reading) return;

    CoverAsked made{*this};

    told(made);
}

// Asks for the window that searches the sources for the album (`AlbumSearchAsked`); nothing while
// it is read or written, or without a source to ask.
void AlbumCard::ask_search() {
    if (stage_ != Stage::ready || inquiry_ == nullptr) return;

    AlbumSearchAsked made{*this};

    told(made);
}

// The release `chosen` found by a search, for the tags: among the releases (in place of the same
// one), weighed again with them by the tracks, and picked.
void AlbumCard::take(AlbumRelease chosen) {
    if (stage_ != Stage::ready) return;

    const auto same = std::find_if(releases_.begin(), releases_.end(), [&chosen](const AlbumRelease& one) { return one.source == chosen.source && one.id == chosen.id; });
    std::size_t at = static_cast<std::size_t>(same - releases_.begin());

    if (same == releases_.end()) releases_.push_back(std::move(chosen));
    else *same = std::move(chosen);

    const std::string album = known_.name.title.empty() && !tracks_.empty() ? tracks_.front().album : known_.name.title;

    judged_ = albums_judged(AlbumClues{known_.artist, album, known_.name.year, tracks_}, releases_);
    picked_ = at;
    restated();
}

// Reads the album shown again, as the disk has it now.
void AlbumCard::relook() {
    if (entry_) shown(entry_);
}

// The album card fits a folder of a library of music; while it writes, any.
bool AlbumCard::fitting(const FolderCard& source) const { return busy() || source.music(); }

// Shows the album of `entry`: read in the background (`read`); nothing for no entry. The titles
// typed and what the last writing did stay while the same entry is shown again.
void AlbumCard::shown(std::optional<tal::fs::Entry> entry) {
    const bool same = entry && entry_ && entry->where.same(entry_->where);

    ++generation_;
    looks_.cancel();

    if (!same) {
        written_ = 0;
        trouble_.clear();
        typed_.clear();
    }

    entry_ = entry;
    folder_.reset();
    tracks_.clear();
    known_ = Recognized{};
    releases_.clear();
    judged_ = AlbumJudged{};
    picked_.reset();
    asking_ = false;
    silent_ = false;
    cover_.clear();
    cover_there_ = false;
    ++pictured_;

    if (stage_ != Stage::writing) stage_ = entry ? Stage::reading : Stage::none;

    restated();
    retitled();

    if (entry) looks_.run(read(std::move(*entry), generation_));
}

// Tells the views to show the card anew.
void AlbumCard::restated() {
    Restated made;

    told(made);
}

// The album of `entry` read: the folder of an album (its tracks and discs, `album_tracks`), or a
// track alone; nothing outside a library of music, nor for a folder without tracks (the library
// itself, an artist's folder). Then how it lies (`album_recognized`), its cover (cover.jpg, else
// the picture in its first track) and, from the sources, its releases (`asked`). Nothing once
// another entry is shown (`generation`).
tal::Task<void> AlbumCard::read(tal::fs::Entry entry, std::uint64_t generation) {
    const bool folder = entry.type == tal::fs::Type::folder || (entry.type == tal::fs::Type::link && entry.reach == tal::fs::Type::folder);
    const tal::Path place = folder ? entry.where : entry.where.parent();
    const int now = this_year(tal::Port<tal::Clock>{});
    std::optional<std::pair<tal::Path, Shelf>> shelf;

    if (!folder && !sound(entry.where.name())) {
        stage_ = Stage::none;
        restated();

        co_return;
    }

    try {
        shelf = co_await shelf_of(files_, place);
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    if (!shelf || shelf->second.found != Found::library || shelf->second.library.holding != Holding::music) {
        stage_ = Stage::none;
        restated();

        co_return;
    }

    std::vector<Track> tracks;

    if (folder) {
        tracks = co_await album_tracks(files_, place, now);
    } else {
        Track one;

        one.where = entry.where;

        try {
            const tal::meta::Description told_of = co_await tal::meta::described(entry.where, files_);

            one = track_of(entry.where, told_of, now);
        } catch (const tal::Trouble&) {
        }

        tracks.push_back(std::move(one));
    }

    if (generation != generation_) co_return;

    if (tracks.empty()) {
        stage_ = Stage::none;
        restated();

        co_return;
    }

    Recognized known = co_await album_recognized(files_, shelf->first, place, tracks, now);

    if (!folder) {
        const std::string mine = under(shelf->first, entry.where);

        std::erase_if(known.inside, [&mine](const auto& pair) { return pair.first != mine; });
    }

    tal::Bytes picture;
    bool there = false;

    try {
        picture = co_await files_->read(place / cover_name);
        there = true;
    } catch (const tal::Trouble&) {
    }

    if (!there && !tracks.empty()) {
        try {
            picture = co_await tal::meta::pictured(tracks.front().where, 0, files_);
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    if (picture.size() > cover_bytes) picture.clear();

    folder_ = place;
    root_ = shelf->first;
    tracks_ = std::move(tracks);
    known_ = std::move(known);
    cover_ = std::move(picture);
    cover_there_ = there;
    ++pictured_;

    if (stage_ == Stage::reading) stage_ = Stage::ready;

    restated();
    retitled();

    if (!tracks_.empty()) co_await asked(generation, false);
}

// The releases of the album from the sources (asked `again` past the answer kept), weighed against
// the album on the disk (`albums_judged`); the best one chosen when it is certain or close. The
// sources are silent without an inquiry or when every one failed. Nothing once another album is
// shown.
tal::Task<void> AlbumCard::asked(std::uint64_t generation, bool again) {
    if (inquiry_ == nullptr && !sources_.empty()) inquiry_ = std::make_shared<Inquiry>(files_, root_, sources_);

    const std::shared_ptr<Inquiry> asking = inquiry_;

    if (asking == nullptr) {
        silent_ = true;
        restated();

        co_return;
    }

    asking_ = true;
    silent_ = false;
    restated();

    std::vector<AlbumRelease> got;
    bool failed = false;
    const std::string artist = known_.artist;
    const std::string album = known_.name.title.empty() && !tracks_.empty() ? tracks_.front().album : known_.name.title;

    try {
        const AlbumAsked about{artist, album};

        got = co_await asking->releases(about, again);
    } catch (const tal::Trouble&) {
        failed = true;
    }

    try {
        co_await asking->kept();
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    asking_ = false;
    silent_ = failed;
    releases_ = std::move(got);
    judged_ = albums_judged(AlbumClues{artist, album, known_.name.year, tracks_}, releases_);
    picked_ = !releases_.empty() && judged_.verdict != Verdict::none ? std::optional<std::size_t>{judged_.best} : std::nullopt;
    restated();
}

// Writes the tags `after` into every track they change, one by one: each change noted with the
// tags before it, so that the journal writes them back; the journal gets what was written as one
// entry (`Journaled`), even when a file fails (which stops it, its trouble kept), and the album is
// read again.
tal::Task<void> AlbumCard::writing(std::vector<Track> after) {
    std::vector<Operation::Trace> traces;
    std::string failed;
    const std::vector<Track> before = tracks_;

    for (std::size_t at = 0; at < before.size() && at < after.size(); ++at) {
        const tal::meta::Edit edit = tags_edit(before[at], after[at]);

        if (edit == tal::meta::Edit{}) continue;

        try {
            co_await tal::meta::written(before[at].where, edit, {}, files_);
        } catch (const tal::Trouble& why) {
            failed = why.what();
        }

        if (!failed.empty()) break;

        Operation::Trace trace{Operation::Deed::altered, before[at].where, before[at].where, {}, {}, {}};

        trace.before.tags = tags_before(before[at], edit);
        trace.after.tags = edit;
        traces.push_back(std::move(trace));
        ++written_;
        restated();
    }

    if (!traces.empty()) {
        Journaled made{Journal::Act::alter, std::move(traces)};

        told(made);
    }

    stage_ = Stage::ready;
    trouble_ = failed;

    if (entry_) shown(entry_);
    else restated();
}

// The lines of the card, given whole.
class AlbumView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The text of the line `row`.
    [[nodiscard]] const std::string& text(std::size_t row) const { return rows_.at(row).text; }

private:
    std::vector<tal::Entry> rows_;
};

// The lines with a field over the title after the arrow of the track whose title is changed.
class AlbumView::Sheet : public tal::Table {
public:
    explicit Sheet(std::shared_ptr<Lines> lines) : tal::Table(std::move(lines), std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}}) {}

    // The row whose title the field covers, and where in the row the field begins.
    std::optional<std::size_t> covered;
    int from = 0;

    // Whether the field takes the focus once it is laid out.
    bool focusing = false;

protected:
    // The lines, then the field over the row covered while it is seen; else the field gets no room.
    void arrange(tal::Area inside) override {
        tal::Table::arrange(inside);

        for (tal::Node& one : children()) {
            const bool seen = covered && *covered >= top() && *covered < top() + window();
            const int wide = inside.size.wide - from - 1;

            if (!seen || wide <= 0) {
                one.placed(tal::Area{inside.at, {0, 0}});

                continue;
            }

            one.placed(tal::Area{{inside.at.x + from, inside.at.y + static_cast<int>(*covered - top())}, {wide, 1}});
        }
    }
};

// The view of the card, in the class "album", as the properties of a film lay theirs out. The head:
// the cover; beside it the artist and the album (class "title") with the year after them, the
// chips of what the album is (`ChipFlow`: the format, the tracks, MusicBrainz, lit while it is
// asked), and the state (its standing, MusicBrainz, the tags written). Under the head the lines
// across the card (its releases to be chosen by a digit, its tracks now and after the tags, the
// files where the layout wants them), then the hint and the answers ("Write tags", "Cover from the
// source…", "Ask again"). Enter on a track changes its title in its row; Ctrl+S writes the tags. A
// button taken out as the card changes is kept until the view is laid out again.
AlbumView::AlbumView(std::shared_ptr<AlbumCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("album");

    tal::Column& column = children().add<tal::Column>();
    tal::Row& head = column.children().add<tal::Row>(1);

    picture_ = &head.children().add<HeadPicture>();
    picture_->vacant = Cover::square;

    tal::Column& told = head.children().add<tal::Column>();

    told.share(tal::Share{1, 10});

    tal::Row& named = told.children().add<tal::Row>(1);

    title_ = &named.children().add<tal::Label>();
    title_->add_class("title");
    year_ = &named.children().add<tal::Label>();
    year_->add_class("hint");
    year_->elide = tal::Elide::end;
    year_->share(tal::Share{1, 0});
    chips_ = &told.children().add<ChipFlow>();
    standing_ = &told.children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;
    sheet_ = &column.children().add<Sheet>(lines_);
    sheet_->heading = false;
    sheet_->share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>(said::album::hint());
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    save_ = std::make_shared<tal::Action>(said::album::save("0"));
    cover_ = std::make_shared<tal::Action>(said::album::cover());
    again_ = std::make_shared<tal::Action>(said::album::again());
    search_ = std::make_shared<tal::Action>(said::album::search());

    hooks_.add(save_->on<tal::Run>([this](tal::Run&) { album().write(); }));
    hooks_.add(cover_->on<tal::Run>([this](tal::Run&) { album().ask_cover(); }));
    hooks_.add(again_->on<tal::Run>([this](tal::Run&) { album().ask_again(); }));
    hooks_.add(search_->on<tal::Run>([this](tal::Run&) { album().ask_search(); }));
    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(sheet_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (editor_ == nullptr && what.row < tracks_of_.size() && tracks_of_[what.row]) edit(*tracks_of_[what.row]);
    }));
    hooks_.add(sheet_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (editor_ != nullptr) return;

        const char32_t letter = what.key.letter();

        if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{}) {
            what.take();
            album().pick(static_cast<std::size_t>(letter - U'1'));

            return;
        }

        if (what.key == *tal::Key::from_string("Ctrl+S")) {
            what.take();
            album().write();
        }
    }));
    shown();
}

// The focus goes to the lines.
void AlbumView::focus_in() { sheet_->focus(); }

// The card shown.
AlbumCard& AlbumView::album() const { return static_cast<AlbumCard&>(card()); }

// The table of the lines.
tal::Table& AlbumView::table() const { return *sheet_; }

// The texts of the lines, in order.
std::vector<std::string> AlbumView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// Shows the head, the lines, the cover and the answers as the card stands.
void AlbumView::shown() {
    const AlbumCard& card = album();
    std::vector<tal::Entry> made;
    std::vector<std::optional<std::size_t>> tracks;
    const auto line = [&made, &tracks](std::string text, std::string part = {}, std::optional<std::size_t> track = std::nullopt) {
        made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false});
        tracks.push_back(track);
    };

    if (editor_ != nullptr) ended(false);

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    std::string title;
    std::string year;
    std::vector<SheetChip> chips;
    std::string standing;

    if (card.stage() == AlbumCard::Stage::none) {
        standing = said::album::none();
    } else if (card.stage() == AlbumCard::Stage::reading && card.tracks().empty()) {
        standing = said::album::reading();
    } else {
        const Recognized& known = card.known();
        const std::string many = std::to_string(card.releases().size());

        title = known.artist + " · " + known.name.title;

        if (known.name.year) year = "(" + std::to_string(*known.name.year) + ")";

        if (!known.format.empty()) chips.push_back(SheetChip{known.format});

        chips.push_back(SheetChip{said::shelf::tracks(card.tracks().size(), std::to_string(card.tracks().size()))});
        chips.push_back(card.asking() ? SheetChip{said::album::chips::asking(), true} : SheetChip{said::album::chips::brainz(many)});
        standing = std::string{standing_sign(known.standing)} + " " + standing_word(known.standing) + " · ";

        if (card.asking()) standing += said::album::asking();
        else if (card.silent()) standing += said::album::silent();
        else if (card.releases().empty()) standing += said::album::unknown();
        else standing += said::album::releases(card.releases().size(), many);

        if (card.stage() == AlbumCard::Stage::writing) standing += " · " + said::album::writing(std::to_string(card.written()), std::to_string(card.changes() + card.written()));
        else if (!card.trouble().empty()) standing += " · " + said::album::failed(card.trouble());
        else if (card.written() > 0) standing += " · " + said::album::written(std::to_string(card.written()));

        if (!card.releases().empty()) {
            line(said::album::release_group(), "group");

            for (std::size_t at = 0; at < card.releases().size() && at < 9; ++at) {
                const AlbumRelease& one = card.releases()[at];
                const std::string where = one.country + (one.country.empty() || one.medium.empty() ? "" : " ") + one.medium;
                const std::string counted = said::shelf::tracks(one.tracks.size(), std::to_string(one.tracks.size()));
                const bool chosen = card.picked() == at;

                line(std::string{chosen ? "● " : "  "} + said::album::release(std::to_string(at + 1), one.title, one.artist, year_said_of(one), where.empty() ? "—" : where, counted), std::string{});

                if (at < card.judged().weighings.size() && at < card.judged().certainties.size()) {
                    const AlbumWeighing& weighed = card.judged().weighings[at];

                    line("     " + said::album::why(percent(card.judged().certainties[at]), std::to_string(weighed.near), std::to_string(weighed.timed)), "hint");
                }
            }
        }

        line(said::album::tracks_group(), "group");

        const std::vector<Track> after = card.planned();
        const bool discs = std::any_of(after.begin(), after.end(), [](const Track& one) { return one.disc.value_or(1) > 1; });

        for (std::size_t at = 0; at < card.tracks().size(); ++at) {
            const Track& now = card.tracks()[at];
            const Track& then = after[at];
            const bool changing = tags_edit(now, then) != tal::meta::Edit{};

            line(numbered(now, discs) + "  " + titled(now) + "  → " + titled(then) + "  " + clocked(now.length), changing ? std::string{} : "hint", at);
        }

        line(said::album::files_group(), "group");

        bool moving = false;

        for (const auto& [from, to] : known.inside)
            if (from != to) {
                line("  " + said::album::file(to, from));
                moving = true;
            }

        if (!moving) line("  " + said::album::in_place(), "hint");

        line("  " + (card.cover_there() ? said::album::cover_there() : card.cover().empty() ? said::album::cover_none() : said::album::cover_embedded()), "hint");
    }

    title_->text = title;
    year_->text = year;
    chips_->set(chips);
    standing_->text = standing;
    lines_->set(std::move(made));
    tracks_of_ = std::move(tracks);

    if (card.pictured() != pictured_) {
        pictured_ = card.pictured();

        if (card.cover().empty()) picture_->clear();
        else picture_->hold(card.cover());
    }

    const bool ready = card.stage() != AlbumCard::Stage::none && card.stage() != AlbumCard::Stage::reading && card.stage() != AlbumCard::Stage::writing;

    if (ready && card.changes() > 0) {
        save_->text(said::album::save(std::to_string(card.changes())));
        (void)answers_->children().add<tal::Button>(save_);
    }

    if (ready) (void)answers_->children().add<tal::Button>(cover_);

    if (ready && !card.asking() && card.inquiry() != nullptr) (void)answers_->children().add<tal::Button>(again_);

    if (ready && card.stage() == AlbumCard::Stage::ready && card.inquiry() != nullptr) (void)answers_->children().add<tal::Button>(search_);
}

// Changes the title of `track` in its row: a field over its title after the arrow, with the title
// it would have; Enter takes it (`AlbumCard::retitle`), Esc leaves it.
void AlbumView::edit(std::size_t track) {
    const auto row = std::find(tracks_of_.begin(), tracks_of_.end(), std::optional<std::size_t>{track});

    if (row == tracks_of_.end() || track >= album().tracks().size()) return;

    const std::size_t at = static_cast<std::size_t>(row - tracks_of_.begin());
    const std::string& text = lines_->text(at);
    const std::size_t arrow = text.find("→ ");
    const std::vector<Track> after = album().planned();

    if (arrow == std::string::npos) return;

    editing_ = track;
    sheet_->covered = at;
    sheet_->current = at;
    sheet_->from = static_cast<int>(tal::text::width(std::string_view{text}.substr(0, arrow + std::string_view{"→ "}.size())));
    editor_ = &sheet_->children().add<tal::Field>(titled(after[track]));
    editor_->share(tal::Share{1, 1});
    editor_->cursor = editor_->text->size();
    hint_->text = said::album::editing();
    edits_.add(editor_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == *tal::Key::from_string("Enter")) {
            what.take();
            ended(true);
        } else if (what.key == *tal::Key::from_string("Escape")) {
            what.take();
            ended(false);
        }
    }));
    edits_.add(editor_->on<tal::Arranged>([this](tal::Arranged&) {
        if (editor_ == nullptr || !sheet_->focusing || !editor_->focusable()) return;

        sheet_->focusing = false;
        editor_->focus();
    }));
    sheet_->focusing = true;
}

// Ends the change of a title: taken (`taking`) into the card, or left; the field goes.
void AlbumView::ended(bool taking) {
    if (editor_ == nullptr) return;

    const std::string text = *editor_->text;
    const std::optional<std::size_t> track = editing_;
    tal::Field* going = editor_;

    edits_ = tal::Hooks{};
    editor_ = nullptr;
    editing_.reset();
    sheet_->covered.reset();
    sheet_->focusing = false;
    hint_->text = said::album::hint();
    retired_.push_back(sheet_->children().remove(*going));
    sheet_->focus();

    if (taking && track) album().retitle(*track, text);
}

}
