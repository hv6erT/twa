#include "text.hpp"

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <charconv>
#include <system_error>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/view.hpp"

namespace twa {

// A path as UTF-8 text (`talcite::fs::to_string`), for names compared and shown as text.
std::string text(const std::filesystem::path& one) { return talcite::fs::to_string(one); }

// Lowercases ASCII letters only. That is what MC knows without help from the locale, and all that
// file names need for a case-insensitive comparison.
std::string lowered(std::string said) {
    for (char& one : said) one = static_cast<char>(std::tolower(static_cast<unsigned char>(one)));

    return said;
}

// The bytes as lowercase hexadecimal digits, two for each byte: digests and random names.
std::string hexed(const talcite::Bytes& bytes) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string made;

    made.reserve(bytes.size() * 2);

    for (const std::byte one : bytes) {
        const auto value = std::to_integer<unsigned>(one);

        made += digits[value >> 4U];
        made += digits[value & 0x0fU];
    }

    return made;
}

// The text without its last character, as Backspace leaves it in a typed text: the whole UTF-8
// character, not its last byte. An empty text stays empty.
std::string backspaced(std::string said) {
    while (!said.empty() && (static_cast<unsigned char>(said.back()) & 0xc0) == 0x80) said.pop_back();

    if (!said.empty()) said.pop_back();

    return said;
}

// Strips spaces, tabs and line ends from both sides; everything in the middle stays.
std::string trimmed(std::string_view given) {
    const std::size_t from = given.find_first_not_of(" \t\r\n");

    if (from == std::string_view::npos) return {};

    const std::size_t upto = given.find_last_not_of(" \t\r\n");

    return std::string{given.substr(from, upto - from + 1)};
}

// Splits at the separator into trimmed pieces and drops the empty ones. Lists, identifiers and cast
// lines on the card are read this way, and so are the words of a settings field: "a,, b" is two
// words.
std::vector<std::string> split(std::string_view given, char by) {
    std::vector<std::string> made;

    std::size_t from = 0;

    while (from <= given.size()) {
        const std::size_t at = given.find(by, from);
        std::string piece = trimmed(given.substr(from, at == std::string_view::npos ? given.size() - from : at - from));

        if (!piece.empty()) made.push_back(std::move(piece));

        if (at == std::string_view::npos) break;

        from = at + 1;
    }

    return made;
}

// The inverse of `split` at a comma: the words separated by a comma and a space.
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// An integer and nothing else: a character after the digits or an empty string gives nothing.
std::optional<int> counted(std::string_view given) {
    int made = 0;

    const auto [end, why] = std::from_chars(given.data(), given.data() + given.size(), made);

    if (why != std::errc{} || end != given.data() + given.size()) return std::nullopt;

    return made;
}

// At least two digits: 05, 12, 123. Used for the numbers of seasons, episodes, months and days.
std::string padded(int value) {
    const std::string made = std::to_string(value);

    return made.size() < 2 ? "0" + made : made;
}

// The date as yyyy-mm-dd, the form `undated` reads back.
std::string dated(const std::chrono::year_month_day& given) {
    return std::to_string(static_cast<int>(given.year())) + "-" + padded(static_cast<int>(static_cast<unsigned>(given.month()))) +
           "-" + padded(static_cast<int>(static_cast<unsigned>(given.day())));
}

// Reads yyyy-mm-dd and nothing else; a date the calendar does not know (2023-02-30) gives nothing.
std::optional<std::chrono::year_month_day> undated(std::string_view given) {
    if (given.size() != 10 || given[4] != '-' || given[7] != '-') return std::nullopt;

    const std::optional<int> year = counted(given.substr(0, 4));
    const std::optional<int> month = counted(given.substr(5, 2));
    const std::optional<int> day = counted(given.substr(8, 2));

    if (!year || !month || !day) return std::nullopt;

    const std::chrono::year_month_day made{std::chrono::year{*year}, std::chrono::month{static_cast<unsigned>(*month)},
                                           std::chrono::day{static_cast<unsigned>(*day)}};

    if (!made.ok()) return std::nullopt;

    return made;
}

// The text cut to `room` cells with the given ellipsis mark at the end, when it does not fit; the
// cut falls between whole characters as the screen shows them, never inside one.
std::string cut_to(const std::string& text, int room, char32_t mark) {
    if (room <= 0) return {};

    if (talcite::measured(text).wide <= room) return text;

    std::string made;
    int wide = 0;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        at = talcite::cluster_after(text, at);

        const int cells = talcite::width(std::string_view{text}.substr(from, at - from));

        if (wide + cells > room - 1) break;

        made.append(text, from, at - from);
        wide += cells;
    }

    return made + talcite::utf8::encode(mark);
}

// The text cut from its start to `room` cells, the ellipsis mark first, when it does not fit: the
// end stays, as for a path, whose last parts tell it apart. The cut falls between whole characters.
std::string cut_before(const std::string& text, int room, char32_t mark) {
    if (room <= 0) return {};

    if (talcite::measured(text).wide <= room) return text;

    std::size_t from = text.size();
    int wide = 0;

    while (from > 0) {
        const std::size_t at = talcite::cluster_before(text, from);
        const int cells = talcite::width(std::string_view{text}.substr(at, from - at));

        if (wide + cells > room - 1) break;

        from = at;
        wide += cells;
    }

    return talcite::utf8::encode(mark) + text.substr(from);
}

// The text laid out in lines of at most `wide` cells, word by word, the paragraphs kept; a word
// longer than a line is cut where the line ends.
std::string worded(std::string_view text, int wide) {
    std::string made;

    const auto cut = [wide](std::string_view word, std::string& into, int& filled) {
        std::size_t at = 0;

        while (at < word.size()) {
            const std::size_t next = talcite::cluster_after(word, at);
            const std::string_view letter = word.substr(at, next - at);
            const int much = talcite::measured(letter).wide;

            if (filled > 0 && filled + much > wide) {
                into += '\n';
                filled = 0;
            }

            into += letter;
            filled += much;
            at = next;
        }
    };

    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t end = text.find('\n', from);
        const std::string_view paragraph = text.substr(from, end == std::string_view::npos ? std::string_view::npos : end - from);

        int filled = 0;
        std::size_t at = 0;

        while (at < paragraph.size()) {
            const std::size_t space = paragraph.find(' ', at);
            const std::string_view word = paragraph.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at);
            const int much = talcite::measured(word).wide;

            if (!word.empty()) {
                if (filled > 0 && filled + 1 + much > wide) {
                    made += '\n';
                    filled = 0;
                } else if (filled > 0) {
                    made += ' ';
                    ++filled;
                }

                if (much > wide)
                    cut(word, made, filled);
                else {
                    made += word;
                    filled += much;
                }
            }

            if (space == std::string_view::npos) break;

            at = space + 1;
        }

        if (end == std::string_view::npos) break;

        made += '\n';
        from = end + 1;
    }

    return made;
}

}
