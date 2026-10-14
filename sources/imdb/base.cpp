#include "imdb/base.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>
#include <utility>

#include "kit/kit.hpp"

// The local IMDb base on the disk: plain text, one record a line, fields split by tabs, in sorted
// files that a binary search reads without loading them. Each kind of record is spread over
// `buckets` files, so that building sorts one bucket in memory at a time and a lookup searches one
// file of a few megabytes:
//
//     titles/NN.tsv     id \t kind \t year \t end \t runtime \t genres \t primary \t original \t local
//                       a film or a series, in the bucket id % 32
//     keys/NN.tsv       key \t id       a title in the comparison form (`plained`), in the bucket of
//                                       the key's hash; one per title a work is known under
//     episodes/NN.tsv   parent \t season \t number \t id \t title
//                       an episode, in the bucket of its series' id % 32
//     state.tsv         when the base was made, how many records, which region the local titles are
//                       from, and the format
//
// Numbers that order the lines (ids, seasons, episode numbers) are padded with zeros, so the byte
// order of the lines is their numeric order, and a lookup by an id or a key is a search for the
// lines that begin with it. A missing field is empty.
namespace twa::sources::imdb {

namespace {

// The digits an id is padded to: IMDb ids have seven or eight digits, and ten hold any 32-bit one.
constexpr std::size_t id_digits = 10;

// The digits a season or an episode number is padded to.
constexpr std::size_t number_digits = 5;

// How many bytes a probe of the binary search reads at once.
constexpr std::size_t probe = 512;

// The number padded with zeros to `digits`.
std::string zeroed(std::uint64_t number, std::size_t digits) {
    std::string made = std::to_string(number);

    if (made.size() < digits) made.insert(0, digits - made.size(), '0');

    return made;
}

// The text with the characters that would break a line (tabs, line ends) as spaces.
std::string tidied(std::string_view text) {
    std::string made{text};

    std::replace_if(made.begin(), made.end(), [](char one) { return one == '\t' || one == '\n' || one == '\r'; }, ' ');

    return made;
}

// The field as a number, or nothing when it is empty or not a number.
std::optional<std::uint64_t> counted(std::string_view field) {
    std::uint64_t made = 0;

    const auto [end, why] = std::from_chars(field.data(), field.data() + field.size(), made);

    if (field.empty() || why != std::errc{} || end != field.data() + field.size()) return std::nullopt;

    return made;
}

// An optional number as a field: the digits, or empty.
std::string fielded(const std::optional<int>& number) { return number ? std::to_string(*number) : std::string{}; }

// The line that starts at `at`, without its line end, and the offset just past it; the last line
// of the file may lack a line end.
std::pair<std::string, std::uint64_t> line_at(std::ifstream& in, std::uint64_t at, std::uint64_t size) {
    std::string made;
    std::string block(probe, '\0');

    while (at < size) {
        in.clear();
        in.seekg(static_cast<std::streamoff>(at));
        in.read(block.data(), static_cast<std::streamsize>(std::min<std::uint64_t>(probe, size - at)));

        const auto got = static_cast<std::size_t>(in.gcount());

        if (got == 0) break;

        const std::string_view seen{block.data(), got};
        const std::size_t end = seen.find('\n');

        if (end != std::string_view::npos) {
            made.append(seen.substr(0, end));

            return {std::move(made), at + end + 1};
        }

        made.append(seen);
        at += got;
    }

    return {std::move(made), size};
}

// The offset of the first line that starts at `at` or later: zero, or just past the first line end
// at `at - 1` or later.
std::uint64_t start_of(std::ifstream& in, std::uint64_t at, std::uint64_t size) {
    if (at == 0) return 0;

    return line_at(in, at - 1, size).second;
}

// The lines that begin with `prefix` in the open sorted file of `size` bytes, at most `most`.
std::vector<std::string> sought_in(std::ifstream& in, std::uint64_t size, std::string_view prefix, std::size_t most) {
    std::vector<std::string> made;

    std::uint64_t low = 0;
    std::uint64_t high = size;

    while (low < high) {
        const std::uint64_t middle = low + (high - low) / 2;
        const std::uint64_t start = start_of(in, middle, size);

        if (start < size && line_at(in, start, size).first < prefix) low = middle + 1;
        else high = middle;
    }

    for (std::uint64_t at = start_of(in, low, size); at < size && made.size() < most;) {
        auto [line, next] = line_at(in, at, size);

        if (!line.starts_with(prefix)) break;

        made.push_back(std::move(line));
        at = next;
    }

    return made;
}

}

// The id padded for the base (133093 as 0000133093).
std::string padded(std::uint32_t id) { return zeroed(id, id_digits); }

// The number of an IMDb id ("tt0133093" is 133093), or nothing for any other text.
std::optional<std::uint32_t> numbered(std::string_view written) {
    if (!written.starts_with("tt") || written.size() < 3 || written.size() > 2 + id_digits) return std::nullopt;

    const std::optional<std::uint64_t> made = counted(written.substr(2));

    if (!made || *made == 0 || *made > UINT32_MAX) return std::nullopt;

    return static_cast<std::uint32_t>(*made);
}

// The id from its padded digits in the base, or nothing for anything else.
std::optional<std::uint32_t> unpadded(std::string_view digits) {
    const std::optional<std::uint64_t> made = counted(digits);

    if (!made || *made == 0 || *made > UINT32_MAX) return std::nullopt;

    return static_cast<std::uint32_t>(*made);
}

// The IMDb id of a number: "tt" and at least seven digits, as IMDb writes it.
std::string named(std::uint32_t id) { return "tt" + zeroed(id, 7); }

// The bucket of a key: its 32-bit FNV-1a hash modulo the number of buckets.
std::size_t hashed(std::string_view key) {
    std::uint32_t made = 2166136261u;

    for (const char one : key) {
        made ^= static_cast<unsigned char>(one);
        made *= 16777619u;
    }

    return made % buckets;
}

// The file of a bucket: folder/part/NN.tsv.
std::filesystem::path bucket(const std::filesystem::path& folder, std::string_view part, std::size_t which) {
    return folder / std::filesystem::path{std::string{part}} / std::filesystem::path{zeroed(which, 2) + ".tsv"};
}

// The fields of a line split by tabs, a trailing carriage return dropped.
std::vector<std::string_view> fields(std::string_view line) {
    if (line.ends_with('\r')) line.remove_suffix(1);

    std::vector<std::string_view> made;

    std::size_t from = 0;

    for (;;) {
        const std::size_t tab = line.find('\t', from);

        made.push_back(line.substr(from, tab == std::string_view::npos ? std::string_view::npos : tab - from));

        if (tab == std::string_view::npos) return made;

        from = tab + 1;
    }
}

// A field of an IMDb file as a number: nothing for "\N", for an empty field and for anything that
// is not a number up to a few million.
std::optional<int> whole(std::string_view field) {
    const std::optional<std::uint64_t> made = counted(field);

    if (!made || *made > 10'000'000) return std::nullopt;

    return static_cast<int>(*made);
}

// The region of a language tag in capitals ("pl-PL" is "PL"); empty without one.
std::string regional(std::string_view language) {
    const std::size_t dash = language.find('-');

    if (dash == std::string_view::npos) return {};

    std::string made{language.substr(dash + 1)};

    for (char& one : made)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return made;
}

// The state of the base in `base`, or nothing when there is no base there or it has another format.
std::optional<State> stated(const std::filesystem::path& base) {
    std::ifstream in{base / "state.tsv", std::ios::binary};

    if (!in) return std::nullopt;

    State made;
    bool formed = false;
    bool dated = false;

    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string_view> parts = fields(line);

        if (parts.size() != 2) continue;

        const std::optional<std::uint64_t> number = counted(parts[1]);

        if (parts[0] == "format") formed = number == std::optional<std::uint64_t>{format};
        else if (parts[0] == "made" && number) {
            made.made = std::chrono::sys_seconds{std::chrono::seconds{static_cast<std::int64_t>(*number)}};
            dated = true;
        } else if (parts[0] == "titles" && number) made.titles = *number;
        else if (parts[0] == "episodes" && number) made.episodes = *number;
        else if (parts[0] == "region") made.region = std::string{parts[1]};
    }

