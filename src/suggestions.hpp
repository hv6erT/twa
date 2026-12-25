#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/clock.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "albumgaps.hpp"
#include "episodes.hpp"
#include "imdb.hpp"
#include "musicsound.hpp"
#include "spectrum.hpp"
#include "intake.hpp"
#include "quality.hpp"
#include "sources.hpp"

namespace twa {

class ImdbSource;

inline constexpr std::string_view suggestions_name = "suggestions.json";

inline constexpr std::string_view measured_name = "suggestions-cache.json";

enum class Suggested { remove, upgrade, complete, add };

enum class Mark { best, keep, skip };

struct SeasonGaps {
    int season = 0;
    std::size_t expected = 0;
    std::size_t owned = 0;
    std::vector<Telecast> missing{};
    bool suggested = false;
    bool whole = false;

    friend bool operator==(const SeasonGaps&, const SeasonGaps&) = default;
};

struct Rated {
    double rating = 0.0;
    std::uint32_t votes = 0;

    friend bool operator==(const Rated&, const Rated&) = default;
};

struct RatingPrior {
    double mean = 0.0;
    double votes = 500.0;

    friend bool operator==(const RatingPrior&, const RatingPrior&) = default;
};

struct SeriesGaps {
    std::string id{};
    std::vector<SeasonGaps> seasons{};
    std::optional<Rated> rated{};
    RatingPrior prior{};
    double weighted = 0.0;

    [[nodiscard]] double covered() const;

    friend bool operator==(const SeriesGaps&, const SeriesGaps&) = default;
};

struct Assessed {
    Quality quality{};
    std::array<double, factors> usual{};
    std::optional<Release> release{};
    std::optional<Rated> rated{};
    RatingPrior prior{};
    double value = 0.0;
    double lift = 0.0;
    bool genres_known = false;
    double keep = 1.0;
    KeepFeatures features{};
    std::size_t taught = 0;
    std::optional<double> ceiling{};
    std::uint64_t bytes = 0;
    bool classic = false;
    bool copy = false;
    std::string copy_of{};
    std::optional<double> copy_quality{};
    std::string episode{};
    std::optional<double> season_quality{};

    friend bool operator==(const Assessed&, const Assessed&) = default;
};

struct AlbumGaps {
    std::string artist{};
    std::string title{};
    std::vector<Track> local{};
    std::vector<AlbumRelease> editions{};
    AlbumFit fit{};
    std::vector<std::pair<int, int>> tagged{};
    AlbumListing listing{};
    std::size_t owned = 0;
    std::size_t total = 0;

    [[nodiscard]] const AlbumRelease* release() const;

    friend bool operator==(const AlbumGaps&, const AlbumGaps&) = default;
};

struct AlbumMeasured {
    std::string place{};
    std::string print{};
    std::vector<Track> tracks{};
    std::vector<std::string> within{};
    std::vector<std::size_t> heard_tracks{};
    std::vector<SpectrumJudged> heard{};
    std::optional<AlbumListing> listing{};

    friend bool operator==(const AlbumMeasured&, const AlbumMeasured&) = default;
};

struct DoubledTrack {
    std::size_t track = 0;
    std::string place{};
    std::string album{};
    Track other{};
    std::optional<double> other_q{};
    std::uint64_t bytes = 0;

    friend bool operator==(const DoubledTrack&, const DoubledTrack&) = default;
};

struct AlbumSounded {
    std::vector<Track> local{};
    std::vector<std::uint64_t> sizes{};
    AlbumSound sound{};
    std::optional<std::size_t> editions{};
    double value_z = 0.0;
    std::optional<double> library_q{};
    std::vector<DoubledTrack> doubled{};
    std::vector<SpectrumJudged> heard{};
    std::optional<double> lossy{};
    bool upsampled = false;
    bool padded = false;
    std::uint64_t reclaim = 0;

    [[nodiscard]] std::uint64_t bytes() const;

    [[nodiscard]] std::uint64_t doubled_bytes() const;

