#include <cstddef>
#include <string>
#include <vector>

#include "query.hpp"
#include "unicode.hpp"

#include "proving.hpp"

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
    same(twa::unicode::bare(U'Ź'), std::u32string{U"z"});
    same(twa::unicode::bare(U'ł'), std::u32string{U"l"});
    same(twa::unicode::bare(U'ß'), std::u32string{U"ss"});
    same(twa::unicode::bare(U'É'), std::u32string{U"e"});
    same(twa::unicode::bare(U'文'), std::u32string{U"文"});

    ought(whole("zrodlo", "Źródło danych"));
    ought(whole("ZRÓDŁO", "źródło"));
    ought(whole("strasse", "Straße"));
    ought(!whole("zrodlo", "zupełnie coś innego"));
}

// Every word of the query is looked for, in any order; a text that lacks one answers only partly.
TRIAL("Query: every word counts, in any order") {
    ought(whole("panel copy", "Copy the files of the panel"));

    const Query query{"panel zebra"};
    const Query::Score score = query.scored({}, {}, "Copy the files of the panel");

    same(query.words(), std::size_t{2});
    same(score.matched, std::size_t{1});
    ought(Query{"  "}.empty());
    ought(Query{"+-*"}.empty());
}

// A word is found as itself, as the start of a word, as a word sharing a start of four letters or
// more (inflection), and with one typing error from five letters, two from eight. A word of one
// letter is found only whole, so the first letter typed does not find everything.
TRIAL("Query: starts, inflection and typing errors") {
    ought(whole("term", "The terminal under the panels"));
    ought(whole("kopiuj", "kopiowanie plików"));
    ought(whole("kopii", "kopiowanie plików"));
    ought(whole("termnal", "The terminal"));
    ought(whole("terminl", "The terminal"));
    ought(whole("synchronizacja", "synhronizacja skrzynek"));
    ought(whole("synchronizacja", "snyhronizacja skrzynek"));
    ought(!whole("tetmixnl", "The terminal"));
    ought(!whole("e", "The editor"));
    ought(whole("a", "a library"));
    ought(whole("ca", "catalogue"));
}

// A word found whole weighs more than its start, the start more than a shared start or a typing
// error; a word in the title four times as much as in the text, in the terms three times.
TRIAL("Query: the title weighs most, then the terms, then the text") {
    const Query query{"shell"};

    const int titled = query.scored("Shell", {}, {}).weight;
    const int termed = query.scored({}, "shell, console", {}).weight;
    const int told = query.scored({}, {}, "the shell").weight;

    ought(titled > termed);
    ought(termed > told);
    ought(told > 0);

    ought(Query{"shell"}.scored({}, {}, "shell").weight > Query{"shel"}.scored({}, {}, "shell").weight);
    ought(Query{"shel"}.scored({}, {}, "shell").weight > Query{"shlel"}.scored({}, {}, "shells").weight);
}

// Key names hold together across their plus, so a key is found as the settings write it.
TRIAL("Query: a key is one word across its plus") {
    ought(whole("ctrl+o", "Ctrl+O shows the terminal"));
    ought(!whole("ctrl+o", "Ctrl+X O lends the keys"));
    same(pointed("ctrl+o", "Press Ctrl+O now"), std::vector<std::string>{"Ctrl+O"});
}

// Chinese and Japanese are written without spaces: a word of the query is found inside a run of
// their characters, and only its own characters are pointed at.
TRIAL("Query: a word inside a run of ideographs") {
    ought(whole("终端", "面板下方的终端窗口"));
    same(pointed("终端", "面板下方的终端窗口"), std::vector<std::string>{"终端"});
    ought(!whole("终端", "面板下方的窗口"));
}

// The pieces pointed at are whole words of the text, in order, every word that answers.
TRIAL("Query: found points at the words of the text") {
    same(pointed("panel", "Panels and the panel"), (std::vector<std::string>{"Panels", "panel"}));
    same(pointed("źródło", "Źródła metadanych"), std::vector<std::string>{"Źródła"});
    same(pointed("zebra", "nothing here"), std::vector<std::string>{});
}
