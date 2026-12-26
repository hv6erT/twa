#include "suggestions.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "imdb.hpp"
#include "imdbsource.hpp"
#include "library.hpp"
#include "nfo.hpp"
#include "shelving.hpp"

// What the review suggests beyond the rules of the library (`Suggestions`): for now the episodes and
// the seasons a series lacks, ranked by what the series is worth and how near it is to whole; and
// the marks put on suggestions, kept in the library's `.twa/suggestions.json`.
namespace twa {

namespace {

constexpr std::int64_t review_memory_version = 2;
constexpr std::int64_t measured_version = 2;

// The q under which an album is suggested to be replaced, whatever the library holds; and the
// least spread of the values of albums.
constexpr double weak_album_q = 0.80;
constexpr double least_value_spread = 0.25;

// How many tracks of an album its spectrum is heard from.
constexpr std::size_t tracks_heard = 4;

// The share of its seasons' coverage a missing season must stand among for the whole of it to be
// suggested, and the coverage from which a season's missing episodes are.
constexpr double whole_season_from = 0.8;
constexpr double episodes_from = 0.5;

// The fewest votes that weigh a rating as much as the library's mean does.
constexpr double least_prior_votes = 500.0;

// The days the episodes of a series kept from a source are trusted: of one that ended, and of one
// still running; and the days the editions of an album are.
constexpr std::chrono::days ended_fresh{30};
constexpr std::chrono::days running_fresh{7};
constexpr std::chrono::days editions_fresh{30};

// The words of `Mark` in suggestions.json.
constexpr std::array<std::pair<Mark, std::string_view>, 3> mark_words{{{Mark::best, "best"}, {Mark::keep, "keep"}, {Mark::skip, "skip"}}};

// The identity of IMDb among `known`, or none.
std::optional<std::string> imdb_of(const std::vector<Identity>& known) {
    for (const Identity& one : known)
        if (one.kind == "imdb") return one.id;

    return std::nullopt;
}

// The time `one` was last changed, in nanoseconds since the epoch.
std::int64_t nanoseconds_of(const tal::fs::Entry& one) { return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(one.modified.time_since_epoch()).count()); }

// The print of the entries `files` under the library at `root` (`item_print`): of the files among
// them, by their places in it.
std::string entries_printed(const tal::Path& root, const std::vector<tal::fs::Entry>& files) {
    std::vector<PrintedFile> printed;

    for (const tal::fs::Entry& file : files)
        if (file.type != tal::fs::Type::folder) printed.push_back(PrintedFile{under(root, file.where), file.size, nanoseconds_of(file)});

    return item_print(std::move(printed));
}

// The largest video among `files`, or none.
std::optional<tal::fs::Entry> largest_video(const std::vector<tal::fs::Entry>& files) {
    std::optional<tal::fs::Entry> made;

    for (const tal::fs::Entry& one : files)
        if (one.type != tal::fs::Type::folder && video(one.where.name()) && (!made || one.size > made->size)) made = one;

    return made;
}

// The numbers a recognized item is known by: its own, then those of the best candidate the sources
// gave when they are certain of it (the candidate's own first), each once.
std::vector<Identity> numbers_of(const Recognized& one) {
    std::vector<Identity> made = one.known;
    const auto add = [&made](const Identity& number) {
        if (!number.id.empty() && std::find(made.begin(), made.end(), number) == made.end()) made.push_back(number);
    };
    const bool certain = one.consulted && one.consulted->judged.verdict == Verdict::certain;

    if (const Candidate* best = certain ? one.consulted->best() : nullptr) {
        add(Identity{best->source, best->id});

        for (const Identity& number : best->numbers) add(number);
    }

    return made;
}

}

// "S03" for the season `season`.
std::string season_code(int season) {
    char made[16];

    (void)std::snprintf(made, sizeof made, "S%02d", season);

    return made;
}

// How much of what has been aired the series holds, over all its seasons: 0 without any.
double SeriesGaps::covered() const {
    std::size_t expected = 0;
    std::size_t owned = 0;

    for (const SeasonGaps& one : seasons) {
        expected += one.expected;
        owned += one.owned;
    }

    return expected == 0 ? 0.0 : static_cast<double>(owned) / static_cast<double>(expected);
}

// The seasons of the episodes `listed` (by a source) against those `owned`, by the day `today`:
// each season (but the specials, season 0) with how many of its episodes have been aired, how many
// of those are owned and which are missing. An episode counts as aired by its day where the source
// gives one; without a day, every episode of a series that `ended`, else every one before the last
// season listed and, of the last, those after which a later one is owned. The missing episodes of a
// season are suggested when half of it is owned or a season beside it is whole; a season none of
// whose episodes is owned is suggested whole when the other seasons are owned, on average, four
// fifths at least.
std::vector<SeasonGaps> season_gaps(const std::vector<Telecast>& listed, const Aired& owned, bool ended, std::chrono::sys_days today) {
    int last = 0;
    std::map<int, int> latest_owned;

    for (const Telecast& one : listed)
        if (one.season > 0 && one.number > 0) last = std::max(last, one.season);

    for (const auto& [season, number] : owned) latest_owned[season] = std::max(latest_owned[season], number);

    std::map<int, std::vector<Telecast>> aired;
    std::set<std::pair<int, int>> seen;

    for (const Telecast& one : listed) {
        if (one.season <= 0 || one.number <= 0 || !seen.insert({one.season, one.number}).second) continue;

        bool due = false;

        if (one.aired) due = *one.aired <= today;
        else if (ended || one.season < last) due = true;
        else due = latest_owned.contains(one.season) && latest_owned.at(one.season) > one.number;

        if (due) aired[one.season].push_back(one);
    }

    std::vector<SeasonGaps> made;

    for (auto& [season, episodes] : aired) {
        SeasonGaps one;

        one.season = season;
        one.expected = episodes.size();

        std::sort(episodes.begin(), episodes.end(), [](const Telecast& a, const Telecast& b) { return a.number < b.number; });

        for (const Telecast& episode : episodes) {
            if (owned.contains({episode.season, episode.number})) ++one.owned;
            else one.missing.push_back(episode);
        }

        made.push_back(std::move(one));
    }

    const auto coverage = [](const SeasonGaps& one) { return static_cast<double>(one.owned) / static_cast<double>(one.expected); };

    for (std::size_t at = 0; at < made.size(); ++at) {
        SeasonGaps& one = made[at];

        if (one.owned == one.expected) continue;

        if (one.owned > 0) {
            const bool whole_beside = std::any_of(made.begin(), made.end(), [&one](const SeasonGaps& other) {
                return (other.season == one.season - 1 || other.season == one.season + 1) && other.owned == other.expected;
            });

            one.suggested = coverage(one) >= episodes_from || whole_beside;

            continue;
        }

        if (made.size() < 2) continue;

        double others = 0.0;

        for (std::size_t other = 0; other < made.size(); ++other)
            if (other != at) others += coverage(made[other]);

        one.whole = one.suggested = others / static_cast<double>(made.size() - 1) >= whole_season_from;
    }

    return made;
}

// The mean rating `library` has and the votes that weigh as much as it does: the quarter of the
// titles with the fewest votes, but no fewer than 500. Without any rating, a mean of nought.
RatingPrior rating_prior(std::vector<Rated> library) {
    RatingPrior made;

    if (library.empty()) return made;

    std::sort(library.begin(), library.end(), [](const Rated& a, const Rated& b) { return a.votes < b.votes; });

    double sum = 0.0;

    for (const Rated& one : library) sum += one.rating;

    made.mean = sum / static_cast<double>(library.size());
    made.votes = std::max(least_prior_votes, static_cast<double>(library[(library.size() - 1) / 4].votes));

    return made;
}

// The rating of `one` weighed by its votes against the library's (`prior`): v/(v+m)·R + m/(v+m)·C;
// the library's mean for a title without one.
double weighted_rating(const std::optional<Rated>& one, const RatingPrior& prior) {
    if (!one) return prior.mean;

    const double votes = static_cast<double>(one->votes);

    return votes / (votes + prior.votes) * one->rating + prior.votes / (votes + prior.votes) * prior.mean;
}

// How many of the parts of the collection are owned.
std::size_t CollectionGaps::owned() const { return static_cast<std::size_t>(std::count_if(parts.begin(), parts.end(), [](const PartOwned& one) { return !one.place.empty(); })); }

// The name of a collection without the word that says it is one, as TMDB adds it ("Powrót do
// przyszłości - Kolekcja", "Back to the Future Collection").
std::string collection_title(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    for (const std::string_view word : {" - kolekcja", " – kolekcja", " — kolekcja", " (kolekcja)", " kolekcja", " collection", " (collection)"})
        if (lowered.size() > word.size() && lowered.size() == name.size() && lowered.ends_with(word)) return std::string{name.substr(0, name.size() - word.size())};

    return std::string{name};
}

// The suggestion of the parts of `collection` the library lacks, of the parts it owns (`owned`, by
// their numbers at the source) on `today`: when it owns two of its parts or more, each part out
// before `today` and not owned whose rating weighed against the library's (`prior`; of a library
// without ratings, against the mean of the parts' own) is at most 1,0 below the mean of the parts
// owned is missing ("collection:<id>"); ranked by that mean times how much of the collection is
// owned. None when it owns fewer or misses none such; parts not out
// yet are not counted.
std::optional<Suggestion> collection_suggested(const FilmCollection& collection, const std::vector<OwnedPart>& owned, const RatingPrior& prior, std::chrono::sys_days today) {
    constexpr double weaker_by = 1.0;
    CollectionGaps gaps;
    const OwnedPart* first = nullptr;
    double sum = 0.0;

    gaps.id = collection.id;
    gaps.prior = prior;

    if (gaps.prior.mean <= 0.0) {
        double sum_rated = 0.0;
        std::size_t rated = 0;

        for (const CollectionPart& part : collection.parts)
            if (part.votes > 0) {
                sum_rated += part.rating;
                ++rated;
            }

        if (rated > 0) gaps.prior.mean = sum_rated / static_cast<double>(rated);
    }

    for (const CollectionPart& part : collection.parts) {
        if (!part.released || *part.released > today) continue;

        PartOwned made{part};

        made.weighted = weighted_rating(part.votes > 0 ? std::optional<Rated>{Rated{part.rating, part.votes}} : std::nullopt, gaps.prior);

        if (const auto found = std::find_if(owned.begin(), owned.end(), [&part](const OwnedPart& one) { return one.film == part.id; }); found != owned.end()) {
            made.place = found->place;
            sum += made.weighted;

            if (first == nullptr) first = &*found;
        }

        gaps.parts.push_back(std::move(made));
    }

    const std::size_t count = gaps.owned();

    if (count < 2 || first == nullptr) return std::nullopt;

    gaps.owned_mean = sum / static_cast<double>(count);

    bool missing = false;

    for (PartOwned& one : gaps.parts)
        if (one.place.empty() && one.weighted >= gaps.owned_mean - weaker_by) {
            one.missing = true;
            missing = true;
        }

    if (!missing) return std::nullopt;

    Suggestion made;

    made.group = Suggested::complete;
    made.key = "collection:" + collection.id;
    made.place = first->place;
    made.item = first->item;
    made.name = collection.name.empty() ? first->place : collection_title(collection.name);
    made.priority = gaps.owned_mean * static_cast<double>(count) / static_cast<double>(gaps.parts.size());
    made.collection = std::move(gaps);

    return made;
}

// A name in short, each word but the last by its first letter ("Francis Ford Coppola" is "F. F.
// Coppola"); a name of one word as it is.
std::string name_short(std::string_view name) {
    std::vector<std::string_view> words;

    for (std::size_t from = 0; from < name.size();) {
        const std::size_t space = std::min(name.find(' ', from), name.size());

        if (space > from) words.push_back(name.substr(from, space - from));

        from = space + 1;
    }

    if (words.size() < 2) return std::string{name};

    std::string made;

    for (std::size_t at = 0; at + 1 < words.size(); ++at) {
        std::size_t end = 0;
        const std::optional<char32_t> first = tal::text::decoded(words[at], end);

        if (!first) continue;

        made += std::string{words[at].substr(0, end)} + ". ";
    }

    return made + std::string{words.back()};
}

// The creators the library likes, of the films it owns (`owned`, each weighed against `prior`):
// each who directed or wrote two of them or more, by ln(1 + n) times how far the mean of their
// ratings stands above the library's (`affinity`), those above it alone, the most liked first.
std::vector<CreatorShare> creators_liked(const std::vector<OwnedFilm>& owned, const RatingPrior& prior) {
    std::map<std::uint32_t, CreatorShare> shares;

    for (const OwnedFilm& film : owned)
        for (const Creator& one : film.creators) {
            CreatorShare& share = shares[one.person];

            share.person = one.person;
            share.directed = share.directed || one.directed;
            share.wrote = share.wrote || one.wrote;
            share.owned.push_back(film.name);
            share.weighted.push_back(film.weighted);
        }

    std::vector<CreatorShare> made;

    for (auto& [person, share] : shares) {
        if (share.owned.size() < 2) continue;

        share.mean = std::accumulate(share.weighted.begin(), share.weighted.end(), 0.0) / static_cast<double>(share.weighted.size());
        share.affinity = std::log(1.0 + static_cast<double>(share.owned.size())) * std::max(0.0, share.mean - prior.mean);

        if (share.affinity > 0.0) made.push_back(std::move(share));
    }

    std::stable_sort(made.begin(), made.end(), [](const CreatorShare& a, const CreatorShare& b) { return a.affinity > b.affinity; });

    return made;
}

