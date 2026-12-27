#include "intakeform.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string_view>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "bookshelf.hpp"
#include "carried.hpp"
#include "episodes.hpp"
#include "forms.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "reviewreading.hpp"
#include "said.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "spinner.hpp"

// The window of what comes into a library (`Intake`): the items in groups at the left, the one
// under the cursor in detail at the right (`ItemPane`), how many go in and what stays behind at the
// foot.
namespace twa {

namespace {

// What follows the name of an item decided in the window.
constexpr std::string_view settled_sign = "✓";

// The library at `root` by its name, or its path when it has none.
std::string library_name(const tal::Path& root) { return root.name().empty() ? root.text() : std::string{root.name()}; }

// What the top of the window says the intake is busy with (`review_step`), after the spinner's
// `frame`.
std::string busy_said(const ReviewStep& one, std::string_view frame) {
    const std::string done = std::to_string(one.done);
    const std::string total = std::to_string(one.total);
    const std::string spinner = std::string{frame} + " ";

    switch (one.phase) {
        case ReviewPhase::recognizing: return spinner + (one.total == 0 ? said::incoming::recognizing() : said::intake::recognizing_of(done, total));
        case ReviewPhase::weighing: return spinner + said::intake::weighing_of(done, total);
        case ReviewPhase::surveying: return spinner + said::intake::surveying_of(done, total);
        case ReviewPhase::suggesting: return spinner + said::review::suggesting(done, total);
        case ReviewPhase::listening: return spinner + said::review::listening(done, total);
        case ReviewPhase::collecting: return spinner + said::review::collecting(done, total);
        case ReviewPhase::crediting: return spinner + said::review::crediting(done, total);
        case ReviewPhase::discographing: return spinner + said::review::discographing(done, total);
        case ReviewPhase::gathering: return spinner + said::memories::reading(done, total);
    }

    return {};
}

// The word of the group `one` of items, as library.json keeps it folded.
std::string group_word(Bound one) {
    switch (one) {
        case Bound::coming: return "fix";
        case Bound::clash: return "clash";
        case Bound::deciding: return "deciding";
        case Bound::out: return "out";
        case Bound::fine: return "fine";
    }

    return {};
}

// The word of the group `one` of suggestions, as library.json keeps it folded.
std::string group_word(Suggested one) {
    switch (one) {
        case Suggested::remove: return "remove";
        case Suggested::upgrade: return "upgrade";
        case Suggested::complete: return "complete";
        case Suggested::add: return "add";
    }

    return {};
}

// The name of the group `one` of suggestions.
std::string group_named(Suggested one) {
    switch (one) {
        case Suggested::remove: return said::review::remove();
        case Suggested::upgrade: return said::review::upgrade();
        case Suggested::complete: return said::review::complete();
        case Suggested::add: return said::review::add();
    }

    return {};
}

// The season of `one` its gaps are about, or none.
const SeasonGaps* season_of(const Suggestion& one) {
    if (!one.series) return nullptr;

    const auto found = std::find_if(one.series->seasons.begin(), one.series->seasons.end(), [&one](const SeasonGaps& season) { return season.season == one.season; });

    return found == one.series->seasons.end() ? nullptr : &*found;
}

// What the release `one` is in short: its origin and the tier of its picture ("DVD 576p").
std::string release_said(const Release& one) {
    const std::string origin = one.bootleg ? said::review::bootleg() : one.origin ? std::string{origin_named(*one.origin)} : std::string{};
    const std::string tier = resolution_tier(one) >= 0 ? resolution_said(one) : std::string{};

    return origin + (origin.empty() || tier.empty() ? "" : " ") + tier;
}

// Whether the tags of the album `one`, or its playlist, give it more discs than one.
bool tagged_discs(const AlbumGaps& one) {
    return std::any_of(one.local.begin(), one.local.end(), [](const Track& track) { return track.disc.value_or(1) > 1 || track.discs.value_or(1) > 1; }) ||
           std::any_of(one.tagged.begin(), one.tagged.end(), [](const std::pair<int, int>& gap) { return gap.first > 1; }) ||
           std::any_of(one.listing.tracks.begin(), one.listing.tracks.end(), [](const ListedTrack& track) { return track.disc > 1; });
}

// What an album that misses tracks `one` lacks in short: by its edition, the disc it misses whole
// ("brak CD2"), else how many of its tracks are owned of how many ("10/12"); by its tags and its
// playlist, the numbers they skip and it misses ("brak 3, 7"), else, only cut short, how many are
// whole of how many.
std::string album_said(const AlbumGaps& one) {
    const AlbumRelease* release = one.fit.recognized ? one.release() : nullptr;

    if (release == nullptr) {
        std::string numbers;
        const bool discs = tagged_discs(one);
        std::set<std::pair<int, int>> gaps{one.tagged.begin(), one.tagged.end()};
        std::size_t said_of = 0;

        for (const ListedTrack& track : one.listing.tracks)
            if (!track.local) gaps.emplace(track.disc, track.number);

        if (gaps.empty()) return std::to_string(one.owned) + "/" + std::to_string(one.total);

        for (const auto& [disc, number] : gaps) {
            if (said_of++ == 3) break;

            numbers += (numbers.empty() ? "" : ", ") + (discs ? std::to_string(disc) + "-" : std::string{}) + std::to_string(number);
        }

        if (gaps.size() > 3) numbers += ", …";

        return said::review::album_gaps(numbers);
    }

    std::map<int, std::pair<std::size_t, std::size_t>> discs;

    for (const PairedTrack& track : one.fit.best->tracks) {
        auto& [owned, all] = discs[release->tracks[track.released].disc];

        ++all;

        if (track.local) ++owned;
    }

    if (discs.size() > 1)
        for (const auto& [disc, counted] : discs)
            if (counted.first == 0) return said::review::album_disc(std::to_string(disc));

    return std::to_string(one.owned) + "/" + std::to_string(one.total);
}

// The sound of the album `one` in short, by its commonest source: its codec and its bitrate
// ("MP3 128"), the codec alone without a bitrate.
std::string sound_said(const AlbumSounded& one) {
    std::vector<std::size_t> counted(one.sound.sources.size(), 0);

    for (const std::size_t source : one.sound.source_of)
        if (source < counted.size()) ++counted[source];

    const auto commonest = static_cast<std::size_t>(std::max_element(counted.begin(), counted.end()) - counted.begin());

    for (std::size_t at = 0; at < one.local.size() && at < one.sound.source_of.size(); ++at) {
        if (one.sound.source_of[at] != commonest) continue;

        const Track& track = one.local[at];
        const std::string codec = codec_short(tal::text::lowered(track.codec));

        return track.bitrate ? codec + " " + std::to_string((*track.bitrate + 500) / 1000) : codec;
    }

    return {};
}

// The line of the suggestion `one` in the list: that the crew of IMDb's films is wanted; of a film
// worth adding its title and year with its first creator in short ("Rozmowa (1974) · F. F.
// Coppola"); of a collection how many of its parts are missing ("Powrót do przyszłości · brak 1"),
// of a season missing whole "Fargo · brak sezonu 3", of episodes missing "The Wire · S03: brak 2 z
// 12"; to remove, why ("drugi egzemplarz", "nagranie z kina", its rating when its value is below
// the library's mean, else its poor quality; an album how many of its tracks other albums hold); to
// replace, its release in short, of an episode that it stands out, of an album its sound ("MP3
// 128"), how many sources it is mixed of, that its FLAC was lossy once ("podróbka") or that its
// hi-res is not ("fałszywe 24/96").
std::string suggestion_named(const Suggestion& one) {
    if (one.key == crew_wanted_key) return said::review::crew_wanted();

    if (one.adding) return one.adding->creators.empty() || one.adding->creators.front().name.empty() ? one.name : one.name + " · " + name_short(one.adding->creators.front().name);

    if (one.collection) {
        const auto missing = std::count_if(one.collection->parts.begin(), one.collection->parts.end(), [](const PartOwned& part) { return part.missing; });

        return one.name + " · " + said::review::parts_missing(std::to_string(missing));
    }

    if (one.album) return one.name + " · " + album_said(*one.album);

    if (one.sounded) {
        const AlbumSounded& sounded = *one.sounded;

        if (one.group == Suggested::remove) return one.name + " · " + said::review::doubles(sounded.doubled.size(), std::to_string(sounded.doubled.size()));

        if (sounded.lossy && *sounded.lossy >= lossy_from) return one.name + " · " + said::review::fake_lossless();

        if (sounded.reclaim > 0 && !sounded.heard.empty())
            return one.name + " · " + said::review::fake_hires(std::to_string(sounded.heard.front().depth), tal::text::number(static_cast<double>(sounded.heard.front().rate) / 1000.0, 1));

        if (sounded.sound.mixed) return one.name + " · " + said::review::sources(sounded.sound.sources.size(), std::to_string(sounded.sound.sources.size()));

        const std::string sound = sound_said(sounded);

        return sound.empty() ? one.name : one.name + " · " + sound;
    }

    if (one.assessed) {
        const Assessed& assessed = *one.assessed;

        if (one.group == Suggested::remove) {
            std::string why = said::review::reason_quality();

            if (assessed.copy) why = said::review::reason_copy();
            else if (assessed.release && assessed.release->bootleg) why = said::review::reason_bootleg();
            else if (assessed.features.value * 1.6 < assessed.features.quality * 0.9 && assessed.rated) why = said::review::reason_value(tal::text::number(assessed.rated->rating, 1));

            return one.name + " · " + why;
        }

        if (!assessed.episode.empty()) return one.name + " · " + said::review::outlying();

        const std::string release = assessed.release ? release_said(*assessed.release) : std::string{};

        return release.empty() ? one.name : one.name + " · " + release;
    }

    const SeasonGaps* season = season_of(one);

    if (season == nullptr) return one.name;

    if (season->whole) return one.name + " · " + said::review::missing_season(std::to_string(season->season));

    return one.name + " · " + said::review::missing_episodes(season_code(season->season), std::to_string(season->missing.size()), std::to_string(season->expected));
}

// The figure beside the suggestion `one`: of an album worth adding its rating at MusicBrainz
// ("★4,6"); of a film worth adding its rating at IMDb; of the parts of
// a collection, how many are owned of how
// many are out ("2/3"); to remove, its size (of an album only partly doubled, of
// its doubles); to replace, its quality ("Q 41", of an album "q 61" or "mix", "FLAC?" of one lossy
// once, what a false hi-res would free); of a season
// missing whole, how many seasons of the series have anything owned out of how many; of episodes
// missing, how much of the season is owned.
std::string suggestion_figure(const Suggestion& one) {
    if (one.discography) {
        const auto chosen = std::find_if(one.discography->albums.begin(), one.discography->albums.end(), [&one](const AlbumOwned& album) { return album.album.id == one.discography->chosen; });

        return chosen != one.discography->albums.end() && chosen->album.votes > 0 ? "★" + tal::text::number(chosen->album.rating, 1) : std::string{};
    }

    if (one.adding) return one.adding->title.rating ? tal::text::number(*one.adding->title.rating, 1) : std::string{};

    if (one.collection) return std::to_string(one.collection->owned()) + "/" + std::to_string(one.collection->parts.size());

    if (one.album) return one.album->total > 0 ? std::to_string((one.album->owned * 100 + one.album->total / 2) / one.album->total) + "%" : std::string{};

    if (one.sounded) {
        const AlbumSounded& sounded = *one.sounded;

        if (one.group == Suggested::remove) return tal::text::size(one.key.starts_with("remove:") ? sounded.bytes() : sounded.doubled_bytes());

        if (sounded.lossy && *sounded.lossy >= lossy_from) return said::review::figure_fake();

        if (sounded.reclaim > 0) return tal::text::size(sounded.reclaim);

        if (sounded.sound.mixed) return said::review::figure_mixed();

        return sounded.sound.q ? said::review::figure_q(std::to_string(static_cast<int>(*sounded.sound.q * 100.0 + 0.5))) : std::string{};
    }

    if (one.assessed) return one.group == Suggested::remove ? tal::text::size(one.assessed->bytes) : said::review::figure_quality(std::to_string(static_cast<int>(one.assessed->quality.score + 0.5)));

    const SeasonGaps* season = season_of(one);

    if (season == nullptr) return {};

    if (season->whole) {
        const auto any = std::count_if(one.series->seasons.begin(), one.series->seasons.end(), [](const SeasonGaps& each) { return each.owned > 0; });

        return std::to_string(any) + "/" + std::to_string(one.series->seasons.size());
    }

    return std::to_string((season->owned * 100 + season->expected / 2) / season->expected) + "%";
}

// What the mark `one` says of what it put away: of an album at its best, that it is complete as it
// can be.
std::string mark_said(const Marked& one) {
    switch (one.mark) {
        case Mark::best: return one.suggestion.starts_with("album:") ? said::review::mark_complete() : said::review::mark_best();
        case Mark::keep: return said::review::mark_keep();
        case Mark::skip: return said::review::mark_skip();
    }

    return {};
}

// That letter as text, upper.
std::string letter_said(std::size_t place) {
    const char32_t letter = review_letter(place);
    std::string made;

    tal::text::append_utf8(made, letter >= U'a' && letter <= U'z' ? letter - U'a' + U'A' : letter);

    return made;
}

}

// The missing of the suggestions `suggestions` as text, a line each: an episode by its series, code
// and title ("The Wire S03E05 – Title"), a season missing whole as such ("Fargo S03 – cały sezon"),
// a track by its album, number and title ("Kult · Spokojnie – 04 Title", of a cut one that it is),
// a number its tags skip by its album ("Kult · Spokojnie – 2-03"), a part of a collection by its
// title and year ("Powrót do przyszłości III (1990)"), a film worth adding by its title and year.
std::string missing_listed(const std::vector<Suggestion>& suggestions) {
    std::string made;

    for (const Suggestion& one : suggestions) {
        if (one.adding || one.discography) {
            made += one.name + "\n";

            continue;
        }

        if (one.album) {
            const AlbumRelease* release = one.album->fit.recognized ? one.album->release() : nullptr;

            if (release == nullptr) {
                for (const ListedTrack& track : one.album->listing.tracks)
                    if (!track.local || track.cut)
                        made += one.name + " – " + track_code(track.disc, track.number, tagged_discs(*one.album)) + (track.title.empty() ? std::string{} : " " + track.title) +
                                (track.cut ? " (" + said::review::track_cut() + ")" : std::string{}) + "\n";

                for (const auto& [disc, number] : one.album->tagged) made += one.name + " – " + track_code(disc, number, tagged_discs(*one.album)) + "\n";

                continue;
            }

            for (const PairedTrack& track : one.album->fit.best->tracks) {
                if (track.local && !track.cut) continue;

                const Released& released = release->tracks[track.released];

                made += one.name + " – " + track_code(released.disc, released.number, release->discs > 1) + " " + released.title + (track.cut ? " (" + said::review::track_cut() + ")" : std::string{}) + "\n";
            }

            continue;
        }

        if (one.collection) {
            for (const PartOwned& part : one.collection->parts)
                if (part.missing) made += part.part.title + (part.part.released ? " (" + std::to_string(static_cast<int>(std::chrono::year_month_day{*part.part.released}.year())) + ")" : std::string{}) + "\n";

            continue;
        }

        const SeasonGaps* season = season_of(one);

        if (season == nullptr) continue;

        if (season->whole) {
            made += said::review::whole_listed(one.name + " " + season_code(season->season)) + "\n";

            continue;
        }

        for (const Telecast& episode : season->missing) made += one.name + " " + episode_code(episode.season, episode.number) + (episode.title.empty() ? std::string{} : " – " + episode.title) + "\n";
    }

    return made;
}

// The sign of the item `item` of `intake` where it stands (`Intake::bound`): the spinner's `frame`
// while it waits to be known (`Intake::waiting`), ✔ coming in, or in its place under review, ⇄
// meeting what is there, ? to be decided, ✗ blocked, ↷ of the other library, – junk or a file on
// its own; under review, to be put right: → out of its place, ! for anything else.
std::string bound_sign(const Intake& intake, std::size_t item, std::string_view frame) {
    const Intake::Item& one = intake.items()[item];

    if (intake.waiting(item)) return std::string{frame};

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
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The spinners among the signs turned to `frame` (`rows_turned`), the lines they stand on told
    // changed; whether there was any.
    bool spun(std::string_view frame) {
        const std::optional<std::pair<std::size_t, std::size_t>> turned = rows_turned(rows_, frame);

        if (turned) tell(tal::Changes{tal::Changes::Kind::changed, turned->first, turned->second});

        return turned.has_value();
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The window of the entries `intake` weighs, in the class "intake", titled with the library they go
// into. Under the title where they come from and whether they are copied or moved, and at the
// right, while they are weighed, a spinner and how far it got. At the left the items in groups
// (coming in, there already, to be decided, not going in; under review last those in their place,
// faint), each with its box (■ in, □ not, none for one that cannot go in or is in its place), its
// sign (`bound_sign`) and its name (crossed when it does not go in; ✓ after it once decided in the
// window). At the right the item under the cursor (`ItemPane`). At the foot how many go in and how
// many files stay behind, "Cancel" and "Carry in N" (Ctrl+Enter), and the line of the keys where
// the focus is (`show_keys`). Space, or a click on its box, turns the item in or out, Enter (as
// Ctrl+F) or Tab goes to its search (`start_search`), Esc there comes back, a result chosen names
// it (`name_chosen`; it, a digit and a name by hand leave the list where it was, `stand_at`), Alt+R
// asks for its name by hand in the pane (`name_offered`, `name_by_hand`), PgUp and PgDn scroll the
// pane; the window closes as "Carry in" starts (`Intake::run`). Under review, with the library's
// `suggestions`: their groups follow those to be put right, each suggestion a line with its figure
// at the right and in detail in the pane (`ItemPane::show_suggestion`), the marks last; Enter on
// the heading of a group folds or unfolds it, the library keeping the groups folded (`keep_folds`);
// the keys of a suggestion as `take_suggestion_key` says. Del on an item, or its row carried with
// the mouse onto the bin that takes the place of the foot meanwhile (`lift`), throws it out into
// the library's trash at once (`throw_out`); the items thrown out and their suggestions are no more
// listed.
IntakeForm::IntakeForm(std::shared_ptr<Intake> intake, std::shared_ptr<Suggestions> suggestions)
    : Form(intake->reviewing() ? said::review::title(library_name(intake->root())) : said::intake::title(library_name(intake->root()))),
      intake_(std::move(intake)),
      suggestions_(std::move(suggestions)),
      rows_(std::make_shared<Rows>()) {
    add_class("intake");

    if (intake_->reviewing()) folded_ = intake_->library().folded;

    tal::Row& top = body().children().add<tal::Row>(2);

    from_ = &top.children().add<tal::Label>();
    busy_ = &top.children().add<tal::Label>();
    busy_->add_class("busy");
    busy_->elide = tal::Elide::end;
    busy_->justify = tal::Edge::end;
    busy_->set_share(tal::Share{1, 0});
    (void)body().children().add<tal::Rule>();

    tal::Row& sides = body().children().add<tal::Row>(1);

    sides.set_share(tal::Share{1, 0});
    list_ = &sides.children().add<GroupedTable>(
        rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{1, 20}}, {std::string{}, tal::Share{0, 8}, tal::Edge::end}});
    list_->heading = false;
    list_->set_share(tal::Share{2, 28});
    (void)sides.children().add<tal::Scroll>(*list_);
    (void)sides.children().add<tal::Rule>(tal::Axis::vertical);
    pane_ = &sides.children().add<ItemPane>(intake_);
    pane_->set_share(tal::Share{3, 36});
    (void)body().children().add<tal::Rule>();

    foot_ = &body().children().add<Alternate>();
    sums_ = &foot_->children().add<tal::Row>(2);
    bin_ = &foot_->children().add<Bin>(Bin::Takes::reviewed);
    foot_->choose(*sums_);

    tal::Row& foot = *sums_;

    summary_ = &foot.children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    summary_->set_share(tal::Share{1, 10});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    go_ = std::make_shared<tal::Action>(said::intake::go("0"), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    (void)foot.children().add<tal::Button>(cancel_);
    foot.children().add<tal::Button>(go_).primary = true;

    keys_ = &body().children().add<tal::Label>();
    keys_->add_class("hint");
    keys_->elide = tal::Elide::end;

    for (const auto& [how, action] : pane_->settles()) bind(action);

    for (const auto& [how, action] : pane_->marks()) heard_.add(action->on<tal::Run>([this, how](tal::Run&) { (void)mark_suggestion(how); }));

    bind(go_);
    bind(cancel_);
    bind(manual_);
    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (going_ || intake_->running() || intake_->recognizing() || intake_->chosen() + intake_->removed() == 0) return;

        going_ = true;
        works_.run(carry_out());
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(pane_->on<PaneScrolled>([this](PaneScrolled&) { show_keys(); }));
    heard_.add(pane_->on<PaneRestated>([this](PaneRestated&) { keep_spinning(); }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { keep_spinning(); }));
    heard_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current)) step(*list_->current);
    }));
    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (const Line* at = line(); at != nullptr && at->kind == Line::Kind::group && intake_->reviewing()) fold(at->group);
        else if (const Suggestion* wanted = suggestion(); wanted != nullptr && wanted->key == crew_wanted_key) {
            CrewWanted asked;

            notify(asked);
        } else if (const std::optional<std::size_t> one = item()) start_search(*one);
    }));
    heard_.add(list_->on<tal::Focused>([this](tal::Focused&) { show_keys(); }));
    heard_.add(pane_->on<PaneFocused>([this](PaneFocused&) { show_keys(); }));
    heard_.add(pane_->on<PaneLeft>([this](PaneLeft&) { list_->focus(); }));
    heard_.add(pane_->on<WorkChosen>([this](WorkChosen& what) { name_chosen(std::move(what.known), what.next); }));
    heard_.add(pane_->on<ReleaseChosen>([this](ReleaseChosen& what) { name_by_release(what.release, what.next); }));
    heard_.add(pane_->on<EditionChosen>([this](EditionChosen& what) { name_by_edition(what.edition, what.next); }));
    heard_.add(pane_->on<SeriesChosen>([this](SeriesChosen& what) { name_by_series(what.edition, what.next); }));
    heard_.add(manual_->on<tal::Run>([this](tal::Run&) {
        const std::optional<std::size_t> at = item();

        if (at && intake_->items()[*at].kept == Kept::none) ask_name(*at);
    }));
    heard_.add(pane_->on<NameGiven>([this](NameGiven& what) { name_by_hand(what.text); }));
    heard_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent&) {
            if (due_) show();
        },
        tal::Phase::capture));
    heard_.add(bin_->on<ReviewedThrown>([this](ReviewedThrown& what) { throw_out(what.item); }));
    heard_.add(list_->on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press == tal::Press::down) {
                const std::optional<std::size_t> row = list_->row_at(what.screen);

                pressed_.reset();

                // The item under the press, held by itself: the list may be shown anew before the
                // mouse carries it off, and its row then holds another line.
                if (what.button == tal::MouseButton::left && row && *row < items_of_.size()) pressed_ = Hold{what.screen, items_of_[*row]};

                return;
            }

            if (what.press == tal::Press::up) {
                pressed_.reset();

                return;
            }

            if (what.press != tal::Press::move || !pressed_ || what.button != tal::MouseButton::left) return;

            if (std::abs(what.screen.x - pressed_->at.x) <= 1 && std::abs(what.screen.y - pressed_->at.y) <= 1) return;

            const std::optional<std::size_t> item = pressed_->item;

            pressed_.reset();

            if (!item) return;

            what.take();
            lift(*item);
        },
        tal::Phase::capture));
    heard_.add(list_->on<RowClicked>([this](RowClicked& what) {
        if (what.row >= lines_.size()) return;

        const Line clicked = lines_[what.row];

        if (what.x <= 1 && intake_->reviewing() && clicked.kind == Line::Kind::group) fold(clicked.group);
        else if (what.x == 0 && clicked.kind == Line::Kind::item) intake_->toggle(clicked.at);
        else if (const Suggestion* one = suggestion(); what.x == 0 && one != nullptr && one->group == Suggested::remove) (void)take_suggestion_key(*tal::Key::from_string("Space"));
    }));
    heard_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (take_folding_key(what.key) || take_suggestion_key(what.key)) {
            what.take();

            return;
        }

        const std::optional<std::size_t> at = item();
        const char32_t letter = what.key.letter();

        if (what.key == *tal::Key::from_string("Ctrl+F")) {
            what.take();

            if (at) start_search(*at);

            return;
        }

        if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{}) {
            what.take();

            if (at && !pane_->pick(static_cast<std::size_t>(letter - U'1'))) {
                const std::size_t row = *list_->current;

                intake_->pick(*at, static_cast<std::size_t>(letter - U'1'));
                stand_at(row);
            }

            return;
        }

        if (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown}) {
            what.take();
            pane_->page(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);

            return;
        }

        if (what.key == tal::Key{tal::Code::tab} && pane_->focus_search()) {
            what.take();

            return;
        }

        if (what.key == tal::Key{tal::Code::remove} && intake_->reviewing()) {
            what.take();

            if (at) throw_out(*at);

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        if (at) intake_->toggle(*at);
    }));
    changed_ = intake_->on<IntakeChanged>([this](IntakeChanged&) { show_changes(); });

    if (suggestions_ != nullptr) suggested_ = suggestions_->on<SuggestionsChanged>([this](SuggestionsChanged&) { show_changes(); });

    show();
}

