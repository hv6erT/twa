#include "imdb.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <iterator>
#include <tuple>
#include <utility>

#include "tal/archive.hpp"
#include "tal/executor.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

// IMDb's own files for personal use (datasets.imdbws.com), made into an index of twa's own. The
// index keeps the films and the series (no adult titles), their titles in the regions twa speaks
// for (PL, US, GB, the world) and the original, their episodes and their ratings. Its tables of
// whole titles and of words, both as 64-bit hashes of the normalized text, come into memory; the
// titles, their texts and their episodes are read from the file as they are asked for.
//
// The file, little-endian: a head of 112 bytes ("TWAIMDB1", the counts of titles, keys and words,
// the version 2, the place of each section, the date of the files); the numbers of the titles in
// order (u32); the titles (48 bytes each, their genres a mask of `imdb_genres` in the last four);
// the keys (hash u64, title u32); the words (hash u64, start u32, count u32); the postings of the
// words (title u32, in order); the episodes (season, number, minutes u16, a padding u16, title
// text u32); the other titles of each title (text u32); the genres (how many titles have 10 000
// votes and more, then how many of them have each genre, u32 each); the texts (length u16, then
// the bytes), the empty text first. An index of version 1 has a head of 104 bytes without the
// place of the genres, and titles without them; it is read as it is.
namespace twa {

namespace {

constexpr std::string_view magic = "TWAIMDB1";
constexpr std::size_t head_size = 112;
constexpr std::size_t first_head_size = 104;
constexpr std::uint32_t index_version = 2;
constexpr std::uint32_t counted_votes = 10'000;
constexpr std::size_t title_size = 48;
constexpr std::size_t key_size = 12;
constexpr std::size_t word_size = 16;
constexpr std::size_t episode_size = 12;
constexpr std::uint32_t no_text = 0xFFFFFFFFU;
constexpr std::size_t piece = std::size_t{1} << 20;

// The regions whose titles the index keeps besides the original.
constexpr std::array<std::string_view, 4> regions{"PL", "US", "GB", "XWW"};

// The kinds of title the index keeps: films, then series.
constexpr std::array<std::string_view, 4> film_kinds{"movie", "tvMovie", "tvSpecial", "video"};
constexpr std::array<std::string_view, 2> series_kinds{"tvSeries", "tvMiniSeries"};

// The fields of a line of IMDb's files, split at the tabs.
std::vector<std::string_view> fields_of(std::string_view line) {
    std::vector<std::string_view> made;
    std::size_t from = 0;

    for (;;) {
        const std::size_t tab = line.find('\t', from);

        made.push_back(line.substr(from, tab == std::string_view::npos ? std::string_view::npos : tab - from));

        if (tab == std::string_view::npos) break;

        from = tab + 1;
    }

    return made;
}

// A whole number of a field, none for "\N" or anything else.
std::optional<std::uint32_t> whole(std::string_view field) {
    std::uint32_t made = 0;
    const auto [end, why] = std::from_chars(field.data(), field.data() + field.size(), made);

    if (field.empty() || why != std::errc{} || end != field.data() + field.size()) return std::nullopt;

    return made;
}

// A whole number of a field cut to what 16 bits hold, 0 for none.
std::uint16_t small(std::string_view field) { return static_cast<std::uint16_t>(std::min<std::uint32_t>(whole(field).value_or(0), 0xFFFFU)); }

// A field as text, "\N" as nothing.
std::string_view text_of(std::string_view field) { return field == "\\N" ? std::string_view{} : field; }

// The 64-bit FNV-1a hash of `text`.
std::uint64_t hashed(std::string_view text) {
    std::uint64_t made = 14695981039346656037ULL;

    for (const char one : text) {
        made ^= static_cast<std::uint8_t>(one);
        made *= 1099511628211ULL;
    }

    return made;
}

// The words of a normalized title, which one space parts.
std::vector<std::string_view> words_in(std::string_view normal) {
    std::vector<std::string_view> made;
    std::size_t from = 0;

    while (from < normal.size()) {
        const std::size_t space = std::min(normal.find(' ', from), normal.size());

        if (space > from) made.push_back(normal.substr(from, space - from));

        from = space + 1;
    }

    return made;
}

// Whether an episode's title only numbers it ("Episode #1.2", "Episode 3"), as IMDb fills in
// where it knows no title.
bool numbering(std::string_view title) {
    if (!title.starts_with("Episode ")) return false;

    title.remove_prefix(8);

    if (title.starts_with('#')) title.remove_prefix(1);

    return !title.empty() && std::all_of(title.begin(), title.end(), [](char one) { return (one >= '0' && one <= '9') || one == '.'; });
}

// Appends `value` in `much` bytes, the lowest first.
void put(tal::Bytes& into, std::uint64_t value, std::size_t much) {
    for (std::size_t at = 0; at < much; ++at) into.push_back(static_cast<std::byte>((value >> (8 * at)) & 0xFFU));
}

// The number in `much` bytes of `from` at `at`, the lowest first.
std::uint64_t got(const tal::Bytes& from, std::size_t at, std::size_t much) {
    std::uint64_t made = 0;

    for (std::size_t one = much; one > 0; --one) made = (made << 8) | std::to_integer<std::uint64_t>(from[at + one - 1]);

    return made;
}

// Exactly `much` bytes of `file` from `at`, read in pieces; a file that ends first is malformed.
tal::Task<tal::Bytes> whole_read(tal::fs::File file, std::uint64_t at, std::uint64_t much) {
    tal::Bytes made;

    made.reserve(static_cast<std::size_t>(much));

    while (made.size() < much) {
        tal::Bytes part = co_await file.read(at + made.size(), static_cast<std::size_t>(std::min<std::uint64_t>(much - made.size(), piece)));

        if (part.empty()) throw tal::Trouble{tal::Kind::malformed, "The index of IMDb is cut short."};

        made.insert(made.end(), part.begin(), part.end());
    }

    co_return made;
}

// The places of the sections of the index, as its head gives them.
struct Places {
    std::uint64_t numbers = 0;
    std::uint64_t titles = 0;
    std::uint64_t keys = 0;
    std::uint64_t words = 0;
    std::uint64_t postings = 0;
    std::uint64_t episodes = 0;
    std::uint64_t others = 0;
    std::uint64_t genres = 0;
    std::uint64_t texts = 0;
};

// The mask of the genres IMDb lists in `field` ("Crime,Drama"), those of `imdb_genres`.
std::uint32_t genres_masked(std::string_view field) {
    std::uint32_t made = 0;

    for (std::size_t from = 0; from <= field.size();) {
        const std::size_t to = std::min(field.find(',', from), field.size());
        const std::string_view one = field.substr(from, to - from);
        const auto found = std::find(imdb_genres.begin(), imdb_genres.end(), one);

        if (found != imdb_genres.end()) made |= std::uint32_t{1} << static_cast<std::uint32_t>(found - imdb_genres.begin());

        from = to + 1;
    }

    return made;
}

}

// The folder IMDb's files and twa's index of them stand in: "imdb" beside the settings file, none
// without one.
tal::Path imdb_folder(const tal::Path& settings_file) { return settings_file.empty() ? tal::Path{} : settings_file.parent() / "imdb"; }

// The number of an IMDb title ("tt0133093" is 133093), none for anything else.
std::optional<std::uint32_t> imdb_number(std::string_view id) {
    if (!id.starts_with("tt") || id.size() < 3) return std::nullopt;

    return whole(id.substr(2));
}

// The IMDb title of `number`, at least seven digits after "tt".
std::string imdb_id(std::uint32_t number) {
    std::string digits = std::to_string(number);

    if (digits.size() < 7) digits.insert(0, 7 - digits.size(), '0');

    return "tt" + digits;
}

// What the index is made of while IMDb's files are read: the ratings, the numbers of the episodes,
// the titles kept and their episodes, the other titles, and their texts in one pool.
struct ImdbBuilding::Held {
    struct Rating {
        std::uint32_t number = 0;
        std::uint16_t rating = 0;
        std::uint32_t votes = 0;
    };