// The films worth adding of `candidates` (films the library lacks, each with who of the creators it
// likes, `liked`, made it): of as many votes as weigh like the library's (`prior`) and rated, so
// weighed, no lower than its mean; scored by that rating times 1 plus the affinities of their
// creators, times 1 plus what their genres add (`genre_lift`, of the library's `affinity`), the
// best first ("add:<id>"); at most three of the creator who weighs most in each and fifty in all.
std::vector<Suggestion> additions_suggested(const std::vector<CreatorShare>& liked, const std::vector<AddedFilm>& candidates, const RatingPrior& prior, const std::array<double, 28>& affinity) {
    constexpr std::size_t most_of_one = 3;
    constexpr std::size_t most = 50;
    std::vector<WorthAdding> worth;

    for (const AddedFilm& one : candidates) {
        if (one.title.form != Form::film || !one.title.rating || static_cast<double>(one.title.votes) < prior.votes) continue;

        WorthAdding made;

        made.title = one.title;
        made.weighted = weighted_rating(Rated{*one.title.rating, one.title.votes}, prior);

        if (made.weighted < prior.mean) continue;

        double lifted = 0.0;

        for (const CreatorShare& share : liked)
            if (std::find(one.creators.begin(), one.creators.end(), share.person) != one.creators.end()) {
                made.creators.push_back(share);
                lifted += share.affinity;
            }

        if (made.creators.empty()) continue;

        made.lift = genre_lift(one.title.genres, affinity);
        made.score = made.weighted * (1.0 + lifted) * (1.0 + made.lift);
        made.prior = prior;
        worth.push_back(std::move(made));
    }

    std::stable_sort(worth.begin(), worth.end(), [](const WorthAdding& a, const WorthAdding& b) {
        if (a.score != b.score) return a.score > b.score;

        return a.title.id < b.title.id;
    });

    std::map<std::uint32_t, std::size_t> of_one;
    std::vector<Suggestion> made;

    for (WorthAdding& one : worth) {
        if (made.size() >= most) break;

        std::size_t& counted = of_one[one.creators.front().person];

        if (counted >= most_of_one) continue;

        ++counted;

        Suggestion suggested;

        suggested.group = Suggested::add;
        suggested.key = "add:" + one.title.id;
        suggested.name = one.title.start ? one.title.title + " (" + std::to_string(*one.title.start) + ")" : one.title.title;
        suggested.priority = one.score;
        suggested.adding = std::move(one);
        made.push_back(std::move(suggested));
    }

    return made;
}

// The studio albums of `artist` (`all`, at MusicBrainz) the library lacks, of those it owns
// (`owned`, by their groups of releases or, without one, a title alike) in the year `year`: of an
// artist of three albums owned or more, each album out by `year` and not owned, rated as
// v/(v+5)·R + 5/(v+5)·C (C the mean of the artist's albums rated, 1 without any) and scored by that
// rating times ln(1 + its releases) times 1 + ln of the albums owned; the three best suggested
// ("discography:<group>"), the best first, each with the whole discography.
std::vector<Suggestion> discography_suggested(const std::string& artist, const std::vector<StudioAlbum>& all, const std::vector<OwnedAlbum>& owned, int year) {
    constexpr std::size_t least_owned = 3;
    constexpr std::size_t most = 3;
    constexpr double alike = 0.9;
    constexpr double weight = 5.0;
    std::vector<Suggestion> made;

    if (owned.size() < least_owned) return made;

    Discography discography;
    double rated_sum = 0.0;
    std::size_t rated = 0;

    for (const StudioAlbum& one : all)
        if (one.votes > 0) {
            rated_sum += one.rating;
            ++rated;
        }

    const double mean = rated > 0 ? rated_sum / static_cast<double>(rated) : 1.0;

    discography.artist = artist;
    discography.owned = owned.size();

    for (const StudioAlbum& one : all) {
        AlbumOwned entry;
        const double votes = static_cast<double>(one.votes);

        entry.album = one;
        entry.owned = std::any_of(owned.begin(), owned.end(), [&one](const OwnedAlbum& mine) { return (!mine.group.empty() && mine.group == one.id) || title_likeness(mine.title, one.title) >= alike; });
        entry.weighted = votes / (votes + weight) * one.rating + weight / (votes + weight) * mean;
        entry.score = entry.weighted * std::log(1.0 + static_cast<double>(one.releases)) * (1.0 + std::log(static_cast<double>(owned.size())));
        discography.albums.push_back(std::move(entry));
    }

    std::stable_sort(discography.albums.begin(), discography.albums.end(), [](const AlbumOwned& a, const AlbumOwned& b) { return a.album.year.value_or(9999) < b.album.year.value_or(9999); });

    std::vector<std::size_t> missing;

    for (std::size_t at = 0; at < discography.albums.size(); ++at)
        if (!discography.albums[at].owned && discography.albums[at].album.year && *discography.albums[at].album.year <= year) missing.push_back(at);

    std::stable_sort(missing.begin(), missing.end(), [&discography](std::size_t a, std::size_t b) { return discography.albums[a].score > discography.albums[b].score; });

    if (missing.size() > most) missing.resize(most);

    for (const std::size_t at : missing) discography.albums[at].suggested = true;

    for (const std::size_t at : missing) {
        const AlbumOwned& one = discography.albums[at];
        Suggestion suggested;

        suggested.group = Suggested::add;
        suggested.key = "discography:" + one.album.id;
        suggested.name = artist + " · " + one.album.title + " (" + std::to_string(*one.album.year) + ")";
        suggested.priority = one.score;
        suggested.discography = discography;
        suggested.discography->chosen = one.album.id;
        made.push_back(std::move(suggested));
    }

    return made;
}

// The suggestions of the series `name` at `place` lacking what `series` says: one for each season
// whose missing episodes are suggested ("missing:<id>:S03"), one for each season suggested whole
// ("season:<id>:3"); each ranked by the series' weighted rating times how much of it is owned.
std::vector<Suggestion> gaps_suggested(const std::string& place, const std::string& name, const SeriesGaps& series) {
    std::vector<Suggestion> made;

    for (const SeasonGaps& one : series.seasons) {
        if (!one.suggested) continue;

        Suggestion suggested;

        suggested.group = Suggested::complete;
        suggested.key = one.whole ? "season:" + series.id + ":" + std::to_string(one.season) : "missing:" + series.id + ":" + season_code(one.season);
        suggested.place = place;
        suggested.name = name;
        suggested.season = one.season;
        suggested.priority = series.weighted * series.covered();
        suggested.series = series;
        made.push_back(std::move(suggested));
    }

    return made;
}

namespace {

// The share of its library's median below which no spread of a feature is taken, and the least
// spread of the qualities of the episodes of a season.
constexpr double least_spread_share = 0.05;
constexpr double least_season_spread = 2.0;

// The chance of keeping below which a title is suggested to remove, the points of quality to gain
// from which one is suggested to replace, and how far below its season an episode stands out.
constexpr double removing_below = 0.3;
constexpr double replacing_from = 15.0;
constexpr double outlying_below = -2.5;

// The difference of quality within which two copies are told apart by their sound and subtitles.
constexpr double copies_alike = 5.0;

// What a title came to, as `appraisals_suggested` weighs it.
struct Weighed {
    std::optional<Quality> quality{};
    std::vector<Quality> episodes{};
    std::optional<Release> release{};
    double value = 0.0;
    double lift = 0.0;
    double weighted = 0.0;
    std::uint64_t bytes = 0;
    double hours = 0.0;
    bool bootleg = false;
    bool polish_sound = false;
    bool polish_subtitles = false;
    bool copy = false;
    std::string copy_of{};
    std::optional<double> copy_quality{};
};

// Whether `languages` hold Polish.
bool polish_in(const std::vector<std::string>& languages) { return std::find(languages.begin(), languages.end(), "pl") != languages.end(); }

// The spread of `values` with a least scale of a twentieth of their median.
Spread spread_with_floor(const std::vector<double>& values) {
    const double middle = median_of(values);

    return spread_of(values, std::max(std::abs(middle) * least_spread_share, 1e-3));
}

// The quality of a series of the episodes `episodes`: each factor the median of theirs, its score
// the median of theirs.
Quality series_quality(const std::vector<Quality>& episodes) {
    Quality made;
    std::vector<double> scores;

    for (const Quality& one : episodes) scores.push_back(one.score);

    for (std::size_t at = 0; at < factors; ++at) {
        std::vector<double> parts;

        for (const Quality& one : episodes)
            if (one.known[at]) parts.push_back(one.parts[at]);

        made.parts[at] = median_of(parts);
        made.known[at] = !parts.empty();
    }

    made.score = median_of(std::move(scores));

    return made;
}

// What the title `one` comes to before it is weighed against the library: the quality of its
// release (a film's) or of each episode, its gigabytes and hours, whether a copy of it is a bootleg,
// whether it has Polish sound and subtitles, the release it is shown by.
[[nodiscard]] Weighed weighed_of(const Appraised& one) {
    Weighed made;

    if (one.form == Form::film && one.release) {
        made.quality = quality_of(*one.release, one.reference);
        made.release = one.release;
        made.bytes = one.release->size;
        made.hours = one.release->length ? static_cast<double>(one.release->length->count()) / 3600.0 : 0.0;
        made.bootleg = one.release->bootleg;
        made.polish_sound = polish_in(one.release->sounds);
        made.polish_subtitles = polish_in(one.release->subtitles);
    }

    for (const Episodic& episode : one.episodes) {
        made.episodes.push_back(quality_of(episode.release, std::nullopt));
        made.bytes += episode.release.size;
        made.hours += episode.release.length ? static_cast<double>(episode.release.length->count()) / 3600.0 : 0.0;
        made.bootleg = made.bootleg || episode.release.bootleg;

        if (!made.release) made.release = episode.release;
    }

    return made;
}

// Marks the copies among the films `titles`, weighed as `weighed`: of the films known by the same
// number, all but the best, each with the place and quality of the best. The best by quality, or
// within five points by Polish sound, then Polish subtitles, then the smaller, then the place.
void mark_copies(std::vector<Weighed>& weighed, const std::vector<Appraised>& titles) {
    std::map<std::string, std::vector<std::size_t>> by_key;

    for (std::size_t at = 0; at < titles.size(); ++at)
        if (titles[at].form == Form::film && weighed[at].quality)
            for (const std::string& key : titles[at].keys) by_key[key].push_back(at);

    const auto better = [&](std::size_t one, std::size_t other) {
        const double apart = weighed[one].quality->score - weighed[other].quality->score;

        if (std::abs(apart) >= copies_alike) return apart > 0.0;

        if (weighed[one].polish_sound != weighed[other].polish_sound) return weighed[one].polish_sound;

        if (weighed[one].polish_subtitles != weighed[other].polish_subtitles) return weighed[one].polish_subtitles;

        if (weighed[one].bytes != weighed[other].bytes) return weighed[one].bytes < weighed[other].bytes;

        return titles[one].place < titles[other].place;
    };

    for (const auto& [key, same] : by_key) {
        if (same.size() < 2) continue;

        const std::size_t best = *std::min_element(same.begin(), same.end(), [&better](std::size_t one, std::size_t other) { return better(one, other); });

        for (const std::size_t at : same) {
            if (at == best || weighed[at].copy) continue;

            weighed[at].copy = true;
            weighed[at].copy_of = titles[best].place;
            weighed[at].copy_quality = weighed[best].quality->score;
        }
    }
}

// Adds to `into` the episodes of the series `one`, weighed as `made` and assessed as `assessed`,
// that stand 2.5 spreads and more below the median of their season: each to replace, ranked by
// the points it lies below times `sigma`, how the value of the series stands.
void suggest_outlying(std::vector<Suggestion>& into, const Appraised& one, const Weighed& made, const Assessed& assessed, double sigma) {
    std::map<int, std::vector<std::size_t>> seasons;

    for (std::size_t episode = 0; episode < one.episodes.size(); ++episode) seasons[one.episodes[episode].season].push_back(episode);

    for (const auto& [season, in_season] : seasons) {
        std::vector<double> scores;

        for (const std::size_t episode : in_season) scores.push_back(made.episodes[episode].score);

        const Spread spread = spread_of(scores, least_season_spread);

        for (const std::size_t episode : in_season) {
            const double z = robust_z(made.episodes[episode].score, spread);

            if (z >= outlying_below) continue;

            const Episodic& file = one.episodes[episode];
            Suggestion outlying;
            Assessed of_episode = assessed;

            of_episode.quality = made.episodes[episode];
            of_episode.release = file.release;
            of_episode.bytes = file.release.size;
            of_episode.episode = file.place;
            of_episode.season_quality = spread.median;
            of_episode.ceiling.reset();
            outlying.group = Suggested::upgrade;
            outlying.key = "upgrade:" + file.place;
            outlying.place = one.place;
            outlying.name = one.name + " · " + episode_code(file.season, file.number);
            outlying.season = file.season;
            outlying.print = file.print;
            outlying.item = one.item;
            outlying.priority = (spread.median - made.episodes[episode].score) / 100.0 * sigma;
            outlying.assessed = of_episode;
            into.push_back(std::move(outlying));
        }
    }
}

// Adds to `into` what the title `one`, weighed as `made` and assessed as `assessed`, suggests: to
// remove it, when its chance of being kept is below 0.3 (ranked by the gigabytes it frees times
// the chance it goes); else to replace it, when its picture is known and its quality lies 15 points
// and more below the best it can be had in (`ceiling_of`; ranked by the points times σ of its
// value's z), and to replace each of its episodes that stands out below its season
// (`suggest_outlying`).
void suggest_title(std::vector<Suggestion>& into, const Appraised& one, const Weighed& made, Assessed assessed) {
    Suggestion suggested;

    suggested.place = one.place;
    suggested.name = one.name;
    suggested.print = one.print;
    suggested.item = one.item;

    if (1.0 - assessed.keep >= 1.0 - removing_below) {
        suggested.group = Suggested::remove;
        suggested.key = "remove:" + one.place;
        suggested.priority = static_cast<double>(made.bytes) / 1e9 * (1.0 - assessed.keep);
        suggested.assessed = std::move(assessed);
        into.push_back(std::move(suggested));

        return;
    }

    Quality ceiling = quality_of(ceiling_of(one.form, one.year), std::nullopt);

    ceiling.parts[static_cast<std::size_t>(Factor::whole)] = 1.0;
    ceiling.known[static_cast<std::size_t>(Factor::whole)] = true;
    ceiling.score = quality_scored(ceiling.parts, ceiling.known);
    assessed.ceiling = ceiling.score;

    const double sigma = 1.0 / (1.0 + std::exp(-assessed.features.value));

    if (made.quality->known[static_cast<std::size_t>(Factor::picture)] && ceiling.score - made.quality->score >= replacing_from) {
        suggested.group = Suggested::upgrade;
        suggested.key = "upgrade:" + one.place;
        suggested.priority = (ceiling.score - made.quality->score) / 100.0 * sigma;
        suggested.assessed = assessed;
        into.push_back(suggested);
    }

    suggest_outlying(into, one, made, assessed, sigma);
}

}