    friend bool operator==(const AlbumSounded&, const AlbumSounded&) = default;
};

struct MusicAlbum {
    std::size_t item = 0;
    std::string place{};
    std::string print{};
    std::string name{};
    std::vector<Track> tracks{};
    std::vector<std::uint64_t> sizes{};
    std::optional<std::size_t> editions{};
    std::vector<SpectrumJudged> heard{};
    std::string artist{};
    std::string artist_id{};
    std::string title{};
    std::string group_id{};

    friend bool operator==(const MusicAlbum&, const MusicAlbum&) = default;
};

struct PartOwned {
    CollectionPart part{};
    std::string place{};
    double weighted = 0.0;
    bool missing = false;

    friend bool operator==(const PartOwned&, const PartOwned&) = default;
};

struct CollectionGaps {
    std::string id{};
    std::vector<PartOwned> parts{};
    double owned_mean = 0.0;
    RatingPrior prior{};

    [[nodiscard]] std::size_t owned() const;

    friend bool operator==(const CollectionGaps&, const CollectionGaps&) = default;
};

struct OwnedPart {
    std::string film{};
    std::string place{};
    std::size_t item = 0;
};

enum class Unasked { none, keyless, unanswered };

enum class Inquiring { none, collections, creators, discographies };

struct AlbumOwned {
    StudioAlbum album{};
    bool owned = false;
    double weighted = 0.0;
    double score = 0.0;
    bool suggested = false;

    friend bool operator==(const AlbumOwned&, const AlbumOwned&) = default;
};

struct Discography {
    std::string artist{};
    std::vector<AlbumOwned> albums{};
    std::size_t owned = 0;
    std::string chosen{};

    friend bool operator==(const Discography&, const Discography&) = default;
};

struct OwnedAlbum {
    std::string group{};
    std::string title{};
};

struct CreatorShare {
    std::uint32_t person = 0;
    std::string name{};
    bool directed = false;
    bool wrote = false;
    std::vector<std::string> owned{};
    std::vector<double> weighted{};
    double mean = 0.0;
    double affinity = 0.0;

    friend bool operator==(const CreatorShare&, const CreatorShare&) = default;
};

struct OwnedFilm {
    std::string name{};
    double weighted = 0.0;
    std::vector<Creator> creators{};
};

struct AddedFilm {
    ImdbTitle title{};
    std::vector<std::uint32_t> creators{};
};

struct WorthAdding {
    ImdbTitle title{};
    double weighted = 0.0;
    double lift = 0.0;
    double score = 0.0;
    std::vector<CreatorShare> creators{};
    RatingPrior prior{};

    friend bool operator==(const WorthAdding&, const WorthAdding&) = default;
};

struct Suggestion {
    Suggested group = Suggested::complete;
    std::string key{};
    std::string place{};
    std::string name{};
    int season = 0;
    double priority = 0.0;
    std::string print{};
    std::optional<std::size_t> item{};
    std::optional<SeriesGaps> series{};
    std::optional<Assessed> assessed{};
    std::optional<AlbumGaps> album{};
    std::optional<AlbumSounded> sounded{};
    std::optional<CollectionGaps> collection{};
    std::optional<WorthAdding> adding{};
    std::optional<Discography> discography{};

    friend bool operator==(const Suggestion&, const Suggestion&) = default;
};

struct Marked {
    std::string place{};
    Mark mark = Mark::skip;
    std::string print{};
    std::string suggestion{};
    std::string name{};

    friend bool operator==(const Marked&, const Marked&) = default;
};

struct ReviewMemory {
    std::vector<Marked> marks{};
    std::vector<KeepLesson> lessons{};

    friend bool operator==(const ReviewMemory&, const ReviewMemory&) = default;
};

struct PrintedFile {
    std::string place{};
    std::uint64_t size = 0;
    std::int64_t modified = 0;
};

struct Episodic {
    std::string place{};
    int season = 0;
    int number = 0;
    std::string print{};
    Release release{};
};

struct Appraised {
    std::size_t item = 0;
    std::string place{};
    std::string name{};
    std::string print{};
    Form form = Form::film;
    std::vector<std::string> keys{};
    std::optional<int> year{};
    std::optional<std::chrono::minutes> reference{};
    std::optional<Rated> rated{};
    std::uint32_t genres = 0;
    std::optional<Release> release{};
    std::vector<Episodic> episodes{};
};

struct MeasuredRelease {
    std::string place{};
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    Release release{};

