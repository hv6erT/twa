#include "seeking.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <utility>

#include "tal/clock.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "options.hpp"
#include "said.hpp"
#include "tidying.hpp"

// What the sources say of a film or a series being sought (`WorkSeeking`), or of an album
// (`AlbumSeeking`), without a view of it: what is typed, how the sources answer, the results in
// order and the details of the one pointed at. Each change is told (`SeekingChanged`), for the
// parts of a pane that show it.
namespace twa {

namespace {

using namespace std::chrono_literals;

// How long the typing rests before the sources are asked.
constexpr auto typing_rest = 400ms;

// How many editions of a book are listed at most.
constexpr std::size_t most_editions = 12;

// How long a result stays pointed at before its details are asked.
constexpr auto pointing_rest = 250ms;

// The year typed in `text`, or none when it is no year.
std::optional<int> year_typed(const std::string& text) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

    if (text.empty() || fault != std::errc{} || end != text.data() + text.size() || made < 1800 || made > 3000) return std::nullopt;

    return made;
}

// The numbers of `one` at the sources: its own, then those its source knows elsewhere.
std::vector<Identity> numbers_of(const Candidate& one) {
    std::vector<Identity> made{Identity{one.source, one.id}};

    for (const Identity& number : one.numbers)
        if (std::find(made.begin(), made.end(), number) == made.end()) made.push_back(number);

    return made;
}

}

// `said` with its candidate `candidate` chosen by hand: certain, with its own share.
Consulted chosen_of(Consulted said, std::size_t candidate) {
    said.judged.best = candidate;
    said.judged.verdict = Verdict::certain;
    said.judged.certainty = candidate < said.judged.certainties.size() ? said.judged.certainties[candidate] : 0.0;

    return said;
}

// The candidates of `said`, the one the most speaks for first (`Judged::certainties`).
std::vector<std::size_t> ordered(const Consulted& said) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < said.candidates.size(); ++at) made.push_back(at);

    const auto share = [&said](std::size_t at) { return at < said.judged.certainties.size() ? said.judged.certainties[at] : 0.0; };

    std::stable_sort(made.begin(), made.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });

    return made;
}

// How much a share `certainty` speaks for a candidate, in three dots: "●●○".
std::string fit_said(double certainty) {
    const int full = std::clamp(static_cast<int>(std::lround(certainty * 3.0)), 0, 3);
    std::string made;

    for (int at = 0; at < 3; ++at) made += at < full ? "●" : "○";

    return made;
}

// The seeking of the item recognized as `known`, its name once chosen laid out for `server`, asked
// through `inquiry` and titled as `titling` rules: the title and the year from its name, the kind
// its form is (a series sought as series, else films); what the sources said of it already
// (`answered`, even when it was nothing) is what it has found, unasked.
WorkSeeking::WorkSeeking(Recognized known, Server server, Titling titling, std::shared_ptr<Inquiry> inquiry)
    : known_(std::move(known)),
      server_(server),
      titling_(titling),
      inquiry_(std::move(inquiry)),
      seeking_(known_.form() == twa::Form::series ? Seeking::series : Seeking::films),
      heard_from_(inquiry_->sources().size(), Heard::waiting),
      counted_(inquiry_->sources().size(), 0) {
    const Clues clues = known_.clues();

    title_ = clues.title;
    year_ = clues.year ? std::to_string(*clues.year) : std::string{};

    if (!known_.consulted) return;

    found_ = *known_.consulted;
    order_ = ordered(found_);

    for (std::size_t at = 0; at < heard_from_.size(); ++at) {
        const std::string id{inquiry_->sources()[at]->id()};
        const auto said_by = [&id](const std::vector<std::string>& ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };

        heard_from_[at] = said_by(found_.answered) ? Heard::answered : said_by(found_.silent) ? Heard::silent : Heard::waiting;
        counted_[at] = static_cast<std::size_t>(std::count_if(found_.candidates.begin(), found_.candidates.end(), [&id, &said_by](const Candidate& one) { return one.source == id || said_by(one.also_at); }));
    }
}