// The line under the cursor, or none.
const IntakeForm::Line* IntakeForm::line() const {
    const std::size_t row = *list_->current;

    return row < lines_.size() ? &lines_[row] : nullptr;
}

// The suggestion under the cursor, or none.
const Suggestion* IntakeForm::suggestion() const {
    const Line* at = line();

    return at != nullptr && at->kind == Line::Kind::suggestion && suggestions_ != nullptr && at->at < suggestions_->all().size() ? &suggestions_->all()[at->at] : nullptr;
}

// The group `group` folded when it was open, opened when it was folded; the library keeps it.
void IntakeForm::fold(const std::string& group) {
    if (const auto found = std::find(folded_.begin(), folded_.end(), group); found != folded_.end()) folded_.erase(found);
    else folded_.push_back(group);

    works_.run(keep_folds(folded_));
    show();
}

// The groups `folded` written into the library's library.json as it stands on the disk; a library
// that cannot be read or written keeps what it had.
tal::Task<void> IntakeForm::keep_folds(std::vector<std::string> folded) {
    try {
        Shelf shelf = co_await shelf_at(intake_->files(), intake_->root());

        if (shelf.found != Found::library) co_return;

        shelf.library.folded = std::move(folded);
        co_await rewrite_library(intake_->files(), intake_->root(), shelf.library);
    } catch (const tal::Trouble&) {
    }
}

