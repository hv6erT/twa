#include "shelfwords.hpp"

#include <string_view>

#include "twa/shelf.hpp"

// The words the library windows share (`FoundingDialog`, `LibraryDialog`, `RemovalDialog`): what
// the layouts are called where a person picks the program that plays the library, and the phrases
// of counts and periods, so that the three windows say the same thing the same way.
namespace twa::ui {

// The names of the layouts in the order of the conventions, as the "Played by" choice lists them:
// the media servers by their names, and the neutral layout as "No server", since a person picks the
// program, not a layout.
std::vector<std::string> layout_names(const Lang& said) {
    std::vector<std::string> made;

    for (const shelf::Convention& one : shelf::conventions())
        made.push_back(one.layout == shelf::Layout::neutral ? said.get("library", "unserved") : said.get("layout", std::string{one.name}));

    return made;
}

// The name of a tidying mode, as the options list it.
std::string tidy_name(const Lang& said, shelf::Tidy how) { return said.get("tidy", std::string{shelf::name_of(how)}); }

// How long the trash keeps things: so many days, or for good when the period is zero.
std::string trash_phrase(const Lang& said, int days) {
    if (days <= 0) return said.get("library", "forever");

    return filled(said.counted(static_cast<std::uint64_t>(days), "library", "days"), {std::to_string(days)});
}

// What made a history entry, in the words of Info: tidying, a drop, an undo and the rest. An
// operation from the panels never stands in a library's history; it would count as from outside.
std::string cause_name(const Lang& said, shelf::Cause one) {
    const char* key = "tidy";

    switch (one) {
        case shelf::Cause::tidy: key = "tidy"; break;
        case shelf::Cause::undo: key = "undo"; break;
        case shelf::Cause::redo: key = "redo"; break;
        case shelf::Cause::drop: key = "drop"; break;
        case shelf::Cause::outside: key = "outside"; break;
        case shelf::Cause::sync: key = "sync"; break;
        case shelf::Cause::restore: key = "restore"; break;
        case shelf::Cause::copy:
        case shelf::Cause::move:
        case shelf::Cause::info: key = "outside"; break;
    }

    return said.get("info", "cause", key);
}

// So many history entries.
std::string entries_phrase(const Lang& said, std::size_t many) {
    return filled(said.counted(many, "library", "entries"), {std::to_string(many)});
}

// So many files.
std::string files_phrase(const Lang& said, std::size_t many) {
    return filled(said.counted(many, "library", "files"), {std::to_string(many)});
}

}