// What the file says beside its name: the size of its picture, its length, what went from its name
// (`Named::tail`, `Named::dated`); empty when it says nothing.
std::string WorkSeeking::file_said() const {
    const Clues clues = known_.clues();
    std::vector<std::string> from;

    if (!clues.picture.empty()) from.push_back(clues.picture);

    if (clues.length) from.push_back(clock_of(*clues.length));

    if (!known_.name.tail.empty()) from.push_back(known_.name.dated ? said::search::without_both(known_.name.tail) : said::search::without_tail(known_.name.tail));
    else if (known_.name.dated) from.push_back(said::search::without_date());

    std::string made;

    for (const std::string& one : from) made += (made.empty() ? "" : " · ") + one;

    return made.empty() ? std::string{} : said::search::from_file(made);
}

// The details the sources gave of the candidate `candidate`: none when it was not asked yet, an
// empty one when they gave nothing.
const std::optional<Details>* WorkSeeking::details(std::size_t candidate) const {
    const auto held = details_.find(candidate);

    return held == details_.end() ? nullptr : &held->second;
}

// What is typed, as the clues of a search: the title and the year typed, the rest of the file. With
// a link typed in place of the title, the file's own title (the work is asked by its number), or
// the title the address spells when it is searched by its name (`link_named`).
Clues WorkSeeking::clues() const {
    Clues made = known_.clues();
    const std::optional<int> year = year_typed(year_);

    if (!link_) {
        made.title = title_;
        made.year = year;
    } else if (link_named_) {
        made.title = link_->title;
        made.year = year ? year : link_->year;
    } else if (year) {
        made.year = year;
    }

    return made;
}

// The item as it stands once the candidate `candidate` is chosen: named by the title and the year
// typed where the candidate bears them out, else by the candidate's (`settled`), by the season and
// the episode of the link when it names one, its name laid out for the server.
Recognized WorkSeeking::chosen(std::size_t candidate) const {
    Recognized base = known_;
    const Clues typed = clues();

    base.name.title = typed.title;
    base.name.year = typed.year;
    base.described_year.reset();

    if (link_ && link_->episode) {
        base.name.season = link_->season;
        base.name.episode = link_->episode;
        base.name.episode_title.clear();
    }

    return settled(std::move(base), chosen_of(found_, candidate), server_, titling_);
}

// What speaks for the candidate `candidate` and against it (`evidence_said`), weighed against what
// is typed (against the file, for a work found by a link, the link first); empty without its
// weighing.
std::string WorkSeeking::evidence(std::size_t candidate) const {
    if (candidate >= found_.candidates.size() || candidate >= found_.judged.weighings.size()) return {};

    std::string made = evidence_said(by_link() ? known_.clues() : clues(), found_.candidates[candidate], found_.judged.weighings[candidate]);

    if (by_link()) made = said::search::link_evidence(link_->site, link_->number.id) + " ✔" + (made.empty() ? std::string{} : " · " + made);

    return made;
}

// The title and the year typed set to `title` and `year`: the sources are asked once the typing
// rests (`search_after_rest`).
void WorkSeeking::take_typed(std::string title, std::string year) {
    if (title == title_ && year == year_) return;

    title_ = std::move(title);
    year_ = std::move(year);
    pauses_.cancel();
    pauses_.run(search_after_rest());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> WorkSeeking::search_after_rest() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`ask_sources`), unless a search is under way: that one is asked once more
// after it ends. Nothing without a title; an address twa does not know (`address_like`, or one of
// music) is said to be such, and nothing is asked.
void WorkSeeking::search() {
    pauses_.cancel();

    if (title_.empty()) return;

    const std::optional<Link> parsed = link_of(title_);

    unrecognized_ = parsed ? parsed->music : address_like(title_);

    if (unrecognized_) {
        searches_.cancel();
        searching_ = false;
        wanted_ = false;
        link_.reset();
        link_named_ = false;
        found_ = Consulted{};
        order_.clear();
        details_.clear();
        heard_from_.assign(heard_from_.size(), Heard::waiting);
        tell_part(SeekingChanged::Part::results);

        return;
    }

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    tell_part(SeekingChanged::Part::asking);
    searches_.run(ask_sources());
}