    if (!formed || !dated) return std::nullopt;

    return made;
}

// Writes the state of the base; a failed write is a refusal, so a base without a state is never
// taken for a whole one.
void state(const std::filesystem::path& base, const State& given) {
    std::ofstream out{base / "state.tsv", std::ios::binary | std::ios::trunc};

    out << "format\t" << format << '\n'
        << "made\t" << given.made.time_since_epoch().count() << '\n'
        << "titles\t" << given.titles << '\n'
        << "episodes\t" << given.episodes << '\n'
        << "region\t" << tidied(given.region) << '\n';

    out.close();

    if (!out) throw kit::broken("The state of the IMDb base could not be written.");
}

// The line of a title in titles/NN.tsv.
std::string lined(const Title& one) {
    std::string genres;

    for (const std::string& genre : one.genres) {
        if (!genres.empty()) genres += ',';

        genres += tidied(genre);
    }

    return padded(one.id) + '\t' + tidied(one.kind) + '\t' + fielded(one.year) + '\t' + fielded(one.end) + '\t' +
           fielded(one.runtime) + '\t' + genres + '\t' + tidied(one.primary) + '\t' + tidied(one.original) + '\t' +
           tidied(one.local);
}

// A title from its line, or nothing for a line of another shape.
std::optional<Title> titled(std::string_view line) {
    const std::vector<std::string_view> parts = fields(line);

    if (parts.size() != 9) return std::nullopt;

    const std::optional<std::uint64_t> id = counted(parts[0]);

    if (!id || *id == 0 || *id > UINT32_MAX) return std::nullopt;

    Title made;

    made.id = static_cast<std::uint32_t>(*id);
    made.kind = std::string{parts[1]};
    made.year = whole(parts[2]);
    made.end = whole(parts[3]);
    made.runtime = whole(parts[4]);

    for (std::string_view rest = parts[5]; !rest.empty();) {
        const std::size_t comma = rest.find(',');

        if (const std::string_view one = rest.substr(0, comma); !one.empty()) made.genres.emplace_back(one);

        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    }

    made.primary = std::string{parts[6]};
    made.original = std::string{parts[7]};
    made.local = std::string{parts[8]};

    return made;
}