// What the titles `titles` of a library suggest, weighed together against the ratings of the
// library (`prior`) and IMDb's counts of genres (`counted`), by the year `now`. Each film by the
// quality of its release, each series by the median of its episodes' (`series_quality`), a factor
// not known taken as is usual in the library (`quality_filled`); its value its weighted rating
// lifted by the genres the library leans to (`genre_affinity`, `genre_lift`). Of the films known by
// the same number, all but the best are copies (`mark_copies`; a copy is no classic: the title
// stays in the better one). Each title's chance of being kept (`keep_chance`) is by how its value,
// quality and gigabytes an hour stand against the library's (`robust_z`), weighed as the decisions
// `lessons` teach (`keep_learned`); by it and its quality a title is suggested to remove or to
// replace, and so are the episodes of a series that stand out below their season
// (`suggest_title`).
std::vector<Suggestion> appraisals_suggested(const std::vector<Appraised>& titles, const RatingPrior& prior, const std::vector<std::uint32_t>& counted, const std::vector<KeepLesson>& lessons, int now) {
    std::vector<Weighed> weighed;
    std::vector<Quality> library;
    std::vector<std::uint32_t> genres;

    for (const Appraised& one : titles) {
        const Weighed& made = weighed.emplace_back(weighed_of(one));

        if (made.quality) library.push_back(*made.quality);

        library.insert(library.end(), made.episodes.begin(), made.episodes.end());

        if (one.genres != 0) genres.push_back(one.genres);
    }

    const std::array<double, factors> usual = factors_usual(library);
    const std::array<double, 28> affinity = genre_affinity(genres, counted);
    const bool genres_known = counted.size() == affinity.size() + 1;

    for (std::size_t at = 0; at < titles.size(); ++at) {
        Weighed& made = weighed[at];

        if (made.quality) made.quality = quality_filled(*made.quality, usual);

        for (Quality& episode : made.episodes) episode = quality_filled(episode, usual);

        if (!made.episodes.empty()) made.quality = series_quality(made.episodes);

        made.weighted = weighted_rating(titles[at].rated, prior);
        made.lift = genre_lift(titles[at].genres, affinity);
        made.value = made.weighted + made.lift;
    }

    mark_copies(weighed, titles);

    std::vector<double> values;
    std::vector<double> qualities;
    std::vector<double> sizes;

    for (const Weighed& made : weighed) {
        if (!made.quality) continue;

        values.push_back(made.value);
        qualities.push_back(made.quality->score);

        if (made.hours > 0.0) sizes.push_back(static_cast<double>(made.bytes) / 1e9 / made.hours);
    }

    const KeepWeights weights = keep_learned(lessons);
    const Spread value_spread = spread_with_floor(values);
    const Spread quality_spread = spread_with_floor(qualities);
    const Spread size_spread = spread_with_floor(sizes);
    std::vector<Suggestion> made_all;

    for (std::size_t at = 0; at < titles.size(); ++at) {
        const Appraised& one = titles[at];
        const Weighed& made = weighed[at];

        if (!made.quality) continue;

        KeepFeatures features;

        features.value = robust_z(made.value, value_spread);
        features.quality = robust_z(made.quality->score, quality_spread);
        features.size = made.hours > 0.0 ? robust_z(static_cast<double>(made.bytes) / 1e9 / made.hours, size_spread) : 0.0;
        features.copy = made.copy;
        features.bootleg = made.bootleg;
        features.classic = !made.copy && classic_title(one.year, now, made.weighted, one.rated ? one.rated->votes : 0);

        Assessed assessed;

        assessed.quality = *made.quality;
        assessed.usual = usual;
        assessed.release = made.release;
        assessed.rated = one.rated;
        assessed.prior = prior;
        assessed.value = made.value;
        assessed.lift = made.lift;
        assessed.genres_known = genres_known;
        assessed.keep = keep_chance(features, weights);
        assessed.taught = lessons.size();
        assessed.features = features;
        assessed.bytes = made.bytes;
        assessed.classic = features.classic;
        assessed.copy = made.copy;
        assessed.copy_of = made.copy_of;
        assessed.copy_quality = made.copy_quality;
        suggest_title(made_all, one, made, std::move(assessed));
    }

    return made_all;
}

namespace {

// The playlist `one` of an album as suggestions-cache.json keeps it.
tal::json::Value listing_saved(const AlbumListing& one) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value tracks = tal::json::Value::array();

    for (const ListedTrack& track : one.tracks) {
        tal::json::Value each = tal::json::Value::object();

        each.put("disc", static_cast<std::int64_t>(track.disc));
        each.put("number", static_cast<std::int64_t>(track.number));
        each.put("title", track.title);
        each.put("cut", track.cut);

        if (track.length) each.put("length", static_cast<std::int64_t>(track.length->count()));

        if (track.local) each.put("local", static_cast<std::int64_t>(*track.local));

        tracks.push(std::move(each));
    }

    made.put("name", one.name);
    made.put("tracks", std::move(tracks));

    return made;
}

// The playlist `record` keeps (`listing_saved`); none when twa had not read it yet.
std::optional<AlbumListing> listing_kept(const tal::json::Value* record) {
    if (record == nullptr || record->kind() != tal::json::Kind::object) return std::nullopt;

    const auto number = [](const tal::json::Value& one, std::string_view name) -> std::optional<std::int64_t> {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{field->integer()} : std::nullopt;
    };
    const auto word = [](const tal::json::Value& one, std::string_view name) {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::string ? field->string() : std::string{};
    };
    AlbumListing made;
    const tal::json::Value* tracks = record->find("tracks");

    made.name = word(*record, "name");

    for (std::size_t at = 0; tracks != nullptr && tracks->kind() == tal::json::Kind::array && at < tracks->size(); ++at) {
        const tal::json::Value& each = tracks->at(at);

        if (each.kind() != tal::json::Kind::object) continue;

        ListedTrack one;

        one.disc = static_cast<int>(number(each, "disc").value_or(1));
        one.number = static_cast<int>(number(each, "number").value_or(0));
        one.title = word(each, "title");

        if (const std::optional<std::int64_t> length = number(each, "length")) one.length = std::chrono::milliseconds{*length};

        if (const std::optional<std::int64_t> local = number(each, "local"); local && *local >= 0) one.local = static_cast<std::size_t>(*local);

        if (const tal::json::Value* cut = each.find("cut"); cut != nullptr && cut->kind() == tal::json::Kind::boolean) one.cut = cut->boolean();

        made.tracks.push_back(std::move(one));
    }

    return made;
}

}

// suggestions-cache.json of the releases measured `all` and the tracks of the albums `albums` (each
// track by its file within the album's folder, `within`), its version first.
std::string measured_written(const std::vector<MeasuredRelease>& all, const std::vector<AlbumMeasured>& albums) {
    tal::json::Value list = tal::json::Value::array();

    for (const MeasuredRelease& one : all) {
        const Release& release = one.release;
        tal::json::Value each = tal::json::Value::object();
        tal::json::Value sounds = tal::json::Value::array();
        tal::json::Value subtitles = tal::json::Value::array();

        for (const std::string& language : release.sounds) sounds.push(tal::json::Value{language});

        for (const std::string& language : release.subtitles) subtitles.push(tal::json::Value{language});

        each.put("place", one.place);
        each.put("size", static_cast<std::int64_t>(one.size));
        each.put("modified", one.modified);
        each.put("wide", static_cast<std::int64_t>(release.wide));
        each.put("high", static_cast<std::int64_t>(release.high));
        each.put("depth", static_cast<std::int64_t>(release.depth));
        each.put("hdr", release.hdr);
        each.put("codec", release.codec);
        each.put("bitrate", static_cast<std::int64_t>(release.bitrate));
        each.put("picture_bitrate", static_cast<std::int64_t>(release.picture_bitrate));
        each.put("picture_guessed", release.picture_guessed);
        each.put("frames", release.frames);
        each.put("sounds", std::move(sounds));
        each.put("subtitles", std::move(subtitles));
        each.put("sounds_bitrate", static_cast<std::int64_t>(release.sounds_bitrate));
        each.put("bootleg", release.bootleg);

        if (release.length) each.put("length", static_cast<std::int64_t>(release.length->count()));

        if (release.origin) each.put("origin", static_cast<std::int64_t>(*release.origin));

        if (release.sound) {
            tal::json::Value sound = tal::json::Value::object();

            sound.put("codec", release.sound->codec);
            sound.put("channels", static_cast<std::int64_t>(release.sound->channels));
            sound.put("lossless", release.sound->lossless);
            sound.put("bitrate", static_cast<std::int64_t>(release.sound->bitrate));
            each.put("sound", std::move(sound));
        }

        list.push(std::move(each));
    }

    tal::json::Value made = tal::json::Value::object();

    tal::json::Value folders = tal::json::Value::array();

    for (const AlbumMeasured& album : albums) {
        tal::json::Value each = tal::json::Value::object();
        tal::json::Value tracks = tal::json::Value::array();

        for (std::size_t at = 0; at < album.tracks.size(); ++at) {
            const Track& one = album.tracks[at];
            tal::json::Value track = tal::json::Value::object();
            const auto number = [&track](std::string_view name, const std::optional<int>& value) {
                if (value) track.put(std::string{name}, static_cast<std::int64_t>(*value));
            };

            track.put("file", at < album.within.size() ? album.within[at] : std::string{});
            track.put("title", one.title);
            track.put("artist", one.artist);
            track.put("album_artist", one.album_artist);
            track.put("album", one.album);
            track.put("release", one.release_id);
            number("year", one.year);
            number("number", one.number);
            number("numbers", one.numbers);
            number("disc", one.disc);
            number("discs", one.discs);

            if (one.length) track.put("length", static_cast<std::int64_t>(one.length->count()));

            if (one.bitrate) track.put("bitrate", static_cast<std::int64_t>(*one.bitrate));

            if (one.rate) track.put("rate", static_cast<std::int64_t>(*one.rate));

            if (one.lowpass) track.put("lowpass", static_cast<std::int64_t>(*one.lowpass));

            track.put("recording", one.recording_id);
            track.put("codec", one.codec);
            track.put("profile", one.profile);
            track.put("encoder", one.encoder);
            track.put("lossless", one.lossless);

            tracks.push(std::move(track));
        }

        tal::json::Value heard = tal::json::Value::array();

        for (std::size_t at = 0; at < album.heard.size() && at < album.heard_tracks.size(); ++at) {
            const SpectrumJudged& one = album.heard[at];
            tal::json::Value spectrum = tal::json::Value::object();
            tal::json::Value bands = tal::json::Value::array();

            for (const float band : one.bands) bands.push(tal::json::Value{std::round(static_cast<double>(band) * 10.0) / 10.0});

            spectrum.put("track", static_cast<std::int64_t>(album.heard_tracks[at]));
            spectrum.put("rate", static_cast<std::int64_t>(one.rate));
            spectrum.put("depth", static_cast<std::int64_t>(one.depth));
            spectrum.put("used", static_cast<std::int64_t>(one.used));

            if (one.cutoff) spectrum.put("cutoff", *one.cutoff);

            spectrum.put("slope", one.slope);
            spectrum.put("holes", one.holes);
            spectrum.put("marked", one.marked);
            spectrum.put("lossy", one.lossy);
            spectrum.put("upsampled", one.upsampled);
            spectrum.put("padded", one.padded);
            spectrum.put("bands", std::move(bands));
            heard.push(std::move(spectrum));
        }

        each.put("place", album.place);
        each.put("print", album.print);
        each.put("tracks", std::move(tracks));
        each.put("heard", std::move(heard));

        if (album.listing) each.put("listing", listing_saved(*album.listing));

        folders.push(std::move(each));
    }

    made.put("version", measured_version);
    made.put("measured", std::move(list));
    made.put("albums", std::move(folders));

    return tal::json::written(made, false) + "\n";
}