// The key `key` on the list as a suggestion or a mark takes it, whether it did. On a suggestion:
// the letter of skip marks it skipped (`Suggestions::mark`), that of showing closes the window and
// asks for its item in the panel (`PlaceShown`); of what to complete or to add Ctrl+C copies what
// it misses or the film (`MissingCopied`, `missing_listed`); of what to remove Space or Del marks
// its item to go into the library's trash (`Intake::remove`), of an album partly doubled all its
// doubles or none (`Intake::mark_doubles`, Tab to them in the pane), and the letter of keeping
// marks it kept; of what to replace the letter of the best marks it at its best, as it does an
// album that misses tracks (complete as it can be, while its files stay as they are). On the crew
// wanted, Enter asks for it (`CrewWanted`). On the heading of the group of what to complete or to
// add, Ctrl+C copies what all of them miss or the films. On a mark, Space takes it off.
bool IntakeForm::take_suggestion_key(const tal::Key& key) {
    const Line* at = line();

    if (at == nullptr || suggestions_ == nullptr) return false;

    const bool copying = key == *tal::Key::from_string("Ctrl+C");

    if (at->kind == Line::Kind::mark) {
        if (key != *tal::Key::from_string("Space")) return false;

        suggestions_->unmark(at->at);

        return true;
    }

    if (at->kind == Line::Kind::group) {
        if (!copying || (at->group != group_word(Suggested::complete) && at->group != group_word(Suggested::add))) return false;

        const Suggested group = at->group == group_word(Suggested::add) ? Suggested::add : Suggested::complete;
        std::vector<Suggestion> all;

        std::copy_if(suggestions_->all().begin(), suggestions_->all().end(), std::back_inserter(all), [group](const Suggestion& one) { return one.group == group && one.key != crew_wanted_key; });

        MissingCopied telling{missing_listed(all)};

        notify(telling);

        return true;
    }

    const Suggestion* one = suggestion();

    if (one == nullptr) return false;

    if (one->key == crew_wanted_key) {
        if (key != tal::Key{tal::Code::enter}) return false;

        CrewWanted asked;

        notify(asked);

        return true;
    }

    if (copying) {
        if (one->group != Suggested::complete && one->group != Suggested::add) return false;

        MissingCopied telling{missing_listed({*one})};

        notify(telling);

        return true;
    }

    const bool removing = one->group == Suggested::remove && one->item && *one->item < intake_->items().size();
    const bool partly = removing && one->sounded && one->key.starts_with("doubles:");

    if (partly && key == tal::Key{tal::Code::tab}) {
        pane_->focus_doubles();

        return true;
    }

    if (removing && (key == *tal::Key::from_string("Space") || key == tal::Key{tal::Code::remove})) {
        if (partly) {
            const std::vector<std::string> places = doubled_places(intake_->root(), *one->sounded);
            const std::vector<std::string>& marked = intake_->items()[*one->item].doubled;
            const bool all = std::all_of(places.begin(), places.end(), [&marked](const std::string& place) { return std::find(marked.begin(), marked.end(), place) != marked.end(); });

            intake_->mark_doubles(*one->item, places, !all);
        } else {
            intake_->remove(*one->item, !intake_->items()[*one->item].removed);
        }

        return true;
    }

    const char32_t letter = tal::text::lowered(key.letter());

    if (key.mods() != tal::Mods{} || letter == 0) return false;

    if (letter == review_letter(0)) return mark_suggestion(Mark::best);

    if (letter == review_letter(1)) return mark_suggestion(Mark::keep);

    if (letter == review_letter(2)) return mark_suggestion(Mark::skip);

    if (letter == review_letter(3)) {
        tal::Path where = intake_->root();

        for (std::size_t from = 0; from <= one->place.size();) {
            const std::size_t to = std::min(one->place.find('/', from), one->place.size());

            if (to > from) where = where / std::string_view{one->place}.substr(from, to - from);

            from = to + 1;
        }

        PlaceShown telling{where};

        notify(telling);
        close();

        return true;
    }

    return false;
}

