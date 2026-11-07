#include "shelfwords.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string_view>

#include "talcite/fs.hpp"
#include "twa/shelf.hpp"

#include "cells.hpp"

// The words the library windows share (`FoundingDialog`, `LibraryDialog`, `RemovalDialog`): what
// the layouts are called where a person picks the program that plays the library, and the phrases
// of counts and periods, so that the three windows say the same thing the same way. Also the way
// Info writes permissions and attributes, which the window of an undo from the panels shares.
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

// The permissions as in ls -l and in octal, as in MC's Info; empty when unknown.
std::string righted(std::filesystem::perms rights) {
    using std::filesystem::perms;

    if (rights == perms::unknown) return {};

    const unsigned bits = static_cast<unsigned>(rights) & 07777u;

    constexpr const char* letters = "rwxrwxrwx";

    std::string made;

    for (int at = 0; at < 9; ++at) made += (bits & (0400u >> at)) != 0 ? letters[at] : '-';

    char octal[8] = {};

    (void)std::snprintf(octal, sizeof octal, "%04o", bits);

    return made + " (" + octal + ")";
}

// The attributes of a file where the system keeps no permissions (Windows): read-only, hidden and
// system, or the word for none.
std::string attributed(const talcite::fs::Attributes& one) {
    const Lang& said = Lang::instance();

    std::vector<std::string> made;

    if (one.readonly) made.push_back(said.get("info", "flag", "readonly"));
    if (one.hidden) made.push_back(said.get("info", "flag", "hidden"));
    if (one.system) made.push_back(said.get("info", "flag", "system"));

    if (made.empty()) return said.get("info", "flag", "none");

    std::string joined_up;

    for (const std::string& each : made) joined_up += (joined_up.empty() ? "" : ", ") + each;

    return joined_up;
}

// A value of a time, the permissions or the attributes as Info writes it, for the rows of undoing
// a change from Info: the full date and time, the permissions as in ls -l and in octal, the
// attributes by their words.
std::string facet_said(shelf::Facet facet, std::int64_t value) {
    switch (facet) {
        case shelf::Facet::time: return cells::instant(std::chrono::sys_seconds{std::chrono::seconds{value}});
        case shelf::Facet::rights: return righted(static_cast<std::filesystem::perms>(value));
        case shelf::Facet::attributes: {
            talcite::fs::Attributes flags;

            flags.hidden = (value & 1) != 0;
            flags.readonly = (value & 2) != 0;
            flags.system = (value & 4) != 0;

            return attributed(flags);
        }
    }

    return {};
}

}