// The albums measured that suggestions-cache.json `text` holds, each with its place, its print and
// its tracks (their paths empty, each file within the album's folder in `within`), and what the
// spectra of some of its tracks said (`heard`, by the tracks' places in `heard_tracks`); none of a text
// that is not one of this version, and an entry without a place or a print passes.
std::vector<AlbumMeasured> albums_measured_read(std::string_view text) {
    std::vector<AlbumMeasured> made;
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return made;
    }

    const tal::json::Value* version = document.kind() == tal::json::Kind::object ? document.find("version") : nullptr;
    const tal::json::Value* all = version != nullptr ? document.find("albums") : nullptr;

    if (version == nullptr || version->kind() != tal::json::Kind::integer || version->integer() != measured_version || all == nullptr || all->kind() != tal::json::Kind::array) return made;

    const auto word = [](const tal::json::Value& one, std::string_view name) {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::string ? field->string() : std::string{};
    };
    const auto number = [](const tal::json::Value& one, std::string_view name) -> std::optional<std::int64_t> {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{field->integer()} : std::nullopt;
    };
    const auto small = [&number](const tal::json::Value& one, std::string_view name) -> std::optional<int> {
        const std::optional<std::int64_t> got = number(one, name);

        return got ? std::optional<int>{static_cast<int>(*got)} : std::nullopt;
    };

    for (std::size_t at = 0; at < all->size(); ++at) {
        const tal::json::Value& one = all->at(at);

        if (one.kind() != tal::json::Kind::object || word(one, "place").empty() || word(one, "print").empty()) continue;

        AlbumMeasured album;
        const tal::json::Value* tracks = one.find("tracks");

        album.place = word(one, "place");
        album.print = word(one, "print");

        for (std::size_t track = 0; tracks != nullptr && tracks->kind() == tal::json::Kind::array && track < tracks->size(); ++track) {
            const tal::json::Value& each = tracks->at(track);

            if (each.kind() != tal::json::Kind::object) continue;

            Track read;

            read.title = word(each, "title");
            read.artist = word(each, "artist");
            read.album_artist = word(each, "album_artist");
            read.album = word(each, "album");
            read.release_id = word(each, "release");
            read.year = small(each, "year");
            read.number = small(each, "number");
            read.numbers = small(each, "numbers");
            read.disc = small(each, "disc");
            read.discs = small(each, "discs");

            if (const std::optional<std::int64_t> length = number(each, "length")) read.length = std::chrono::milliseconds{*length};

            if (const std::optional<std::int64_t> bitrate = number(each, "bitrate")) read.bitrate = static_cast<std::uint32_t>(*bitrate);

            if (const std::optional<std::int64_t> rate = number(each, "rate")) read.rate = static_cast<std::uint32_t>(*rate);

            if (const std::optional<std::int64_t> lowpass = number(each, "lowpass")) read.lowpass = static_cast<std::uint32_t>(*lowpass);

            read.recording_id = word(each, "recording");
            read.codec = word(each, "codec");
            read.profile = word(each, "profile");
            read.encoder = word(each, "encoder");

            if (const tal::json::Value* lossless = each.find("lossless"); lossless != nullptr && lossless->kind() == tal::json::Kind::boolean) read.lossless = lossless->boolean();

            album.tracks.push_back(std::move(read));
            album.within.push_back(word(each, "file"));
        }

        album.listing = listing_kept(one.find("listing"));

        const tal::json::Value* heard = one.find("heard");
        const auto real = [](const tal::json::Value& value, std::string_view name) -> std::optional<double> {
            const tal::json::Value* field = value.find(name);

            if (field == nullptr) return std::nullopt;

            if (field->kind() == tal::json::Kind::number) return field->number();

            if (field->kind() == tal::json::Kind::integer) return static_cast<double>(field->integer());

            return std::nullopt;
        };
        const auto flag = [](const tal::json::Value& value, std::string_view name) {
            const tal::json::Value* field = value.find(name);

            return field != nullptr && field->kind() == tal::json::Kind::boolean && field->boolean();
        };

        for (std::size_t spectrum = 0; heard != nullptr && heard->kind() == tal::json::Kind::array && spectrum < heard->size(); ++spectrum) {
            const tal::json::Value& each = heard->at(spectrum);
            const std::optional<std::int64_t> track = each.kind() == tal::json::Kind::object ? number(each, "track") : std::nullopt;

            if (!track || *track < 0) continue;

            SpectrumJudged read;

            read.rate = static_cast<std::uint32_t>(number(each, "rate").value_or(0));
            read.depth = static_cast<std::uint16_t>(number(each, "depth").value_or(0));
            read.used = static_cast<std::uint16_t>(number(each, "used").value_or(0));
            read.cutoff = real(each, "cutoff");
            read.slope = real(each, "slope").value_or(0.0);
            read.holes = real(each, "holes").value_or(0.0);
            read.marked = flag(each, "marked");
            read.lossy = real(each, "lossy").value_or(0.0);
            read.upsampled = flag(each, "upsampled");
            read.padded = flag(each, "padded");

            if (const tal::json::Value* bands = each.find("bands"); bands != nullptr && bands->kind() == tal::json::Kind::array)
                for (std::size_t band = 0; band < bands->size(); ++band)
                    if (const std::optional<double> value = bands->at(band).kind() == tal::json::Kind::number ? std::optional<double>{bands->at(band).number()}
                                                            : bands->at(band).kind() == tal::json::Kind::integer ? std::optional<double>{static_cast<double>(bands->at(band).integer())}
                                                                                                                 : std::nullopt)
                        read.bands.push_back(static_cast<float>(*value));

            album.heard_tracks.push_back(static_cast<std::size_t>(*track));
            album.heard.push_back(std::move(read));
        }

        made.push_back(std::move(album));
    }

    return made;
}

// The places under the library at `root` of the tracks of the album `one` other albums hold.
std::vector<std::string> doubled_places(const tal::Path& root, const AlbumSounded& one) {
    std::vector<std::string> made;

    for (const DoubledTrack& doubled : one.doubled)
        if (doubled.track < one.local.size()) made.push_back(under(root, one.local[doubled.track].where));

    return made;
}

// The bytes of the album's tracks.
std::uint64_t AlbumSounded::bytes() const { return std::accumulate(sizes.begin(), sizes.end(), std::uint64_t{0}); }

// The bytes of its tracks another album holds the same.
std::uint64_t AlbumSounded::doubled_bytes() const {
    std::uint64_t made = 0;

    for (const DoubledTrack& one : doubled) made += one.bytes;

    return made;
}

// What the sound of the albums `albums` of a library of music suggests (`album_sounded`,
// `recordings_doubled`), the other album of a double named without the artist they share. To
// remove: an album every track of which another album holds no worse
// ("remove:<place>"), else one with some such tracks ("doubles:<place>"), by the gigabytes they
// free. To replace, unless it goes whole: an album of mixed sources with a track not lossless, and
// one whose q is under `weak_album_q` or under the library's median, by (1 − q) · σ(z(V)) · its
// tracks; V = ln(1 + the editions of its group), z robust over the albums whose editions are
// known, 0 without them. What the spectra of an album's tracks said (`heard`) counts: lossless
// tracks of an album that was lossy once (`lossy_together` from `lossy_from`) take the median
// cutoff, so their q falls, and the album is to replace; one resampled up or written in 24 bits
// of 16 used is to replace when it takes over twice what it needs, by the gigabytes it would free.
std::vector<Suggestion> music_suggested(const std::vector<MusicAlbum>& albums) {
    std::vector<Suggestion> made;
    std::vector<AlbumSound> sounds;
    std::vector<std::vector<Track>> tracks;
    std::vector<double> qualities;
    std::vector<double> values;

    std::vector<std::optional<double>> lossy(albums.size());

    for (std::size_t at = 0; at < albums.size(); ++at) {
        const MusicAlbum& one = albums[at];
        std::vector<Track> heard_as = one.tracks;

        if (!one.heard.empty()) {
            lossy[at] = lossy_together(one.heard);

            std::vector<double> cutoffs;

            for (const SpectrumJudged& spectrum : one.heard)
                if (spectrum.cutoff) cutoffs.push_back(*spectrum.cutoff);

            if (*lossy[at] >= lossy_from && !cutoffs.empty())
                for (Track& track : heard_as)
                    if (lossless_codec(track)) track.cutoff = static_cast<std::uint32_t>(median_of(cutoffs));
        }

        sounds.push_back(album_sounded(heard_as));
        tracks.push_back(std::move(heard_as));

        if (sounds.back().q) qualities.push_back(*sounds.back().q);

        if (one.editions) values.push_back(std::log1p(static_cast<double>(*one.editions)));
    }

    const std::optional<double> library_q = qualities.empty() ? std::nullopt : std::optional<double>{median_of(qualities)};
    const Spread value_spread = spread_of(values, least_value_spread);
    const std::vector<std::vector<RecordingDouble>> doubles = recordings_doubled(tracks, sounds);

    for (std::size_t at = 0; at < albums.size(); ++at) {
        const MusicAlbum& one = albums[at];
        const AlbumSound& sound = sounds[at];
        AlbumSounded weighed;

        weighed.local = tracks[at];
        weighed.sizes = one.sizes;
        weighed.heard = one.heard;
        weighed.lossy = lossy[at];
        weighed.upsampled = !one.heard.empty() && std::all_of(one.heard.begin(), one.heard.end(), [](const SpectrumJudged& spectrum) { return spectrum.upsampled; });
        weighed.padded = !one.heard.empty() && std::all_of(one.heard.begin(), one.heard.end(), [](const SpectrumJudged& spectrum) { return spectrum.padded; });

        if ((weighed.upsampled || weighed.padded) && !one.heard.empty()) {
            const double rate = weighed.upsampled ? 44100.0 : static_cast<double>(one.heard.front().rate);
            const double depth = weighed.padded ? 16.0 : static_cast<double>(one.heard.front().depth);
            const double needed = rate * depth / (static_cast<double>(one.heard.front().rate) * static_cast<double>(one.heard.front().depth));

            if (needed < 0.5) weighed.reclaim = static_cast<std::uint64_t>(static_cast<double>(weighed.bytes()) * (1.0 - needed));
        }

        weighed.sound = sound;
        weighed.editions = one.editions;
        weighed.value_z = one.editions && !values.empty() ? robust_z(std::log1p(static_cast<double>(*one.editions)), value_spread) : 0.0;
        weighed.library_q = library_q;

        for (const RecordingDouble& twin : doubles[at]) {
            DoubledTrack doubled;

            doubled.track = twin.track;
            doubled.place = albums[twin.album].place;
            const std::size_t parted = one.name.find(" · ");
            const std::string artist = parted == std::string::npos ? std::string{} : one.name.substr(0, parted + 3);
            const std::string& other = albums[twin.album].name;

            doubled.album = !artist.empty() && other.starts_with(artist) ? other.substr(artist.size()) : other;
            doubled.other = albums[twin.album].tracks[twin.other];
            doubled.other_q = sounds[twin.album].tracks[twin.other];
            doubled.bytes = twin.track < one.sizes.size() ? one.sizes[twin.track] : 0;
            weighed.doubled.push_back(std::move(doubled));
        }

        const bool whole = !one.tracks.empty() && weighed.doubled.size() == one.tracks.size();
        Suggestion suggested;

        suggested.place = one.place;
        suggested.name = one.name;
        suggested.print = one.print;
        suggested.item = one.item;

        if (!weighed.doubled.empty()) {
            Suggestion removing = suggested;

            removing.group = Suggested::remove;
            removing.key = (whole ? "remove:" : "doubles:") + one.place;
            removing.priority = static_cast<double>(whole ? weighed.bytes() : weighed.doubled_bytes()) / 1e9;
            removing.sounded = weighed;
            made.push_back(std::move(removing));
        }

        if (whole || !sound.q) continue;

        const bool once_lossy = lossy[at] && *lossy[at] >= lossy_from;
        const bool lossy_tracks = std::any_of(sound.tracks.begin(), sound.tracks.end(), [](const std::optional<double>& q) { return q && *q < 1.0; });
        const bool weak = *sound.q < weak_album_q || (library_q && *sound.q < *library_q);

        if (!once_lossy && weighed.reclaim == 0 && (!lossy_tracks || !(sound.mixed || weak))) continue;

        suggested.group = Suggested::upgrade;
        suggested.key = "upgrade:" + one.place;
        suggested.priority = weighed.reclaim > 0 && !once_lossy ? static_cast<double>(weighed.reclaim) / 1e9
                                                               : (1.0 - *sound.q) / (1.0 + std::exp(-weighed.value_z)) * static_cast<double>(one.tracks.size());
        suggested.sounded = std::move(weighed);
        made.push_back(std::move(suggested));
    }

    return made;
}