// The title typed set to `typed` and searched at once (`search`).
void WorkSeeking::search_for(std::string typed) {
    title_ = std::move(typed);
    search();
}

// Seeks the kind `how` from now on, the sources asked again when it changed.
void WorkSeeking::seek(Seeking how) {
    if (how == seeking_) return;

    seeking_ = how;
    tell_part(SeekingChanged::Part::asking);
    search();
}

// Points at the candidate `candidate`, or at none: its details are asked once it stays pointed at a
// while, unless they are known or asked already.
void WorkSeeking::point(std::optional<std::size_t> candidate) {
    pointed_ = candidate;
    details_pauses_.cancel();

    if (!candidate || details_.contains(*candidate) || detailing_) return;

    details_pauses_.run(ask_details_later());
}

// Asks the details of the candidate pointed at once it stayed so (`ask_details`).
tal::Task<void> WorkSeeking::ask_details_later() {
    co_await tal::after(pointing_rest);

    if (!pointed_ || details_.contains(*pointed_) || detailing_) co_return;

    detailing_ = pointed_;
    tell_part(SeekingChanged::Part::details);
    details_asks_.run(ask_details(*pointed_));
}

// What the sources say in detail of the candidate `candidate` (by its numbers), kept for it; none
// when they fail; nothing kept when the results changed meanwhile. Then the candidate pointed at
// now, which may be another, is asked for in turn.
tal::Task<void> WorkSeeking::ask_details(std::size_t candidate) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const Candidate one = found_.candidates[candidate];
    const Consulted was = found_;
    std::optional<Details> got;

    try {
        tal::Task<std::optional<Details>> asking_details = asking->details(one.form, numbers_of(one));

        got = co_await std::move(asking_details);
    } catch (const tal::Trouble&) {
    }

    detailing_.reset();

    if (found_ == was) details_[candidate] = std::move(got);

    tell_part(SeekingChanged::Part::details);
    point(pointed_);
}

// Asks the sources what is typed (`consult`), again while more was typed meanwhile; then keeps the
// answers in the library and holds the results. A link typed asks for its work by its number
// (`ask_by_link`), the kind sought following what the address tells; when no source knows the
// number, or the address gives no number, the title and the year it spells are searched (the year
// set when none is typed).
tal::Task<void> WorkSeeking::ask_sources() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    Consulted made;

    do {
        wanted_ = false;
        link_ = link_of(title_);
        link_named_ = false;
        unknown_to_.clear();

        if (link_ && link_->form) seeking_ = *link_->form == twa::Form::film ? Seeking::films : Seeking::series;

        tell_part(SeekingChanged::Part::asking);

        try {
            if (link_ && !link_->number.kind.empty()) {
                tal::Task<Consulted> asking_link = ask_by_link(*link_, seeking_);

                made = co_await std::move(asking_link);
            }

            if (link_ && made.candidates.empty() && !link_->title.empty()) {
                link_named_ = true;

                if (link_->year && year_.empty()) year_ = std::to_string(*link_->year);

                tell_part(SeekingChanged::Part::asking);
            }

            if (!link_ || link_named_) {
                tal::Task<Consulted> asking_now = consult(clues(), seeking_);

                made = co_await std::move(asking_now);
            }
        } catch (const tal::Trouble&) {
            made = Consulted{};
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->keep();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    found_ = std::move(made);
    order_ = ordered(found_);
    details_.clear();
    searching_ = false;
    ++searches_made_;
    tell_part(SeekingChanged::Part::results);
}

// What the sources say of `clues` for the kind `how`: each source asked in turn
// (`Inquiry::heard`), its answer joined to those before (`Inquiry::join`), how it answers told as
// it comes; once one is certain the sources after are not asked. Films or series as asked, or both,
// the candidates of both together (a film and a series are never the same) and weighed together.
tal::Task<Consulted> WorkSeeking::consult(Clues clues, Seeking how) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::size_t many = asking->sources().size();
    std::vector<twa::Form> forms;
    Consulted made;

    if (how != Seeking::series) forms.push_back(twa::Form::film);

    if (how != Seeking::films) forms.push_back(twa::Form::series);

    heard_from_.assign(many, Heard::waiting);
    counted_.assign(many, 0);

    for (const twa::Form form : forms) {
        Consulted one;

        for (std::size_t at = 0; at < many; ++at) {
            const Heard before = heard_from_[at];

            heard_from_[at] = Heard::asking;
            tell_part(SeekingChanged::Part::asking);

            try {
                tal::Task<std::vector<Candidate>> hearing = asking->heard(at, clues, form, false);
                const std::vector<Candidate> found = co_await std::move(hearing);

                asking->join(one, at, found, clues);
                heard_from_[at] = Heard::answered;
                counted_[at] += found.size();
            } catch (const tal::Trouble&) {
                one.silent.push_back(std::string{asking->sources()[at]->id()});
                heard_from_[at] = before == Heard::answered ? Heard::answered : Heard::silent;
            }

            tell_part(SeekingChanged::Part::asking);

            if (one.judged.verdict == Verdict::certain) break;
        }

        made.candidates.insert(made.candidates.end(), one.candidates.begin(), one.candidates.end());

        for (const std::string& id : one.answered)
            if (std::find(made.answered.begin(), made.answered.end(), id) == made.answered.end()) made.answered.push_back(id);

        for (const std::string& id : one.silent)
            if (std::find(made.silent.begin(), made.silent.end(), id) == made.silent.end()) made.silent.push_back(id);
    }

    made.judged = judged(clues, made.candidates, this_year(tal::Port<tal::Clock>{}));
    made.identified = false;

    co_return made;
}