// The review carried out: the lessons of the titles chosen to go learned and written first
// (`Suggestions::learn_removals`), as the window takes its suggestions with it; then the
// intake runs and the window closes.
tal::Task<void> IntakeForm::carry_out() {
    if (suggestions_ != nullptr) co_await suggestions_->learn_removals();

    intake_->run();
    close();
}

// The mark `how` put on the suggestion under the cursor, when it takes it (the best possible of one
// to replace or of an album, keep of one to remove, skip of each but the crew wanted); an item kept
// is no longer chosen to go, whole or in its doubles. Whether it was put.
bool IntakeForm::mark_suggestion(Mark how) {
    const Suggestion* one = suggestion();

    if (one == nullptr || one->key == crew_wanted_key) return false;

    if ((how == Mark::best && one->group != Suggested::upgrade && !one->album) || (how == Mark::keep && one->group != Suggested::remove)) return false;

    const Suggestion marked = *one;
    const bool removing = one->group == Suggested::remove && one->item && *one->item < intake_->items().size();

    if (how == Mark::keep && removing && one->sounded && one->key.starts_with("doubles:")) intake_->mark_doubles(*one->item, doubled_places(intake_->root(), *one->sounded), false);
    else if (how == Mark::keep && removing) intake_->remove(*one->item, false);

    suggestions_->mark(marked, how);

    return true;
}