    struct Numbered {
        std::uint32_t episode = 0;
        std::uint32_t parent = 0;
        std::uint16_t season = 0;
        std::uint16_t number = 0;
    };

    struct Title {
        std::uint32_t number = 0;
        Form form = Form::film;
        std::uint16_t start = 0;
        std::uint16_t end = 0;
        std::uint16_t runtime = 0;
        std::uint16_t rating = 0;
        std::uint32_t votes = 0;
        std::uint32_t primary = 0;
        std::uint32_t original = 0;
        std::uint32_t others_at = 0;
        std::uint32_t others = 0;
        std::uint32_t episodes_at = 0;
        std::uint32_t episodes = 0;
        std::uint32_t genres = 0;
    };

    struct Episode {
        std::uint32_t parent = 0;
        std::uint16_t season = 0;
        std::uint16_t number = 0;
        std::uint16_t runtime = 0;
        std::uint32_t title = no_text;
    };

    std::vector<Rating> ratings;
    std::vector<Numbered> numbered;
    bool numbers_sorted = false;
    std::vector<Title> titles;
    bool titles_sorted = false;
    std::vector<Episode> episodes;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> others;
    std::string pool = std::string(2, '\0');

    // The text `given` put in the pool, its place there; the empty text at 0.
    std::uint32_t kept(std::string_view given) {
        if (given.empty()) return 0;

        const std::size_t much = std::min<std::size_t>(given.size(), 0xFFFFU);
        const auto at = static_cast<std::uint32_t>(pool.size());

        pool.push_back(static_cast<char>(much & 0xFFU));
        pool.push_back(static_cast<char>(much >> 8));
        pool.append(given.substr(0, much));

        return at;
    }

    // The text at `at` in the pool.
    [[nodiscard]] std::string_view text(std::uint32_t at) const {
        const std::size_t much = static_cast<std::uint8_t>(pool[at]) | (static_cast<std::size_t>(static_cast<std::uint8_t>(pool[at + 1])) << 8);

        return std::string_view{pool}.substr(at + 2, much);
    }