// What the sources say of the work `link` names by its number, for the kind `how` (or the form the
// address tells): the sources that know numbers of its kind (`Source::knows`) asked in turn
// (`Inquiry::identified`) until one finds it. What a source of less precedence found by the number
// of another site (Wikidata by that of Filmweb) is asked again of the sources before it by the
// numbers it gives (TMDB by its own first, then by that of IMDb), the two joined. The work found is
// certain, weighed against what the file says; nothing found, the sources asked are those that do
// not know the number (`unknown_to`).
tal::Task<Consulted> WorkSeeking::ask_by_link(Link link, Seeking how) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::vector<std::shared_ptr<Source>>& all = asking->sources();
    std::vector<twa::Form> forms;
    std::optional<std::size_t> first;
    Candidate found;
    Consulted made;

    if (link.form) forms.push_back(*link.form);
    else if (how != Seeking::series) forms.push_back(twa::Form::film);

    if (!link.form && how != Seeking::films) forms.push_back(twa::Form::series);

    heard_from_.assign(all.size(), Heard::waiting);
    counted_.assign(all.size(), 0);

    for (const twa::Form form : forms) {
        for (std::size_t at = 0; at < all.size() && !first; ++at) {
            if (!all[at]->knows(link.number.kind)) continue;

            tal::Task<std::vector<Candidate>> hearing = ask_by_number(at, form, link.number, made);
            const std::vector<Candidate> got = co_await std::move(hearing);

            if (got.empty()) continue;

            found = got.front();
            first = at;
        }

        if (first) break;
    }

    if (!first) {
        for (std::size_t at = 0; at < all.size(); ++at)
            if (heard_from_[at] == Heard::answered) unknown_to_.push_back(source_named(all[at]->id()));

        co_return made;
    }

    bool joined = false;

    for (std::size_t at = 0; at < *first && !joined; ++at) {
        std::vector<Identity> elsewhere = found.numbers;

        std::stable_partition(elsewhere.begin(), elsewhere.end(), [&all, at](const Identity& number) { return number.kind == all[at]->id(); });

        for (const Identity& number : elsewhere) {
            if (!all[at]->knows(number.kind)) continue;

            tal::Task<std::vector<Candidate>> hearing = ask_by_number(at, found.form, number, made);
            const std::vector<Candidate> got = co_await std::move(hearing);

            if (got.empty()) continue;

            found = merged(got.front(), found);
            joined = true;

            break;
        }
    }

    const tal::Port<tal::Clock> clock{};

    made.candidates = {found};
    made.judged = Judged{0, 1.0, {1.0}, {weighed(known_.clues(), found, this_year(clock))}, Verdict::certain};
    made.identified = true;

    co_return made;
}