// Del on the item `item` under review, or its row dropped on the bin at the foot: it goes into the
// library's trash at once under its name in the list (`Intake::throw_out`), off the list; the
// cursor that stood on it stays on its row, the next one now (past a heading onto the line under
// it), or the last; nothing when the item cannot go (`Intake::throwable`).
void IntakeForm::throw_out(std::size_t item) {
    if (!intake_->throwable(item)) return;

    const bool standing = this->item() == std::optional<std::size_t>{item};
    const std::size_t row = *list_->current;

    intake_->throw_out(item, named_of(intake_->items()[item], false));

    if (standing) stand_at(row);
    else show();
}

// The list shown as the intake stands now, the cursor on the row `row` it stood on, whatever line
// is there now (past a heading onto the line under it), or on the last: after a decision the list
// stays where it was, the item decided going to its group.
void IntakeForm::stand_at(std::size_t row) {
    show();

    if (lines_.empty()) return;

    std::size_t at = std::min(row, lines_.size() - 1);

    if (lines_[at].kind == Line::Kind::group && at + 1 < lines_.size()) ++at;

    list_->current = at;
}

// The item `item` carried off with the mouse, when it is under review and can go into the
// library's trash (`Intake::throwable`): faint in the part "source" while it is, the foot of the
// window giving way to the bin (`Bin`, `ReviewedThrown`) until it lands (`tell_landed`).
void IntakeForm::lift(std::size_t item) {
    if (!intake_->throwable(item)) return;

    const Intake::Item& one = intake_->items()[item];
    const std::uint64_t bytes = one.release ? one.release->size : one.foldered ? 0 : one.entry.size;
    auto carried = std::make_shared<ReviewedCarried>(item, named_of(one, false), bytes, std::static_pointer_cast<IntakeForm>(shared_from_this()));

    lifted_ = item;
    bin_->show_drop(carried);
    foot_->choose(*bin_);
    show();
    start_carrying(std::move(carried));
}

