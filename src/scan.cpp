#include "twa/shelf.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/nfo.hpp"
#include "twa/listings.hpp"
#include "twa/recall.hpp"
#include "clocks.hpp"
#include "journal.hpp"
#include "names.hpp"
#include "pictures.hpp"
#include "probes.hpp"
#include "sequence.hpp"
#include "tagged.hpp"
#include "text.hpp"
#include "titles.hpp"
#include "unicode.hpp"
#include "unwanted.hpp"

// The shelf scan: recognizes the entries of a directory by their names and by what lies next to
// them, and finds their pictures, the place of their NFO and the description in it. It reads the
// disk directly because it runs only on the pool: `Panels::visit` calls it after reading the
// directory, before the result returns to the loop. The scan does not compute the size of a
// container; `weighed` does that in a separate promise, after the panel has already shown the items.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;


// A path as UTF-8 text.
std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// --- Recognition ------------------------------------------------------------------------------

// The kind of media a file is, judged by its extension.
Media mediated(const stdfs::path& one) { return media(one); }

// An entry that recognition asks about: its path, its kind and the listing of its contents, each
// read at most once. Recognizing a film directory asks about its contents several times
// (`seriesish`, `holds` twice, and the scan looking for the video in `first`), and on a network
// share every read is a separate round trip; so all of them take from one listing, read on the
// first question. Nobody asks a file about its contents, so nothing is read for a file. Names are
// converted to UTF-8 once, when read, not at every comparison while sorting, and so are their
// caseless keys (`unicode::caseless`), by which a file is found in the listing (`spotted`).
//
// The caller gives the kind when it knows it; the scan has it from the directory listing. An entry
// given by path alone asks the disk when first needed, following links, as `is_directory` does.
// Pictures, tvshow.nfo and NFO files are found in the listing too, by their names without regard to
// case or Unicode normalization, as the plan finds subtitles and NFOs next to a film: a share
// answers a question about a name it does not have with a round trip of its own.
class Visited {
public:
    struct Seen {
        stdfs::directory_entry entry;
        std::string name;
        std::string low;
    };

    // An entry whose kind is asked of the disk when first needed; its contents come through the
    // listings of the visit (`listings`) when there are any.
    explicit Visited(stdfs::path path, Listings* listings = nullptr) : path_(std::move(path)), listings_(listings) {}

    // An entry whose kind the caller already knows.
    Visited(stdfs::path path, talcite::fs::Kind kind, Listings* listings = nullptr)
        : path_(std::move(path)), kind_(kind), listings_(listings) {}

    // The path of the entry.
    [[nodiscard]] const stdfs::path& path() const { return path_; }

    // Whether the entry is a directory.
    [[nodiscard]] bool folder() const { return kinded() == talcite::fs::Kind::folder; }

    // Whether the entry is a regular file.
    [[nodiscard]] bool file() const { return kinded() == talcite::fs::Kind::file; }

    // The entries inside, with their names in UTF-8, read on the first call; an unreadable
    // directory gives an empty listing.
    [[nodiscard]] const std::vector<Seen>& seen() const {
        if (read_) return seen_;

        read_ = true;

        // The listing is held here: a range over the result of a call would end with the call.
        const std::shared_ptr<const Listing> entries = entries_of(path_, listings_);

        for (const stdfs::directory_entry& one : *entries)
            seen_.push_back(Seen{one, text(one.path().filename()), unicode::caseless(text(one.path().filename()))});

        return seen_;
    }

private:
    // The kind of the entry, asked of the disk once if the caller did not give it.
    [[nodiscard]] talcite::fs::Kind kinded() const {
        if (kind_) return *kind_;

        std::error_code why;

        kind_ = stdfs::is_directory(path_, why)      ? talcite::fs::Kind::folder
                : stdfs::is_regular_file(path_, why) ? talcite::fs::Kind::file
                                                     : talcite::fs::Kind::none;

        return *kind_;
    }

    stdfs::path path_;
    mutable std::optional<talcite::fs::Kind> kind_;
    Listings* listings_ = nullptr;
    mutable bool read_ = false;
    mutable std::vector<Seen> seen_;
};

// The entry of the directory with this name, found in its listing: the one spelled exactly so, or
// else, of those with the same caseless key (Poster.JPG for poster.jpg), the first in byte order of
// the names, so that the answer does not depend on the order the system lists in; null when there
// is none.
const Visited::Seen* spotted(const Visited& folder, std::string_view name) {
    const std::string low = unicode::caseless(name);

    const Visited::Seen* found = nullptr;

    for (const Visited::Seen& one : folder.seen()) {
        if (one.name == name) return &one;

        if (one.low == low && (found == nullptr || one.name < found->name)) found = &one;
    }

    return found;
}

// Whether the directory holds a disc image.
bool imaged(const Visited& folder) {
    std::error_code why;

    return std::any_of(folder.seen().begin(), folder.seen().end(),
                       [&why](const Visited::Seen& one) { return disc_image(one.name, one.entry.is_directory(why)); });
}

// Whether the directory directly holds a regular file of the wanted media.
bool holds(const Visited& folder, Media wanted) {
    std::error_code why;

    for (const Visited::Seen& one : folder.seen()) {
        if (!one.entry.is_regular_file(why)) continue;
        if (mediated(one.entry.path()) == wanted) return true;
    }

    return false;
}

// The content of a film in a directory, chosen the way media servers choose it: first the file
// named like the directory, then the first one that is not an extra, in UTF-8 byte order rather
// than by path's operator<, which compares differently on Windows. Only extras means a film without
// a video. Taking simply the smallest path would be wrong: "Heat (1995)-trailer.mkv" sorts before
// "Heat (1995).mkv" because "-" comes before ".", which would give the wrong size and, without a
// movie.nfo, make the card window create the NFO under the trailer's name.
const Visited::Seen* first(const Visited& folder, Media wanted) {
    std::error_code why;

    std::vector<const Visited::Seen*> found;

    for (const Visited::Seen& one : folder.seen())
        if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == wanted) found.push_back(&one);

    std::sort(found.begin(), found.end(),
              [](const Visited::Seen* left, const Visited::Seen* right) { return left->name < right->name; });

    const std::string named = text(folder.path().filename());

    for (const Visited::Seen* one : found)
        if (text(one->entry.path().stem()) == named) return one;

    for (const Visited::Seen* one : found)
        if (!extra(one->entry.path())) return one;

    return nullptr;
}