// What the source at `at` finds by `number` for the form `form` (`Inquiry::identified`), how it
// answers told as it is asked and as it answers, and `made` told whether it answered.
tal::Task<std::vector<Candidate>> WorkSeeking::ask_by_number(std::size_t at, twa::Form form, Identity number, Consulted& made) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::string id{asking->sources()[at]->id()};
    const Heard before = heard_from_[at];
    std::vector<Candidate> got;

    heard_from_[at] = Heard::asking;
    tell_part(SeekingChanged::Part::asking);

    try {
        tal::Task<std::vector<Candidate>> hearing = asking->identified(at, form, std::move(number), false);

        got = co_await std::move(hearing);
        heard_from_[at] = Heard::answered;
        counted_[at] += got.size();

        if (std::find(made.answered.begin(), made.answered.end(), id) == made.answered.end()) made.answered.push_back(id);
    } catch (const tal::Trouble&) {
        heard_from_[at] = before == Heard::answered ? Heard::answered : Heard::silent;

        made.silent.push_back(id);
    }

    tell_part(SeekingChanged::Part::asking);

    co_return got;
}

// Tells that the part `part` changed.
void WorkSeeking::tell_part(SeekingChanged::Part part) {
    SeekingChanged told{part};

    bell_.ring(told);
}

// The seeking of the album whose tracks say `clues`, asked through `inquiry` (`Inquiry::releases`):
// the artist and the album from them; the releases the sources gave it already (`found`, when they
// were asked) are what it has found, unasked.
AlbumSeeking::AlbumSeeking(AlbumClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<std::vector<AlbumRelease>> found)
    : clues_(std::move(clues)), inquiry_(std::move(inquiry)), artist_(clues_.artist), album_(clues_.album) {
    if (!found) return;

    answered_ = true;
    hold(std::move(*found));
}

// What is typed, as the clues of the album: the artist and the album typed, the rest of its tracks;
// with an address typed in place of the album, the album its tracks say.
AlbumClues AlbumSeeking::clues() const {
    AlbumClues made = clues_;

    if (!address_like(album_)) made.album = album_;

    made.artist = artist_;

    return made;
}

// The artist and the album typed set to `artist` and `album`: the sources are asked once the typing
// rests (`search_after_rest`).
void AlbumSeeking::take_typed(std::string artist, std::string album) {
    if (artist == artist_ && album == album_) return;

    artist_ = std::move(artist);
    album_ = std::move(album);
    pauses_.cancel();
    pauses_.run(search_after_rest());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> AlbumSeeking::search_after_rest() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`ask_sources`), unless a search is under way: that one is asked once more