// The item carried off the list landed, wherever it did: its row as it was, the foot of the window
// back.
void IntakeForm::tell_landed() {
    lifted_.reset();
    bin_->show_drop(nullptr);
    foot_->choose(*sums_);
    show();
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
// pane (a link given in the card of the item), the focus there, not on the list as the window
// opens.
void IntakeForm::seek_typed(std::size_t item, std::string typed) {
    standing_focus_ = tal::Hook{};
    point(item);
    pane_->seek_typed(std::move(typed));
}

// Enter or Ctrl+F on the item `item`: the focus to the title (the album) of its search in the
// pane; for an item the pane does not seek (without a source, or the albums of an artist) its
// name is asked by hand in the pane (`ask_name`); nothing for one that does not go in.
void IntakeForm::start_search(std::size_t item) {
    if (intake_->items()[item].kept != Kept::none || pane_->focus_search()) return;

    ask_name(item);
}

// The name of the item `item` asked by hand in the pane, from what is known of it: of a book part
// by part (`ItemPane::ask_book`), and so of a comic (`ItemPane::ask_comic`), of anything else in
// one line (`name_offered`).
void IntakeForm::ask_name(std::size_t item) {
    const Recognized& known = intake_->items()[item].known;

    // Loose pictures are no comic yet, so there is nothing to name.
    if (known.comics && known.comics->all.empty()) return;

    if (of_books(intake_->library().holding)) pane_->ask_book(book_of(known));
    else if (known.comics && !known.comics->all.empty()) pane_->ask_comic(known.comics->all.front().comic, known.comics->all.size() > 1);
    else pane_->ask_name(name_offered(item));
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

// The name `text` typed by hand for the item under the cursor: it goes in under it
// (`Intake::name`), marked as named by hand, the pane back to its search and the focus to the list,
// which stays where it was (`stand_at`); or the pane says what a name wants.
void IntakeForm::name_by_hand(const std::string& text) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    const std::size_t row = *list_->current;

    if (!intake_->name(*at, text)) {
        const Holding holding = intake_->library().holding;

        pane_->name_refused(holding == Holding::comics ? said::comics::manual_unparsed() : of_books(holding) ? said::search::manual_unparsed_book() : holding == Holding::music ? said::search::manual_unparsed_music() : said::search::manual_unparsed());

        return;
    }

    (void)pane_->return_to_search();
    list_->focus();
    stand_at(row);
}

// The item under the cursor named as `made` (a result chosen in its pane): a series chosen for a
// file whose name does not say its episode, while files of the batch are such, pairs them with its
// episodes in the pane (`ItemPane::pair_episodes`), the focus going there; anything else names the
// item (`Intake::identify`), and with `next` the cursor goes to the next item still to be decided,
// the focus to its search; without, the list stays where it was (`stand_at`).
void IntakeForm::name_chosen(Recognized made, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    if (made.form() == twa::Form::series && !made.name.numbered() && made.consulted && made.consulted->best() != nullptr && !intake_->unnumbered(*at).empty()) {
        pane_->pair_episodes(std::move(made));

        return;
    }

    const std::size_t row = *list_->current;

    intake_->identify(*at, std::move(made));

    if (next) move_onward(*at);
    else stand_at(row);
}

// The item under the cursor named by the release `release` (chosen in its pane): an album names
// its folder and its tracks by it (`Intake::choose_release`), or the pane says why it cannot; a
// track alone is named "Artist - Album (Year)" (`Intake::name`). With `next` the cursor goes on as
// for a work (`move_onward`); without, the list stays where it was (`stand_at`).
void IntakeForm::name_by_release(const AlbumRelease& release, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    const std::size_t row = *list_->current;

    if (intake_->items()[*at].foldered) {
        std::string why = intake_->choose_release(*at, release);

        if (!why.empty()) {
            pane_->say_refused(std::move(why));

            return;
        }
    } else {
        const std::optional<int> year = release.first_year ? release.first_year : release.year;

        (void)intake_->name(*at, release.artist + " - " + release.title + (year ? " (" + std::to_string(*year) + ")" : std::string{}), false);
    }

    if (next) move_onward(*at);
    else stand_at(row);
}

// The book under the cursor named by the edition `edition` (chosen in its pane,
// `Intake::choose_edition`). With `next` the cursor goes on as for a work (`move_onward`); without,
// the list stays where it was (`stand_at`).
void IntakeForm::name_by_edition(const BookEdition& edition, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    const std::size_t row = *list_->current;

    (void)intake_->choose_edition(*at, edition);

    if (next) move_onward(*at);
    else stand_at(row);
}

// The comics under the cursor named by the series `edition` (chosen in their pane,
// `Intake::choose_series`), the cursor then as after an edition of a book (`name_by_edition`).
void IntakeForm::name_by_series(const ComicEdition& edition, bool next) {
    const std::optional<std::size_t> at = item();

    if (!at) return;

    const std::size_t row = *list_->current;

    (void)intake_->choose_series(*at, edition);

    if (next) move_onward(*at);
    else stand_at(row);
}

// The cursor to the next item after `item` still to be decided, the focus to its search.
void IntakeForm::move_onward(std::size_t item) {
    if (const std::optional<std::size_t> later = intake_->next_open(item)) {
        point(*later);
        (void)pane_->focus_search();
    }
}

// The focus goes to the list once the window is shown.
void IntakeForm::focus_first() { standing_focus_ = twa::standing(*this, *list_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size IntakeForm::measure(tal::Limits room) const {
    const int wide = std::max(80, room.most.wide * 9 / 10);
    const int high = std::max(20, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// A click on the row `row` at the column `x` told (`RowClicked`) after the list took it.
void GroupedTable::click_row(std::size_t row, int x) {
    RowClicked telling{row, x};

    notify(telling);
}

// Whether the intake or its suggestions are at work: recognizing, weighing, counting, listening or
// asking the sources.
bool IntakeForm::working() const { return review_step(*intake_, suggestions_.get()).has_value(); }

// The intake or its suggestions changed: the list shown anew at once when nothing is at work or the
// last showing is long enough ago; while they work, at most once in a pause of nine times what the
// last showing took (no less than 30 ms, no more than half a second), the changes meanwhile shown
// together at its end (`show_later`), so that showing takes about a tenth of the loop at most. A
// key on the window shows what waits first, so that it acts on the list as it stands; the mouse
// acts on the list as it is seen, so it shows nothing first.
void IntakeForm::show_changes() {
    constexpr std::chrono::steady_clock::duration least = std::chrono::milliseconds{30};
    constexpr std::chrono::steady_clock::duration most = std::chrono::milliseconds{500};

    if (!working()) {
        show();

        return;
    }

    if (due_) return;

    const std::chrono::steady_clock::duration pause = std::clamp(rebuilt_ * 9, least, most);
    const std::chrono::steady_clock::duration since = std::chrono::steady_clock::now() - last_shown_;

    if (since >= pause) {
        show();

        return;
    }

    due_ = true;
    works_.run(show_later(pause - since));
}

// The list shown once `wait` passed, unless it was shown meanwhile.
tal::Task<void> IntakeForm::show_later(std::chrono::steady_clock::duration wait) {
    co_await tal::after(std::chrono::duration_cast<std::chrono::milliseconds>(wait) + std::chrono::milliseconds{1});

    if (due_) show();
}

// The row of the heading of the group the row `row` is in, or none.
std::optional<std::size_t> IntakeForm::heading_of(std::size_t row) const {
    for (std::size_t at = std::min(row, lines_.size()); at-- > 0;)
        if (lines_[at].kind == Line::Kind::group) return at;

    return std::nullopt;
}

// The key `key` on the list as a folding of the groups under review takes it, whether it did: ←
// folds the group of the row (the cursor to its heading), → unfolds the group of a heading,
// Ctrl+← folds them all, Ctrl+→ unfolds them all; the library keeps what is folded.
bool IntakeForm::take_folding_key(const tal::Key& key) {
    if (!intake_->reviewing() || lines_.empty()) return false;

    if (key == *tal::Key::from_string("Ctrl+Left") || key == *tal::Key::from_string("Ctrl+Right")) {
        std::vector<std::string> folded;

        if (key == *tal::Key::from_string("Ctrl+Left"))
            for (const Line& one : lines_)
                if (one.kind == Line::Kind::group) folded.push_back(one.group);

        const std::optional<std::size_t> heading = heading_of(*list_->current + 1);
        const std::string kept = heading ? lines_[*heading].group : std::string{};

        folded_ = std::move(folded);
        works_.run(keep_folds(folded_));
        show();

        for (std::size_t at = 0; at < lines_.size(); ++at)
            if (lines_[at].kind == Line::Kind::group && lines_[at].group == kept) list_->current = at;

        return true;
    }

    const bool folding = key == tal::Key{tal::Code::left};

    if (!folding && key != tal::Key{tal::Code::right}) return false;

    const std::optional<std::size_t> heading = heading_of(*list_->current + 1);

    if (!heading) return false;

    const std::string& group = lines_[*heading].group;
    const bool folded = std::find(folded_.begin(), folded_.end(), group) != folded_.end();

    if (folding) list_->current = *heading;

    if (folded != folding) fold(group);

    return true;
}

// Adds to `into` the heading of the group `group`, named `named`, holding `count` lines: under
// review ▸ or ▾ as the group is folded or not, with the count; else between rules. Whether the
// group's lines show (under review, not when it is folded).
bool IntakeForm::add_group_heading(ListDrawn& into, const std::string& group, const std::string& named, std::size_t count) {
    const bool review = intake_->reviewing();
    const bool folded = review && std::find(folded_.begin(), folded_.end(), group) != folded_.end();
    const std::string text = review ? std::string{folded ? "▸ " : "▾ "} + named + " · " + std::to_string(count) : "── " + named + " ──";

    into.rows.push_back({tal::Entry{text, "group", {}, tal::Elide::end, true}});
    into.lines.push_back(Line{Line::Kind::group, 0, group});
    headings_[group] = {named, count};
    into.items.push_back(std::nullopt);

    return !folded;
}

// Adds to `into` the items bound as `group` under its heading (`add_group_heading`), each with its
// box (when it may be chosen), its sign and its name, faint when it is not chosen, with ✓ (in the
// part "ok") once decided in the window; of the items in their place the containers and those kept
// back are left out.
void IntakeForm::list_bound(ListDrawn& into, Bound group) {
    const Intake& intake = *intake_;
    const bool review = intake.reviewing();
    std::vector<std::size_t> of;

    for (std::size_t at = 0; at < intake.items().size(); ++at) {
        if (intake.items()[at].thrown || intake.bound(at) != group) continue;

        if (group == Bound::fine && (intake.items()[at].container || intake.items()[at].kept != Kept::none)) continue;

        of.push_back(at);
    }

    if (of.empty()) return;

    std::string named;

    switch (group) {
        case Bound::coming: named = review ? said::review::fix() : said::intake::coming(); break;
        case Bound::clash: named = said::intake::clashing(); break;
        case Bound::deciding: named = said::intake::deciding(); break;
        case Bound::out: named = said::intake::out(); break;
        case Bound::fine: named = said::review::fine(); break;
    }

    if (!add_group_heading(into, group_word(group), named, of.size())) return;

    for (const std::size_t at : of) {
        const Intake::Item& one = intake.items()[at];
        const std::string sign = bound_sign(intake, at, spinner_now(*this));
        const std::string sign_part = intake.waiting(at) ? "busy" : sign == "!" ? "clash" : sign == "→" ? "decide" : group == Bound::coming || group == Bound::fine ? "ok" : group == Bound::clash ? "clash" : group == Bound::deciding ? "decide" : one.kept == Kept::blocked ? "bad" : "out";
        const std::string named_as = named_of(one, false);
        const bool placed = group == Bound::fine;
        const bool boxed = !placed && (one.kept == Kept::none || (review && !one.flaws.empty()));
        const std::string faint = placed ? "out" : one.chosen ? std::string{} : "off";
        const bool away = lifted_ == at;
        const std::string carried = away ? "source" : std::string{};
        const bool settled = one.decided.has_value() && !one.remembered;
        std::vector<tal::Mark> marks;

        if (!faint.empty() && !away) marks.push_back(tal::Mark{0, named_as.size(), faint, {}});

        if (settled && !away) marks.push_back(tal::Mark{named_as.size() + 1, settled_sign.size(), "ok", {}});

        into.rows.push_back({tal::Entry{!boxed ? " " : one.chosen ? "■" : "□", carried, {}, tal::Elide::none, false},
                             tal::Entry{sign, away ? carried : sign_part, {}, tal::Elide::none, false},
                             tal::Entry{settled ? named_as + " " + std::string{settled_sign} : named_as, carried, std::move(marks), tal::Elide::end, false}});
        into.lines.push_back(Line{Line::Kind::item, at, group_word(group)});
        into.items.push_back(at);
    }
}

// Adds to `into` the suggestions by group, each under its heading (`add_group_heading`) with its
// box (to remove, marked when its item is), its sign, its name and its figure; then the marks.
void IntakeForm::list_suggestions(ListDrawn& into) {
    const Intake& intake = *intake_;
    const std::vector<Suggestion>& all = suggestions_->all();
    const auto shown = [&intake](const Suggestion& one) { return !one.item || *one.item >= intake.items().size() || !intake.items()[*one.item].thrown; };

    for (const Suggested group : {Suggested::remove, Suggested::upgrade, Suggested::complete, Suggested::add}) {
        const auto count = static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [group, &shown](const Suggestion& one) { return one.group == group && shown(one); }));

        if (count == 0 || !add_group_heading(into, group_word(group), group_named(group), count)) continue;

        for (std::size_t at = 0; at < all.size(); ++at) {
            if (all[at].group != group || !shown(all[at])) continue;

            const bool removing = group == Suggested::remove && all[at].item && *all[at].item < intake.items().size();
            const bool partly = removing && all[at].sounded && all[at].key.starts_with("doubles:");
            const bool marked = removing && (partly ? !intake.items()[*all[at].item].doubled.empty() : intake.items()[*all[at].item].removed);
            const std::string box = !removing ? " " : marked ? "■" : "□";
            const std::string sign = group == Suggested::remove ? "✕" : group == Suggested::upgrade ? "▲" : group == Suggested::add ? (all[at].key == crew_wanted_key ? "⤓" : "+") : "◌";
            const std::string sign_part = group == Suggested::remove ? "bad" : group == Suggested::add ? "ok" : "decide";

            into.rows.push_back({tal::Entry{box, {}, {}, tal::Elide::none, false}, tal::Entry{sign, sign_part, {}, tal::Elide::none, false},
                                 tal::Entry{suggestion_named(all[at]), {}, {}, tal::Elide::end, false}, tal::Entry{suggestion_figure(all[at]), "hint", {}, tal::Elide::none, false}});
            into.lines.push_back(Line{Line::Kind::suggestion, at, group_word(group)});
            into.items.push_back(std::nullopt);
        }
    }

    const std::vector<Marked>& marks = suggestions_->marks();

    if (!marks.empty() && add_group_heading(into, "marked", said::review::marked(), marks.size()))
        for (std::size_t at = 0; at < marks.size(); ++at) {
            into.rows.push_back({tal::Entry{" ", {}, {}, tal::Elide::none, false}, tal::Entry{"·", "out", {}, tal::Elide::none, false},
                                 tal::Entry{marks[at].name + " · " + mark_said(marks[at]), {}, {}, tal::Elide::end, false}});
            into.lines.push_back(Line{Line::Kind::mark, at, "marked"});
            into.items.push_back(std::nullopt);
        }
}

// Puts the cursor back on the line it was on, `was` (an item, a suggestion by its key `was_key`, a
// group, a mark by its place); else past a heading onto the item under it, or, under review at
// first, onto the first line under the first heading.
void IntakeForm::keep_cursor(const std::optional<Line>& was, const std::string& was_key) {
    const bool review = intake_->reviewing();
    std::optional<std::size_t> back;

    for (std::size_t row = 0; was && row < lines_.size() && !back; ++row) {
        const Line& one = lines_[row];

        if (one.kind != was->kind) continue;

        if (one.kind == Line::Kind::item && one.at == was->at) back = row;
        else if (one.kind == Line::Kind::suggestion && suggestions_->all()[one.at].key == was_key) back = row;
        else if (one.kind == Line::Kind::group && one.group == was->group) back = row;
        else if (one.kind == Line::Kind::mark && one.at >= std::min(was->at, suggestions_->marks().size() - 1)) back = row;
    }

    if (back) list_->current = *back;
    else if (!review && *list_->current < items_of_.size() && !items_of_[*list_->current] && *list_->current + 1 < items_of_.size()) list_->current = *list_->current + 1;
    else if (!was && review && lines_.size() > 1 && lines_.front().kind == Line::Kind::group && lines_[1].kind != Line::Kind::group) list_->current = std::size_t{1};
}

// Shows the totals as the intake stands: where it comes from (under review, how many were gone
// through and differ, and what removing would free), the summary, the count on "Go", and what it is
// busy with (or why the sources were not asked), "Go" enabled once something is chosen.
void IntakeForm::tell_totals() {
    const Intake& intake = *intake_;

    if (intake.reviewing()) {
        from_->text = intake.surveying() ? said::review::surveying(std::to_string(intake.reviewed())) : said::review::deviating(std::to_string(intake.deviating()), std::to_string(intake.reviewed()));
        std::uint64_t removing = 0;
        std::uint64_t reclaimable = 0;

        if (suggestions_ != nullptr)
            for (const Suggestion& one : suggestions_->all()) {
                if (one.group != Suggested::remove || !one.assessed) continue;

                reclaimable += one.assessed->bytes;

                if (one.item && *one.item < intake.items().size() && intake.items()[*one.item].removed) removing += one.assessed->bytes;
            }

        if (reclaimable > 0) from_->text = *from_->text + " · " + said::review::reclaim(tal::text::size(reclaimable));

        summary_->text = said::review::summary(std::to_string(intake.chosen()), std::to_string(intake.trashed()), std::to_string(intake.added())) +
                         (intake.removed() > 0 ? " · " + said::review::removing(std::to_string(intake.removed()), tal::text::size(removing)) : std::string{});
        go_->set_text(said::review::go(std::to_string(intake.chosen() + intake.removed())));
    } else {
        const std::string from = intake.from().name().empty() ? intake.from().text() : std::string{intake.from().name()};

        from_->text = intake.kind() == Operation::Kind::move ? said::intake::from_moving(intake.from().text()) : said::intake::from_copying(intake.from().text());
        summary_->text = intake.kind() == Operation::Kind::move ? said::intake::summary_moving(std::to_string(intake.chosen()), std::to_string(intake.discarded()), from, std::to_string(intake.left()), std::to_string(intake.added()))
                                                                : said::intake::summary(std::to_string(intake.chosen()), from, std::to_string(intake.junk()), std::to_string(intake.blocked()), std::to_string(intake.added()));
        go_->set_text(said::intake::go(std::to_string(intake.chosen())));
    }

    // What twa writes anew keeps the file it was for as long as the trash does.
    if (const std::uint64_t kept = intake.kept_bytes(); kept > 0) summary_->text = *summary_->text + " · " + said::comics::kept_bytes(tal::text::size(kept));

    const std::optional<ReviewStep> step = review_step(intake, suggestions_.get());

    if (!step && suggestions_ != nullptr && suggestions_->unasked() == Unasked::keyless) busy_->text = said::review::unasked_keyless();
    else if (!step && suggestions_ != nullptr && suggestions_->unasked() == Unasked::unanswered) busy_->text = said::review::unasked_unanswered();
    else if (!step) busy_->text = std::string{};
    else busy_->text = busy_said(*step, spinner_now(*this));

    go_->enable(!intake.recognizing() && intake.chosen() + intake.removed() > 0);
}

// The list, the foot and the detail as the intake stands: the items by group in their order (under
// review the suggestions by group after those to be put right and the marks after them, a group
// folded showing its heading alone, with how many it holds), the cursor staying on the line it was
// on (`keep_cursor`) and where it was on the screen, the totals under it (`tell_totals`).
void IntakeForm::show() {
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    const std::optional<Line> was = line() != nullptr ? std::optional<Line>{*line()} : std::nullopt;
    const std::string was_key = suggestion() != nullptr ? suggestion()->key : std::string{};
    ListDrawn made;

    for (const Bound group : {Bound::coming, Bound::clash, Bound::deciding}) list_bound(made, group);

    if (intake_->reviewing() && suggestions_ != nullptr) list_suggestions(made);

    for (const Bound group : {Bound::out, Bound::fine}) list_bound(made, group);

    // The view keeps the cursor's line where it was on the screen while lines come and go above it,
    // or, the cursor out of sight (the wheel took the view away), stays where it was.
    const std::size_t was_top = list_->top();
    const std::size_t was_row = *list_->current;
    const bool seen = was_row >= was_top && was_row < was_top + list_->window();

    items_of_ = std::move(made.items);
    lines_ = std::move(made.lines);
    rows_->set(std::move(made.rows));
    keep_cursor(was, was_key);

    const std::size_t row = *list_->current;
    const std::size_t down = was_row - was_top;

    list_->set_top(!seen ? was_top : row >= down ? row - down : 0);
    tell_totals();
    show_details();
    due_ = false;
    ++showings_;
    last_shown_ = std::chrono::steady_clock::now();
    rebuilt_ = last_shown_ - started;
}

// The cursor came to the line `row`: past a group, to the item after it (before it, when it came
// up), and the item in detail; under review a group stays under the cursor, to be folded.
void IntakeForm::step(std::size_t row) {
    const bool up = row < last_row_;

    last_row_ = row;

    if (!intake_->reviewing() && row < items_of_.size() && !items_of_[row]) {
        if (up && row > 0) list_->current = row - 1;
        else if (row + 1 < items_of_.size()) list_->current = row + 1;

        return;
    }

    show_details();
}


// The item under the cursor in the pane (or the suggestion), and the keys it takes.
void IntakeForm::show_details() {
    const Line* at = line();

    if (const Suggestion* one = suggestion()) pane_->show_suggestion(*one);
    else if (at != nullptr && at->kind == Line::Kind::group && intake_->reviewing() && headings_.contains(at->group))
        pane_->show_group(headings_.at(at->group).first, headings_.at(at->group).second);
    else pane_->show(item());

    show_keys();
    keep_spinning();
}

// The spinners of the window turning while anything in it is under way: the next frame every tenth
// of a second (`turn_spinners`), the clock standing once none is left, till the window shows anew.
void IntakeForm::keep_spinning() {
    tal::Document* in = document();

    if (spinner_.waiting() || in == nullptr) return;

    spinner_ = in->after(std::chrono::milliseconds{100}, [this](tal::Timer& again) {
        if (turn_spinners()) again.restart(std::chrono::milliseconds{100});
    });
}

// The spinners of the window turned to the frame of now: the signs of the list, the line at the
// top, the chips and the lines of the pane; whether any is left.
bool IntakeForm::turn_spinners() {
    const std::string_view frame = spinner_now(*this);
    const bool listed = rows_->spun(frame);

    return turn_spinners_in(*this, frame) || listed;
}

// The line of the keys where the focus is. In the name by hand: Enter that sets it, Esc back to the
// results (to the items without a search). In the fields of the search: Enter that searches, Ctrl+F
// the kind (not of an album), Tab onward, Alt+R by hand. In the results (the releases): the cursor,
// Enter that chooses, Ctrl+Enter that chooses and goes on, a digit, Tab and Alt+R. In the episodes:
// the cursor, ← →, Alt+← →, digits, Space, Alt+N. In the list of the items, as the item under the
// cursor takes them: the cursor, Enter that searches and Space that turns it in or out (for one
// that can go in), under review Del that throws it out (for one that can go), a digit that picks a
// result (when the pane lists them), the letters of a clash, PgUp and PgDn while the pane scrolls,
// Ctrl+Enter and Esc. Under review, on the heading of a group Enter that folds it, on a suggestion
// its keys, on a mark Space that takes it off.
void IntakeForm::show_keys() {
    const Intake& intake = *intake_;
    const std::optional<std::size_t> at = item();
    const Intake::Item* one = at ? &intake.items()[*at] : nullptr;
    const ItemPane::Part part = pane_->focused();
    std::vector<std::string> parts;

    if (part == ItemPane::Part::manual) {
        parts = {said::intake::keys_name()};

        if (pane_->manual().parted()) parts.push_back(said::intake::keys_tab());
    } else if (part == ItemPane::Part::seek) {
        parts = {said::intake::keys_seek(), said::intake::keys_tab(), said::intake::keys_manual()};

        if (pane_->seeking() != nullptr) parts.insert(parts.begin() + 1, said::intake::keys_kind());
    } else if (part == ItemPane::Part::episodes) {
        parts = {said::intake::keys_file(), said::intake::keys_step(), said::intake::keys_season(), said::intake::keys_digits(), said::intake::keys_skip(), said::intake::keys_numbered()};
    } else if (part == ItemPane::Part::doubles) {
        parts = {said::review::keys_doubled()};
    } else if (part == ItemPane::Part::results) {
        parts = {pane_->seeking() == nullptr ? said::intake::keys_release() : said::intake::keys_result(), said::intake::keys_choose(), said::intake::keys_choose_next(), said::intake::keys_pick(), said::intake::keys_tab(), said::intake::keys_manual()};
    } else if (const Line* here = line(); intake.reviewing() && here != nullptr && here->kind != Line::Kind::item) {
        parts.push_back(said::intake::keys_items());

        if (here->kind == Line::Kind::group) parts.push_back(said::review::keys_fold());
        else if (here->kind == Line::Kind::suggestion && suggestion() != nullptr && suggestion()->group == Suggested::remove && suggestion()->key.starts_with("doubles:"))
            parts.push_back(said::review::keys_doubles(letter_said(1), letter_said(2), letter_said(3)));
        else if (here->kind == Line::Kind::suggestion && suggestion() != nullptr && suggestion()->group == Suggested::remove) parts.push_back(said::review::keys_remove(letter_said(1), letter_said(2), letter_said(3)));
        else if (here->kind == Line::Kind::suggestion && suggestion() != nullptr && suggestion()->group == Suggested::upgrade) parts.push_back(said::review::keys_upgrade(letter_said(0), letter_said(2), letter_said(3)));
        else if (here->kind == Line::Kind::suggestion && suggestion() != nullptr && suggestion()->album) parts.push_back(said::review::keys_album(letter_said(0), letter_said(2), letter_said(3)));
        else if (here->kind == Line::Kind::suggestion) parts.push_back(said::review::keys_suggestion(letter_said(2), letter_said(3)));
        else parts.push_back(said::review::keys_unmark());
    } else {
        parts.push_back(said::intake::keys_items());

        if (one != nullptr && one->kept == Kept::none && one->known.comics) {
            if (!one->known.comics->all.empty()) parts.push_back(pane_->comic() != nullptr ? said::intake::keys_search() : said::comics::keys_naming());
        } else if (one != nullptr && one->kept == Kept::none) {
            parts.push_back(said::intake::keys_search());
        }

        if (one != nullptr && (one->kept == Kept::none || (intake.reviewing() && !one->flaws.empty()))) parts.push_back(said::intake::keys_toggle());

        if (at && intake.throwable(*at)) parts.push_back(said::review::keys_throw());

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
    } else if (part == ItemPane::Part::manual && (pane_->seeking() != nullptr || pane_->album() != nullptr || pane_->book() != nullptr || pane_->comic() != nullptr)) {
        parts.push_back(said::intake::keys_return());
    } else {
        parts.push_back(said::intake::keys_back());
    }

    std::string made;

    for (const std::string& piece : parts) made += (made.empty() ? "" : " · ") + piece;

    keys_->text = made;
}

}
