#include "contents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "codepages.hpp"

namespace twa {

namespace {

// How much of a file is read at once.
constexpr std::size_t portion = 65536;

// How much of the start of a file tells whether it is binary (a byte nought in it).
constexpr std::size_t sniffed = 8192;

// A line longer than this, with no end in sight, is searched as it is and let go.
constexpr std::size_t longest_line = 1 << 20;

// How far before the first find a line shown begins, and how long it is shown at most (bytes).
constexpr std::size_t lead = 40;
constexpr std::size_t shown_length = 200;

// How the text of a file is written: UTF-8 (or a code page), or UTF-16 by its mark of order.
enum class Encoding { eight, sixteen_little, sixteen_big };

// The start of the character `at` lies in, in the UTF-8 `text`.
std::size_t character_start(std::string_view text, std::size_t at) {
    while (at > 0 && at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) --at;

    return at;
}

// The units of UTF-16 of `raw` (as `order` writes them) after `carried`, a byte or an unpaired high
// surrogate left by the portion before, added to `into` as UTF-8; what is left at the end goes
// back into `carried`.
void sixteen_decoded(std::string_view raw, Encoding order, std::string& carried, std::string& into) {
    std::string all = carried + std::string{raw};
    std::size_t at = 0;

    carried.clear();

    const auto unit = [&all, order](std::size_t from) {
        const auto first = static_cast<unsigned char>(all[from]);
        const auto second = static_cast<unsigned char>(all[from + 1]);

        return static_cast<char32_t>(order == Encoding::sixteen_little ? first | second << 8 : first << 8 | second);
    };

    while (at + 2 <= all.size()) {
        const char32_t one = unit(at);

        if (one >= 0xD800 && one <= 0xDBFF) {
            if (at + 4 > all.size()) break;

            const char32_t two = unit(at + 2);

            if (two >= 0xDC00 && two <= 0xDFFF) {
                tal::text::append_utf8(into, 0x10000 + ((one - 0xD800) << 10) + (two - 0xDC00));
                at += 4;

                continue;
            }
        }

        tal::text::append_utf8(into, one >= 0xD800 && one <= 0xDFFF ? U'\uFFFD' : one);
        at += 2;
    }

    carried = all.substr(at);
}

}

// The line `line` of a file as a find shows it, with its marks `marks` (bytes of the line): the
// blanks at its start left out, begun a little before the first mark when that lies far in ("…"
// before), and cut at a length to show ("…" after); the marks follow, those past the cut left out.
Hit hit_shown(std::string line, std::vector<tal::Mark> marks) {
    std::size_t from = line.find_first_not_of(" \t");

    if (from == std::string::npos) from = line.size();

    if (!marks.empty() && marks.front().from > from + lead + lead) from = character_start(line, marks.front().from - lead);

    const bool cut_before = from > 0 && line.find_first_not_of(" \t") < from;
    std::size_t upto = std::min(line.size(), from + shown_length);

    if (upto < line.size()) upto = character_start(line, upto);

    const std::string before = cut_before ? "…" : "";
    Hit made{before + line.substr(from, upto - from) + (upto < line.size() ? "…" : ""), {}};

    for (tal::Mark& one : marks) {
        if (one.from < from || one.from >= upto) continue;

        made.marks.push_back(tal::Mark{one.from - from + before.size(), std::min(one.upto, upto) - from + before.size(), std::move(one.part), std::move(one.address)});
    }

    return made;
}

// The first line of the file `file` of `files` in which the condition of content of `by` finds its
// text (`Filter::found_in`), as it is shown (`hit_shown`); none when no line holds it, for a file
// that cannot be read, or for a binary one (a byte nought in its start, past any mark of order),
// unless `binaries`. The file is read a portion at a time, a line split between two portions
// joined first. Its text is UTF-16 by its mark of order, else UTF-8 (a mark of order passed by), a
// line that is not UTF-8 read in the code page of Windows 1250.
tal::Task<std::optional<Hit>> hit_in(tal::Port<tal::fs::Files> files, tal::fs::Entry file, Filter by, bool binaries) {
    Encoding encoding = Encoding::eight;
    std::uint64_t at = 0;
    std::string pending;
    std::string carried;

    const auto found = [&by](std::string line) -> std::optional<Hit> {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (!tal::text::valid(line)) line = decoded_1250(line);

        std::optional<std::vector<tal::Mark>> marks = by.found_in(line);

        if (!marks) return std::nullopt;

        return hit_shown(std::move(line), std::move(*marks));
    };

    for (;;) {
        std::optional<tal::Bytes> bytes;

        try {
            const tal::fs::Range part{at, portion};

            bytes = co_await files->read(file.where, part);
        } catch (const tal::Trouble&) {
            co_return std::nullopt;
        }

        if (!bytes || bytes->empty()) break;

        std::string_view raw{reinterpret_cast<const char*>(bytes->data()), bytes->size()};

        if (at == 0) {
            if (raw.starts_with("\xEF\xBB\xBF")) {
                raw.remove_prefix(3);
            } else if (raw.starts_with("\xFF\xFE")) {
                encoding = Encoding::sixteen_little;
                raw.remove_prefix(2);
            } else if (raw.starts_with("\xFE\xFF")) {
                encoding = Encoding::sixteen_big;
                raw.remove_prefix(2);
            } else if (!binaries && raw.substr(0, sniffed).find('\0') != std::string_view::npos) {
                co_return std::nullopt;
            }
        }

        at += bytes->size();

        if (encoding == Encoding::eight) pending += raw;
        else sixteen_decoded(raw, encoding, carried, pending);

        std::size_t start = 0;

        for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n', start)) {
            if (std::optional<Hit> hit = found(pending.substr(start, end - start))) co_return hit;

            start = end + 1;
        }

        pending.erase(0, start);

        if (pending.size() > longest_line) {
            if (std::optional<Hit> hit = found(std::exchange(pending, std::string{}))) co_return hit;
        }

        if (bytes->size() < portion) break;
    }

    if (!pending.empty()) co_return found(std::move(pending));

    co_return std::nullopt;
}

}
