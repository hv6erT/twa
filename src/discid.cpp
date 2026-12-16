#include "discid.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <sstream>

#include "tal/bytes.hpp"
#include "tal/checksums.hpp"
#include "tal/crypto.hpp"
#include "tal/text.hpp"

namespace twa {

namespace {

// The sectors before the first track that every disc has (two seconds), counted in its offsets.
constexpr int lead_in = 150;

// The sectors a second of a disc has.
constexpr int sectors_a_second = 75;

// The gap between the sessions of an enhanced disc, before its data track.
constexpr int session_gap = 11400;

// The most tracks a disc has.
constexpr int most_tracks = 99;

// The most minutes an image of a disc is taken to last; a sheet or a length past it is no disc
// (and the sectors of it stay far from the bounds of int).
constexpr int most_minutes = 999;

// `text` without spaces around it.
std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);

    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);

    return text;
}

// `text` as a whole number of digits only; none for anything else.
std::optional<int> number_in(std::string_view text) {
    text = trimmed(text);

    if (text.empty() || text.size() > 9 || !std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; })) return std::nullopt;

    int made = 0;

    for (const char one : text) made = made * 10 + (one - '0');

    return made;
}

// The parts of `text` between `split`.
std::vector<std::string_view> parts_of(std::string_view text, char split) {
    std::vector<std::string_view> made;

    for (std::size_t from = 0;;) {
        const std::size_t at = text.find(split, from);

        made.push_back(text.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));

        if (at == std::string_view::npos) return made;

        from = at + 1;
    }
}

// The lines of `text`.
std::vector<std::string_view> lines_of(std::string_view text) { return parts_of(text, '\n'); }

// "mm:ss:ff" of a cue sheet as sectors; none for anything else.
std::optional<int> sectors_of(std::string_view text) {
    const std::vector<std::string_view> parts = parts_of(trimmed(text), ':');

    if (parts.size() != 3) return std::nullopt;

    const std::optional<int> minutes = number_in(parts[0]);
    const std::optional<int> seconds = number_in(parts[1]);
    const std::optional<int> frames = number_in(parts[2]);

    if (!minutes || !seconds || !frames || *minutes > most_minutes || *seconds >= 60 || *frames >= sectors_a_second) return std::nullopt;

    return (*minutes * 60 + *seconds) * sectors_a_second + *frames;
}

// Whether `toc` can be a disc: tracks from 1 to 99 in order, each after the one before and all
// before the end.
bool sound(const Toc& toc) {
    if (toc.first < 1 || toc.last < toc.first || toc.last > most_tracks || toc.offsets.size() != static_cast<std::size_t>(toc.last - toc.first + 1)) return false;

    for (std::size_t at = 1; at < toc.offsets.size(); ++at)
        if (toc.offsets[at] <= toc.offsets[at - 1]) return false;

    return toc.offsets.front() >= lead_in && toc.leadout > toc.offsets.back();
}

}

// The disc ID of MusicBrainz for `toc`: SHA-1 of the first and the last track (two hex digits
// each) and of the end and the 99 offsets (eight each, 0 for tracks there are not), in base64
// with "._-" for "+/=". SHA-1 of `tal::checksums`: an identifier, not a guard of anything.
std::string disc_id(const Toc& toc) {
    std::string text;
    char piece[16];

    std::snprintf(piece, sizeof piece, "%02X%02X", static_cast<unsigned>(toc.first), static_cast<unsigned>(toc.last));
    text += piece;
    std::snprintf(piece, sizeof piece, "%08X", static_cast<unsigned>(toc.leadout));
    text += piece;

    for (int at = 0; at < most_tracks; ++at) {
        const auto index = static_cast<std::size_t>(at);

        std::snprintf(piece, sizeof piece, "%08X", static_cast<unsigned>(index < toc.offsets.size() ? toc.offsets[index] : 0));
        text += piece;
    }

    const std::array<tal::checksums::Kind, 1> kinds{tal::checksums::Kind::sha1};
    tal::checksums::Checksums sum{kinds};

    sum.feed(tal::bytes(text));

    std::string made = tal::crypto::base64(sum.done().front());

    for (char& one : made) {
        if (one == '+') one = '.';
        else if (one == '/') one = '_';
        else if (one == '=') one = '-';
    }

    return made;
}

