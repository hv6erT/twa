#include "twa/quicksearch.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "tal/testing.hpp"
#include "text.hpp"

namespace {

// The lowercase names of a panel with `..` first: row 0 is never a match.
const std::vector<std::string> names{"..", "abecadło.txt", "brzask.md", "brzoza.txt", "cis.txt", "brzeg"};

}

// The first name that starts with the text, ignoring the case of ASCII letters; no match leaves
// the cursor where it was, and an empty text ends the search.
TRIAL("Quick search: the first name that starts with the text, nothing without a match") {
    twa::ui::QuickSearch one;

    OUGHT(!one.active());

    one.start();

    OUGHT(one.active());
    OUGHT(one.text().empty());

    SAME(one.typed("B", names, 1, 0), (std::optional<std::size_t>{2}));
    SAME(one.text(), std::string{"B"});

    SAME(one.typed("Bx", names, 1, 2), (std::optional<std::size_t>{}));
    OUGHT(one.active());

    SAME(one.typed("", names, 1, 2), (std::optional<std::size_t>{}));
    OUGHT(!one.active());

    // `..` never matches, even for a text it starts with.
    one.start();

    SAME(one.typed(".", names, 1, 0), (std::optional<std::size_t>{}));
}

// A text that only grew goes on from the row under the cursor; any other starts from the top.
TRIAL("Quick search: a longer text goes on from the cursor, another one from the top") {
    twa::ui::QuickSearch one;

    one.start();

    SAME(one.typed("brz", names, 1, 0), (std::optional<std::size_t>{2}));

    // Under the cursor stands brzask.md (row 2); "brzo" goes on from there to brzoza.txt.
    SAME(one.typed("brzo", names, 1, 2), (std::optional<std::size_t>{3}));

    // With the cursor moved below brzoza.txt a longer text would miss it, while a changed one
    // searches from the top.
    SAME(one.typed("brze", names, 1, 3), (std::optional<std::size_t>{5}));
    SAME(one.typed("brzeg", names, 1, 5), (std::optional<std::size_t>{5}));
    SAME(one.typed("brzo", names, 1, 5), (std::optional<std::size_t>{3}));
}

// The search key during a search goes to the next match after the cursor, from the top after the
// last; without a text it goes nowhere.
TRIAL("Quick search: the next match goes round") {
    twa::ui::QuickSearch one;

    one.start();

    SAME(one.next(names, 1, 0), (std::optional<std::size_t>{}));

    (void)one.typed("b", names, 1, 0);

    SAME(one.next(names, 1, 2), (std::optional<std::size_t>{3}));
    SAME(one.next(names, 1, 3), (std::optional<std::size_t>{5}));
    SAME(one.next(names, 1, 5), (std::optional<std::size_t>{2}));
    SAME(one.next(names, 1, std::nullopt), (std::optional<std::size_t>{2}));
    SAME(one.next({}, 0, std::nullopt), (std::optional<std::size_t>{}));

    // Without a cursor the first match is the next one, the first row counted too.
    (void)one.typed("br", names, 2, 2);

    SAME(one.next(names, 2, std::nullopt), (std::optional<std::size_t>{2}));

    // After the search key went on to a later match, a longer text goes on from it.
    (void)one.typed("b", names, 1, 2);

    SAME(one.next(names, 1, 2), (std::optional<std::size_t>{3}));
    SAME(one.typed("br", names, 1, 3), (std::optional<std::size_t>{3}));

    // `..` is never the next match either.
    one.start();

    (void)one.typed(".", names, 1, 0);

    SAME(one.next(names, 1, 0), (std::optional<std::size_t>{}));

    one.stop();

    OUGHT(!one.active());
    OUGHT(one.text().empty());
}

// Backspace takes the whole last character, a multibyte one too, and leaves an empty text empty.
TRIAL("Text: backspaced drops the last character, not its last byte") {
    SAME(twa::backspaced("abc"), std::string{"ab"});
    SAME(twa::backspaced("ał"), std::string{"a"});
    SAME(twa::backspaced("ż"), std::string{});
    SAME(twa::backspaced(""), std::string{});
}
