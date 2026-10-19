#include "query.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/encoding.hpp"
#include "twa/help.hpp"
#include "unicode.hpp"

// What a person types into Find, in the help and in the options, and how well a text answers it.
// People describe one thing in different words, so a plain search for the typed text would miss
// most of what they mean. Three layers make up for it, all local and without the network:
//
// The words are compared in one form: lower case and without marks (`unicode::bare`), so "zrodlo"
// finds "źródło". A text answers when every word of the query is found in it, in any order. A word
// of the query is found as itself, as the start of a word (the person is still typing), as a word
// sharing its start of four letters or more with it, which carries most inflection (Polish
// "kopiuj", "kopiowanie" and "kopii" meet at "kopi"), and with a typing error: one in a word of
// five letters or more, two from eight on. Chinese and Japanese are written without spaces, so
// there a word of the query is found inside a run of their characters.
//
// The second layer are the terms: every chapter of the help and every setting has a list of words
// in the language file that people use for the same thing although the text does not use them
// (the terminal: console, shell, bash). They are searched like the title and the text.
//
// The third is the order: a word found in the title weighs most, in the terms less, in the text
// least, and a word found whole more than its start or a shared start, and these more than a word
// with a typing error. Key names hold together across their plus ("Ctrl+O"), so a key can be found
// as it is written in the settings.
namespace twa::ui {

namespace {

// A word of a text: its letters in the form searches compare (`bare`), where it stands in the text,
// and whether it is a run of characters of a script without spaces. For such a run `starts` holds
// where each of its characters begins, so a part of the run can be pointed at.
struct Token {
    std::u32string bare;
    std::size_t from = 0;
    std::size_t upto = 0;
    bool ideograph = false;
    std::vector<std::size_t> starts;
};

// Whether a character is a mark of a script without spaces (its commas, stops and brackets), which
// parts its words like a space.
bool punctuating(char32_t one) {
    return (one >= 0x3000 && one <= 0x303F) || (one >= 0xFF00 && one <= 0xFF0F) || (one >= 0xFF1A && one <= 0xFF20) ||
           (one >= 0xFF3B && one <= 0xFF40) || (one >= 0xFF5B && one <= 0xFF65);
}

// Whether a character belongs to a word: a letter or a digit of any script, not a space, a mark
// of punctuation or a frame. Outside ASCII, everything below the general punctuation, the arrows
// and the frames counts as a letter, which is true of the alphabets the program speaks.
bool lettered(char32_t one) {
    if (one < 0x80) return (one >= U'a' && one <= U'z') || (one >= U'A' && one <= U'Z') || (one >= U'0' && one <= U'9');

    if (one >= 0x2000 && one <= 0x2BFF) return false;

    return !punctuating(one) && one != 0xA0 && one != 0xAB && one != 0xBB && one != 0xB7;
}

// The words of a text, in order. A plus between two words joins them into one, as in key names.
std::vector<Token> tokens(std::string_view text) {
    std::vector<Token> made;

    std::size_t at = 0;

    while (at < text.size()) {
        std::size_t next = at;
        const char32_t one = talcite::utf8::decode(text, next);

        if (!lettered(one)) {
            // A plus that joins a word before it to a word after it stays inside the word.
            if (one == U'+' && !made.empty() && made.back().upto == at && !made.back().ideograph && next < text.size()) {
                std::size_t after = next;
                const char32_t then = talcite::utf8::decode(text, after);

                if (lettered(then) && !ideographic(then)) {
                    made.back().bare += U'+';
                    made.back().upto = next;
                    at = next;

                    std::size_t more = next;

                    while (more < text.size()) {
                        std::size_t step = more;
                        const char32_t letter = talcite::utf8::decode(text, step);

                        if (!lettered(letter) || ideographic(letter)) break;

                        made.back().bare += unicode::bare(letter);
                        more = step;
                    }

                    made.back().upto = more;
                    at = more;

                    continue;
                }
            }

            at = next;

            continue;
        }

        const bool ideograph = ideographic(one);

        if (!made.empty() && made.back().upto == at && made.back().ideograph == ideograph && made.back().bare.back() != U'+') {
            Token& last = made.back();

            if (ideograph) last.starts.push_back(at);

            last.bare += unicode::bare(one);
            last.upto = next;
        } else {
            Token fresh;

            fresh.bare = unicode::bare(one);
            fresh.from = at;
            fresh.upto = next;
            fresh.ideograph = ideograph;

            if (ideograph) fresh.starts.push_back(at);

            made.push_back(std::move(fresh));
        }

        at = next;
    }

    return made;
}

// The distance between two words with transpositions (optimal string alignment): how many
// characters are to be added, removed, changed or swapped with a neighbor to make one of the other.
std::size_t apart(const std::u32string& one, const std::u32string& two) {
    const std::size_t wide = two.size() + 1;

    std::vector<std::size_t> table((one.size() + 1) * wide, 0);

    const auto cell = [&table, wide](std::size_t row, std::size_t column) -> std::size_t& { return table[row * wide + column]; };

    for (std::size_t row = 0; row <= one.size(); ++row) cell(row, 0) = row;
    for (std::size_t column = 0; column <= two.size(); ++column) cell(0, column) = column;

    for (std::size_t row = 1; row <= one.size(); ++row)
        for (std::size_t column = 1; column <= two.size(); ++column) {
            const std::size_t changed = one[row - 1] == two[column - 1] ? 0 : 1;

            std::size_t best = std::min({cell(row - 1, column) + 1, cell(row, column - 1) + 1, cell(row - 1, column - 1) + changed});

            if (row > 1 && column > 1 && one[row - 1] == two[column - 2] && one[row - 2] == two[column - 1])
                best = std::min(best, cell(row - 2, column - 2) + 1);

            cell(row, column) = best;
        }

    return cell(one.size(), two.size());
}

// How well a word of the text answers a word of the query: 3 the same word, 2 the start of it (the
// query is still being typed), 1 a shared start long enough to carry inflection or the word with
// a typing error, 0 not at all. A query word of one letter is found only as a whole word, and a key
// name only as itself or its start.
int matched(const std::u32string& wanted, const Token& one) {
    const std::u32string& word = one.bare;

    if (ideographic(wanted.front())) {
        if (!one.ideograph) return 0;

        if (word == wanted) return 3;

        return word.find(wanted) != std::u32string::npos ? 2 : 0;
    }

    if (one.ideograph) return 0;

    if (word == wanted) return 3;

    if (wanted.size() >= 2 && word.starts_with(wanted)) return 2;

    // A key is its exact name: Ctrl+O is not Ctrl+X, however much of them is alike.
    if (wanted.find(U'+') != std::u32string::npos || word.find(U'+') != std::u32string::npos) return 0;

    const std::size_t shorter = std::min(wanted.size(), word.size());

    std::size_t common = 0;

    while (common < shorter && wanted[common] == word[common]) ++common;

    if (common >= 4 && common + 3 >= shorter) return 1;

    if (wanted.size() >= 5) {
        const std::size_t allowed = wanted.size() >= 8 ? 2 : 1;
        const std::u32string head = word.substr(0, std::min(word.size(), wanted.size()));

        if (apart(wanted, word) <= allowed || apart(wanted, head) <= allowed) return 1;
    }

    return 0;
}

// The best answer to a word of the query among the words of a text.
int best_in(const std::u32string& wanted, const std::vector<Token>& among) {
    int made = 0;

    for (const Token& one : among) made = std::max(made, matched(wanted, one));

    return made;
}

}

// The query from what the person typed: its words in the form searches compare.
Query::Query(std::string_view asked) {
    for (Token& one : tokens(asked)) words_.push_back(std::move(one.bare));
}

// How well a chapter or a setting answers: how many words of the query it holds anywhere, and the
// weight of their best places, four times for the title, three times for the terms, once for the
// text.
Query::Score Query::scored(std::string_view title, std::string_view terms, std::string_view text) const {
    const std::vector<Token> titled = tokens(title);
    const std::vector<Token> termed = tokens(terms);
    const std::vector<Token> told = tokens(text);

    Score made;

    for (const std::u32string& wanted : words_) {
        const int best = std::max({4 * best_in(wanted, titled), 3 * best_in(wanted, termed), best_in(wanted, told)});

        if (best == 0) continue;

        ++made.matched;
        made.weight += best;
    }

    return made;
}

// Where the words of the query stand in a text, as bytes, in order: whole words of the text, and
// in a run of characters of a script without spaces only the characters the query word covers.
std::vector<Query::Stretch> Query::found(std::string_view text) const {
    std::vector<Stretch> made;

    for (const Token& one : tokens(text)) {
        for (const std::u32string& wanted : words_) {
            if (matched(wanted, one) == 0) continue;

            if (one.ideograph) {
                const std::size_t at = one.bare.find(wanted);

                if (at != std::u32string::npos) {
                    const std::size_t end = at + wanted.size();

                    made.push_back({one.starts[at], end < one.starts.size() ? one.starts[end] : one.upto});

                    break;
                }
            }

            made.push_back({one.from, one.upto});

            break;
        }
    }

    return made;
}

}