// The line of an episode in episodes/NN.tsv.
std::string lined(const Episode& one) {
    return padded(one.parent) + '\t' + zeroed(static_cast<std::uint64_t>(one.season), number_digits) + '\t' +
           zeroed(static_cast<std::uint64_t>(one.number), number_digits) + '\t' + padded(one.id) + '\t' + tidied(one.title);
}

// The beginning of the lines of a season's episodes in episodes/NN.tsv.
std::string seasoned(std::uint32_t parent, int season) {
    return padded(parent) + '\t' + zeroed(static_cast<std::uint64_t>(season), number_digits) + '\t';
}

// An episode from its line, or nothing for a line of another shape.
std::optional<Episode> episoded(std::string_view line) {
    const std::vector<std::string_view> parts = fields(line);

    if (parts.size() != 5) return std::nullopt;

    const std::optional<std::uint64_t> parent = counted(parts[0]);
    const std::optional<std::uint64_t> id = counted(parts[3]);
    const std::optional<int> season = whole(parts[1]);
    const std::optional<int> number = whole(parts[2]);

    if (!parent || !id || !season || !number || *parent > UINT32_MAX || *id > UINT32_MAX) return std::nullopt;

    return Episode{static_cast<std::uint32_t>(*parent), *season, *number, static_cast<std::uint32_t>(*id), std::string{parts[4]}};
}

// The lines of a sorted file that begin with `prefix`, at most `most` of them, in the file's order.
// A missing file has no lines.
std::vector<std::string> sought(const std::filesystem::path& file, std::string_view prefix, std::size_t most) {
    return sought(file, std::vector<std::string>{std::string{prefix}}, most).front();
}

// The lines of a sorted file that begin with each of the prefixes, at most `most` for each, the
// file opened once for all of them: the titles of the works a search found lie in a few bucket
// files, and opening one per work made a search for an unknown title open thousands. For each
// prefix a binary search over byte offsets finds the first line not below it: each probe moves to
// the start of the next line and compares that line, so the file is never read whole. A missing
// file has no lines for any prefix.
std::vector<std::vector<std::string>> sought(const std::filesystem::path& file, const std::vector<std::string>& prefixes,
                                             std::size_t most) {
    std::vector<std::vector<std::string>> made(prefixes.size());

    std::ifstream in{file, std::ios::binary};

    if (!in) return made;

    in.seekg(0, std::ios::end);

    const auto size = static_cast<std::uint64_t>(in.tellg());

    for (std::size_t which = 0; which < prefixes.size(); ++which) made[which] = sought_in(in, size, prefixes[which], most);

    return made;
}

// The bucket files folder/name-NN.tsv, created anew.
Spread::Spread(const std::filesystem::path& folder, std::string_view name) : folder_(folder), name_(name) {
    files_.reserve(buckets);

    for (std::size_t which = 0; which < buckets; ++which) {
        files_.emplace_back(path(which), std::ios::binary | std::ios::trunc);

        if (!files_.back()) throw kit::broken("A working file of the IMDb base could not be created.");
    }
}

// Appends the line to the bucket.
void Spread::put(std::size_t which, std::string_view line) {
    std::ofstream& one = files_[which];

    one.write(line.data(), static_cast<std::streamsize>(line.size()));
    one.put('\n');
}

// Closes the files; a failed write anywhere (a full disk) is a refusal.
void Spread::close() {
    bool whole = true;

    for (std::ofstream& one : files_) {
        one.close();

        whole = whole && static_cast<bool>(one);
    }

    if (!whole) throw kit::broken("A working file of the IMDb base could not be written; the disk may be full.");
}

// The file of a bucket.
std::filesystem::path Spread::path(std::size_t which) const {
    return folder_ / std::filesystem::path{name_ + "-" + zeroed(which, 2) + ".tsv"};
}

}