// The films of a directory (videos that are not extras), in byte order of their names.
std::vector<stdfs::path> films_of(const Visited& folder) {
    std::error_code why;

    std::vector<stdfs::path> made;

    for (const Visited::Seen& one : folder.seen())
        if (one.entry.is_regular_file(why) && !unseen(one.entry.path()) && mediated(one.entry.path()) == Media::video &&
            !extra(one.entry.path()))
            made.push_back(one.entry.path());

    std::sort(made.begin(), made.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

    return made;
}

// A series is recognized by seasons inside it, by tvshow.nfo, by files with "S01E05" in their
// names, or by files whose names make a sequence (`sequenced`): "E01 - Pilot" says nothing alone,
// eighteen such names side by side do. "Specials" counts only with an episode with a code inside:
// Emby keeps a film's extras in a folder of that name, and a film folder with it would pass for a
// series without episodes.
bool seriesish(const Visited& folder) {
    std::error_code why;

    if (const Visited::Seen* told = spotted(folder, "tvshow.nfo"); told != nullptr && told->entry.is_regular_file(why)) return true;

    for (const Visited::Seen& one : folder.seen()) {
        if (one.entry.is_directory(why)) {
            if (!season_of(one.entry.path())) continue;

            if (lowered(one.name) != "specials") return true;

            for (const stdfs::directory_entry& inner : stdfs::directory_iterator{one.entry.path(), why})
                if (mediated(inner.path()) == Media::video && episodic(text(inner.path().stem()))) return true;

            continue;
        }

        if (mediated(one.entry.path()) == Media::video && episodic(text(one.entry.path().stem()))) return true;
    }

    return !sequenced(films_of(folder), text(folder.path().filename())).empty();
}

// The vote of an album's tracks. An album is what its tracks say: the most common pair (album,
// album artist), and with it the most common year: of the first release when the tags know it,
// otherwise of this release ("Album (1973)" is the same album regardless of a remaster). An album
// artist missing from the tags is "Various Artists" for a compilation, otherwise the first artist
// of the track. `many`: an album on several discs, by a disc number or disc count above one in any
// track, or by discs in subdirectories. `agreed`: all tagged tracks say the same; `identified`: and
// they also share the same MusicBrainz album id. `sample` holds the tags of the first track that
// agrees with the vote; the album's description comes from them (genres, compilation, ids).
struct Voted {
    std::optional<Identity> album;
    bool many = false;
    bool agreed = false;
    bool identified = false;
    Tagged sample;
};

// The tags and votes of one scan run, shared by every `Above` in it, so a track read for the
// album's vote is not read a second time for its own recognition.
struct Heard {
    std::map<stdfs::path, std::optional<Tagged>> tags;
    std::map<stdfs::path, Voted> votes;
    std::map<stdfs::path, std::map<stdfs::path, Sequenced>> sequences;
};

// The identity of the directory above an entry, computed once. Recognizing an entry deeper than
// one level asks about its parent, and recognizing the parent reads its directory and, through
// `seriesish` and `holds`, the directory above it as well. So the scan has one `Above` for the
// whole directory, and the parent's identity is computed on the first question; lazily, because
// music on the second level and books outside a cycle never ask about the parent.
//
// A disc of an album: a directory "CD1" or "Disc 2" inside an album is not an item; its identity
// is the album above, and `disc()` tells which disc it is. The seams (`readers`) go down to every
// recognition, and the tags are read through them once per run (`Heard`).
class Above {
public:
    // The directory above the entries being recognized, in the given library.
    Above(stdfs::path folder, const Library& on, codecs::Readers readers = {},
          std::shared_ptr<Heard> heard = std::make_shared<Heard>())
        : folder_(std::move(folder)), on_(on), readers_(std::move(readers)), heard_(std::move(heard)) {}

    [[nodiscard]] const std::optional<Identity>& identity() const;

    // The disc number when the directory is a disc of an album, otherwise nothing.
    [[nodiscard]] std::optional<int> disc() const {
        (void)identity();

        return disc_;
    }

    [[nodiscard]] const Tagged* tags(const stdfs::path& file) const;

    [[nodiscard]] const Voted& voted(const Visited& album) const;

    [[nodiscard]] const Voted* album() const;

    [[nodiscard]] std::optional<Episodic> sequenced_as(const stdfs::path& file) const;

    // The directory above, sharing this run's seams and tags.
    [[nodiscard]] Above higher(const stdfs::path& folder) const { return Above{folder, on_, readers_, heard_}; }

private:
    stdfs::path folder_;
    const Library& on_;
    codecs::Readers readers_;
    std::shared_ptr<Heard> heard_;
    mutable std::optional<std::optional<Identity>> known_;
    mutable std::optional<int> disc_;
};

// An identity of the given kind, title, years and author.
Identity built(Kind kind, std::string title, Years years = {}, std::string by = {}) {
    Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

// A numbered identity under a parent (a season in a series, an episode in a season).
Identity within(Kind kind, std::string title, int number, Identity above) {
    Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const Identity>(std::move(above));

    return one;
}

// The identity if it is valid, otherwise nothing.
std::optional<Identity> validated(Identity one) {
    if (!valid(one)) return std::nullopt;

    return one;
}

// The readings of a film folder's name (`readings`), the likeliest first; a work's part right after
// the year stays in each (`parting`): "Nazwa filmu (2010) Część 2" is "Nazwa filmu Część 2" from
// 2010. A series folder does not go this way: its parts are its seasons, and it keeps its title.
std::vector<Named> foldered(std::string_view name) {
    const std::optional<Parting> split = parting(name);

    if (!split) return readings(name);

    std::vector<Named> made = readings(split->base);

    for (Named& one : made) one.title += " " + split->part;

    return made;
}

// The first of the readings, or an empty title when there are none.
Named likeliest(const std::vector<Named>& all) { return all.empty() ? Named{} : all.front(); }

// The piece of a film folder's name its certainty is judged by: the base before a work's part after
// its year (`parting`), or the whole name.
std::string unparted(const std::string& name) {
    const std::optional<Parting> split = parting(name);

    return split ? split->base : name;
}

// An episode under a season, with the last episode of the file when the file holds several.
std::optional<Identity> episode_of(const Episodic& coded, Identity season) {
    Identity one = within(Kind::episode, coded.title, coded.number, std::move(season));

    one.through = coded.through;

    return validated(std::move(one));
}

// A series from the messy name before an episode code or a season mark: "Breaking.Bad." gives
// "Breaking Bad", "Doctor.Who.2005." gives "Doctor Who" from 2005. Without a title, nothing.
std::optional<Identity> show_of(std::string_view before) {
    const Named told = reading(before);

    if (told.title.empty()) return std::nullopt;

    return validated(built(Kind::series, told.title, {told.years.from, std::nullopt}));
}

// What a film is read from: its name, or, when the name carries no title (`contentless`), the
// title in the video's own tags (a loose file's, a directory's content by `first`), which MakeMKV
// and mkvmerge write into a Matroska file and taggers into an MP4. Without such a title the name
// stays, and the person searches by hand.
struct Spoken {
    std::string text;
    bool tagged = false;
};

// The text a film at `one` is read from, its name being `name` (`Spoken`).
Spoken spoken_by(const Visited& one, std::string name, const Above& up) {
    if (!contentless(name)) return {std::move(name), false};

    stdfs::path video = one.path();

    if (one.folder()) {
        const Visited::Seen* content = first(one, Media::video);

        if (content == nullptr) return {std::move(name), false};

        video = content->entry.path();
    }

    const Tagged* tags = up.tags(video);

    if (tags == nullptr || tags->title.empty() || contentless(tags->title)) return {std::move(name), false};

    return {tags->title, true};
}

// Recognition in a film library. On the first level: a season pack, a single-episode release, a
// series, or a film (a directory or a loose video file, possibly a loose episode). Deeper: seasons
// under a series, a film's video, and episodes under a season or a series.
std::optional<Identity> filmed(const Visited& one, std::size_t depth, const Above& up) {
    const stdfs::path& path = one.path();
    const bool folder = one.folder();
    const std::string name = text(path.filename());
    const std::string stem = text(path.stem());

    if (depth == 1) {
        if (folder) {
            // A season pack ("Show.S02.1080p") is a season under the series named in it, even
            // though it lies loose.
            if (const std::optional<Packed> pack = packed(name); pack && holds(one, Media::video))
                if (std::optional<Identity> show = show_of(pack->before))
                    return validated(within(Kind::season, {}, pack->season, std::move(*show)));

            // A release of a single episode in a directory ("Show.S02E05.720p/") is also a season
            // under the series from its name.
            if (const std::optional<Episodic> coded = episodic(name); coded && holds(one, Media::video))
                if (std::optional<Identity> show = show_of(coded->before))
                    return validated(within(Kind::season, {}, coded->season, std::move(*show)));

            if (seriesish(one)) {
                const Named told = reading(name);

                return validated(built(Kind::series, told.title, told.years));
            }

            // A film on discs in subdirectories, or a disc image, is a film too, although the
            // directory itself holds no video.
            if (!holds(one, Media::video) && !holds(one, Media::nfo) && !imaged(one) && discs(path).empty())
                return std::nullopt;

            const Spoken said = spoken_by(one, name, up);
            const Named told = likeliest(said.tagged ? readings(said.text) : foldered(said.text));

            return validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));
        }

        if (mediated(path) != Media::video) return std::nullopt;

        // A loose episode ("Breaking.Bad.S01E01.Pilot.mkv"): the series comes from what precedes
        // the code.
        if (const std::optional<Episodic> coded = episodic(stem))
            if (std::optional<Identity> show = show_of(coded->before))
                return episode_of(*coded, within(Kind::season, {}, coded->season, std::move(*show)));

        const Named told = reading(spoken_by(one, stem, up).text);

        return validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));
    }

    const std::optional<Identity>& above = up.identity();

    if (!above) return std::nullopt;

    if (folder) {
        if (above->kind != Kind::series) return std::nullopt;

        const std::optional<int> count = season_of(path);

        if (!count) return std::nullopt;

        return validated(within(Kind::season, {}, *count, *above));
    }

    if (mediated(path) != Media::video) return std::nullopt;

    if (above->kind == Kind::movie) return above;

    // An episode without a code in its name takes its place from its siblings' sequence.
    std::optional<Episodic> coded = episodic(stem);

    if (!coded) coded = up.sequenced_as(path);

    if (!coded) return std::nullopt;

    if (above->kind == Kind::season) return episode_of(*coded, *above);

    if (above->kind != Kind::series) return std::nullopt;

    return episode_of(*coded, within(Kind::season, {}, coded->season, *above));
}

