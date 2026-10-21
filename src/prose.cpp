#include "prose.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "talcite/bytes.hpp"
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

        if (needed_ > 0) {
            const std::uint32_t lead = pending_[0];
            const bool second = pended_ == 1;
            const bool fits = (byte & 0xC0) == 0x80 && !(second && lead == 0xE0 && byte < 0xA0) && !(second && lead == 0xED && byte > 0x9F) &&
                              !(second && lead == 0xF0 && byte < 0x90) && !(second && lead == 0xF4 && byte > 0x8F);

            if (fits) {
                pending_[pended_++] = static_cast<std::uint8_t>(byte);

                if (pended_ < needed_) continue;

                std::uint32_t code = lead & (needed_ == 2 ? 0x1Fu : needed_ == 3 ? 0x0Fu : 0x07u);

                for (std::size_t one = 1; one < needed_; ++one) code = (code << 6) | (pending_[one] & 0x3Fu);

                const std::size_t size = needed_;

                needed_ = 0;
                pended_ = 0;

                took(static_cast<char32_t>(code), size);

                continue;
            }

            for (std::size_t one = 0; one < pended_; ++one) took(char32_t{0xFFFD}, 1);

            invalid_ = true;
            needed_ = 0;
            pended_ = 0;
        }

        if (byte < 0x80) {
            took(static_cast<char32_t>(byte), 1);
        } else if (byte >= 0xC2 && byte <= 0xF4) {
            pending_[0] = static_cast<std::uint8_t>(byte);
            pended_ = 1;
            needed_ = byte <= 0xDF ? 2 : byte <= 0xEF ? 3 : 4;
        } else {
            invalid_ = true;
            took(char32_t{0xFFFD}, 1);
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
    for (std::size_t one = 0; one < pended_; ++one) took(char32_t{0xFFFD}, 1);

    if (pended_ > 0) invalid_ = true;

    pended_ = 0;
    needed_ = 0;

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
