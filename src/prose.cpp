#include "prose.hpp"

#include <algorithm>
#include <exception>
#include <string_view>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"

// What a text file is made of, for Info: its coding, its ends of lines (and whether they are
// mixed, from which line), whether the last line has one, how many lines, empty lines, words and
// characters it holds, how many characters lie outside ASCII and which, its longest line, its tabs,
// and how long its lines are. The quick view shows what the text says; this says how it is written.
//
// The coding comes from the bytes: a byte order mark of UTF-16 or UTF-8 says it outright; otherwise
// the text is read as UTF-8, and a single sequence that is not UTF-8 makes it an eight-bit text of
// some code page, whose characters are its bytes (which code page cannot be told, so its letters
// are not named). A zero is not text: a file with one is binary, and the reading stops there.
//
// The file is read in pieces (`Reading::fed`), so a log of gigabytes needs no more memory than a
// piece; the reading stops at `most_read`, and the description says it is `cut`. Lengths of lines
// are kept per length up to `most_length` (one count for all longer), both in characters and in
// bytes, because only at the end is it known which of the two is the character.
namespace twa::ui {

namespace {

// How much of the file one read takes.
constexpr std::size_t piece_size = std::size_t{1} << 20;

// How many characters outside ASCII are remembered to be named.
constexpr std::size_t most_letters = 64;

// The byte as a number.
[[nodiscard]] std::uint32_t value_of(std::byte one) { return std::to_integer<std::uint32_t>(one); }

// Whether the character separates words: ASCII white space and the no-break space.
[[nodiscard]] bool spacing(char32_t one) { return one == ' ' || one == '\t' || one == '\f' || one == '\v' || one == 0xA0; }

// Counts a line of the given length into a measure; the first of the longest lines keeps its
// number.
void measured(Measure& into, std::uint64_t length, std::uint64_t number) {
    ++into.lengths[std::min<std::uint64_t>(length, most_length)];

    if (length > into.longest || into.longest_at == 0) {
        into.longest = length;
        into.longest_at = number;
    }
}

}

// Takes the next piece of the file; says whether it is still text. The first piece decides the
// coding by its byte order mark.
bool Reading::fed(std::span<const std::byte> piece) {
    if (binary_) return false;

    made_.bytes += piece.size();

    std::size_t at = 0;

    if (!begun_) {
        begun_ = true;

        const auto starts = [&piece](std::initializer_list<std::uint32_t> mark) {
            if (piece.size() < mark.size()) return false;

            std::size_t one = 0;

            for (const std::uint32_t each : mark)
                if (value_of(piece[one++]) != each) return false;

            return true;
        };

        if (starts({0xEF, 0xBB, 0xBF})) {
            made_.marked = true;
            made_.coding = Coding::utf8;
            at = 3;
        } else if (starts({0xFF, 0xFE})) {
            made_.marked = true;
            made_.coding = Coding::utf16le;
            at = 2;
        } else if (starts({0xFE, 0xFF})) {
            made_.marked = true;
            made_.coding = Coding::utf16be;
            at = 2;
        }
    }

    const bool sixteen = made_.coding == Coding::utf16le || made_.coding == Coding::utf16be;

    for (; at < piece.size() && !binary_; ++at) {
        const std::uint32_t byte = value_of(piece[at]);

        if (sixteen) {
            if (!half_) {
                half_ = static_cast<std::uint8_t>(byte);

                continue;
            }

            const std::uint32_t unit_value = made_.coding == Coding::utf16le ? *half_ | (byte << 8) : (static_cast<std::uint32_t>(*half_) << 8) | byte;

            half_.reset();

            if (!unit(unit_value)) return false;

            continue;
        }

        if (byte >= 0x80) ++high_bytes_;

        // UTF-8 by the one rule of talcite (`utf8::span`): an unfinished character waits for its
        // bytes; what the rule does not let through is one replacement character for its maximal
        // subpart, and the byte that broke it off is read anew.
        for (bool anew = true; anew;) {
            anew = false;

            if (pended_ == 0 && byte < 0x80) {
                took(static_cast<char32_t>(byte), 1);

                break;
            }

            pending_[pended_++] = static_cast<std::uint8_t>(byte);

            const std::string_view held{reinterpret_cast<const char*>(pending_.data()), pended_};
            const talcite::utf8::Span got = talcite::utf8::span(held);

            if (got.kind == talcite::utf8::Span::Kind::partial) break;

            const std::size_t size = pended_;

            pended_ = 0;

            if (got.kind == talcite::utf8::Span::Kind::whole) {
                std::size_t from = 0;

                took(talcite::utf8::decode(held, from), size);

                break;
            }

            invalid_ = true;
            anew = got.size < size;

            took(char32_t{0xFFFD}, got.size);
        }
    }

    return !binary_;
}

// One unit of UTF-16: a surrogate waits for its pair, a lone one is a broken character. Says
// whether the text goes on.
bool Reading::unit(std::uint32_t value) {
    if (high_unit_ != 0) {
        const std::uint32_t high = high_unit_;

        high_unit_ = 0;

        if (value >= 0xDC00 && value < 0xE000) {
            took(static_cast<char32_t>(0x10000 + ((high - 0xD800) << 10) + (value - 0xDC00)), 4);

            return !binary_;
        }

        took(char32_t{0xFFFD}, 2);
    }

    if (value >= 0xD800 && value < 0xDC00) high_unit_ = value;
    else if (value >= 0xDC00 && value < 0xE000) took(char32_t{0xFFFD}, 2);
    else took(static_cast<char32_t>(value), 2);

    return !binary_;
}

// One character of `size` bytes: an end of line ends the line (CR waits for the LF that may
// follow it), anything else belongs to it. A zero makes the file binary.
void Reading::took(char32_t one, std::size_t size) {
    if (one == 0) {
        binary_ = true;

        return;
    }

    if (pending_cr_) {
        pending_cr_ = false;

        if (one == '\n') {
            broke(Ending::crlf);

            return;
        }

        broke(Ending::cr);
    }

    if (one == '\r') {
        pending_cr_ = true;

        return;
    }

    if (one == '\n') {
        broke(Ending::lf);

        return;
    }

    open_ = true;
    ++chars_in_line_;
    bytes_in_line_ += size;
    ++made_.characters;

    if (one == '\t') ++made_.tabs;

    if (one >= 0x80) {
        ++made_.foreign;

        if (one != 0xFFFD && made_.letters.size() < most_letters && std::find(made_.letters.begin(), made_.letters.end(), one) == made_.letters.end())
            made_.letters.push_back(one);
    }

    if (spacing(one)) {
        spaced_ = true;
    } else {
        if (spaced_) ++made_.words;

        spaced_ = false;
    }
}

// The end of a line: the line is counted, and so is its end, the first of another kind than the
// first one telling from which line the ends are mixed.
void Reading::broke(Ending how) {
    counted();

    if (how == Ending::crlf) ++made_.crlf;
    else if (how == Ending::lf) ++made_.lf;
    else ++made_.cr;

    if (first_ == Ending::none) first_ = how;
    else if (how != first_ && !made_.switched) made_.switched = made_.lines;

    spaced_ = true;
    open_ = false;
}

// Counts the line now ending into the measures, in characters and in bytes.
void Reading::counted() {
    ++made_.lines;

    if (chars_in_line_ == 0) ++made_.empty;

    measured(made_.measure, chars_in_line_, made_.lines);
    measured(bytes_, bytes_in_line_, made_.lines);

    chars_in_line_ = 0;
    bytes_in_line_ = 0;
}

// The description after the last piece: a sequence cut by the end is broken, a CR at the end is
// an end of line, a last line without its end is still a line. An eight-bit text counts its bytes
// as its characters, and its letters are not named; the others name theirs in the order of the
// characters, at most ten.
Prose Reading::ended() {
    // A cut-off tail is one replacement character, as everywhere by the one rule (`utf8::span`).
    if (pended_ > 0) {
        took(char32_t{0xFFFD}, pended_);

        invalid_ = true;
    }

    pended_ = 0;

    if (high_unit_ != 0) {
        high_unit_ = 0;
        took(char32_t{0xFFFD}, 2);
    }

    if (pending_cr_) {
        pending_cr_ = false;
        broke(Ending::cr);
    }

    if (open_) {
        counted();
        made_.ended = false;
    } else {
        made_.ended = true;
    }

    if (made_.coding == Coding::ascii || made_.coding == Coding::utf8) {
        if (invalid_) made_.coding = Coding::eight;
        else if (made_.foreign > 0) made_.coding = Coding::utf8;
    }

    if (made_.coding == Coding::eight) {
        made_.characters = made_.bytes;
        made_.foreign = high_bytes_;
        made_.letters.clear();
        made_.measure = bytes_;
    }

    std::sort(made_.letters.begin(), made_.letters.end());

    if (made_.letters.size() > 10) made_.letters.resize(10);

    made_.cut = cut_;

    return std::move(made_);
}

// Reads a file as text on the pool, piece by piece, up to `most_read`; nothing when it is binary.
talcite::Promise<std::optional<Prose>> prose_of(std::filesystem::path where) {
    const talcite::fs::File file = co_await talcite::fs::open(where);

    Reading reading;
    std::uintmax_t at = 0;

    for (;;) {
        const talcite::Bytes piece = co_await file.read(at, piece_size);

        if (piece.empty()) break;

        at += piece.size();

        if (!reading.fed(std::span<const std::byte>{piece.data(), piece.size()})) co_return std::nullopt;

        if (at >= most_read) {
            reading.cut();

            break;
        }
    }

    co_return reading.ended();
}

}