// after it ends. Nothing without an album.
void AlbumSeeking::search() {
    pauses_.cancel();

    if (album_.empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    tell_part(SeekingChanged::Part::asking);
    searches_.run(ask_sources());
}

// The album typed set to `typed` and searched at once (`search`).
void AlbumSeeking::search_for(std::string typed) {
    album_ = std::move(typed);
    search();
}

// Asks the sources the releases of what is typed, again while more was typed meanwhile, weighed by
// the tracks: of the artist and the album, or of the address typed in place of the album (a release
// or a group of releases of MusicBrainz, or a page of another site MusicBrainz links to one, which
// `linked` says); then keeps the answers in the library and holds them.
tal::Task<void> AlbumSeeking::ask_sources() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    std::vector<AlbumRelease> made;

    do {
        wanted_ = false;

        const AlbumClues now = clues();
        const std::string typed = album_;
        const std::optional<Link> link = link_of(typed);
        AlbumAsked asked{now.artist, now.album};

        linked_.clear();

        if (link && link->number.kind == "musicbrainz") {
            asked = AlbumAsked{};
            asked.releases.push_back(link->number.id);
            linked_ = said::search::from_link_release(site_genitive(link->site));
        } else if (link && link->number.kind == "musicbrainz-group") {
            asked = AlbumAsked{};
            asked.groups.push_back(link->number.id);
            linked_ = said::search::from_link_group(site_genitive(link->site));
        } else if (address_like(typed)) {
            asked = AlbumAsked{};
            asked.addresses.push_back(std::string{tal::text::trimmed(typed)});
            linked_ = said::search::from_link_page(site_genitive(site_of(typed)));
        }

        tell_part(SeekingChanged::Part::asking);

        try {
            tal::Task<std::vector<AlbumRelease>> asking_now = asking->releases(std::move(asked));

            made = co_await std::move(asking_now);
        } catch (const tal::Trouble&) {
            made.clear();
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->keep();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    searching_ = false;
    answered_ = true;
    ++searches_made_;
    hold(std::move(made));
    tell_part(SeekingChanged::Part::results);
}

// Holds the releases `releases`, weighed by the tracks (`albums_judged`), in order of what speaks
// for them.
void AlbumSeeking::hold(std::vector<AlbumRelease> releases) {
    found_ = std::move(releases);
    judged_ = albums_judged(clues(), found_);
    order_.clear();

    for (std::size_t at = 0; at < found_.size(); ++at) order_.push_back(at);

    const auto share = [this](std::size_t at) { return at < judged_.certainties.size() ? judged_.certainties[at] : 0.0; };

    std::stable_sort(order_.begin(), order_.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });
}

// The tracks of the album on the disk, read after the seeking began (`tracks`): the clues take
// them and the releases found are weighed again, by the lengths too.
void AlbumSeeking::take_tracks(std::vector<Track> tracks) {
    clues_.tracks = std::move(tracks);

    if (found_.empty()) return;

    hold(std::move(found_));
    tell_part(SeekingChanged::Part::results);
}

// Tells that the part `part` changed.
void AlbumSeeking::tell_part(SeekingChanged::Part part) {
    SeekingChanged told{part};

    bell_.ring(told);
}

// The seeking of the book of which the disk says `clues`, asked through `inquiry`
// (`Inquiry::books`); what the sources said of it already (`heard`, when they were asked) is what
// it has found, unasked.
BookSeeking::BookSeeking(BookClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<BooksHeard> heard) : clues_(std::move(clues)), inquiry_(std::move(inquiry)) {
    if (!heard) return;

    answered_ = true;
    heard_ = std::move(*heard);
    weigh();
}

// What is typed set: the sources are asked by the author and the title once the typing rests
// (`search_after_rest`); the narrator only weighs what they gave.
void BookSeeking::take_typed(std::string author, std::string title, std::string narrator) {
    const bool asked = author != clues_.author || title != clues_.title;

    if (!asked && narrator == clues_.narrator) return;

    clues_.author = std::move(author);
    clues_.title = std::move(title);
    clues_.narrator = std::move(narrator);

    if (!asked) {
        weigh();
        tell_part(SeekingChanged::Part::results);

        return;
    }

    pauses_.cancel();
    pauses_.run(search_after_rest());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> BookSeeking::search_after_rest() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`ask_sources`), unless a search is under way: that one is asked once more
// after it ends. Nothing without a title.
void BookSeeking::search() {
    pauses_.cancel();

    if (clues_.title.empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    tell_part(SeekingChanged::Part::asking);
    searches_.run(ask_sources());
}

// The title typed set to `typed` and searched at once (`search`).
void BookSeeking::search_for(std::string typed) {
    clues_.title = std::move(typed);
    search();
}

// Asks the sources the editions of what is typed, again while more was typed meanwhile, then keeps
// the answers in the library and weighs them.
tal::Task<void> BookSeeking::ask_sources() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    BooksHeard made;

    do {
        wanted_ = false;

        const BookAsked asked{clues_.holding, clues_.author, clues_.title};

        try {
            tal::Task<BooksHeard> asking_now = asking->books(asked);

            made = co_await std::move(asking_now);
        } catch (const tal::Trouble& why) {
            made = BooksHeard{};
            made.why = why.what();
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->keep();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    searching_ = false;
    answered_ = true;
    ++searches_made_;
    heard_ = std::move(made);
    weigh();
    tell_part(SeekingChanged::Part::results);
}

// Weighs what was found by what is typed (`editions_judged`), in order of what speaks for it, the
// first `most_editions` of them.
void BookSeeking::weigh() {
    judged_ = editions_judged(clues_, heard_.editions);
    order_.clear();

    for (std::size_t at = 0; at < heard_.editions.size(); ++at) order_.push_back(at);

    std::stable_sort(order_.begin(), order_.end(), [this](std::size_t one, std::size_t other) { return judged_.certainties[one] > judged_.certainties[other]; });

    if (order_.size() > most_editions) order_.resize(most_editions);
}

// Tells that the part `part` changed.
void BookSeeking::tell_part(SeekingChanged::Part part) {
    SeekingChanged told{part};

    bell_.ring(told);
}

// The seeking of the series of comics of which the disk says `clues`, asked through `inquiry`
// (`Inquiry::comics`); what the sources said of it already (`heard`, when they were asked) is what
// it has found, unasked.
ComicSeeking::ComicSeeking(ComicClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<ComicsHeard> heard) : clues_(std::move(clues)), inquiry_(std::move(inquiry)) {
    if (!heard) return;

    answered_ = true;
    heard_ = std::move(*heard);
    weigh();
}

// What is typed set: the sources are asked by the name of the series once the typing rests
// (`search_after_rest`); the year it began only weighs what they gave.
void ComicSeeking::take_typed(std::string series, std::optional<int> began) {
    const bool asked = series != clues_.series;

    if (!asked && began == clues_.began) return;

    clues_.series = std::move(series);
    clues_.began = began;

    if (!asked) {
        weigh();
        tell_part(SeekingChanged::Part::results);

        return;
    }

    pauses_.cancel();
    pauses_.run(search_after_rest());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> ComicSeeking::search_after_rest() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`ask_sources`), unless a search is under way: that one is asked once more
// after it ends. Nothing without a name.
void ComicSeeking::search() {
    pauses_.cancel();

    if (clues_.series.empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    tell_part(SeekingChanged::Part::asking);
    searches_.run(ask_sources());
}

// The name typed set to `typed` and searched at once (`search`).
void ComicSeeking::search_for(std::string typed) {
    clues_.series = std::move(typed);
    search();
}

// Asks the sources the series of the name typed, again while more was typed meanwhile, then keeps
// the answers in the library and weighs them.
tal::Task<void> ComicSeeking::ask_sources() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    ComicsHeard made;

    do {
        wanted_ = false;

        try {
            tal::Task<ComicsHeard> asking_now = asking->comics(clues_.series);

            made = co_await std::move(asking_now);
        } catch (const tal::Trouble& why) {
            made = ComicsHeard{};
            made.why = why.what();
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->keep();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    searching_ = false;
    answered_ = true;
    ++searches_made_;
    heard_ = std::move(made);
    weigh();
    tell_part(SeekingChanged::Part::results);
}

// Weighs what was found by what is typed (`comics_judged`), in order of what speaks for it, the
// first `most_editions` of them.
void ComicSeeking::weigh() {
    judged_ = comics_judged(clues_, heard_.editions);
    order_.clear();

    for (std::size_t at = 0; at < heard_.editions.size(); ++at) order_.push_back(at);

    std::stable_sort(order_.begin(), order_.end(), [this](std::size_t one, std::size_t other) { return judged_.certainties[one] > judged_.certainties[other]; });

    if (order_.size() > most_editions) order_.resize(most_editions);
}

// Tells that the part `part` changed.
void ComicSeeking::tell_part(SeekingChanged::Part part) {
    SeekingChanged told{part};

    bell_.ring(told);
}

}