// The subdirectories of an album that are its discs: a disc name ("CD1", "Disc 2") and audio
// inside.
std::vector<std::pair<int, stdfs::path>> disc_folders(const Visited& album) {
    std::error_code why;

    std::vector<std::pair<int, stdfs::path>> made;

    for (const Visited::Seen& one : album.seen()) {
        if (!one.entry.is_directory(why)) continue;

        const std::optional<int> number = disc_of(one.name);

        if (number && holds(Visited{one.entry.path(), talcite::fs::Kind::folder}, Media::audio))
            made.emplace_back(*number, one.entry.path());
    }

    std::sort(made.begin(), made.end());

    return made;
}

// A track: number and title from the tags, or without them from the name ("05 - Title"); a disc
// number only in an album on several discs, from the disc directory or, without one, from the tags.
std::optional<Identity> track_of(const Visited& one, const Above& up) {
    const std::optional<Identity>& above = up.identity();

    if (!above || above->kind != Kind::album) return std::nullopt;

    const Tagged* told = up.tags(one.path());
    const std::optional<Numbered> counted = numbered(text(one.path().stem()));
    const std::optional<int> number = told != nullptr && told->track ? told->track : counted ? std::optional<int>{counted->number} : std::nullopt;

    if (!number) return std::nullopt;

    const std::string title = told != nullptr && !told->title.empty() ? told->title : counted ? counted->title : std::string{};

    Identity made = within(Kind::track, title, *number, *above);

    if (const std::optional<int> disc = up.disc()) {
        made.disc = disc;
    } else if (const Voted* vote = up.album(); vote != nullptr && vote->many && told != nullptr && told->disc) {
        made.disc = told->disc;
    }

    return validated(std::move(made));
}

// Recognition in a music library: tracks under an album, and albums on the first level (by the
// tracks' vote or the directory name) or on the second, under an artist directory.
std::optional<Identity> played(const Visited& one, const Library& on, std::size_t depth, const Above& up) {
    (void)on;

    const stdfs::path& path = one.path();
    const std::string name = text(path.filename());

    if (!one.folder()) return mediated(path) == Media::audio ? track_of(one, up) : std::nullopt;

    // A disc of an album is not an item; its tracks belong to the album above (`Above`).
    if (depth >= 2 && disc_of(name))
        if (const std::optional<Identity>& above = up.identity(); above && above->kind == Kind::album) return std::nullopt;

    if (depth > 2) return std::nullopt;

    if (depth == 1 && !holds(one, Media::audio) && disc_folders(one).empty()) return std::nullopt;

    if (const Voted& vote = up.voted(one); vote.album) return vote.album;

    const Named told = titled(name);

    if (depth == 1) return validated(built(Kind::album, told.title, told.years));

    return validated(built(Kind::album, told.title, told.years, text(path.parent_path().filename())));
}

// Recognition in a book library: a book on the first level, a cycle or a book under an author on
// the second, and numbered books inside a cycle on the third.
std::optional<Identity> read(const Visited& one, std::size_t depth, const Above& up) {
    const stdfs::path& path = one.path();
    const bool folder = one.folder();
    const std::string name = text(path.filename());
    const std::string stem = text(path.stem());

    if (depth == 1) {
        if (folder || mediated(path) != Media::book) return std::nullopt;

        const Named told = titled(stem);

        return validated(built(Kind::book, told.title, {told.years.from, std::nullopt}));
    }

    if (folder) {
        if (depth != 2) return std::nullopt;

        const Named told = titled(name);

        return validated(built(Kind::cycle, told.title, told.years, text(path.parent_path().filename())));
    }

    if (mediated(path) != Media::book) return std::nullopt;

    if (depth == 2) {
        const Named told = titled(stem);

        return validated(built(Kind::book, told.title, {told.years.from, std::nullopt},
                            text(path.parent_path().filename())));
    }

    const std::optional<Identity>& above = up.identity();

    if (!above || above->kind != Kind::cycle) return std::nullopt;

    const std::optional<Numbered> counted = numbered(stem);

    if (!counted) return std::nullopt;

    return validated(within(Kind::book, counted->title, counted->number, *above));
}

// The inverse of naming: from a place under the root to an identity, with parents from the names
// above. The depth says what a thing can be; the name and what lies next to it decide the rest.
// Outside the shelf and at the root itself, nothing. Too deep, nothing either, and that follows by
// itself: the fourth level asks about its parent on the third, which is no longer anything one
// could enter. Kinds outside the domain need no guard either: each domain produces only its own.
std::optional<Identity> recognized(const Visited& one, const Library& on, const Above& up) {
    const stdfs::path& path = one.path();
    const stdfs::path relative = path.lexically_relative(on.root);

    if (relative.empty() || relative == "." || *relative.begin() == "..") return std::nullopt;

    const std::size_t depth =
        static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    if (depth == 0 || unseen(path)) return std::nullopt;

    if (!one.folder() && !one.file()) return std::nullopt;

    std::optional<Identity> found;

    switch (on.realm) {
        case Realm::film:
            found = filmed(one, depth, up);
            break;
        case Realm::music:
            found = played(one, on, depth, up);
            break;
        case Realm::book:
            found = read(one, depth, up);
            break;
    }

    return found;
}