// The release of the editions `editions` the album's tracks fit best, or none.
const AlbumRelease* AlbumGaps::release() const { return fit.best && fit.best->fit.release < editions.size() ? &editions[fit.best->fit.release] : nullptr; }

// The suggestion of the album at `place` that `album` says lacks tracks ("album:<place>"): by the
// edition its tracks fit best when they are recognized among its editions (tracks missing, or cut
// short), else by the numbers its tags skip and the tracks its playlist lists that are missing or
// cut short; ranked by how much of it is owned. None of an album whole.
std::optional<Suggestion> album_suggested(const std::string& place, AlbumGaps album) {
    const AlbumRelease* release = album.fit.recognized ? album.release() : nullptr;

    if (release != nullptr) {
        const std::vector<PairedTrack>& tracks = album.fit.best->tracks;
        const bool lacking = std::any_of(tracks.begin(), tracks.end(), [](const PairedTrack& one) { return !one.local || one.cut; });

        if (!lacking) return std::nullopt;

        album.total = tracks.size();
        album.owned = static_cast<std::size_t>(std::count_if(tracks.begin(), tracks.end(), [](const PairedTrack& one) { return one.local && !one.cut; }));
    } else {
        // A gap both the tags and the playlist tell is one, with the title of the playlist.
        std::erase_if(album.tagged, [&album](const std::pair<int, int>& gap) {
            return std::any_of(album.listing.tracks.begin(), album.listing.tracks.end(), [&gap](const ListedTrack& one) { return !one.local && std::pair{one.disc, one.number} == gap; });
        });

        const std::size_t cut = album.listing.cut();

        if (album.tagged.empty() && album.listing.missing() + cut == 0) return std::nullopt;

        album.owned = album.local.size() - cut;
        album.total = album.local.size() + album.tagged.size() + album.listing.missing();
    }

    Suggestion made;
    const std::string& artist = release != nullptr && !release->artist.empty() ? release->artist : album.artist;
    const std::string& title = release != nullptr && !release->title.empty() ? release->title : album.title;

    made.group = Suggested::complete;
    made.key = "album:" + place;
    made.place = place;
    made.name = artist.empty() ? title : artist + " · " + title;
    made.priority = album.total > 0 ? static_cast<double>(album.owned) / static_cast<double>(album.total) : 0.0;
    made.album = std::move(album);

    return made;
}

// The releases measured that suggestions-cache.json `text` holds, each with its place under the
// library; none of a text that is not one of this version, and an entry without a place or a size
// passes. The release's own place is left empty: the place says it.
std::vector<MeasuredRelease> measured_read(std::string_view text) {
    std::vector<MeasuredRelease> made;
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return made;
    }

    const tal::json::Value* version = document.kind() == tal::json::Kind::object ? document.find("version") : nullptr;
    const tal::json::Value* all = version != nullptr ? document.find("measured") : nullptr;

    if (version == nullptr || version->kind() != tal::json::Kind::integer || version->integer() != measured_version || all == nullptr || all->kind() != tal::json::Kind::array) return made;

    const auto number = [](const tal::json::Value& one, std::string_view name) -> std::int64_t {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::integer ? field->integer() : 0;
    };
    const auto flag = [](const tal::json::Value& one, std::string_view name) {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::boolean && field->boolean();
    };
    const auto words = [](const tal::json::Value& one, std::string_view name) {
        std::vector<std::string> list;
        const tal::json::Value* field = one.find(name);

        if (field != nullptr && field->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < field->size(); ++at)
                if (field->at(at).kind() == tal::json::Kind::string) list.push_back(field->at(at).string());

        return list;
    };

    for (std::size_t at = 0; at < all->size(); ++at) {
        const tal::json::Value& one = all->at(at);

        if (one.kind() != tal::json::Kind::object) continue;

        const tal::json::Value* place = one.find("place");
        const tal::json::Value* size = one.find("size");

        if (place == nullptr || place->kind() != tal::json::Kind::string || size == nullptr || size->kind() != tal::json::Kind::integer) continue;

        MeasuredRelease each;
        Release& release = each.release;

        each.place = place->string();
        each.size = static_cast<std::uint64_t>(size->integer());
        each.modified = number(one, "modified");
        release.size = each.size;
        release.wide = static_cast<std::uint32_t>(number(one, "wide"));
        release.high = static_cast<std::uint32_t>(number(one, "high"));
        release.depth = static_cast<std::uint16_t>(number(one, "depth"));
        release.hdr = flag(one, "hdr");
        release.bitrate = static_cast<std::uint32_t>(number(one, "bitrate"));
        release.picture_bitrate = static_cast<std::uint32_t>(number(one, "picture_bitrate"));
        release.picture_guessed = flag(one, "picture_guessed");
        release.sounds = words(one, "sounds");
        release.subtitles = words(one, "subtitles");
        release.sounds_bitrate = static_cast<std::uint32_t>(number(one, "sounds_bitrate"));
        release.bootleg = flag(one, "bootleg");

        if (const tal::json::Value* codec = one.find("codec"); codec != nullptr && codec->kind() == tal::json::Kind::string) release.codec = codec->string();

        if (const tal::json::Value* frames = one.find("frames"); frames != nullptr && (frames->kind() == tal::json::Kind::number || frames->kind() == tal::json::Kind::integer))
            release.frames = frames->kind() == tal::json::Kind::integer ? static_cast<double>(frames->integer()) : frames->number();

        if (one.find("length") != nullptr) release.length = std::chrono::seconds{number(one, "length")};

        if (const tal::json::Value* origin = one.find("origin"); origin != nullptr && origin->kind() == tal::json::Kind::integer && origin->integer() >= 0 && origin->integer() <= static_cast<std::int64_t>(Origin::dvd))
            release.origin = static_cast<Origin>(origin->integer());

        if (const tal::json::Value* sound = one.find("sound"); sound != nullptr && sound->kind() == tal::json::Kind::object) {
            Sound heard;

            if (const tal::json::Value* codec = sound->find("codec"); codec != nullptr && codec->kind() == tal::json::Kind::string) heard.codec = codec->string();

            heard.channels = static_cast<std::uint16_t>(number(*sound, "channels"));
            heard.lossless = flag(*sound, "lossless");
            heard.bitrate = static_cast<std::uint32_t>(number(*sound, "bitrate"));
            release.sound = heard;
        }

        made.push_back(std::move(each));
    }

    return made;
}

// The episodes the video files among `files` are by their names (`named`, `now` the year), a file of
// several ("S01E01-E02") counting for each.
Aired episodes_owned(const std::vector<tal::fs::Entry>& files, int now) {
    Aired made;

    for (const tal::fs::Entry& one : files) {
        if (one.type == tal::fs::Type::folder || !video(one.where.name())) continue;

        const Named name = named(one.where, now);

        if (!name.season || !name.episode) continue;

        for (int number = *name.episode; number <= std::max(*name.episode, name.last_episode.value_or(*name.episode)); ++number) made.insert({*name.season, number});
    }

    return made;
}

// The print of an item made of `files`: the first sixteen hexadecimal digits of SHA-256 over their
// places, sizes and times of change, in the order of their places; another when any of them changes.
std::string item_print(std::vector<PrintedFile> files) {
    std::sort(files.begin(), files.end(), [](const PrintedFile& a, const PrintedFile& b) { return a.place < b.place; });

    std::string text;

    for (const PrintedFile& one : files) text += one.place + "\t" + std::to_string(one.size) + "\t" + std::to_string(one.modified) + "\n";

    const tal::Bytes sum = tal::crypto::summed(tal::crypto::Sum::sha256, tal::bytes(text));
    std::string made;
    char digits[4];

    for (std::size_t at = 0; at < 8 && at < sum.size(); ++at) {
        (void)std::snprintf(digits, sizeof digits, "%02x", static_cast<unsigned>(sum[at]));
        made += digits;
    }

    return made;
}

// Where the library at `root` keeps the marks of its suggestions.
tal::Path suggestions_file(const tal::Path& root) { return root / den / suggestions_name; }

// suggestions.json of `memory`, its version first: the marks, then the lessons of keeping, each
// with its features.
std::string review_memory_written(const ReviewMemory& memory) {
    tal::json::Value list = tal::json::Value::array();

    for (const Marked& one : memory.marks) {
        tal::json::Value each = tal::json::Value::object();
        const auto word = std::find_if(mark_words.begin(), mark_words.end(), [&one](const auto& pair) { return pair.first == one.mark; });

        each.put("place", one.place);
        each.put("mark", std::string{word->second});

        if (!one.print.empty()) each.put("print", one.print);

        if (!one.suggestion.empty()) each.put("suggestion", one.suggestion);

        each.put("name", one.name);
        list.push(std::move(each));
    }

    tal::json::Value lessons = tal::json::Value::array();

    for (const KeepLesson& one : memory.lessons) {
        tal::json::Value each = tal::json::Value::object();
        tal::json::Value features = tal::json::Value::object();

        each.put("place", one.place);
        each.put("name", one.name);
        each.put("kept", one.kept);
        features.put("value", one.features.value);
        features.put("quality", one.features.quality);
        features.put("size", one.features.size);
        features.put("copy", one.features.copy);
        features.put("bootleg", one.features.bootleg);
        features.put("classic", one.features.classic);
        each.put("features", std::move(features));
        lessons.push(std::move(each));
    }

    tal::json::Value made = tal::json::Value::object();

    made.put("version", review_memory_version);
    made.put("marks", std::move(list));
    made.put("lessons", std::move(lessons));

    return tal::json::written(made, true) + "\n";
}

// The marks and the lessons suggestions.json `text` holds (version 1 has marks alone); none of a
// text that is not one of these versions. A mark without a place or of an unknown word passes, and
// a lesson without a place or its features.
ReviewMemory review_memory_read(std::string_view text) {
    ReviewMemory made;
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return made;
    }

    const tal::json::Value* version = document.kind() == tal::json::Kind::object ? document.find("version") : nullptr;
    const tal::json::Value* marks = version != nullptr ? document.find("marks") : nullptr;

    if (version == nullptr || version->kind() != tal::json::Kind::integer || version->integer() < 1 || version->integer() > review_memory_version || marks == nullptr ||
        marks->kind() != tal::json::Kind::array)
        return made;

    const auto text_of = [](const tal::json::Value& one, std::string_view name) {
        const tal::json::Value* field = one.find(name);

        return field != nullptr && field->kind() == tal::json::Kind::string ? field->string() : std::string{};
    };

    for (std::size_t at = 0; at < marks->size(); ++at) {
        const tal::json::Value& one = marks->at(at);

        if (one.kind() != tal::json::Kind::object) continue;

        const std::string word = text_of(one, "mark");
        const auto found = std::find_if(mark_words.begin(), mark_words.end(), [&word](const auto& pair) { return pair.second == word; });
        Marked each;

        each.place = text_of(one, "place");
        each.print = text_of(one, "print");
        each.suggestion = text_of(one, "suggestion");
        each.name = text_of(one, "name");

        if (each.place.empty() || found == mark_words.end()) continue;

        each.mark = found->first;
        made.marks.push_back(std::move(each));
    }

    const tal::json::Value* lessons = document.find("lessons");

    if (lessons == nullptr || lessons->kind() != tal::json::Kind::array) return made;

    const auto number_of = [](const tal::json::Value& one, std::string_view name) -> std::optional<double> {
        const tal::json::Value* field = one.find(name);

        if (field == nullptr || (field->kind() != tal::json::Kind::number && field->kind() != tal::json::Kind::integer)) return std::nullopt;

        return field->number();
    };
    const auto flag_of = [](const tal::json::Value& one, std::string_view name) -> std::optional<bool> {
        const tal::json::Value* field = one.find(name);

        if (field == nullptr || field->kind() != tal::json::Kind::boolean) return std::nullopt;

        return field->boolean();
    };

    for (std::size_t at = 0; at < lessons->size(); ++at) {
        const tal::json::Value& one = lessons->at(at);
        const tal::json::Value* features = one.kind() == tal::json::Kind::object ? one.find("features") : nullptr;

        if (features == nullptr || features->kind() != tal::json::Kind::object) continue;

        const std::optional<bool> kept = flag_of(one, "kept");
        const std::optional<double> value = number_of(*features, "value");
        const std::optional<double> quality = number_of(*features, "quality");
        const std::optional<double> size = number_of(*features, "size");
        const std::optional<bool> copy = flag_of(*features, "copy");
        const std::optional<bool> bootleg = flag_of(*features, "bootleg");
        const std::optional<bool> classic = flag_of(*features, "classic");
        KeepLesson each;

        each.place = text_of(one, "place");
        each.name = text_of(one, "name");

        if (each.place.empty() || !kept || !value || !quality || !size || !copy || !bootleg || !classic) continue;

        each.kept = *kept;
        each.features = KeepFeatures{*value, *quality, *size, *copy, *bootleg, *classic};
        made.lessons.push_back(std::move(each));
    }

    return made;
}