// The table of contents in the log of a rip (EAC, XLD): its first table of tracks, each row the
// track, its start and length, and its first and last sector. A data track after the gap of the
// second session is left out, the disc ending where that gap begins. None without such a table
// or with one that is no disc.
std::optional<Toc> toc_of_log(std::string_view text) {
    struct Row {
        int track;
        int start;
        int end;
    };
    std::vector<Row> rows;

    for (const std::string_view line : lines_of(text)) {
        const std::vector<std::string_view> parts = parts_of(line, '|');
        const std::optional<int> track = parts.size() >= 5 ? number_in(parts[0]) : std::nullopt;
        const std::optional<int> start = parts.size() >= 5 ? number_in(parts[3]) : std::nullopt;
        const std::optional<int> end = parts.size() >= 5 ? number_in(parts[4]) : std::nullopt;

        if (track && start && end) {
            rows.push_back(Row{*track, *start, *end});

            continue;
        }

        if (!rows.empty()) break;
    }

    if (rows.empty()) return std::nullopt;

    int leadout = rows.back().end + 1 + lead_in;

    if (rows.size() >= 2 && rows.back().start - (rows[rows.size() - 2].end + 1) == session_gap) {
        rows.pop_back();
        leadout = rows.back().end + 1 + lead_in;
    }

    Toc made{rows.front().track, rows.back().track, leadout, {}};

    for (const Row& row : rows) made.offsets.push_back(row.start + lead_in);

    if (!sound(made)) return std::nullopt;

    return made;
}

// The table of contents of a cue sheet of one image of the disc, `length` long: each audio track
// at its index 1, the disc ending at the end of the image. None for a sheet of more than one file
// (the lengths of the others are not known here), without the length, or one that is no disc.
std::optional<Toc> toc_of_cue(std::string_view text, std::optional<std::chrono::milliseconds> length) {
    if (!length || length->count() <= 0 || length->count() > std::int64_t{most_minutes} * 60 * 1000) return std::nullopt;

    int files = 0;
    std::optional<int> track;
    bool audio = false;
    std::vector<std::pair<int, int>> starts;

    for (const std::string_view line : lines_of(text)) {
        std::istringstream words{std::string{trimmed(line)}};
        std::string first;
        std::string second;
        std::string third;

        words >> first >> second >> third;
        first = tal::text::folded(first);

        if (first == "file") {
            ++files;
        } else if (first == "track") {
            track = number_in(second);
            audio = tal::text::folded(third) == "audio";
        } else if (first == "index" && track && audio && number_in(second) == 1) {
            if (const std::optional<int> at = sectors_of(third)) starts.emplace_back(*track, *at);
        }
    }

    if (files != 1 || starts.empty()) return std::nullopt;

    const auto sectors = static_cast<int>((length->count() * sectors_a_second + 500) / 1000);
    Toc made{starts.front().first, starts.back().first, sectors + lead_in, {}};

    for (const auto& [number, start] : starts) made.offsets.push_back(start + lead_in);

    if (!sound(made)) return std::nullopt;

    return made;
}

// `bytes` of a text as UTF-8: UTF-16 by its mark (as EAC writes its logs), UTF-8 without its
// mark, else as they are.
std::string text_decoded(std::span<const std::byte> bytes) {
    const auto at = [&bytes](std::size_t index) { return std::to_integer<unsigned>(bytes[index]); };

    if (bytes.size() >= 3 && at(0) == 0xEF && at(1) == 0xBB && at(2) == 0xBF) return std::string{reinterpret_cast<const char*>(bytes.data()) + 3, bytes.size() - 3};

    const bool little = bytes.size() >= 2 && at(0) == 0xFF && at(1) == 0xFE;
    const bool big = bytes.size() >= 2 && at(0) == 0xFE && at(1) == 0xFF;

    if (!little && !big) return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};

    std::string made;

    for (std::size_t index = 2; index + 1 < bytes.size(); index += 2) {
        const auto unit = [&](std::size_t from) { return little ? at(from) | (at(from + 1) << 8) : (at(from) << 8) | at(from + 1); };
        char32_t point = static_cast<char32_t>(unit(index));

        if (point >= 0xD800 && point <= 0xDBFF && index + 3 < bytes.size()) {
            const auto low = static_cast<char32_t>(unit(index + 2));

            if (low >= 0xDC00 && low <= 0xDFFF) {
                point = 0x10000 + ((point - 0xD800) << 10) + (low - 0xDC00);
                index += 2;
            }
        }

        tal::text::append_utf8(made, point >= 0xD800 && point <= 0xDFFF ? char32_t{0xFFFD} : point);
    }

    return made;
}

}