// The identity of the directory above the entries. A disc of an album takes the identity of the
// album above it and remembers its own number; any other directory is recognized itself, with its
// parent one level up. All of it lazily and once.
const std::optional<Identity>& Above::identity() const {
    if (known_) return *known_;

    if (on_.realm == Realm::music)
        if (const std::optional<int> number = disc_of(text(folder_.filename()))) {
            const stdfs::path album = folder_.parent_path();
            std::optional<Identity> found = recognized(Visited{album}, on_, higher(album.parent_path()));

            if (found && found->kind == Kind::album) {
                disc_ = number;
                known_ = std::move(found);

                return *known_;
            }
        }

    known_ = recognized(Visited{folder_}, on_, higher(folder_.parent_path()));

    return *known_;
}

// The tags of a file, read through the seam once per run. Without a seam, on a read error and for
// a file with no field at all, nothing: recognition then goes by the name, as without tags.
const Tagged* Above::tags(const stdfs::path& file) const {
    const auto known = heard_->tags.find(file);

    if (known != heard_->tags.end()) return known->second ? &*known->second : nullptr;

    std::optional<Tagged> made;

    if (readers_.meta.bound()) {
        try {
            const talcite::meta::Description told = readers_.meta.described(file).get();

            if (!told.fields.empty()) made = tags_of(told);
        } catch (const std::exception&) {
        }
    }

    const auto put = heard_->tags.emplace(file, std::move(made)).first;

    return put->second ? &*put->second : nullptr;
}

// How many tracks are asked for their tags in an album's vote: this many, spread evenly over the
// album, because an album with a hundred tracks on a network share has no reason to read a hundred
// files to learn its own name.
constexpr std::size_t asked = 8;

// The vote of an album directory's tracks (see `Voted`), counted once per run. The tracks are taken
// from the directory and its disc subdirectories in UTF-8 byte order; without a tag seam the vote
// is empty.
const Voted& Above::voted(const Visited& album) const {
    if (const auto known = heard_->votes.find(album.path()); known != heard_->votes.end()) return known->second;

    Voted made;

    if (readers_.meta.bound()) {
        std::error_code why;

        std::vector<stdfs::path> files;

        for (const Visited::Seen& one : album.seen())
            if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == Media::audio) files.push_back(one.entry.path());

        const std::vector<std::pair<int, stdfs::path>> discs = disc_folders(album);

        for (const auto& [number, folder] : discs) {
            const Visited disc{folder, talcite::fs::Kind::folder};

            for (const Visited::Seen& one : disc.seen())
                if (one.entry.is_regular_file(why) && mediated(one.entry.path()) == Media::audio) files.push_back(one.entry.path());
        }

        std::sort(files.begin(), files.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

        std::vector<const Tagged*> heard;

        for (std::size_t at = 0; at < std::min(files.size(), asked); ++at)
            if (const Tagged* one = tags(files[files.size() <= asked ? at : at * files.size() / asked])) heard.push_back(one);

        using Key = std::pair<std::string, std::string>;

        const auto by = [](const Tagged& one) {
            if (!one.album_artist.empty()) return one.album_artist;

            if (one.compilation) return std::string{"Various Artists"};

            return one.artists.empty() ? std::string{} : one.artists.front();
        };

        std::vector<std::pair<Key, std::size_t>> counted;

        for (const Tagged* one : heard) {
            if (one->album.empty()) continue;

            const Key key{one->album, by(*one)};
            const auto seen = std::find_if(counted.begin(), counted.end(), [&](const auto& each) { return each.first == key; });

            if (seen == counted.end()) counted.emplace_back(key, 1);
            else ++seen->second;
        }

        const auto best = std::max_element(counted.begin(), counted.end(),
                                           [](const auto& left, const auto& right) { return left.second < right.second; });

        if (best != counted.end()) {
            const Key& key = best->first;

            std::vector<std::pair<int, std::size_t>> years;
            const Tagged* sample = nullptr;

            for (const Tagged* one : heard) {
                if (one->album != key.first || by(*one) != key.second) continue;

                if (sample == nullptr) sample = one;

                if (const std::optional<int> year = one->original ? one->original : one->released) {
                    const auto seen = std::find_if(years.begin(), years.end(), [&](const auto& each) { return each.first == *year; });

                    if (seen == years.end()) years.emplace_back(*year, 1);
                    else ++seen->second;
                }
            }

            const auto year = std::max_element(years.begin(), years.end(),
                                               [](const auto& left, const auto& right) { return left.second < right.second; });

            made.album = validated(built(Kind::album, key.first, {year == years.end() ? std::nullopt : std::optional<int>{year->first}, std::nullopt},
                                         key.second));
            made.sample = *sample;
            made.agreed = counted.size() == 1 && best->second == heard.size();

            const auto id = [](const Tagged& one) {
                const auto found = one.ids.find("musicbrainzalbum");

                return found == one.ids.end() ? std::string{} : found->second;
            };

            made.identified = made.agreed && !id(*heard.front()).empty() &&
                              std::all_of(heard.begin(), heard.end(), [&](const Tagged* one) { return id(*one) == id(*heard.front()); });
        }

        made.many = !discs.empty() || std::any_of(heard.begin(), heard.end(), [](const Tagged* one) {
                        return (one->disc && *one->disc > 1) || (one->discs && *one->discs > 1);
                    });
    }

    return heard_->votes.emplace(album.path(), std::move(made)).first->second;
}

// The vote of the album the entries of this directory belong to: the directory itself or, for a
// disc, the directory above.
const Voted* Above::album() const {
    const std::optional<Identity>& found = identity();

    if (!found || found->kind != Kind::album) return nullptr;

    return &voted(Visited{disc_ ? folder_.parent_path() : folder_});
}

// An episode without a code, placed by the sequence of the videos in this directory (`sequenced`),
// as a code would place it: the number and title from the sequence, the season from the names or,
// without one, the first (in a season directory `filmed` takes the directory's). The sequence is
// worked out once per run, for the first episode that asks, since it reads the whole directory.
// Nothing for a file outside the sequence.
std::optional<Episodic> Above::sequenced_as(const stdfs::path& file) const {
    auto known = heard_->sequences.find(folder_);

    if (known == heard_->sequences.end())
        known = heard_->sequences.emplace(folder_, sequenced(films_of(Visited{folder_, talcite::fs::Kind::folder}), text(folder_.filename())))
                    .first;

    const auto found = known->second.find(folder_ / file.filename());

    if (found == known->second.end()) return std::nullopt;

    Episodic made;
    made.season = found->second.season.value_or(1);
    made.number = found->second.number;
    made.through = found->second.through;
    made.title = found->second.title;

    return made;
}

// --- Scan -------------------------------------------------------------------------------------

// The file's date from the listing entry: where the system gives it together with the listing
// (Windows), the entry already has it and the disk need not be asked a second time.
std::chrono::sys_seconds dated(const stdfs::directory_entry& one) {
    std::error_code why;

    const stdfs::file_time_type told = one.last_write_time(why);

    if (why) return {};

    return clocked(told);
}

