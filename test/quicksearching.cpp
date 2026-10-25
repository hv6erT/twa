#include "twa/quicksearch.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "proving.hpp"
#include "text.hpp"

namespace {

// The lowercase names of a panel with `..` first: row 0 is never a match.
const std::vector<std::string> names{"..", "abecadło.txt", "brzask.md", "brzoza.txt", "cis.txt", "brzeg"};

}

// The first name that starts with the text, ignoring the case of ASCII letters; no match leaves
// the cursor where it was, and an empty text ends the search.
TRIAL("Quick search: the first name that starts with the text, nothing without a match") {
    twa::ui::QuickSearch one;

    ought(!one.active());

    one.start();

    ought(one.active());
    ought(one.text().empty());

    same(one.typed("B", names, 1, 0), (std::optional<std::size_t>{2}));
    same(one.text(), std::string{"B"});

    same(one.typed("Bx", names, 1, 2), (std::optional<std::size_t>{}));
    ought(one.active());

    same(one.typed("", names, 1, 2), (std::optional<std::size_t>{}));
    ought(!one.active());

    // `..` never matches, even for a text it starts with.
    one.start();

    same(one.typed(".", names, 1, 0), (std::optional<std::size_t>{}));
}

// A text that only grew goes on from the row under the cursor; any other starts from the top.
TRIAL("Quick search: a longer text goes on from the cursor, another one from the top") {
    twa::ui::QuickSearch one;

    one.start();

    same(one.typed("brz", names, 1, 0), (std::optional<std::size_t>{2}));

    // Under the cursor stands brzask.md (row 2); "brzo" goes on from there to brzoza.txt.
    same(one.typed("brzo", names, 1, 2), (std::optional<std::size_t>{3}));

    // With the cursor moved below brzoza.txt a longer text would miss it, while a changed one
    // searches from the top.
    same(one.typed("brze", names, 1, 3), (std::optional<std::size_t>{5}));
    same(one.typed("brzeg", names, 1, 5), (std::optional<std::size_t>{5}));
    same(one.typed("brzo", names, 1, 5), (std::optional<std::size_t>{3}));
}

// The search key during a search goes to the next match after the cursor, from the top after the
// last; without a text it goes nowhere.
TRIAL("Quick search: the next match goes round") {
    twa::ui::QuickSearch one;

    one.start();

    same(one.next(names, 1, 0), (std::optional<std::size_t>{}));

    (void)one.typed("b", names, 1, 0);

    same(one.next(names, 1, 2), (std::optional<std::size_t>{3}));
    same(one.next(names, 1, 3), (std::optional<std::size_t>{5}));
    same(one.next(names, 1, 5), (std::optional<std::size_t>{2}));
    same(one.next(names, 1, std::nullopt), (std::optional<std::size_t>{2}));
    same(one.next({}, 0, std::nullopt), (std::optional<std::size_t>{}));

    // Without a cursor the first match is the next one, the first row counted too.
    (void)one.typed("br", names, 2, 2);

    same(one.next(names, 2, std::nullopt), (std::optional<std::size_t>{2}));

    // After the search key went on to a later match, a longer text goes on from it.
    (void)one.typed("b", names, 1, 2);

    same(one.next(names, 1, 2), (std::optional<std::size_t>{3}));
    same(one.typed("br", names, 1, 3), (std::optional<std::size_t>{3}));

    // `..` is never the next match either.
    one.start();

    (void)one.typed(".", names, 1, 0);

    same(one.next(names, 1, 0), (std::optional<std::size_t>{}));

    one.stop();

    ought(!one.active());
    ought(one.text().empty());
}

// Backspace takes the whole last character, a multibyte one too, and leaves an empty text empty.
TRIAL("Text: backspaced drops the last character, not its last byte") {
    same(twa::backspaced("abc"), std::string{"ab"});
    same(twa::backspaced("ał"), std::string{"a"});
    same(twa::backspaced("ż"), std::string{});
    same(twa::backspaced(""), std::string{});
}