    friend bool operator==(const MeasuredRelease&, const MeasuredRelease&) = default;
};

struct SuggestionsChanged : tal::Event {};

[[nodiscard]] std::vector<Suggestion> appraisals_suggested(const std::vector<Appraised>& titles, const RatingPrior& prior, const std::vector<std::uint32_t>& counted, const std::vector<KeepLesson>& lessons, int now);

[[nodiscard]] std::string measured_written(const std::vector<MeasuredRelease>& all, const std::vector<AlbumMeasured>& albums = {});

[[nodiscard]] std::vector<AlbumMeasured> albums_measured_read(std::string_view text);

[[nodiscard]] std::optional<Suggestion> album_suggested(const std::string& place, AlbumGaps album);

[[nodiscard]] std::vector<Suggestion> music_suggested(const std::vector<MusicAlbum>& albums);

[[nodiscard]] std::vector<std::string> doubled_places(const tal::Path& root, const AlbumSounded& one);

[[nodiscard]] std::vector<MeasuredRelease> measured_read(std::string_view text);

[[nodiscard]] std::string season_code(int season);

[[nodiscard]] std::vector<SeasonGaps> season_gaps(const std::vector<Telecast>& listed, const Aired& owned, bool ended, std::chrono::sys_days today);

[[nodiscard]] RatingPrior rating_prior(std::vector<Rated> library);

[[nodiscard]] double weighted_rating(const std::optional<Rated>& one, const RatingPrior& prior);

[[nodiscard]] std::string collection_title(std::string_view name);

[[nodiscard]] std::string name_short(std::string_view name);

[[nodiscard]] std::vector<CreatorShare> creators_liked(const std::vector<OwnedFilm>& owned, const RatingPrior& prior);

[[nodiscard]] std::vector<Suggestion> additions_suggested(const std::vector<CreatorShare>& liked, const std::vector<AddedFilm>& candidates, const RatingPrior& prior, const std::array<double, 28>& affinity);

inline constexpr std::string_view crew_wanted_key = "crew:wanted";

[[nodiscard]] std::vector<Suggestion> discography_suggested(const std::string& artist, const std::vector<StudioAlbum>& all, const std::vector<OwnedAlbum>& owned, int year);

[[nodiscard]] std::optional<Suggestion> collection_suggested(const FilmCollection& collection, const std::vector<OwnedPart>& owned, const RatingPrior& prior, std::chrono::sys_days today);

[[nodiscard]] std::vector<Suggestion> gaps_suggested(const std::string& place, const std::string& name, const SeriesGaps& series);

[[nodiscard]] Aired episodes_owned(const std::vector<tal::fs::Entry>& files, int now);

[[nodiscard]] std::string item_print(std::vector<PrintedFile> files);

[[nodiscard]] tal::Path suggestions_file(const tal::Path& root);

[[nodiscard]] std::string review_memory_written(const ReviewMemory& memory);

[[nodiscard]] ReviewMemory review_memory_read(std::string_view text);

[[nodiscard]] tal::Task<ReviewMemory> review_memory_at(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<void> keep_review_memory(tal::Port<tal::fs::Files> files, tal::Path root, ReviewMemory memory);

[[nodiscard]] tal::Task<std::string> item_printed(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered);

[[nodiscard]] bool marked_away(const std::vector<Marked>& marks, const Suggestion& one, const std::string& print);

[[nodiscard]] bool marked_best(const std::vector<Marked>& marks, const std::string& place, const std::string& print);

[[nodiscard]] tal::Task<bool> best_marked(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered);

[[nodiscard]] tal::Task<bool> best_switched(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path where, bool foldered);

class Suggestions {
public:
    Suggestions(std::shared_ptr<Intake> intake, std::shared_ptr<ImdbSource> imdb, tal::Port<tal::Clock> clock = {});

    ~Suggestions();

    Suggestions(const Suggestions&) = delete;
    Suggestions& operator=(const Suggestions&) = delete;

    [[nodiscard]] const std::vector<Suggestion>& all() const { return shown_; }

    [[nodiscard]] const std::vector<Marked>& marks() const { return memory_.marks; }

    [[nodiscard]] const std::vector<KeepLesson>& lessons() const { return memory_.lessons; }

    [[nodiscard]] KeepWeights weights() const { return keep_learned(memory_.lessons); }

    [[nodiscard]] bool counting() const { return !counted_; }

    [[nodiscard]] std::size_t done() const { return done_; }

    [[nodiscard]] std::size_t total() const { return total_; }

    [[nodiscard]] bool listening() const { return listening_; }

    [[nodiscard]] std::size_t heard() const { return heard_albums_; }

    [[nodiscard]] std::size_t to_hear() const { return to_hear_; }

    [[nodiscard]] Inquiring inquiring() const { return inquiring_; }

    [[nodiscard]] std::size_t inquired() const { return inquired_; }

    [[nodiscard]] std::size_t to_inquire() const { return to_inquire_; }

    [[nodiscard]] Unasked unasked() const { return unasked_; }

    void mark(const Suggestion& one, Mark how);

    void unmark(std::size_t at);

    [[nodiscard]] tal::Task<void> learn_removals();

    void take_crew();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    struct Series {
        tal::Path where{};
        std::string place{};
        std::string name{};
        std::vector<Identity> known{};
        std::vector<tal::fs::Entry> files{};
        std::string print{};
        std::optional<ImdbTitle> title{};
    };

    void begin();

    [[nodiscard]] tal::Task<void> recall_memory();

    [[nodiscard]] tal::Task<void> appraise();

    [[nodiscard]] tal::Task<std::vector<Episodic>> episodes_measured(std::vector<tal::fs::Entry> files, int now);

    [[nodiscard]] tal::Task<void> recall_measured();

    [[nodiscard]] tal::Task<void> keep_measured();

    [[nodiscard]] std::string printed_of(const std::vector<tal::fs::Entry>& files) const;

    [[nodiscard]] int year_now() const;

    [[nodiscard]] tal::Task<void> find_gaps(Series one, RatingPrior prior);

    [[nodiscard]] tal::Task<void> count_albums(std::vector<std::size_t> placed);

    [[nodiscard]] tal::Task<void> listen_to_albums();

    void find_music();

    [[nodiscard]] tal::Task<AlbumRead> album_measured(tal::Path folder, std::string place, std::string print, bool playlisted, int now);

    [[nodiscard]] tal::Task<std::vector<AlbumRelease>> album_editions(std::optional<AlbumRelease> chosen, std::vector<Track> tracks, std::vector<tal::fs::Entry> files) const;

    [[nodiscard]] tal::Task<void> keep_memory();

    [[nodiscard]] tal::Task<void> find_collections(std::vector<Appraised> titles, RatingPrior prior);

    struct Collecting;

    [[nodiscard]] tal::Task<void> ask_collections(std::shared_ptr<Collecting> collecting);

    [[nodiscard]] tal::Task<void> find_discographies();

    [[nodiscard]] tal::Task<void> find_creators(std::vector<Appraised> titles, RatingPrior prior, std::vector<std::uint32_t> counted);

    void sift();

    void tell_changed();

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<ImdbSource> imdb_;
    tal::Port<tal::Clock> clock_;
    std::vector<Suggestion> found_;
    std::vector<Suggestion> shown_;
    ReviewMemory memory_;
    std::vector<tal::Pending<void>> kept_waiting_;
    std::map<std::string, MeasuredRelease> measured_;
    std::map<std::string, AlbumMeasured> albums_;
    std::vector<MusicAlbum> music_;
    std::vector<Appraised> titles_;
    RatingPrior prior_{};
    std::vector<std::uint32_t> genres_;
    Inquiring inquiring_ = Inquiring::none;
    std::size_t inquired_ = 0;
    std::size_t to_inquire_ = 0;
    Unasked unasked_ = Unasked::none;
    bool listening_ = false;
    std::size_t heard_albums_ = 0;
    std::size_t to_hear_ = 0;
    bool measured_changed_ = false;
    bool started_ = false;
    bool counted_ = false;
    bool recalled_ = false;
    bool writing_ = false;
    bool again_ = false;
    std::size_t done_ = 0;
    std::size_t total_ = 0;
    tal::Bell bell_;
    tal::Hook heard_;
    tal::Scope works_;
};

}