// The listing of the directory being scanned, as the panel read it, for finding a file next to a
// loose item by its name without asking the disk: sorted by caseless key (`unicode::caseless`), and
// names of the same key in byte order.
class Around {
public:
    // The listing of `folder`.
    Around(stdfs::path folder, std::span<const talcite::fs::Entry> listed) : folder_(std::move(folder)) {
        names_.reserve(listed.size());

        for (const talcite::fs::Entry& one : listed) {
            std::string name = text(one.where.filename());
            std::string low = unicode::caseless(name);

            names_.push_back(Name{std::move(low), std::move(name), &one});
        }

        std::sort(names_.begin(), names_.end(),
                  [](const Name& left, const Name& right) { return std::tie(left.low, left.name) < std::tie(right.low, right.name); });
    }

    // The directory listed.
    [[nodiscard]] const stdfs::path& folder() const { return folder_; }

    // The entry with this name: the one spelled exactly so, or else, of those with the same
    // caseless key, the first in byte order of the names; null when there is none.
    [[nodiscard]] const talcite::fs::Entry* spotted(std::string_view name) const {
        const std::string low = unicode::caseless(name);

        auto at = std::lower_bound(names_.begin(), names_.end(), low, [](const Name& one, const std::string& wanted) { return one.low < wanted; });

        const talcite::fs::Entry* found = nullptr;

        for (; at != names_.end() && at->low == low; ++at) {
            if (at->name == name) return at->entry;

            if (found == nullptr) found = at->entry;
        }

        return found;
    }

private:
    struct Name {
        std::string low;
        std::string name;
        const talcite::fs::Entry* entry = nullptr;
    };

    stdfs::path folder_;
    std::vector<Name> names_;
};

// A file looked for by its name: its path as the directory spells it, whether it is there, and its
// listing entry when the directory was read through `std::filesystem` (where the system gives the
// size and date with the listing, Windows, the entry has them already).
struct Found {
    stdfs::path path;
    bool there = false;
    std::optional<stdfs::directory_entry> entry;
};

// Where the scan looks for the files of an item by their names: the item's own directory (`item`,
// for a directory item) and the directory the item lies in (`around`), each by its listing. A file
// anywhere else (a disc in a subdirectory) is asked of the disk.
class Lookup {
public:
    // The lookup in the item's directory, when the item is one, and next to the item.
    Lookup(const Visited* item, const Around* around) : item_(item), around_(around) {}

    // The regular file at `wanted`, or nothing when there is none.
    [[nodiscard]] std::optional<Found> found(const stdfs::path& wanted) const {
        std::error_code why;

        const stdfs::path folder = wanted.parent_path();
        const std::string name = text(wanted.filename());

        if (item_ != nullptr && folder == item_->path()) {
            const Visited::Seen* one = spotted(*item_, name);

            if (one == nullptr || !one->entry.is_regular_file(why)) return std::nullopt;

            return Found{one->entry.path(), true, one->entry};
        }

        if (around_ != nullptr && folder == around_->folder()) {
            const talcite::fs::Entry* one = around_->spotted(name);

            if (one == nullptr || one->kind != talcite::fs::Kind::file) return std::nullopt;

            return Found{one->where, true, std::nullopt};
        }

        if (!stdfs::is_regular_file(wanted, why)) return std::nullopt;

        return Found{wanted, true, std::nullopt};
    }

private:
    const Visited* item_;
    const Around* around_;
};

// The first picture with the given stem and a .jpg, .jpeg or .png extension, in that order, as
// `pictured_at` finds it, but through the lookup; an empty path when there is none.
stdfs::path pictured_near(const stdfs::path& stem, const Lookup& near) {
    for (const std::string_view ending : {".jpg", ".jpeg", ".png"})
        if (const std::optional<Found> one = near.found(stem.parent_path() / talcite::fs::from_string(text(stem.filename()) + std::string{ending})))
            return one->path;

    return {};
}

// The pictures next to an item, by the convention: poster and fanart in the item's directory, or
// next to the file with a suffix; an episode's thumbnail next to the file; a season's poster where
// the layout puts it; an album's cover as "cover" or "folder".
void pictured_in(Item& item, const Library& on, bool folder, const Lookup& near) {
    const Convention& how = convention(on.layout);
    const stdfs::path& path = item.path;
    const stdfs::path& file = item.content.empty() ? item.path : item.content;
    const std::string stem = text(file.stem());
    const stdfs::path beside = file.parent_path();

    switch (item.card.identity.kind) {
        case Kind::movie:
            // In a film directory the pictures lie in the directory itself, also when there is no
            // video and the "file" would be the directory, with `beside` pointing one level up.
            item.poster = pictured_near(poster_of(on, path, file, folder), near);

            if (folder) item.fanart = pictured_near(path / "fanart", near);
            else item.fanart = pictured_near(beside / talcite::fs::from_string(stem + "-fanart"), near);

            return;
        case Kind::series:
            item.poster = pictured_near(path / "poster", near);
            item.fanart = pictured_near(path / "fanart", near);

            return;
        case Kind::season:
            item.poster = pictured_near(season_poster_of(how.seasons, beside, path, item.card.identity.number.value_or(0)), near);

            return;
        case Kind::episode:
            item.thumb = pictured_near(beside / talcite::fs::from_string(stem + std::string{how.thumb}), near);

            return;
        case Kind::album:
            item.poster = pictured_near(path / "cover", near);

            if (item.poster.empty()) item.poster = pictured_near(path / "folder", near);

            return;
        default:
            return;
    }
}

// Where an item's NFO lies: a film in a directory has it under the video's name or as movie.nfo, a
// series as tvshow.nfo, a season as season.nfo, an album as album.nfo; a file (an episode, a film
// without a directory) has it next to itself under its own name. The first existing candidate
// wins, as its directory spells it; when none exists, the first candidate comes back as the path
// alone, as the place where the card window will create the NFO, because the window must not
// guess paths. A kind without NFO (track, book, cycle) gives an empty path, and so does a season in
// a layout without season NFOs (Kodi, Plex).
Found noted(const Item& item, bool boxed, Layout layout, const Lookup& near) {
    if (nature(item.card.identity.kind).root.empty()) return {};

    // Only layouts that keep a season's things in its directory have season NFOs.
    if (item.card.identity.kind == Kind::season && convention(layout).seasons != Seasoned::inside) return {};

    std::vector<stdfs::path> these;

    if (!boxed) {
        these.push_back(stdfs::path{item.path}.replace_extension(".nfo"));
    } else {
        switch (item.card.identity.kind) {
            case Kind::movie:
                if (!item.content.empty()) these.push_back(stdfs::path{item.content}.replace_extension(".nfo"));

                these.push_back(item.path / "movie.nfo");
                break;
            case Kind::series: these.push_back(item.path / "tvshow.nfo"); break;
            case Kind::season: these.push_back(item.path / "season.nfo"); break;
            case Kind::album: these.push_back(item.path / "album.nfo"); break;
            default: break;
        }
    }

    for (const stdfs::path& one : these)
        if (std::optional<Found> found = near.found(one)) return std::move(*found);

    return these.empty() ? Found{} : Found{these.front(), false, std::nullopt};
}