// The marks and the lessons of the library at `root`: none when it has no suggestions.json or it
// cannot be read.
tal::Task<ReviewMemory> review_memory_at(tal::Port<tal::fs::Files> files, tal::Path root) {
    std::optional<tal::Bytes> bytes;

    try {
        bytes = co_await files->read(suggestions_file(root));
    } catch (const tal::Trouble&) {
    }

    co_return bytes ? review_memory_read(tal::text::of(*bytes)) : ReviewMemory{};
}

// `memory` written as suggestions.json of the library at `root` (its den made when missing); the
// trouble of the disk thrown.
tal::Task<void> keep_review_memory(tal::Port<tal::fs::Files> files, tal::Path root, ReviewMemory memory) {
    const tal::Path file = suggestions_file(root);

    co_await files->make(file.parent());
    co_await files->write(file, tal::bytes(review_memory_written(memory)), tal::fs::Writing{tal::fs::Conflict::replace, true});
}

// The print of the item at `where` of the library at `root` as the review takes it: of the files
// within its folder (`foldered`), else of its own file; of nothing when it cannot be read.
tal::Task<std::string> item_printed(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered) {
    std::vector<tal::fs::Entry> entries;

    try {
        if (foldered) {
            entries = co_await files->walk(where);
        } else if (const std::optional<tal::fs::Entry> one = co_await files->look(where)) {
            entries.push_back(*one);
        }
    } catch (const tal::Trouble&) {
    }

    co_return entries_printed(root, entries);
}

// Whether `marks` put the suggestion `one` (of an item whose print is `print`) away: skipped, by
// its key; an item kept, of a suggestion to remove it; an item at its best, while its print stays,
// of a suggestion to change it for a better one, or of one to complete its album when the mark is
// of that (its key "album:…").
bool marked_away(const std::vector<Marked>& marks, const Suggestion& one, const std::string& print) {
    return std::any_of(marks.begin(), marks.end(), [&one, &print](const Marked& mark) {
        switch (mark.mark) {
            case Mark::skip: return mark.suggestion == one.key;
            case Mark::keep: return one.group == Suggested::remove && mark.place == one.place;
            case Mark::best:
                return (mark.suggestion.starts_with("album:") ? one.album.has_value() : one.group == Suggested::upgrade) && mark.place == one.place && mark.print == print;
        }

        return false;
    });
}

// Whether `marks` hold the best possible of the item at `place` whose files print `print` (a mark
// of an album complete, with the key of its suggestion, is another).
bool marked_best(const std::vector<Marked>& marks, const std::string& place, const std::string& print) {
    return std::any_of(marks.begin(), marks.end(), [&](const Marked& one) { return one.mark == Mark::best && one.place == place && one.print == print && one.suggestion.empty(); });
}

// Whether the item at `where` of the library at `root` is marked the best possible as its files
// are now (`item_printed`, of the files within it when `foldered`).
tal::Task<bool> best_marked(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered) {
    const ReviewMemory memory = co_await review_memory_at(files, root);
    const std::string print = co_await item_printed(files, root, where, foldered);

    co_return marked_best(memory.marks, under(root, where), print);
}

// The mark of the best possible of the item at `where` of the library at `root` switched: taken
// off (each of its place) when it is on as its files are now, else put on with their print; the
// memory written (its trouble thrown). Whether it is on now.
tal::Task<bool> best_switched(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered) {
    const std::string place = under(root, where);
    ReviewMemory memory = co_await review_memory_at(files, root);
    const std::string print = co_await item_printed(files, root, where, foldered);
    const bool on = !marked_best(memory.marks, place, print);

    std::erase_if(memory.marks, [&place](const Marked& one) { return one.mark == Mark::best && one.place == place && one.suggestion.empty(); });

    if (on) memory.marks.push_back(Marked{place, Mark::best, print, {}, std::string{where.name()}});

    co_await keep_review_memory(std::move(files), std::move(root), std::move(memory));

    co_return on;
}

// The suggestions of the library `intake` reviews, counted once the review has recognized it all
// and its marks and lessons are read (the ratings of its titles from `imdb`, when there is an
// index), by the day of `clock`.
Suggestions::Suggestions(std::shared_ptr<Intake> intake, std::shared_ptr<ImdbSource> imdb, tal::Port<tal::Clock> clock)
    : intake_(std::move(intake)), imdb_(std::move(imdb)), clock_(std::move(clock)) {
    heard_ = intake_->on<IntakeChanged>([this](IntakeChanged&) { begin(); });
    works_.run(recall_memory());
}

// Its counting and writing end with it.
Suggestions::~Suggestions() { works_.cancel(); }

// The crew of IMDb's films came: once the films are counted, the suggestion that asked for it gives
// way to the films of their creators (`find_creators`), weighed from the titles counted.
void Suggestions::take_crew() {
    if (!counted_ || imdb_ == nullptr) return;

    const auto wanted = std::find_if(found_.begin(), found_.end(), [](const Suggestion& one) { return one.key == crew_wanted_key; });

    if (wanted == found_.end()) return;

    found_.erase(wanted);
    sift();
    tell_changed();
    works_.run(find_creators(titles_, prior_, genres_));
}

// The counting started, once: when the memory is read and the review has recognized the library.
void Suggestions::begin() {
    if (started_ || !recalled_ || intake_->recognizing()) return;

    started_ = true;
    works_.run(appraise());
}

// The mark `how` put on the suggestion `one`: on it alone (skip), on its item (keep, which of a
// title weighed is a lesson that it is kept), on its item as its files are now (best, which of an
// album keeps the suggestion's key to say so); it goes away and the memory is kept.
void Suggestions::mark(const Suggestion& one, Mark how) {
    Marked made;

    made.place = one.place;
    made.mark = how;
    made.print = how == Mark::best ? one.print : std::string{};
    made.suggestion = how == Mark::skip || (how == Mark::best && one.album) ? one.key : std::string{};
    made.name = one.season > 0 && one.series ? one.name + " · " + season_code(one.season) : one.name;

    if (how == Mark::keep && one.group == Suggested::remove && one.assessed) memory_.lessons.push_back(KeepLesson{one.assessed->features, true, one.place, made.name});

    memory_.marks.push_back(std::move(made));
    sift();
    tell_changed();
    works_.run(keep_memory());
}

// The mark `at` taken away: what it put away comes back, a keep its lesson with it (the last
// lesson that the item is kept), and the memory is kept.
void Suggestions::unmark(std::size_t at) {
    if (at >= memory_.marks.size()) return;

    const Marked gone = memory_.marks[at];

    memory_.marks.erase(memory_.marks.begin() + static_cast<std::ptrdiff_t>(at));

    if (gone.mark == Mark::keep) {
        const auto lesson = std::find_if(memory_.lessons.rbegin(), memory_.lessons.rend(), [&gone](const KeepLesson& one) { return one.kept && one.place == gone.place; });

        if (lesson != memory_.lessons.rend()) memory_.lessons.erase(std::next(lesson).base());
    }

    sift();
    tell_changed();
    works_.run(keep_memory());
}

// The lessons that the titles suggested to remove and chosen to go are not kept, learned, and the
// memory kept: done once it is written (or its writing failed).
tal::Task<void> Suggestions::learn_removals() {
    bool learned = false;

    for (const Suggestion& one : shown_) {
        if (one.group != Suggested::remove || !one.assessed || !one.item || *one.item >= intake_->items().size() || !intake_->items()[*one.item].removed) continue;

        memory_.lessons.push_back(KeepLesson{one.assessed->features, false, one.place, one.name});
        learned = true;
    }

    if (!learned) co_return;

    tal::Pending<void> written;

    kept_waiting_.push_back(written);
    works_.run(keep_memory());
    co_await written.task();
}

// The marks and the lessons of the library, read once (`review_memory_at`), those made meanwhile
// after them; the counting may start then.
tal::Task<void> Suggestions::recall_memory() {
    ReviewMemory read = co_await review_memory_at(intake_->files(), intake_->root());

    read.marks.insert(read.marks.end(), memory_.marks.begin(), memory_.marks.end());
    read.lessons.insert(read.lessons.end(), memory_.lessons.begin(), memory_.lessons.end());
    memory_ = std::move(read);
    recalled_ = true;
    sift();
    tell_changed();
    begin();
}

// Writes the memory, once at a time (a write asked meanwhile follows); a write that fails is
// passed. Those waiting for it are told once the last is done.
tal::Task<void> Suggestions::keep_memory() {
    if (writing_) {
        again_ = true;

        co_return;
    }

    writing_ = true;

    do {
        again_ = false;

        try {
            co_await keep_review_memory(intake_->files(), intake_->root(), memory_);
        } catch (const tal::Trouble&) {
        }
    } while (again_);

    writing_ = false;

    std::vector<tal::Pending<void>> waiting;

    waiting.swap(kept_waiting_);

    for (tal::Pending<void>& one : waiting) one.settle();
}

// The print of the entries `files` under the library (`entries_printed`).
std::string Suggestions::printed_of(const std::vector<tal::fs::Entry>& files) const { return entries_printed(intake_->root(), files); }

// The counting, once the review has recognized the library: each film and series in its place
// appraised in turn (its files walked and printed, a film by the release the review read, a series
// by the releases of its episodes, `episodes_measured`; its IMDb title with its rating and genres),
// told as each comes; then what they suggest together (`appraisals_suggested`), and the gaps of each
// series known by a number (`find_gaps`). The releases measured and the episodes asked of the sources
// are kept. Each title, album, series, collection, artist and creator waits at the gate of the
// review first (`Intake::gate`), so that the review rests while it is paused.
tal::Task<void> Suggestions::appraise() {
    co_await recall_measured();

    std::vector<std::size_t> placed;

    for (std::size_t at = 0; at < intake_->items().size(); ++at) {
        const Intake::Item& one = intake_->items()[at];

        if (!one.container && one.kept == Kept::none && one.known.standing == Standing::placed) placed.push_back(at);
    }

    total_ = placed.size();
    tell_changed();

    // Nothing is suggested of books and comics yet.
    if (of_books(intake_->library().holding) || intake_->library().holding == Holding::comics) {
        counted_ = true;
        tell_changed();

        co_return;
    }

    if (intake_->library().holding == Holding::music) {
        co_await count_albums(std::move(placed));
        co_await find_discographies();
        co_await keep_measured();

        try {
            co_await intake_->item_inquiry()->keep();
        } catch (const tal::Trouble&) {
        }

        counted_ = true;
        tell_changed();

        if (intake_->reports().lossless) co_await listen_to_albums();

        co_return;
    }

    std::vector<Appraised> titles;
    std::vector<Series> series;
    std::vector<Rated> rated;
    const int now = year_now();

    for (const std::size_t at : placed) {
        co_await intake_->gate()->pass();

        const Intake::Item one = intake_->items()[at];
        Appraised made;

        made.item = at;
        made.place = under(intake_->root(), one.entry.where);
        made.form = one.known.form();
        made.year = one.known.name.year ? one.known.name.year : one.known.described_year;
        made.name = one.known.name.title.empty() ? one.name : one.known.name.title;

        if (made.form == Form::film && made.year && !one.known.name.title.empty()) made.name += " (" + std::to_string(*made.year) + ")";
        made.reference = one.known.runtime;

        const std::vector<Identity> known = numbers_of(one.known);

        for (const Identity& number : known) made.keys.push_back(number.kind + ":" + number.id);

        std::vector<tal::fs::Entry> files;

        try {
            files = one.foldered ? co_await intake_->files()->walk(one.entry.where) : std::vector<tal::fs::Entry>{one.entry};
        } catch (const tal::Trouble&) {
        }

        made.print = printed_of(files);

        std::optional<ImdbTitle> title;

        if (const std::optional<std::string> id = imdb_of(known); imdb_ != nullptr && id) title = co_await imdb_->titled(*id);

        if (title) {
            if (title->rating) made.rated = Rated{*title->rating, title->votes};

            made.genres = title->genres;

            if (!made.year) made.year = title->start;

            if (!made.reference) made.reference = title->runtime;
        }

        if (made.rated) rated.push_back(*made.rated);

        if (made.form == Form::series) {
            made.episodes = co_await episodes_measured(files, now);

            if (!known.empty()) series.push_back(Series{one.entry.where, made.place, made.name, known, files, made.print, title});
        } else {
            made.release = one.release;

            if (!made.release) {
                const std::optional<tal::fs::Entry> film = largest_video(files);

                if (film) made.release = co_await release_of(intake_->files(), *film);
            }
        }

        titles.push_back(std::move(made));
        ++done_;
        tell_changed();
    }

    const RatingPrior prior = rating_prior(std::move(rated));
    std::vector<std::uint32_t> counted;

    if (imdb_ != nullptr) counted = co_await imdb_->genres_counted();

    found_ = appraisals_suggested(titles, prior, counted, memory_.lessons, now);
    sift();
    tell_changed();

    for (const Series& one : series) co_await find_gaps(one, prior);

    titles_ = titles;
    prior_ = prior;
    genres_ = counted;

    co_await find_collections(titles, prior);
    co_await find_creators(std::move(titles), prior, std::move(counted));
    co_await keep_measured();

    if (const std::shared_ptr<Recognition>& recognition = intake_->recognition(); recognition != nullptr && recognition->inquiry() != nullptr) {
        try {
            co_await recognition->inquiry()->keep();
        } catch (const tal::Trouble&) {
        }
    }

    counted_ = true;
    tell_changed();
}

