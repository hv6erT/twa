#include <cstddef>
#include <string>
#include <vector>

#include "query.hpp"
#include "unicode.hpp"

#include "tal/testing.hpp"

namespace {

using twa::ui::Query;

// Whether the text answers every word of the query.
bool whole(const std::string& asked, const std::string& text) {
    const Query query{asked};

    return query.scored({}, {}, text).matched == query.words();
}

// The pieces of the text the query points at, in order.
std::vector<std::string> pointed(const std::string& asked, const std::string& text) {
    std::vector<std::string> made;

    for (const Query::Stretch one : Query{asked}.found(text)) made.push_back(text.substr(one.from, one.upto - one.from));

    return made;
}

}

// The words are compared in one form: lower case and without marks, the Polish letters without
// a mark of their own spelled as their base, and the German sharp s as two.
TRIAL("Query: words are compared without case and marks") {
    SAME(twa::unicode::bare(U'Ź'), std::u32string{U"z"});
    SAME(twa::unicode::bare(U'ł'), std::u32string{U"l"});
    SAME(twa::unicode::bare(U'ß'), std::u32string{U"ss"});
    SAME(twa::unicode::bare(U'É'), std::u32string{U"e"});
    SAME(twa::unicode::bare(U'文'), std::u32string{U"文"});

    OUGHT(whole("zrodlo", "Źródło danych"));
    OUGHT(whole("ZRÓDŁO", "źródło"));
    OUGHT(whole("strasse", "Straße"));
    OUGHT(!whole("zrodlo", "zupełnie coś innego"));
}

// Every word of the query is looked for, in any order; a text that lacks one answers only partly.
TRIAL("Query: every word counts, in any order") {
    OUGHT(whole("panel copy", "Copy the files of the panel"));

    const Query query{"panel zebra"};
    const Query::Score score = query.scored({}, {}, "Copy the files of the panel");

    SAME(query.words(), std::size_t{2});
    SAME(score.matched, std::size_t{1});
    OUGHT(Query{"  "}.empty());
    OUGHT(Query{"+-*"}.empty());
}

// A word is found as itself, as the start of a word, as a word sharing a start of four letters or
// more (inflection), and with one typing error from five letters, two from eight. A word of one
// letter is found only whole, so the first letter typed does not find everything.
TRIAL("Query: starts, inflection and typing errors") {
    OUGHT(whole("term", "The terminal under the panels"));
    OUGHT(whole("kopiuj", "kopiowanie plików"));
    OUGHT(whole("kopii", "kopiowanie plików"));
    OUGHT(whole("termnal", "The terminal"));
    OUGHT(whole("terminl", "The terminal"));
    OUGHT(whole("synchronizacja", "synhronizacja skrzynek"));
    OUGHT(whole("synchronizacja", "snyhronizacja skrzynek"));
    OUGHT(!whole("tetmixnl", "The terminal"));
    OUGHT(!whole("e", "The editor"));
    OUGHT(whole("a", "a library"));
    OUGHT(whole("ca", "catalogue"));
}

// A word found whole weighs more than its start, the start more than a shared start or a typing
// error; a word in the title four times as much as in the text, in the terms three times.
TRIAL("Query: the title weighs most, then the terms, then the text") {
    const Query query{"shell"};

    const int titled = query.scored("Shell", {}, {}).weight;
    const int termed = query.scored({}, "shell, console", {}).weight;
    const int told = query.scored({}, {}, "the shell").weight;

    OUGHT(titled > termed);
    OUGHT(termed > told);
    OUGHT(told > 0);

    OUGHT(Query{"shell"}.scored({}, {}, "shell").weight > Query{"shel"}.scored({}, {}, "shell").weight);
    OUGHT(Query{"shel"}.scored({}, {}, "shell").weight > Query{"shlel"}.scored({}, {}, "shells").weight);
}

// Key names hold together across their plus, so a key is found as the settings write it.
TRIAL("Query: a key is one word across its plus") {
    OUGHT(whole("ctrl+o", "Ctrl+O shows the terminal"));
    OUGHT(!whole("ctrl+o", "Ctrl+X O lends the keys"));
    SAME(pointed("ctrl+o", "Press Ctrl+O now"), std::vector<std::string>{"Ctrl+O"});
}

// Chinese and Japanese are written without spaces: a word of the query is found inside a run of
// their characters, and only its own characters are pointed at.
TRIAL("Query: a word inside a run of ideographs") {
    OUGHT(whole("终端", "面板下方的终端窗口"));
    SAME(pointed("终端", "面板下方的终端窗口"), std::vector<std::string>{"终端"});
    OUGHT(!whole("终端", "面板下方的窗口"));
}

// The pieces pointed at are whole words of the text, in order, every word that answers.
TRIAL("Query: found points at the words of the text") {
    SAME(pointed("panel", "Panels and the panel"), (std::vector<std::string>{"Panels", "panel"}));
    SAME(pointed("źródło", "Źródła metadanych"), std::vector<std::string>{"Źródła"});
    SAME(pointed("zebra", "nothing here"), std::vector<std::string>{});
}