// The size and the date of a file, the date in the ticks of the file system's clock, as a note in
// the memory keeps them (`Noted`); nothing when the disk does not tell.
std::optional<std::pair<std::uintmax_t, std::int64_t>> stamped(const Found& one) {
    std::error_code why;

    const stdfs::directory_entry entry = one.entry ? *one.entry : stdfs::directory_entry{one.path, why};

    if (why) return std::nullopt;

    const std::uintmax_t size = entry.file_size(why);

    if (why) return std::nullopt;

    const stdfs::file_time_type written = entry.last_write_time(why);

    if (why) return std::nullopt;

    return std::pair{size, static_cast<std::int64_t>(written.time_since_epoch().count())};
}

// What the scan knows of NFO files besides the disk: the memory of the library (`kept`) and the
// root, by which the memory names files; and what it reads or takes from the memory on its way
// (`used`), under the folder being scanned (`folder`, relative to the root), for the memory to
// keep.
struct Notebook {
    const Recall& kept;
    const stdfs::path& root;
    stdfs::path folder;
    std::map<stdfs::path, Noted> used;
};

// The bytes of the NFO: from the memory when the file still has the size and date it had when it
// was read, otherwise from the disk; either way noted as used. Nothing when the file is gone.
std::optional<talcite::Bytes> noted_bytes(const Found& where, Notebook& book) {
    const std::optional<std::pair<std::uintmax_t, std::int64_t>> stamp = stamped(where);

    if (!stamp) return std::nullopt;

    const stdfs::path relative = relative_to(book.root, where.path);

    if (relative.empty()) return slurped(where.path);

    const auto [size, written] = *stamp;

    talcite::Bytes bytes;

    if (const Noted* had = noted_in(book.kept, relative, size, written)) bytes = had->bytes;
    else bytes = slurped(where.path);

    book.used[relative] = Noted{book.folder, size, written, bytes};

    return bytes;
}

// The description from the NFO is laid over what came from the name: the title, when the NFO has
// one, and the whole description. The kind stays from the name: the place on the shelf says what a
// thing is, the NFO only what is known about it. An NFO that cannot be read (not XML, a foreign
// root, no provider) simply does not count: the scan must not break the panel over one bad file.
// The bytes come through the memory (`noted_bytes`), and only for an NFO the lookup found.
void described(Item& item, const Found& where, const codecs::Xml& codec, Notebook& book) {
    if (!where.there || !codec.bound()) return;

    try {
        const std::optional<talcite::Bytes> bytes = noted_bytes(where, book);

        if (!bytes) return;

        Nfo one{codec};

        one.bytes(*bytes);

        if (const std::string title = one.title(); !title.empty()) item.card.identity.title = title;

        item.card.description = one.description();
    } catch (const std::exception&) {
    }
}

// The description from tags, only what the NFO did not say: genres, compilation (album) and
// MusicBrainz ids. An album takes them from the track that voted for it; a track from itself.
void told_in(Item& item, const Above& up, const Visited& one) {
    const Kind kind = item.card.identity.kind;
    const Tagged* told = nullptr;

    if (kind == Kind::album) {
        const Voted& vote = up.voted(one);

        if (vote.album) told = &vote.sample;
    } else if (kind == Kind::track) {
        told = up.tags(one.path());
    }

    if (told == nullptr) return;

    Description& made = item.card.description;

    if (!told->genres.empty() && !made.has(Trait::genre)) made.set(Trait::genre, told->genres);

    if (kind == Kind::album && told->compilation && !made.has(Trait::compilation)) made.set(Trait::compilation, true);

    static constexpr std::array<std::string_view, 3> album_ids{"musicbrainzalbum", "musicbrainzreleasegroup", "musicbrainzalbumartist"};
    static constexpr std::array<std::string_view, 3> track_ids{"musicbrainzrecording", "musicbrainztrack", "musicbrainzartist"};

    std::map<std::string, std::string> ids;

    for (const std::string_view key : kind == Kind::album ? album_ids : track_ids)
        if (const auto found = told->ids.find(std::string{key}); found != told->ids.end()) ids.insert(*found);

    if (!ids.empty() && !made.has(Trait::ids)) made.set(Trait::ids, std::move(ids));
}

}

// Recognizes one path with its own `Above`, for callers outside the scan; its contents come
// through the listings of a visit (`listings`) when there are any.
std::optional<Identity> guessed(const stdfs::path& path, const Library& on, Listings* listings) {
    const Above up{path.parent_path(), on};

    return recognized(Visited{path, listings}, on, up);
}

namespace {

// The largest text NFO read for an id: a release's NFO is a few kilobytes of text and art; anything
// larger is not one.
constexpr std::uintmax_t nfo_most = 256 * 1024;

// The IMDb id in a text: "tt" and seven to nine digits, as in "imdb.com/title/tt0080681", not glued
// to a letter or digit on either side. The first one counts, because a release's NFO names its own
// film before anything else.
std::optional<std::string> imdb_in(const talcite::Bytes& said) {
    const auto at = [&said](std::size_t where) { return static_cast<unsigned char>(said[where]); };
    const auto alnum = [](unsigned char one) { return std::isalnum(one) != 0; };

    for (std::size_t from = 0; from + 9 <= said.size(); ++from) {
        if (at(from) != 't' || at(from + 1) != 't' || (from > 0 && alnum(at(from - 1)))) continue;

        std::size_t end = from + 2;

        while (end < said.size() && end - from - 2 < 10 && std::isdigit(at(end)) != 0) ++end;

        const std::size_t digits = end - from - 2;

        if (digits < 7 || digits > 9 || (end < said.size() && alnum(at(end)))) continue;

        std::string made;

        for (std::size_t each = from; each < end; ++each) made += static_cast<char>(at(each));

        return made;
    }

    return std::nullopt;
}

// The ids a release names in its text NFO: the NFO beside a loose film, with the same stem, or any
// NFO in a film's folder, as releases name it after themselves or their group. Kodi's NFO is XML
// and is read elsewhere; this one is only searched for an IMDb id.
std::map<std::string, std::string> released(const Visited& one, bool folder) {
    std::vector<stdfs::path> these;

    std::error_code why;

    if (folder) {
        for (const Visited::Seen& each : one.seen())
            if (each.entry.is_regular_file(why) && unicode::caseless(text(each.entry.path().extension())) == ".nfo")
                these.push_back(each.entry.path());

        std::sort(these.begin(), these.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });
    } else {
        these.push_back(stdfs::path{one.path()}.replace_extension(".nfo"));
    }

    for (const stdfs::path& each : these) {
        if (!stdfs::is_regular_file(each, why) || stdfs::file_size(each, why) > nfo_most || why) continue;

        try {
            if (const std::optional<std::string> imdb = imdb_in(slurped(each))) return {{"imdb", *imdb}};
        } catch (const std::exception&) {
        }
    }

    return {};
}

// Certainty from a name: the tidy form means a person has already named the thing; a messy release
// name with a year is a good guess; a bare title is a weak one.
Certainty certainty_of(std::string_view said) {
    if (titled(said).years.from) return Certainty::high;

    if (reading(said).years.from) return Certainty::fair;

    return Certainty::low;
}

// The other readings of the name a film's identity was read from (`read`, the likeliest first), as
// identities of films: the sources hear them when the likeliest one does not decide, and the match
// weighs a candidate by the reading it fits best. None when the identity is not the likeliest
// reading of that name.
std::vector<Identity> alternatives_of(const Identity& found, const std::vector<Named>& read) {
    if (read.empty() || read.front().title != found.title || read.front().years.from != found.years.from) return {};

    std::vector<Identity> made;

    for (std::size_t at = 1; at < read.size(); ++at)
        if (std::optional<Identity> one = validated(built(Kind::movie, read[at].title, {read[at].years.from, std::nullopt})))
            made.push_back(std::move(*one));

    return made;
}