    // The place of the title of `number` among those kept, once they are in order.
    [[nodiscard]] std::optional<std::size_t> title_of(std::uint32_t number) const {
        const auto found = std::lower_bound(titles.begin(), titles.end(), number, [](const Title& one, std::uint32_t wanted) { return one.number < wanted; });

        if (found == titles.end() || found->number != number) return std::nullopt;

        return static_cast<std::size_t>(found - titles.begin());
    }
};

// A building with nothing read yet.
ImdbBuilding::ImdbBuilding() : held_(std::make_unique<Held>()) {}

ImdbBuilding::~ImdbBuilding() = default;

// A line of title.ratings: tconst, averageRating, numVotes.
void ImdbBuilding::rated(std::string_view line) {
    const std::vector<std::string_view> fields = fields_of(line);

    if (fields.size() < 3) return;

    const std::optional<std::uint32_t> number = imdb_number(fields[0]);
    double rating = 0.0;
    const auto [end, why] = std::from_chars(fields[1].data(), fields[1].data() + fields[1].size(), rating);

    if (!number || why != std::errc{} || rating <= 0.0) return;

    held_->ratings.push_back(Held::Rating{*number, static_cast<std::uint16_t>(rating * 10.0 + 0.5), whole(fields[2]).value_or(0)});
}

// A line of title.episode: tconst, parentTconst, seasonNumber, episodeNumber; one without its season
// or its number is left out.
void ImdbBuilding::numbered(std::string_view line) {
    const std::vector<std::string_view> fields = fields_of(line);

    if (fields.size() < 4) return;

    const std::optional<std::uint32_t> episode = imdb_number(fields[0]);
    const std::optional<std::uint32_t> parent = imdb_number(fields[1]);
    const std::optional<std::uint32_t> season = whole(fields[2]);
    const std::optional<std::uint32_t> number = whole(fields[3]);

    if (!episode || !parent || !season || !number) return;

    held_->numbered.push_back(Held::Numbered{*episode, *parent, static_cast<std::uint16_t>(std::min<std::uint32_t>(*season, 0xFFFFU)), static_cast<std::uint16_t>(std::min<std::uint32_t>(*number, 0xFFFFU))});
}

// A line of title.basics: tconst, titleType, primaryTitle, originalTitle, isAdult, startYear,
// endYear, runtimeMinutes, genres. A film or a series is kept with its rating; an episode numbered
// in title.episode is kept with its title (none where IMDb only numbers it) and length.
void ImdbBuilding::described(std::string_view line) {
    const std::vector<std::string_view> fields = fields_of(line);

    if (fields.size() < 8 || fields[4] == "1") return;

    const std::optional<std::uint32_t> number = imdb_number(fields[0]);

    if (!number) return;

    const std::string_view kind = fields[1];

    if (kind == "tvEpisode") {
        if (!held_->numbers_sorted) {
            std::sort(held_->numbered.begin(), held_->numbered.end(), [](const Held::Numbered& one, const Held::Numbered& other) { return one.episode < other.episode; });
            held_->numbers_sorted = true;
        }

        const auto found = std::lower_bound(held_->numbered.begin(), held_->numbered.end(), *number, [](const Held::Numbered& one, std::uint32_t wanted) { return one.episode < wanted; });

        if (found == held_->numbered.end() || found->episode != *number) return;

        const std::string_view title = text_of(fields[2]);

        held_->episodes.push_back(Held::Episode{found->parent, found->season, found->number, small(fields[7]), title.empty() || numbering(title) ? no_text : held_->kept(title)});

        return;
    }

    const bool film = std::find(film_kinds.begin(), film_kinds.end(), kind) != film_kinds.end();
    const bool series = std::find(series_kinds.begin(), series_kinds.end(), kind) != series_kinds.end();

    if (!film && !series) return;

    Held::Title made;

    made.number = *number;
    made.form = series ? Form::series : Form::film;
    made.start = small(fields[5]);
    made.end = small(fields[6]);
    made.runtime = small(fields[7]);
    made.primary = held_->kept(text_of(fields[2]));
    made.original = text_of(fields[3]) == text_of(fields[2]) ? made.primary : held_->kept(text_of(fields[3]));

    if (fields.size() > 8) made.genres = genres_masked(fields[8]);

    held_->titles.push_back(made);
}

// A line of title.akas: titleId, ordering, title, region, language, types, attributes,
// isOriginalTitle. A title of a region twa keeps, or the original, of a title kept and other than
// its own titles, is kept among its other titles.
void ImdbBuilding::titled(std::string_view line) {
    const std::vector<std::string_view> fields = fields_of(line);

    if (fields.size() < 8) return;

    if (!held_->titles_sorted) {
        std::sort(held_->titles.begin(), held_->titles.end(), [](const Held::Title& one, const Held::Title& other) { return one.number < other.number; });
        held_->titles_sorted = true;
    }

    const std::optional<std::uint32_t> number = imdb_number(fields[0]);
    const std::string_view title = text_of(fields[2]);

    if (!number || title.empty()) return;

    if (fields[7] != "1" && std::find(regions.begin(), regions.end(), fields[3]) == regions.end()) return;

    const std::optional<std::size_t> at = held_->title_of(*number);

    if (!at) return;

    const Held::Title& one = held_->titles[*at];

    if (title == held_->text(one.primary) || title == held_->text(one.original)) return;

    held_->others.emplace_back(static_cast<std::uint32_t>(*at), held_->kept(title));
}

// How many titles were kept.
std::size_t ImdbBuilding::titles() const { return held_->titles.size(); }

// The index written into `into`, its files dated `date`: the titles in order with their ratings,
// other titles and episodes, the keys of every title they go by, the words, then the texts.
tal::Task<void> ImdbBuilding::written(tal::fs::File into, std::string date) {
    Held& held = *held_;

    std::sort(held.titles.begin(), held.titles.end(), [](const Held::Title& one, const Held::Title& other) { return one.number < other.number; });
    std::sort(held.ratings.begin(), held.ratings.end(), [](const Held::Rating& one, const Held::Rating& other) { return one.number < other.number; });

    for (Held::Title& one : held.titles) {
        const auto rated = std::lower_bound(held.ratings.begin(), held.ratings.end(), one.number, [](const Held::Rating& rating, std::uint32_t wanted) { return rating.number < wanted; });

        if (rated != held.ratings.end() && rated->number == one.number) {
            one.rating = rated->rating;
            one.votes = rated->votes;
        }
    }

    held.ratings = {};
    held.numbered = {};

    // How many titles much voted for have each genre.
    std::vector<std::uint32_t> genres(imdb_genres.size() + 1, 0);

    for (const Held::Title& one : held.titles) {
        if (one.votes < counted_votes) continue;

        ++genres[0];

        for (std::size_t genre = 0; genre < imdb_genres.size(); ++genre)
            if ((one.genres >> genre) & 1U) ++genres[genre + 1];
    }

    // The other titles, grouped by title, each text once.
    std::sort(held.others.begin(), held.others.end(), [&held](const auto& one, const auto& other) {
        if (one.first != other.first) return one.first < other.first;

        return held.text(one.second) < held.text(other.second);
    });
    held.others.erase(std::unique(held.others.begin(), held.others.end(), [&held](const auto& one, const auto& other) { return one.first == other.first && held.text(one.second) == held.text(other.second); }),
                      held.others.end());

    for (std::size_t at = 0; at < held.others.size();) {
        std::size_t upto = at;

        while (upto < held.others.size() && held.others[upto].first == held.others[at].first) ++upto;

        held.titles[held.others[at].first].others_at = static_cast<std::uint32_t>(at);
        held.titles[held.others[at].first].others = static_cast<std::uint32_t>(upto - at);
        at = upto;
    }

    // The episodes of the series kept, in order of season and number.
    std::sort(held.episodes.begin(), held.episodes.end(), [](const Held::Episode& one, const Held::Episode& other) {
        return std::tie(one.parent, one.season, one.number) < std::tie(other.parent, other.season, other.number);
    });

    std::vector<Held::Episode> episodes;

    for (std::size_t at = 0; at < held.episodes.size();) {
        std::size_t upto = at;

        while (upto < held.episodes.size() && held.episodes[upto].parent == held.episodes[at].parent) ++upto;

        if (const std::optional<std::size_t> parent = held.title_of(held.episodes[at].parent); parent && held.titles[*parent].form == Form::series) {
            held.titles[*parent].episodes_at = static_cast<std::uint32_t>(episodes.size());
            held.titles[*parent].episodes = static_cast<std::uint32_t>(upto - at);
            episodes.insert(episodes.end(), held.episodes.begin() + static_cast<std::ptrdiff_t>(at), held.episodes.begin() + static_cast<std::ptrdiff_t>(upto));
        }

        at = upto;
    }

    held.episodes = {};

    // The keys of the titles, whole, and their words.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> keys;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> words;

    for (std::size_t at = 0; at < held.titles.size(); ++at) {
        const Held::Title& one = held.titles[at];
        std::vector<std::string> normals{normalized(held.text(one.primary)), normalized(held.text(one.original))};

        for (std::uint32_t other = 0; other < one.others; ++other) normals.push_back(normalized(held.text(held.others[one.others_at + other].second)));

        std::sort(normals.begin(), normals.end());
        normals.erase(std::unique(normals.begin(), normals.end()), normals.end());

        std::vector<std::uint64_t> hashes;

        for (const std::string& normal : normals) {
            if (normal.empty()) continue;

            keys.emplace_back(hashed(normal), static_cast<std::uint32_t>(at));

            for (const std::string_view word : words_in(normal)) hashes.push_back(hashed(word));
        }

        std::sort(hashes.begin(), hashes.end());
        hashes.erase(std::unique(hashes.begin(), hashes.end()), hashes.end());

        for (const std::uint64_t hash : hashes) words.emplace_back(hash, static_cast<std::uint32_t>(at));
    }

    std::sort(keys.begin(), keys.end());
    std::sort(words.begin(), words.end());

    std::size_t distinct = 0;

    for (std::size_t at = 0; at < words.size(); ++at)
        if (at == 0 || words[at].first != words[at - 1].first) ++distinct;

    // The head, then each section in its turn, a piece at a time.
    Places places;

    places.numbers = head_size;
    places.titles = places.numbers + 4 * held.titles.size();
    places.keys = places.titles + title_size * held.titles.size();
    places.words = places.keys + key_size * keys.size();
    places.postings = places.words + word_size * distinct;
    places.episodes = places.postings + 4 * words.size();
    places.others = places.episodes + episode_size * episodes.size();
    places.genres = places.others + 4 * held.others.size();
    places.texts = places.genres + 4 * genres.size();

    tal::Bytes out;
    std::uint64_t at_file = 0;
    const auto flush = [&into, &out, &at_file](bool all) -> tal::Task<void> {
        if (out.empty() || (!all && out.size() < piece)) co_return;

        const std::uint64_t at = at_file;

        at_file += out.size();

        co_await into.write(at, std::exchange(out, tal::Bytes{}));
    };

    out.insert(out.end(), reinterpret_cast<const std::byte*>(magic.data()), reinterpret_cast<const std::byte*>(magic.data()) + magic.size());
    put(out, held.titles.size(), 4);
    put(out, keys.size(), 4);
    put(out, distinct, 4);
    put(out, index_version, 4);

    for (const std::uint64_t place : {places.numbers, places.titles, places.keys, places.words, places.postings, places.episodes, places.others, places.genres, places.texts}) put(out, place, 8);

    std::string dated = date.substr(0, 16);

    dated.resize(16, '\0');
    out.insert(out.end(), reinterpret_cast<const std::byte*>(dated.data()), reinterpret_cast<const std::byte*>(dated.data()) + dated.size());

    for (const Held::Title& one : held.titles) {
        put(out, one.number, 4);
        co_await flush(false);
    }

    for (const Held::Title& one : held.titles) {
        put(out, one.number, 4);
        put(out, one.form == Form::series ? 1 : 0, 1);
        put(out, 0, 1);
        put(out, one.start, 2);
        put(out, one.end, 2);
        put(out, one.runtime, 2);
        put(out, one.rating, 2);
        put(out, 0, 2);
        put(out, one.votes, 4);
        put(out, one.primary, 4);
        put(out, one.original, 4);
        put(out, one.others_at, 4);
        put(out, one.others, 4);
        put(out, one.episodes_at, 4);
        put(out, one.episodes, 4);
        put(out, one.genres, 4);
        co_await flush(false);
    }

    for (const auto& [hash, title] : keys) {
        put(out, hash, 8);
        put(out, title, 4);
        co_await flush(false);
    }

    for (std::size_t at = 0; at < words.size();) {
        std::size_t upto = at;

        while (upto < words.size() && words[upto].first == words[at].first) ++upto;

        put(out, words[at].first, 8);
        put(out, at, 4);
        put(out, upto - at, 4);
        co_await flush(false);
        at = upto;
    }

    for (const auto& one : words) {
        put(out, one.second, 4);
        co_await flush(false);
    }

    for (const Held::Episode& one : episodes) {
        put(out, one.season, 2);
        put(out, one.number, 2);
        put(out, one.runtime, 2);
        put(out, 0, 2);
        put(out, one.title, 4);
        co_await flush(false);
    }

    for (const auto& one : held.others) {
        put(out, one.second, 4);
        co_await flush(false);
    }

    for (const std::uint32_t count : genres) put(out, count, 4);

    co_await flush(true);

    for (std::size_t at = 0; at < held.pool.size(); at += piece) {
        const std::string_view part = std::string_view{held.pool}.substr(at, piece);

        out.assign(reinterpret_cast<const std::byte*>(part.data()), reinterpret_cast<const std::byte*>(part.data()) + part.size());
        co_await flush(true);
    }

    co_await into.flush();
}

// IMDb's four files in `folder` read in turn, each unpacked as it comes, its first line (the
// names of the fields) passed, the bytes counted in `progress`, resting while `pause` is held; the
// index written beside them through a file of its own, which takes the old one's place only once it
// is whole. The work goes on the pool.
tal::Task<void> imdb_built(tal::Port<tal::fs::Files> files, tal::Path folder, std::string date, tal::Progress* progress, const tal::Pause* pause) {
    ImdbBuilding building;

    co_await tal::to(tal::pool());

    for (std::size_t which = 0; which < imdb_files.size(); ++which) {
        const tal::fs::File file = co_await files->open(folder / std::string{imdb_files[which]}, tal::fs::Mode::read);
        const std::uint64_t size = co_await file.size();
        tal::archive::Gunzip unpacking;
        std::string rest;
        bool headed = false;

        for (std::uint64_t at = 0; at < size;) {
            tal::Bytes part = co_await file.read(at, piece);

            co_await tal::to(tal::pool());

            if (part.empty()) throw tal::Trouble{tal::Kind::malformed, "The file ends before its size.", std::string{imdb_files[which]}};

            at += part.size();

            if (progress != nullptr) progress->add(part.size());

            if (pause != nullptr && pause->held()) (void)pause->rested(nullptr);

            const tal::Bytes unpacked = unpacking.fed(part);

            rest.append(reinterpret_cast<const char*>(unpacked.data()), unpacked.size());

            std::size_t from = 0;

            for (std::size_t end = rest.find('\n'); end != std::string::npos; end = rest.find('\n', from)) {
                std::string_view line = std::string_view{rest}.substr(from, end - from);

                if (line.ends_with('\r')) line.remove_suffix(1);

                from = end + 1;

                if (!headed) {
                    headed = true;

                    continue;
                }

                switch (which) {
                    case 0: building.rated(line); break;
                    case 1: building.numbered(line); break;
                    case 2: building.described(line); break;
                    default: building.titled(line); break;
                }
            }

            rest.erase(0, from);
        }

        if (!unpacking.ended()) throw tal::Trouble{tal::Kind::malformed, "The file is cut short.", std::string{imdb_files[which]}};
    }

    const tal::Path index = folder / std::string{imdb_index_name};
    const tal::Path part = folder / (std::string{imdb_index_name} + ".part");
    tal::fs::File into = co_await files->open(part, tal::fs::Mode::truncate);

    co_await building.written(into, std::move(date));
    into.close();
    co_await files->move(part, index, tal::fs::Moving{tal::fs::Conflict::replace});
}

// The date of the files the index in `folder` was made of, read from its head alone; none without
// an index there, or for a file that is not one.
tal::Task<std::optional<std::string>> imdb_dated(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::optional<tal::Bytes> head_read;

    try {
        head_read = co_await files->read(folder / std::string{imdb_index_name}, tal::fs::Range{0, head_size});
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    if (!head_read) co_return std::nullopt;

    const tal::Bytes& head = *head_read;

    if (head.size() < first_head_size || std::memcmp(head.data(), magic.data(), magic.size()) != 0) co_return std::nullopt;

    const std::uint64_t version = got(head, 20, 4);

    if ((version != 1 && version != index_version) || (version == index_version && head.size() < head_size)) co_return std::nullopt;

    std::string date{reinterpret_cast<const char*>(head.data()) + (version == 1 ? 88 : 96), 16};

    date.resize(date.find('\0') == std::string::npos ? date.size() : date.find('\0'));

    co_return date;
}

// The index in memory: the file, the places of its sections, the numbers of its titles in order,
// its keys and its words.
struct ImdbIndex::Held {
    struct Key {
        std::uint64_t hash = 0;
        std::uint32_t title = 0;
    };

    struct Word {
        std::uint64_t hash = 0;
        std::uint32_t start = 0;
        std::uint32_t count = 0;
    };

    tal::fs::File file;
    Places places;
    std::string date;
    std::vector<std::uint32_t> genres;
    std::vector<std::uint32_t> numbers;
    std::vector<Key> keys;
    std::vector<Word> words;
};

ImdbIndex::ImdbIndex(std::unique_ptr<Held> held) : held_(std::move(held)) {}

ImdbIndex::~ImdbIndex() = default;

// The index in `file` opened: its head, then the numbers, the keys, the words and (of version 2)
// the counts of the genres read into memory. Throws `Trouble`: not found, or malformed for a file
// that is not twa's index of IMDb.
tal::Task<std::shared_ptr<ImdbIndex>> ImdbIndex::opened(tal::Port<tal::fs::Files> files, tal::Path file) {
    auto held = std::make_unique<Held>();

    held->file = co_await files->open(file, tal::fs::Mode::read);

    const tal::Bytes head = co_await held->file.read(0, head_size);
    const std::uint64_t version = head.size() >= first_head_size ? got(head, 20, 4) : 0;

    if (head.size() < first_head_size || std::memcmp(head.data(), magic.data(), magic.size()) != 0 || (version != 1 && version != index_version) || (version == index_version && head.size() != head_size))
        throw tal::Trouble{tal::Kind::malformed, "Not twa's index of IMDb.", file.text()};

    const auto titles = static_cast<std::size_t>(got(head, 8, 4));
    const auto keys = static_cast<std::size_t>(got(head, 12, 4));
    const auto words = static_cast<std::size_t>(got(head, 16, 4));
    std::vector<std::uint64_t*> places{&held->places.numbers, &held->places.titles, &held->places.keys, &held->places.words, &held->places.postings, &held->places.episodes, &held->places.others};

    if (version == index_version) places.push_back(&held->places.genres);

    places.push_back(&held->places.texts);

    for (std::size_t at = 0; at < places.size(); ++at) *places[at] = got(head, 24 + 8 * at, 8);

    held->date = std::string{reinterpret_cast<const char*>(head.data()) + 24 + 8 * places.size(), 16};
    held->date.resize(held->date.find('\0') == std::string::npos ? held->date.size() : held->date.find('\0'));

    const tal::Bytes numbers = co_await whole_read(held->file, held->places.numbers, 4 * titles);

    held->numbers.reserve(titles);

    for (std::size_t at = 0; at < titles; ++at) held->numbers.push_back(static_cast<std::uint32_t>(got(numbers, 4 * at, 4)));

    const tal::Bytes keyed = co_await whole_read(held->file, held->places.keys, key_size * keys);

    held->keys.reserve(keys);

    for (std::size_t at = 0; at < keys; ++at) held->keys.push_back(Held::Key{got(keyed, key_size * at, 8), static_cast<std::uint32_t>(got(keyed, key_size * at + 8, 4))});

    const tal::Bytes worded = co_await whole_read(held->file, held->places.words, word_size * words);

    held->words.reserve(words);

    for (std::size_t at = 0; at < words; ++at)
        held->words.push_back(Held::Word{got(worded, word_size * at, 8), static_cast<std::uint32_t>(got(worded, word_size * at + 8, 4)), static_cast<std::uint32_t>(got(worded, word_size * at + 12, 4))});

    if (version == index_version) {
        const tal::Bytes counted = co_await whole_read(held->file, held->places.genres, 4 * (imdb_genres.size() + 1));

        for (std::size_t at = 0; at <= imdb_genres.size(); ++at) held->genres.push_back(static_cast<std::uint32_t>(got(counted, 4 * at, 4)));
    }

    co_return std::make_shared<ImdbIndex>(std::move(held));
}

// The date of the files the index was made of.
const std::string& ImdbIndex::date() const { return held_->date; }

// How many titles with 10 000 votes and more the index holds, then how many of them have each of
// `imdb_genres`; none of an index of version 1.
const std::vector<std::uint32_t>& ImdbIndex::genres() const { return held_->genres; }

// How many titles the index holds.
std::size_t ImdbIndex::size() const { return held_->numbers.size(); }

// The text at `at` among the texts.
tal::Task<std::string> ImdbIndex::text_at(std::uint32_t at) {
    if (at == no_text || at == 0) co_return std::string{};

    const tal::Bytes head = co_await whole_read(held_->file, held_->places.texts + at, 2);

    if (head.size() != 2) co_return std::string{};

    const auto much = static_cast<std::size_t>(got(head, 0, 2));
    const tal::Bytes body = co_await whole_read(held_->file, held_->places.texts + at + 2, much);

    co_return std::string{reinterpret_cast<const char*>(body.data()), body.size()};
}

// The title at `at` among the titles, with its texts.
tal::Task<ImdbTitle> ImdbIndex::title_at(std::uint32_t at) {
    const tal::Bytes record = co_await whole_read(held_->file, held_->places.titles + title_size * at, title_size);

    ImdbTitle made;
    const auto primary = static_cast<std::uint32_t>(got(record, 20, 4));
    const auto original = static_cast<std::uint32_t>(got(record, 24, 4));
    const auto others_at = static_cast<std::uint32_t>(got(record, 28, 4));
    const auto others = static_cast<std::uint32_t>(got(record, 32, 4));

    made.id = imdb_id(static_cast<std::uint32_t>(got(record, 0, 4)));
    made.form = got(record, 4, 1) == 1 ? Form::series : Form::film;

    if (const auto start = static_cast<int>(got(record, 6, 2)); start != 0) made.start = start;

    if (const auto end = static_cast<int>(got(record, 8, 2)); end != 0) made.end = end;

    if (const auto runtime = got(record, 10, 2); runtime != 0) made.runtime = std::chrono::minutes{runtime};

    if (const auto rating = got(record, 12, 2); rating != 0) made.rating = static_cast<double>(rating) / 10.0;

    made.votes = static_cast<std::uint32_t>(got(record, 16, 4));
    made.episodes = static_cast<std::uint32_t>(got(record, 40, 4));
    made.genres = static_cast<std::uint32_t>(got(record, 44, 4));
    made.title = co_await text_at(primary);
    made.original = original == primary ? made.title : co_await text_at(original);

    if (others > 0) {
        const tal::Bytes places = co_await whole_read(held_->file, held_->places.others + 4 * std::uint64_t{others_at}, 4 * std::uint64_t{others});

        for (std::size_t one = 0; one + 4 <= places.size(); one += 4) made.others.push_back(co_await text_at(static_cast<std::uint32_t>(got(places, one, 4))));
    }

    co_return made;
}

// The titles the word of hash `word` stands in, in order; none for a word no title has.
tal::Task<std::vector<std::uint32_t>> ImdbIndex::posted(std::uint64_t word) {
    const auto found = std::lower_bound(held_->words.begin(), held_->words.end(), word, [](const Held::Word& one, std::uint64_t wanted) { return one.hash < wanted; });
    std::vector<std::uint32_t> made;

    if (found == held_->words.end() || found->hash != word) co_return made;

    const tal::Bytes list = co_await whole_read(held_->file, held_->places.postings + 4 * std::uint64_t{found->start}, 4 * std::uint64_t{found->count});

    made.reserve(list.size() / 4);

    for (std::size_t at = 0; at + 4 <= list.size(); at += 4) made.push_back(static_cast<std::uint32_t>(got(list, at, 4)));

    co_return made;
}

namespace {

// Whether the title `one` is of `form` and, with a `year`, began within a year of it or, a series,
// ran through it.
bool fitting_year(const ImdbTitle& one, Form form, std::optional<int> year) {
    if (one.form != form) return false;

    if (!year || !one.start) return true;

    if (*one.start >= *year - 1 && *one.start <= *year + 1) return true;

    return form == Form::series && *one.start <= *year && one.end.value_or(*one.start) >= *year;
}

}

// The titles at `places` of `form` and fitting `year`, each once, the most voted first, at most
// `most`.
tal::Task<std::vector<ImdbTitle>> ImdbIndex::fitting(Form form, std::optional<int> year, std::vector<std::uint32_t> places, std::size_t most) {
    std::sort(places.begin(), places.end());
    places.erase(std::unique(places.begin(), places.end()), places.end());

    std::vector<ImdbTitle> found;

    for (const std::uint32_t at : places) {
        ImdbTitle one = co_await title_at(at);

        if (fitting_year(one, form, year)) found.push_back(std::move(one));
    }

    std::stable_sort(found.begin(), found.end(), [](const ImdbTitle& one, const ImdbTitle& other) { return one.votes > other.votes; });

    if (found.size() > most) found.resize(most);

    co_return found;
}

// At most `most` titles of `form` going by `title`, the most voted first: those whose title,
// original title or other title is the same once normalized; failing those, the titles holding
// every word of it, from the rarest word. A `year` keeps those that began within a year of it, and
// series that ran through it.
tal::Task<std::vector<ImdbTitle>> ImdbIndex::sought(Form form, std::string title, std::optional<int> year, std::size_t most) {
    const std::string normal = normalized(title);
    std::vector<ImdbTitle> made;

    if (normal.empty() || most == 0) co_return made;

    const std::uint64_t whole = hashed(normal);
    std::vector<std::uint32_t> places;

    for (auto at = std::lower_bound(held_->keys.begin(), held_->keys.end(), whole, [](const Held::Key& one, std::uint64_t wanted) { return one.hash < wanted; });
         at != held_->keys.end() && at->hash == whole; ++at)
        places.push_back(at->title);

    if (!places.empty()) {
        made = co_await fitting(form, year, std::move(places), most);

        if (!made.empty()) co_return made;
    }

    std::vector<std::pair<std::uint32_t, std::uint64_t>> counted;

    for (const std::string_view word : words_in(normal)) {
        const std::uint64_t hash = hashed(word);
        const auto found = std::lower_bound(held_->words.begin(), held_->words.end(), hash, [](const Held::Word& one, std::uint64_t wanted) { return one.hash < wanted; });

        if (found == held_->words.end() || found->hash != hash) co_return made;

        counted.emplace_back(found->count, hash);
    }

    std::sort(counted.begin(), counted.end());

    std::vector<std::uint32_t> common = co_await posted(counted.front().second);

    for (std::size_t at = 1; at < counted.size() && !common.empty(); ++at) {
        const std::vector<std::uint32_t> other = co_await posted(counted[at].second);
        std::vector<std::uint32_t> both;

        std::set_intersection(common.begin(), common.end(), other.begin(), other.end(), std::back_inserter(both));
        common = std::move(both);
    }

    co_return co_await fitting(form, year, std::move(common), most);
}

// The title `id` ("tt0133093"), none when the index does not hold it.
tal::Task<std::optional<ImdbTitle>> ImdbIndex::found(std::string id) {
    const std::optional<std::uint32_t> number = imdb_number(id);

    if (!number) co_return std::nullopt;

    const auto at = std::lower_bound(held_->numbers.begin(), held_->numbers.end(), *number);

    if (at == held_->numbers.end() || *at != *number) co_return std::nullopt;

    co_return co_await title_at(static_cast<std::uint32_t>(at - held_->numbers.begin()));
}

// The episodes of the series `id`, in order of season and number; none for a film or a series the
// index does not hold.
tal::Task<std::vector<ImdbEpisode>> ImdbIndex::episodes(std::string id) {
    std::vector<ImdbEpisode> made;
    const std::optional<std::uint32_t> number = imdb_number(id);

    if (!number) co_return made;

    const auto at = std::lower_bound(held_->numbers.begin(), held_->numbers.end(), *number);

    if (at == held_->numbers.end() || *at != *number) co_return made;

    const tal::Bytes record = co_await whole_read(held_->file, held_->places.titles + title_size * static_cast<std::uint64_t>(at - held_->numbers.begin()), title_size);

    const auto start = static_cast<std::uint32_t>(got(record, 36, 4));
    const auto count = static_cast<std::uint32_t>(got(record, 40, 4));

    if (count == 0) co_return made;

    const tal::Bytes list = co_await whole_read(held_->file, held_->places.episodes + episode_size * std::uint64_t{start}, episode_size * std::uint64_t{count});

    for (std::size_t one = 0; one + episode_size <= list.size(); one += episode_size) {
        ImdbEpisode episode;

        episode.season = static_cast<int>(got(list, one, 2));
        episode.number = static_cast<int>(got(list, one + 2, 2));

        if (const auto runtime = got(list, one + 4, 2); runtime != 0) episode.runtime = std::chrono::minutes{runtime};

        episode.title = co_await text_at(static_cast<std::uint32_t>(got(list, one + 8, 4)));
        made.push_back(std::move(episode));
    }

    co_return made;
}

}