// The episodes among `files` of a series (video files named with their season and episode, `now`
// the year), each with its print and its release: as kept when its size and time of change are as
// they were, else read (`release_of`) and kept anew.
tal::Task<std::vector<Episodic>> Suggestions::episodes_measured(std::vector<tal::fs::Entry> files, int now) {
    std::vector<Episodic> made;

    for (const tal::fs::Entry& file : files) {
        if (file.type == tal::fs::Type::folder || !video(file.where.name())) continue;

        const Named name = named(file.where, now);

        if (!name.season || !name.episode) continue;

        Episodic one;

        one.place = under(intake_->root(), file.where);
        one.season = *name.season;
        one.number = *name.episode;
        one.print = item_print({PrintedFile{one.place, file.size, nanoseconds_of(file)}});

        const auto kept = measured_.find(one.place);

        if (kept != measured_.end() && kept->second.size == file.size && kept->second.modified == nanoseconds_of(file)) {
            one.release = kept->second.release;
        } else {
            one.release = co_await release_of(intake_->files(), file);
            measured_[one.place] = MeasuredRelease{one.place, file.size, nanoseconds_of(file), one.release};
            measured_changed_ = true;
        }

        made.push_back(std::move(one));
    }

    co_return made;
}

// The releases and the albums measured before, read once from the library's suggestions-cache.json;
// none when it cannot be read.
tal::Task<void> Suggestions::recall_measured() {
    try {
        const std::optional<tal::Bytes> bytes = co_await intake_->files()->read(intake_->root() / den / measured_name);

        if (bytes) {
            const std::string text = tal::text::of(*bytes);

            for (MeasuredRelease& one : measured_read(text)) measured_[one.place] = std::move(one);

            for (AlbumMeasured& one : albums_measured_read(text)) albums_[one.place] = std::move(one);
        }
    } catch (const tal::Trouble&) {
    }
}

// The albums among the items `placed` of a library of music weighed in turn, told as each comes:
// the tracks of each folder of one album (`album_measured`) with the sizes of their files; when the
// library reports its albums, fitted to the editions of its release group (`album_editions`,
// `album_fitted`), to the numbers its tags give (`gaps_tagged`) and to its playlist, what lacks
// tracks suggested (`album_suggested`) as soon as it is found. Then what their sound suggests
// together (`music_suggested`).
tal::Task<void> Suggestions::count_albums(std::vector<std::size_t> placed) {
    const int now = year_now();
    std::vector<MusicAlbum> weighed;

    for (const std::size_t at : placed) {
        co_await intake_->gate()->pass();

        const Intake::Item one = intake_->items()[at];

        if (one.foldered && one.known.albums == 0) {
            std::vector<tal::fs::Entry> files;

            try {
                files = co_await intake_->files()->walk(one.entry.where);
            } catch (const tal::Trouble&) {
            }

            const std::string place = under(intake_->root(), one.entry.where);
            const std::string print = printed_of(files);
            const bool playlisted = std::any_of(files.begin(), files.end(), [](const tal::fs::Entry& entry) { return playlist_named(entry.where.name()); });
            AlbumRead read = co_await album_measured(one.entry.where, place, print, playlisted, now);
            std::vector<Track> tracks = std::move(read.tracks);

            if (!tracks.empty()) {
                std::optional<AlbumRelease> chosen;

                if (one.album && one.album->release && *one.album->release < one.album->releases.size()) chosen = one.album->releases[*one.album->release];

                AlbumGaps gaps;
                std::map<std::string, std::size_t> artists;
                std::map<std::string, std::size_t> titles;

                for (const Track& track : tracks) {
                    if (!track.credited().empty()) ++artists[track.credited()];

                    if (!track.album.empty()) ++titles[track.album];
                }

                const auto commonest = [](const std::map<std::string, std::size_t>& counted) {
                    const auto found = std::max_element(counted.begin(), counted.end(), [](const auto& a, const auto& b) { return a.second < b.second; });

                    return found == counted.end() ? std::string{} : found->first;
                };

                gaps.artist = commonest(artists);
                gaps.title = commonest(titles);

                if (gaps.title.empty()) gaps.title = one.known.name.title.empty() ? one.name : one.known.name.title;

                MusicAlbum album;

                album.item = at;
                album.place = place;
                album.print = print;
                album.name = gaps.artist.empty() ? gaps.title : gaps.artist + " · " + gaps.title;
                album.artist = gaps.artist;
                album.title = gaps.title;
                album.tracks = tracks;

                for (const Track& track : tracks) {
                    const auto file = std::find_if(files.begin(), files.end(), [&track](const tal::fs::Entry& entry) { return entry.where.same(track.where); });

                    album.sizes.push_back(file != files.end() ? file->size : 0);
                }

                if (intake_->reports().albums) {
                    gaps.editions = co_await album_editions(std::move(chosen), tracks, files);
                    gaps.fit = album_fitted(tracks, gaps.editions);
                    gaps.tagged = gaps_tagged(tracks);
                    gaps.listing = std::move(read.listing);
                    gaps.local = std::move(tracks);

                    if (!gaps.editions.empty()) {
                        album.editions = gaps.editions.size();
                        album.artist_id = gaps.editions.front().artist_id;
                        album.group_id = gaps.editions.front().group_id;
                    }

                    if (std::optional<Suggestion> made = album_suggested(place, std::move(gaps))) {
                        made->item = at;
                        made->print = print;
                        found_.push_back(std::move(*made));
                        sift();
                    }
                }

                if (const auto kept = albums_.find(place); kept != albums_.end())
                    album.heard = kept->second.heard;

                weighed.push_back(std::move(album));
            }
        }

        ++done_;
        tell_changed();
    }

    music_ = std::move(weighed);
    find_music();
}

// The suggestions of the sound of the albums weighed (`music_suggested`) in place of those found
// before, told.
void Suggestions::find_music() {
    std::erase_if(found_, [](const Suggestion& one) { return one.sounded.has_value(); });

    for (Suggestion& made : music_suggested(music_)) found_.push_back(std::move(made));

    sift();
    tell_changed();
}

// The albums weighed that hold lossless tracks listened to in turn (`tal::meta::spectra`, three
// windows of 4 s), told as each is: at most `tracks_heard` of each, spread over it evenly, those
// heard before for its print kept as they were (`AlbumMeasured::heard`); a track that cannot be
// heard is passed. Their suggestions found anew after each album; what was heard is kept.
tal::Task<void> Suggestions::listen_to_albums() {
    std::vector<std::size_t> hearing;

    for (std::size_t at = 0; at < music_.size(); ++at)
        if (std::any_of(music_[at].tracks.begin(), music_[at].tracks.end(), [](const Track& one) { return lossless_codec(one) && tal::text::lowered(one.where.extension()) == "flac"; }))
            hearing.push_back(at);

    listening_ = !hearing.empty();
    to_hear_ = hearing.size();
    heard_albums_ = 0;
    tell_changed();

    for (const std::size_t at : hearing) {
        co_await intake_->gate()->pass();

        MusicAlbum& album = music_[at];
        AlbumMeasured& kept = albums_[album.place];
        std::vector<std::size_t> flacs;

        for (std::size_t track = 0; track < album.tracks.size(); ++track)
            if (lossless_codec(album.tracks[track]) && tal::text::lowered(album.tracks[track].where.extension()) == "flac") flacs.push_back(track);

        std::vector<std::size_t> chosen;

        for (std::size_t pick = 0; pick < std::min(flacs.size(), tracks_heard); ++pick) chosen.push_back(flacs[pick * flacs.size() / std::min(flacs.size(), tracks_heard)]);

        if (kept.print != album.print || kept.heard_tracks != chosen) {
            kept.heard.clear();
            kept.heard_tracks.clear();

            for (const std::size_t track : chosen) {
                try {
                    const tal::meta::Spectra spectra = co_await tal::meta::spectra(album.tracks[track].where, tal::meta::Listening{}, intake_->files());

                    kept.heard.push_back(spectrum_judged(spectra));
                    kept.heard_tracks.push_back(track);
                } catch (const tal::Trouble&) {
                }
            }

            measured_changed_ = true;
        }

        album.heard = kept.heard;
        ++heard_albums_;
        find_music();
    }

    listening_ = false;
    tell_changed();
    co_await keep_measured();
}

// The tracks of the album in `folder` (at `place` under the library, its files printed `print`,
// `now` the year) and how its playlist lists them (when it has one, `playlisted`): as kept when its
// print is as it was, else read (`album_read`) and kept anew; what was kept before twa read
// playlists is read again, with what was heard of it kept.
tal::Task<AlbumRead> Suggestions::album_measured(tal::Path folder, std::string place, std::string print, bool playlisted, int now) {
    const auto kept = albums_.find(place);
    const bool same = kept != albums_.end() && kept->second.print == print;

    if (same && (!playlisted || kept->second.listing)) {
        std::vector<Track> made = kept->second.tracks;

        for (std::size_t at = 0; at < made.size() && at < kept->second.within.size(); ++at) {
            tal::Path where = folder;
            const std::string& within = kept->second.within[at];

            for (std::size_t from = 0; from <= within.size();) {
                const std::size_t till = std::min(within.find('/', from), within.size());

                if (till > from) where = where / std::string_view{within}.substr(from, till - from);

                from = till + 1;
            }

            made[at].where = where;
        }

        co_return AlbumRead{std::move(made), kept->second.listing.value_or(AlbumListing{})};
    }

    AlbumRead made;

    try {
        made = co_await album_read(intake_->files(), folder, now);
    } catch (const tal::Trouble&) {
        co_return made;
    }

    AlbumMeasured measured{place, print, made.tracks, {}, {}, {}, made.listing};

    if (const auto before = albums_.find(place); same && before != albums_.end()) {
        measured.heard = before->second.heard;
        measured.heard_tracks = before->second.heard_tracks;
    }

    for (const Track& track : made.tracks) measured.within.push_back(under(folder, track.where));

    for (Track& track : measured.tracks) track.where = tal::Path{};

    albums_[place] = std::move(measured);
    measured_changed_ = true;

    co_return made;
}

// The editions of the album of `tracks` (`files` its folder's entries), of the release group of the
// release the review chose (`chosen`), else of the release its tracks name the most, else of the
// release or the group its album.nfo names; asked again after 30 days. None when no group is known
// or the sources fail.
tal::Task<std::vector<AlbumRelease>> Suggestions::album_editions(std::optional<AlbumRelease> chosen, std::vector<Track> tracks, std::vector<tal::fs::Entry> files) const {
    const std::shared_ptr<Inquiry> inquiry = intake_->item_inquiry();
    std::string group = chosen ? chosen->group_id : std::string{};
    std::string release;
    std::map<std::string, std::size_t> named;

    for (const Track& track : tracks)
        if (!track.release_id.empty()) ++named[track.release_id];

    for (const auto& [id, count] : named)
        if (release.empty() || count > named[release]) release = id;

    if (group.empty() && release.empty()) {
        const auto nfo = std::find_if(files.begin(), files.end(), [](const tal::fs::Entry& one) { return one.type != tal::fs::Type::folder && tal::text::lowered(one.where.name()) == "album.nfo"; });

        if (nfo != files.end()) {
            try {
                const std::optional<tal::Bytes> bytes = co_await intake_->files()->read(nfo->where);
                const std::optional<Nfo> read = bytes ? Nfo::read(tal::text::of(*bytes)) : std::nullopt;

                if (read) {
                    group = read->value("musicbrainzreleasegroupid");
                    release = read->value("musicbrainzalbumid");
                }
            } catch (const tal::Trouble&) {
            }
        }
    }

    try {
        if (group.empty() && !release.empty()) {
            AlbumAsked asked;

            asked.releases = {release};

            const std::vector<AlbumRelease> found = co_await inquiry->releases(asked);

            for (const AlbumRelease& one : found)
                if (one.id == release && !one.group_id.empty()) group = one.group_id;
        }

        if (group.empty()) co_return std::vector<AlbumRelease>{};

        co_return co_await inquiry->editions(group, editions_fresh);
    } catch (const tal::Trouble&) {
    }

    co_return std::vector<AlbumRelease>{};
}

// The releases measured written to the library's suggestions-cache.json when they changed, those
// of files no longer there left out; a write that fails is passed.
tal::Task<void> Suggestions::keep_measured() {
    if (!measured_changed_) co_return;

    std::vector<MeasuredRelease> all;
    std::vector<AlbumMeasured> albums;

    for (const auto& [place, one] : measured_) all.push_back(one);

    for (const auto& [place, one] : albums_) albums.push_back(one);

    try {
        const tal::Path file = intake_->root() / den / measured_name;

        co_await intake_->files()->make(file.parent());
        co_await intake_->files()->write(file, tal::bytes(measured_written(all, albums)), tal::fs::Writing{tal::fs::Conflict::replace, true});
        measured_changed_ = false;
    } catch (const tal::Trouble&) {
    }
}