// A directory with several films is not a film directory but a bag: each film in it speaks for
// itself. Versions and parts of one film are one film, not a bag.
bool crowded(const Visited& folder) { return grouped(films_of(folder), text(folder.path().filename())).size() >= 2; }

// The versions, parts and extras of a film in a directory: versions from the group when the videos
// make up one film; extras from suffixes and from extras directories, one level deep.
void composed(Item& item, const Visited& folder) {
    const std::vector<Group> groups = grouped(films_of(folder), text(folder.path().filename()));

    if (groups.size() == 1) item.cuts = cut(groups.front());

    std::error_code why;

    for (const Visited::Seen& one : folder.seen()) {
        if (one.entry.is_regular_file(why)) {
            if (mediated(one.entry.path()) == Media::video)
                if (const std::optional<Bonus> kind = bonus(one.entry.path())) item.extras.push_back(Extra{one.entry.path(), *kind});

            continue;
        }

        if (!one.entry.is_directory(why)) continue;

        const std::optional<Bonus> kind = bonus_folder(one.name);

        if (!kind) continue;

        std::vector<stdfs::path> inside;

        for (const stdfs::directory_entry& each : stdfs::directory_iterator{one.entry.path(), why})
            if (each.is_regular_file(why) && mediated(each.path()) == Media::video) inside.push_back(each.path());

        std::sort(inside.begin(), inside.end(), [](const stdfs::path& left, const stdfs::path& right) { return text(left) < text(right); });

        for (stdfs::path& each : inside) item.extras.push_back(Extra{std::move(each), *kind});
    }

    std::sort(item.extras.begin(), item.extras.end(),
              [](const Extra& left, const Extra& right) { return text(left.path) < text(right.path); });
}

}

// Recognition with certainty and evidence: the identity as from `guessed`, and next to it where it
// came from and how certain it is. The name of the file or directory (a file in a film directory
// speaks by the directory's name) gives the certainty from `certainty_of`; an NFO with a title and
// a year, or with a database id, gives high certainty, because someone has already checked it. The
// title from the NFO beats the name (the original before the translated one, because the name on
// disk is made from the recognition), and a year the name lacks comes from the premiere date. A
// film read from its name carries the other readings of the name (`alternatives_of`), which an NFO
// title drops. A film in a bag with several films speaks by its own name, not by the bag's. A
// folder of several videos that is a series (seasons, codes, a sequence of names) is no bag: its
// videos are episodes.
std::optional<Recognition> recognition(const stdfs::path& path, const Library& on, const codecs::Readers& readers) {
    std::error_code why;

    const stdfs::path relative = path.lexically_relative(on.root);
    const auto depth = static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    const Visited folder{path.parent_path()};

    const bool bagged = depth == 2 && !stdfs::is_directory(path, why) && crowded(folder) && !seriesish(folder);

    return recognition(path, on, readers, bagged);
}

// The same, when the caller already knows whether the file lies in a bag: the plan knows the
// directory listing and does not have it counted again for every film inside. The caller's word
// counts whatever the folder alone would be taken for: a folder the person held apart from a series
// (`Plan::apart`) is a bag of films, though its names make a sequence.
std::optional<Recognition> recognition(const stdfs::path& path, const Library& on, const codecs::Readers& readers,
                                       bool bagged) {
    const Visited one{path, readers.listings.get()};
    const Above up{path.parent_path(), on, readers};

    std::error_code why;

    const bool folder = one.folder();
    const stdfs::path relative = path.lexically_relative(on.root);
    const auto depth = static_cast<std::size_t>(std::distance(relative.begin(), relative.end()));

    bagged = bagged && !folder && depth == 2 && mediated(path) == Media::video;

    // In a bag a file speaks by its base, without the version label and the part mark:
    // "Heat (1995) - 2009 Remaster" is "Heat" from 1995, not "Heat (1995)" from 2009.
    const std::string base = bagged ? sliced(text(path.stem()), text(path.parent_path().filename())).base : std::string{};

    std::optional<Identity> found;

    if (bagged) {
        const Named told = reading(spoken_by(one, base, up).text);

        found = validated(built(Kind::movie, told.title, {told.years.from, std::nullopt}));
    } else {
        found = recognized(one, on, up);
    }

    if (!found) return std::nullopt;

    Recognition made;
    made.identity = *found;

    const bool inside = found->kind == Kind::movie && !folder && depth >= 2 && !bagged;
    const std::string name = inside   ? text(path.parent_path().filename())
                             : folder ? text(path.filename())
                             : bagged ? base
                                      : text(path.stem());

    // A film whose name carries no title was read from its video's tags (`spoken_by`), the film's
    // directory's for a file inside it; the tags are then its evidence, judged like a name.
    const Spoken spoken = found->kind != Kind::movie ? Spoken{name, false}
                          : inside ? spoken_by(Visited{path.parent_path()}, name, up.higher(path.parent_path().parent_path()))
                                   : spoken_by(one, name, up);
    const std::string& said = spoken.text;
    const bool foldered_name = (inside || folder) && !spoken.tagged;

    made.evidence.push_back(spoken.tagged ? Evidence::tags : inside ? Evidence::folder : Evidence::name);
    made.certainty = certainty_of(foldered_name && found->kind == Kind::movie ? unparted(said) : said);

    if (found->kind == Kind::movie) made.alternatives = alternatives_of(*found, foldered_name ? foldered(said) : readings(said));

    // Music from tags: an album when the tracks' vote named it, a track when it had its own tags.
    // Certainty from the vote: the same MusicBrainz id in all of them is high, all in agreement is
    // fair, disagreement is low; the directory name then no longer counts. That shared id is a
    // database id the person's tagger wrote, so like the ids of an NFO it approves the album; a
    // track it does not identify, so a track gets no ids from it.
    if (found->kind == Kind::album || found->kind == Kind::track) {
        const Voted* vote = found->kind == Kind::album ? &up.voted(one) : up.album();
        const bool told = found->kind == Kind::album ? vote->album.has_value() : up.tags(path) != nullptr;

        if (told) {
            made.evidence = {Evidence::tags};
            made.certainty = vote == nullptr || !vote->album ? Certainty::low
                             : vote->identified            ? Certainty::high
                             : vote->agreed                ? Certainty::fair
                                                           : Certainty::low;

            if (found->kind == Kind::album && vote->album && vote->identified) {
                const auto id = vote->sample.ids.find("musicbrainzalbum");

                if (id != vote->sample.ids.end()) {
                    made.ids = {{id->first, id->second}};
                    made.evidence.push_back(Evidence::ids);
                }
            }
        }

        return made;
    }

    if (found->kind != Kind::movie) return made;

    const codecs::Xml& codec = readers.xml;

    if (!codec.bound()) {
        made.ids = released(one, folder);

        if (!made.ids.empty()) made.evidence.push_back(Evidence::release);

        return made;
    }

    Item item;
    item.card.identity = *found;
    item.path = path;
    item.content = path;

    if (folder) {
        const Visited::Seen* video = first(one, Media::video);

        item.content = video != nullptr ? video->entry.path() : stdfs::path{};
    }

    const Found nfo = noted(item, folder, on.layout, Lookup{folder ? &one : nullptr, nullptr});
    const stdfs::path where = nfo.there ? nfo.path : stdfs::path{};

    // Without a Kodi NFO, a release's text NFO may still name the film's IMDb id. The release group
    // wrote it, not the person nor their server, so it leads the sources to the film but approves
    // nothing.
    const auto unread = [&] {
        if (!made.ids.empty()) return;

        made.ids = released(one, folder);

        if (!made.ids.empty()) made.evidence.push_back(Evidence::release);
    };

    made = described_by(std::move(made), where, codec, readers.recall.get(), on.root);

    unread();

    return made;
}

// A recognition with the NFO at `where` laid over it, for a film and for a series alike (its
// tvshow.nfo): the title from the NFO beats the name (the original before the translated one,
// because the name on disk is made from the recognition) and drops the other readings of the name,
// a year the name lacks comes from the premiere date or else from `<year>`, and a title with a
// year, or database ids, give high certainty, because someone has already checked them; the ids
// also approve the item. An NFO that is missing or cannot be read (not XML, a foreign root, no
// provider) changes nothing. With the library's memory (`kept`, under the library's `root`) an NFO
// it knows unchanged is not read again (`recalled_bytes`).
Recognition described_by(Recognition made, const stdfs::path& where, const codecs::Xml& codec, const Recall* kept,
                         const stdfs::path& root) {
    if (where.empty() || !codec.bound()) return made;

    try {
        const std::optional<talcite::Bytes> bytes = recalled_bytes(where, root, kept);

        if (!bytes) return made;

        Nfo one{codec};

        one.bytes(*bytes);

        const Description told = one.description();
        const std::string* original = told.get<std::string>(Trait::original);
        const std::string title = original != nullptr && !original->empty() ? *original : one.title();

        if (!made.identity.years.from) {
            if (const auto* day = told.get<std::chrono::year_month_day>(Trait::premiered)) made.identity.years.from = static_cast<int>(day->year());
            else made.identity.years.from = one.year();
        }

        if (!title.empty()) {
            made.identity.title = title;
            made.alternatives.clear();
            made.evidence.push_back(Evidence::nfo);

            if (made.identity.years.from) made.certainty = Certainty::high;
        }

        if (const auto* ids = told.get<std::map<std::string, std::string>>(Trait::ids); ids != nullptr) {
            made.evidence.push_back(Evidence::ids);
            made.certainty = Certainty::high;
            made.ids = *ids;
        }
    } catch (const std::exception&) {
    }

    return made;
}

// The items of one level, in name order. `path` is the entry as the scan saw it, and the panel
// matches an item to a row by it; `content` is the main content file: the video in a film
// directory, the same file for an episode or a track, nothing for a container. The date comes from
// the content. The scan gives a size only to an item that is a file; a container is left without
// one, because weighing it means descending into it, which the scan does not do on its way;
// `weighed` does it in a separate promise. The parent of the entries is recognized once (`Above`),
// not for every entry. The description is read from the NFO right during the scan; that is the
// more expensive path, chosen deliberately: the panel should show what the NFO says, not what came
// from the name.
//
// The caller gives the listing of the level (`listed`) and the entries of it to scan (`these`): the
// panel scans a level in portions, those on the screen first. The panel already has the listing
// from `talcite::fs::list`, so the kind, size and date of a file come from it instead of from the
// disk, and so do the pictures and the NFO next to a loose item. Links are skipped, and no guard
// is needed for that: a link is neither a directory nor a file, so recognition does not take it.
// The disk is still asked for the contents of an entry's directory, once per directory
// (`Visited`), in which its pictures and NFO are then found by name; and for the bytes of an NFO,
// unless the library's memory (`kept`) has them for the same size and date. The NFOs read or taken
// from the memory come back with the items (`Scanned::notes`), for the memory to keep.
Scanned scanned(const stdfs::path& folder, std::span<const talcite::fs::Entry> listed, std::span<const talcite::fs::Entry> these,
                const Library& on, const codecs::Readers& readers, const Recall& kept) {
    struct Named {
        const talcite::fs::Entry* entry = nullptr;
        std::string name;
    };

    std::vector<Named> inside;

    inside.reserve(these.size());

    for (const talcite::fs::Entry& one : these) inside.push_back(Named{&one, text(one.where.filename())});

    std::sort(inside.begin(), inside.end(), [](const Named& left, const Named& right) { return left.name < right.name; });

    Scanned made;

    const Above up{folder, on, readers};
    const Around around{folder, listed};

    Notebook book{kept, on.root, relative_to(on.root, folder), {}};

    // A cancelled visit stops at the next item; its promise is already refused.
    for (const Named& named : inside) {
        if (unwanted()) break;

        const talcite::fs::Entry& entry = *named.entry;
        const Visited one{entry.where, entry.kind, readers.listings.get()};

        std::optional<Identity> found = recognized(one, on, up);

        if (!found) continue;

        Item item;

        item.card.identity = std::move(*found);
        item.path = entry.where;
        item.added = entry.modified;

        const bool boxed = one.folder();

        if (!boxed) {
            item.content = entry.where;
            item.size = entry.size;
        }

        if (boxed && item.card.identity.kind == Kind::movie) {
            if (const Visited::Seen* video = first(one, Media::video); video != nullptr) {
                item.content = video->entry.path();
                item.added = dated(video->entry);
            }

            composed(item, one);

            // Discs in subdirectories: one version in parts, with the first part as the content.
            if (item.content.empty())
                if (const std::vector<Disc> found = discs(entry.where); !found.empty()) {
                    Cut whole;

                    for (const Disc& each : found) whole.parts.push_back(each.video);

                    item.content = found.front().video;
                    item.added = dated(stdfs::directory_entry{found.front().video});
                    item.cuts = {std::move(whole)};
                }
        }

        const Lookup near{boxed ? &one : nullptr, &around};

        pictured_in(item, on, boxed, near);

        const Found nfo = noted(item, boxed, on.layout, near);

        item.nfo = nfo.path;

        described(item, nfo, readers.xml, book);

        told_in(item, up, one);

        made.items.push_back(std::move(item));
    }

    made.notes = std::move(book.used);

    return made;
}

// The same for the whole listing, without a memory.
std::vector<Item> scanned(const stdfs::path& folder, std::span<const talcite::fs::Entry> listed, const Library& on,
                          const codecs::Readers& readers) {
    return scanned(folder, listed, listed, on, readers, Recall{}).items;
}

// A scan without a listing from outside reads the level itself, through `std::filesystem`, and
// answers the same as with a ready listing.
std::vector<Item> scanned(const stdfs::path& folder, const Library& on, const codecs::Readers& readers) {
    std::vector<talcite::fs::Entry> listed;

    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why}) {
        talcite::fs::Entry entry;

        entry.where = one.path();
        entry.modified = dated(one);

        if (one.is_symlink(why)) {
            entry.kind = talcite::fs::Kind::link;
        } else if (one.is_directory(why)) {
            entry.kind = talcite::fs::Kind::folder;
        } else if (one.is_regular_file(why)) {
            entry.kind = talcite::fs::Kind::file;

            const std::uintmax_t size = one.file_size(why);

            if (!why) entry.size = size;
        }

        listed.push_back(std::move(entry));
    }

    return scanned(folder, listed, on, readers);
}

}