// The year by the clock.
int Suggestions::year_now() const { return static_cast<int>(std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(clock_->calendar())}.year()); }

// The gaps of the series `one`, weighed against the library's ratings `prior`: its episodes as the
// sources list them (asked anew after 30 days for a series that ended by IMDb, after 7 for another),
// those its folder holds, and what of them is suggested. Nothing without sources, or when they fail.
tal::Task<void> Suggestions::find_gaps(Series one, RatingPrior prior) {
    co_await intake_->gate()->pass();

    const std::shared_ptr<Recognition>& recognition = intake_->recognition();
    const std::shared_ptr<Inquiry> inquiry = recognition != nullptr ? recognition->inquiry() : nullptr;

    if (inquiry == nullptr) co_return;

    const bool ended = one.title && one.title->end.has_value();
    std::vector<Telecast> listed;

    try {
        listed = co_await inquiry->telecasts(one.known, ended ? ended_fresh : running_fresh);
    } catch (const tal::Trouble&) {
        co_return;
    }

    const std::chrono::sys_days today = std::chrono::floor<std::chrono::days>(clock_->calendar());
    SeriesGaps gaps;

    gaps.id = imdb_of(one.known).value_or(one.known.front().kind + ":" + one.known.front().id);
    gaps.seasons = season_gaps(listed, episodes_owned(one.files, year_now()), ended, today);

    if (one.title && one.title->rating) gaps.rated = Rated{*one.title->rating, one.title->votes};

    gaps.prior = prior;
    gaps.weighted = weighted_rating(gaps.rated, prior);

    for (Suggestion& suggested : gaps_suggested(one.place, one.name, gaps)) {
        suggested.print = one.print;
        found_.push_back(std::move(suggested));
    }

    sift();
    tell_changed();
}

// The suggestions shown: those found that no mark puts away, by group, then the highest first (then
// the series owned the most, the fewest missing, by name and season).
void Suggestions::sift() {
    shown_.clear();

    for (const Suggestion& one : found_)
        if (!marked_away(memory_.marks, one, one.print)) shown_.push_back(one);

    const auto missing = [](const Suggestion& one) {
        if (one.album) return one.album->total - one.album->owned;

        if (one.collection) return one.collection->parts.size() - one.collection->owned();

        if (!one.series) return std::size_t{0};

        const auto found = std::find_if(one.series->seasons.begin(), one.series->seasons.end(), [&one](const SeasonGaps& season) { return season.season == one.season; });

        return found == one.series->seasons.end() ? std::size_t{0} : found->missing.size();
    };
    const auto covered = [](const Suggestion& one) {
        if (one.collection) return static_cast<double>(one.collection->owned()) / static_cast<double>(one.collection->parts.size());

        return one.series ? one.series->covered() : 0.0;
    };

    std::stable_sort(shown_.begin(), shown_.end(), [&](const Suggestion& a, const Suggestion& b) {
        if (a.group != b.group) return a.group < b.group;

        if (a.priority != b.priority) return a.priority > b.priority;

        if (covered(a) != covered(b)) return covered(a) > covered(b);

        if (missing(a) != missing(b)) return missing(a) < missing(b);

        if (a.name != b.name) return a.name < b.name;

        return a.season < b.season;
    });
}

// The films asked for their collections, shared by those asking: the films, the next to ask, how
// many askers have not ended yet, what was found and how many answered or failed, and the end of the
// last asker.
struct Suggestions::Collecting {
    std::shared_ptr<Inquiry> inquiry;
    std::vector<const Appraised*> films;
    std::size_t next = 0;
    std::size_t left = 0;
    std::map<std::string, std::vector<OwnedPart>> owned;
    std::size_t answered = 0;
    std::size_t failed = 0;
    tal::Pending<void> ended;
};

// The parts the library lacks of the collections its films (`titles`) belong to, ratings weighed
// against `prior` (`collection_suggested`): each film known by a number asked for its collection,
// several films at once (`ask_collections`), each collection of two films or more for its parts,
// through the recognition's inquiry with its answers kept for 30 days; counted as it goes
// (`inquired`). Without a key the asking stops, and what was not asked is said (`unasked`).
tal::Task<void> Suggestions::find_collections(std::vector<Appraised> titles, RatingPrior prior) {
    constexpr std::chrono::days fresh{30};
    constexpr std::size_t at_once = 4;
    const std::shared_ptr<Recognition>& recognition = intake_->recognition();

    if (recognition == nullptr || recognition->inquiry() == nullptr) co_return;

    const std::shared_ptr<Inquiry> inquiry = recognition->inquiry();
    const auto collecting = std::make_shared<Collecting>();

    collecting->inquiry = inquiry;

    for (const Appraised& one : titles)
        if (one.form == Form::film && !one.keys.empty()) collecting->films.push_back(&one);

    inquiring_ = Inquiring::collections;
    inquired_ = 0;
    to_inquire_ = collecting->films.size();
    unasked_ = Unasked::none;
    tell_changed();

    if (!collecting->films.empty()) {
        tal::Scope askers;

        collecting->left = std::min(at_once, collecting->films.size());

        for (std::size_t one = 0; one < collecting->left; ++one) askers.run(ask_collections(collecting));

        co_await collecting->ended.task();
    }

    const std::map<std::string, std::vector<OwnedPart>>& owned = collecting->owned;

    if (unasked_ == Unasked::none && collecting->answered == 0 && collecting->failed > 0) unasked_ = Unasked::unanswered;

    const std::chrono::sys_days today = std::chrono::floor<std::chrono::days>(clock_->calendar());

    for (const auto& [id, parts] : owned) {
        co_await intake_->gate()->pass();

        if (parts.size() < 2 || unasked_ == Unasked::keyless) continue;

        std::optional<FilmCollection> collection;

        try {
            collection = co_await inquiry->collection(id, fresh);
        } catch (const tal::Trouble&) {
            continue;
        }

        if (!collection) continue;

        if (std::optional<Suggestion> made = collection_suggested(*collection, parts, prior, today)) found_.push_back(std::move(*made));
    }

    inquiring_ = Inquiring::none;
    sift();
    tell_changed();
}

// Asks the films of `collecting` for their collections one after another, the next one not asked
// yet each time, each waiting at the gate first, counted as it goes; a key refused stops every
// asker (`unasked`). The last asker to end ends the asking.
tal::Task<void> Suggestions::ask_collections(std::shared_ptr<Collecting> collecting) {
    constexpr std::chrono::days fresh{30};

    while (unasked_ != Unasked::keyless) {
        co_await intake_->gate()->pass();

        if (collecting->next >= collecting->films.size() || unasked_ == Unasked::keyless) break;

        const Appraised* one = collecting->films[collecting->next++];
        std::vector<Identity> known;

        for (const std::string& key : one->keys)
            if (const std::size_t colon = key.find(':'); colon != std::string::npos) known.push_back(Identity{key.substr(0, colon), key.substr(colon + 1)});

        try {
            const Collected found = co_await collecting->inquiry->collected(std::move(known), fresh);

            ++collecting->answered;

            if (!found.collection.empty()) collecting->owned[found.collection].push_back(OwnedPart{found.film, one->place, one->item});
        } catch (const tal::Trouble& why) {
            ++collecting->failed;

            if (why.kind() == tal::Kind::refused) unasked_ = Unasked::keyless;
        }

        ++inquired_;
        tell_changed();
    }

    if (--collecting->left == 0) collecting->ended.settle();
}

// The studio albums the library lacks of the artists it holds three albums of or more
// (`discography_suggested`), each artist known by MusicBrainz through the editions of its albums,
// asked through the inquiry of music with its answers kept for 30 days, counted as it goes
// (`inquired`). Various artists pass.
tal::Task<void> Suggestions::find_discographies() {
    constexpr std::chrono::days fresh{30};
    constexpr std::string_view various_id = "89ad4ac3-39f7-470e-963a-56509c546377";
    std::map<std::string, std::vector<const MusicAlbum*>> by_artist;

    for (const MusicAlbum& one : music_)
        if (!one.artist_id.empty() && one.artist_id != various_id) by_artist[one.artist_id].push_back(&one);

    std::erase_if(by_artist, [](const auto& one) { return one.second.size() < 3; });

    if (by_artist.empty()) co_return;

    const std::shared_ptr<Inquiry> inquiry = intake_->item_inquiry();

    inquiring_ = Inquiring::discographies;
    inquired_ = 0;
    to_inquire_ = by_artist.size();
    tell_changed();

    for (const auto& [id, albums] : by_artist) {
        co_await intake_->gate()->pass();

        std::vector<StudioAlbum> all;

        try {
            all = co_await inquiry->discography(id, fresh);
        } catch (const tal::Trouble&) {
        }

        std::vector<OwnedAlbum> owned;

        for (const MusicAlbum* one : albums) owned.push_back(OwnedAlbum{one->group_id, one->title});

        for (Suggestion& made : discography_suggested(albums.front()->artist, all, owned, year_now())) found_.push_back(std::move(made));

        ++inquired_;
        sift();
        tell_changed();
    }

    inquiring_ = Inquiring::none;
    tell_changed();
}

// The films worth adding by the creators the library likes (`creators_liked`,
// `additions_suggested`), of the films of `titles` IMDb rates, weighed against `prior`, their
// genres against IMDb's (`counted`): through the crew of IMDb's films; without it, when IMDb's
// index is there, a suggestion asking for it (`crew_wanted_key`). The films the creators made read
// from the index as it goes (`inquired`); the names of the creators of the films suggested from the
// crew when it has them, else from the sources (asked no more without a key).
tal::Task<void> Suggestions::find_creators(std::vector<Appraised> titles, RatingPrior prior, std::vector<std::uint32_t> counted) {
    constexpr std::chrono::days fresh{30};

    if (imdb_ == nullptr) co_return;

    const std::shared_ptr<ImdbCrew> crew = co_await imdb_->crew();

    if (crew == nullptr) {
        if (counted.empty()) co_return;

        Suggestion wanted;

        wanted.group = Suggested::add;
        wanted.key = std::string{crew_wanted_key};
        wanted.priority = std::numeric_limits<double>::max();
        found_.push_back(std::move(wanted));
        sift();
        tell_changed();

        co_return;
    }

    std::vector<OwnedFilm> owned;
    std::set<std::uint32_t> numbers;
    std::vector<std::uint32_t> genres;

    for (const Appraised& one : titles) {
        if (one.genres != 0) genres.push_back(one.genres);

        if (one.form != Form::film) continue;

        for (const std::string& key : one.keys)
            if (key.starts_with("imdb:"))
                if (const std::optional<std::uint32_t> number = imdb_number(key.substr(5))) {
                    numbers.insert(*number);

                    if (one.rated) owned.push_back(OwnedFilm{one.name, weighted_rating(one.rated, prior), crew->creators(*number)});
                }
    }

    const std::vector<CreatorShare> liked = creators_liked(owned, prior);
    std::map<std::uint32_t, std::vector<std::uint32_t>> made_by;

    for (const CreatorShare& share : liked)
        for (const std::uint32_t film : crew->works(share.person))
            if (!numbers.contains(film)) made_by[film].push_back(share.person);

    inquiring_ = Inquiring::creators;
    inquired_ = 0;
    to_inquire_ = made_by.size();
    tell_changed();

    std::vector<AddedFilm> candidates;

    for (const auto& [film, people] : made_by) {
        co_await intake_->gate()->pass();

        if (std::optional<ImdbTitle> title = co_await imdb_->titled(imdb_id(film))) candidates.push_back(AddedFilm{std::move(*title), people});

        ++inquired_;

        if (inquired_ % 64 == 0) tell_changed();
    }

    std::vector<Suggestion> worth = additions_suggested(liked, candidates, prior, genre_affinity(genres, counted));
    const std::shared_ptr<Recognition>& recognition = intake_->recognition();
    const std::shared_ptr<Inquiry> inquiry = recognition != nullptr ? recognition->inquiry() : nullptr;
    std::map<std::uint32_t, std::string> names;
    bool asking = !crew->named() && inquiry != nullptr;

    for (Suggestion& one : worth)
        for (CreatorShare& share : one.adding->creators) {
            if (const auto known = names.find(share.person); known != names.end()) {
                share.name = known->second;

                continue;
            }

            share.name = crew->name(share.person);

            if (share.name.empty() && asking) {
                try {
                    share.name = co_await inquiry->person_named(Identity{"imdb", person_id(share.person)}, fresh);
                } catch (const tal::Trouble&) {
                    asking = false;
                }
            }

            names[share.person] = share.name;
        }

    for (Suggestion& one : worth) found_.push_back(std::move(one));

    inquiring_ = Inquiring::none;
    sift();
    tell_changed();
}

// Tells that the suggestions or the counting changed.
void Suggestions::tell_changed() {
    SuggestionsChanged telling;

    bell_.ring(telling);
}

}
