#include "twa/handbook.hpp"

#include "talcite/json.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/order.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

using talcite::fs::Entry;
using talcite::fs::Kind;

constexpr const char* named = "handbook.json";

// A condition looks at one scene: the current panel or the other one. The `other.` prefix
// switches all three (entry, marked, folder), so the rest of the language does not need to know
// which panel it asks about.
struct Side {
    const Entry* entry;
    const std::vector<const Entry*>& marked;
    const stdfs::path& where;
};

// The current panel's side of the scene, or the other panel's when `other` is set.
Side sided(const Scene& scene, bool other) {
    if (other) return {scene.other, scene.other_marked, scene.other_where};

    return {scene.entry, scene.marked, scene.where};
}

// The entry's file name, as a string.
std::string called(const Entry& one) { return talcite::fs::to_string(one.where.filename()); }

// Whether anyone (owner, group or others) may execute the entry.
bool runnable(const Entry& one) {
    using stdfs::perms;

    return (one.rights & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
}

// The words of a condition, separated by spaces or tabs. A `!` stuck to a word means the same as
// a separate one, because people write it both ways.
std::vector<std::string> words_of(std::string_view said) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < said.size()) {
        while (at < said.size() && (said[at] == ' ' || said[at] == '\t')) ++at;

        if (at >= said.size()) break;

        std::size_t to = at;

        while (to < said.size() && said[to] != ' ' && said[to] != '\t') ++to;

        std::string_view word = said.substr(at, to - at);

        while (!word.empty() && word.front() == '!') {
            made.emplace_back("!");

            word.remove_prefix(1);
        }

        if (!word.empty()) made.emplace_back(word);

        at = to;
    }

    return made;
}

// One atom: `marked`, `file PATTERN`, `folder PATTERN` or `kind KIND`, with or without the
// `other.` prefix. It consumes as many words as it takes and advances `at` past them.
bool atomed(const std::vector<std::string>& words, std::size_t& at, const Scene& scene) {
    std::string_view word = words[at];

    const bool other = word.starts_with("other.");

    if (other) word.remove_prefix(6);

    const Side side = sided(scene, other);

    const auto argued = [&words, &at](std::string_view what) -> const std::string& {
        if (at + 1 >= words.size())
            throw std::runtime_error{"The condition '" + std::string{what} + "' needs a pattern."};

        return words[++at];
    };

    if (word == "marked") {
        ++at;

        return !side.marked.empty();
    }

    if (word == "file") {
        const std::string& pattern = argued(word);

        ++at;

        return side.entry != nullptr && ui::matched(called(*side.entry), pattern);
    }

    if (word == "folder") {
        const std::string& pattern = argued(word);

        ++at;

        // A folder pattern is written with slashes (`*/sub`), as in Midnight Commander, and such a
        // pattern works everywhere; on Windows a pattern with backslashes matches too, because that
        // is how the user sees the path.
        const std::string native = talcite::fs::to_string(side.where);

        std::string forward = native;

        std::replace(forward.begin(), forward.end(), '\\', '/');

        return ui::matched(forward, pattern) || ui::matched(native, pattern);
    }

    if (word == "kind") {
        const std::string& which = argued(word);

        ++at;

        // The kind name is checked before looking at the entry: a typo must throw in an empty folder
        // as well, not only once there is something to check it on.
        if (which != "file" && which != "folder" && which != "link" && which != "exec")
            throw std::runtime_error{"Unknown kind in a condition: '" + which + "'."};

        if (side.entry == nullptr) return false;

        if (which == "file") return side.entry->kind == Kind::file;
        if (which == "folder") return side.entry->kind == Kind::folder;
        if (which == "link") return side.entry->kind == Kind::link;

        return side.entry->kind == Kind::file && runnable(*side.entry);
    }

    throw std::runtime_error{"Unknown word in a condition: '" + std::string{words[at]} + "'."};
}

// A term: any number of `!` before an atom; each one flips the result.
bool termed(const std::vector<std::string>& words, std::size_t& at, const Scene& scene) {
    bool negated = false;

    while (at < words.size() && words[at] == "!") {
        negated = !negated;

        ++at;
    }

    if (at >= words.size()) throw std::runtime_error{"The condition ends after '!'."};

    return atomed(words, at, scene) != negated;
}

// The entries' names, each quoted for the shell, separated by spaces.
std::string listed(const std::vector<const Entry*>& these) {
    std::string made;

    for (const Entry* one : these) {
        if (!made.empty()) made += ' ';

        made += twa::quoted(called(*one));
    }

    return made;
}

// One macro by name. Something missing from the scene gives an empty string, not an error: the
// script runs with what there is, and the `when` condition is there to hide a command that makes
// no sense.
std::string macroed(std::string_view name, const Scene& scene) {
    const bool other = name.starts_with("other.");

    if (other) name.remove_prefix(6);

    const Side side = sided(scene, other);

    // A part of the current entry's path, quoted; without an entry, an empty quoted string.
    const auto piece = [&side](std::filesystem::path (std::filesystem::path::*part)() const) {
        return side.entry != nullptr ? twa::quoted(talcite::fs::to_string((side.entry->where.*part)()))
                                     : twa::quoted("");
    };

    if (name == "file") return piece(&std::filesystem::path::filename);
    if (name == "name") return piece(&std::filesystem::path::stem);
    if (name == "ext") return piece(&std::filesystem::path::extension);

    if (name == "folder") return twa::quoted(talcite::fs::to_string(side.where));

    if (name == "marked") return listed(side.marked);

    if (name == "chosen") {
        if (!side.marked.empty()) return listed(side.marked);

        return side.entry != nullptr ? twa::quoted(called(*side.entry)) : twa::quoted("");
    }

    throw std::runtime_error{"Unknown macro: '{" + std::string{name} + "}'."};
}

}

// One word for the shell. A name with a space, an apostrophe or an asterisk must reach the script
// as a single argument, neither split into several nor acting as a pattern. On POSIX it goes in
// single quotes, inside which `sh` interprets nothing; an apostrophe inside closes the quotes, is
// added escaped with a backslash, and opens them again (`it's` → `'it'\''s'`). For `cmd` it goes
// in double quotes, with a double quote or a percent sign inside doubled.
//
// Calls to it are qualified with `twa::` on purpose: if any header brings in <iomanip>,
// std::quoted found through ADL on a `std::string` would beat this `string_view` overload, and
// the script would get C++ stream quoting instead of shell quoting, silently.
std::string quoted(std::string_view said) {
#ifdef _WIN32
    std::string made = "\"";

    // The script is a `.cmd` file, where `%NAME%` expands even inside double quotes, so a file
    // name containing `%` would come out changed. In a batch file `%%` is a literal percent sign.
    for (const char one : said) {
        if (one == '"' || one == '%') made += one;

        made += one;
    }

    made += '"';

    return made;
#else
    std::string made = "'";

    for (const char one : said) {
        if (one == '\'') made += "'\\''";
        else made += one;
    }

    made += '\'';

    return made;
#endif
}

// Whether the scene meets the condition; an empty condition always does. The connectives go from
// left to right with no precedence: `a | b & c` is `(a | b) & c`. There are no parentheses,
// because a condition is meant to be one line in JSON; whoever needs more splits the command in
// two.
bool fits(std::string_view when, const Scene& scene) {
    const std::vector<std::string> words = words_of(when);

    if (words.empty()) return true;

    std::size_t at = 0;

    bool made = termed(words, at, scene);

    while (at < words.size()) {
        const std::string& glue = words[at];

        if (glue != "&" && glue != "|")
            throw std::runtime_error{"Expected '&' or '|' in a condition, got '" + glue + "'."};

        ++at;

        if (at >= words.size()) throw std::runtime_error{"The condition ends after '" + glue + "'."};

        const bool next = termed(words, at, scene);

        made = glue == "&" ? (made && next) : (made || next);
    }

    return made;
}

// The `{ask:...}` questions of a line, in order and each once: what has to be known before anyone
// asks the user. Only the shape is checked: an unclosed macro throws, as in `expanded`, but macro
// names are not checked, because `expanded` does that when it substitutes.
std::vector<std::string> questions(std::string_view line) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < line.size()) {
        if (line[at] != '{') {
            ++at;

            continue;
        }

        if (at + 1 < line.size() && line[at + 1] == '{') {
            at += 2;

            continue;
        }

        const std::size_t close = line.find('}', at + 1);

        if (close == std::string_view::npos)
            throw std::runtime_error{"A macro is not closed: '" + std::string{line.substr(at)} + "'."};

        const std::string_view inside = line.substr(at + 1, close - at - 1);

        if (inside.starts_with("ask:")) {
            const std::string prompt{inside.substr(4)};

            if (std::find(made.begin(), made.end(), prompt) == made.end()) made.push_back(prompt);
        }

        at = close + 1;
    }

    return made;
}

// Expands the macros in braces, like the placeholders in `Lang`; `{{` and `}}` are literal braces.
// `{ask:Question}` takes its answer from `answers`: the caller asks the questions before
// substituting (`questions`), because a window does not stop the program. A macro without an
// answer throws; cancelling is the business of the question window.
std::string expanded(std::string_view line, const Scene& scene, const Answers& answers) {
    std::string made;

    std::size_t at = 0;

    while (at < line.size()) {
        const char one = line[at];

        if (one == '{') {
            if (at + 1 < line.size() && line[at + 1] == '{') {
                made += '{';
                at += 2;

                continue;
            }

            const std::size_t close = line.find('}', at + 1);

            if (close == std::string_view::npos)
                throw std::runtime_error{"A macro is not closed: '" + std::string{line.substr(at)} + "'."};

            const std::string_view inside = line.substr(at + 1, close - at - 1);

            if (inside.starts_with("ask:")) {
                const auto told = answers.find(std::string{inside.substr(4)});

                if (told == answers.end())
                    throw std::runtime_error{"The macro '{" + std::string{inside} + "}' has no answer."};

                made += twa::quoted(told->second);
            } else {
                made += macroed(inside, scene);
            }

            at = close + 1;

            continue;
        }

        if (one == '}' && at + 1 < line.size() && line[at + 1] == '}') {
            made += '}';
            at += 2;

            continue;
        }

        made += one;
        ++at;
    }

    return made;
}

// The handbook from its JSON document. The file's shape is checked when it is read, not when it is
// used: the user edits this file by hand and should hear about a typo at once, not at the third
// command from the top. It takes a value, not text: the caller parses through the program's seam,
// where malformed text stops as `Refused` with the adapter's message, so what arrives here is
// already a tree, and only its shape is checked.
Handbook::Handbook(const talcite::json::Value& given) {
    if (given.object() == nullptr) throw std::runtime_error{"The handbook is not a JSON object."};

    const talcite::json::Value* found = talcite::json::member(given, "commands");

    if (found == nullptr || found->array() == nullptr)
        throw std::runtime_error{"The handbook has no 'commands' list."};

    std::size_t which = 0;

    for (const talcite::json::Value& one : *found->array()) {
        ++which;

        const std::string label = "The command #" + std::to_string(which);

        if (one.object() == nullptr) throw std::runtime_error{label + " is not a JSON object."};

        const auto string_at = [&one, &label](const char* key, bool needed) {
            const talcite::json::Value* got = talcite::json::member(one, key);

            if (got == nullptr) {
                if (needed) throw std::runtime_error{label + " has no '" + key + "'."};

                return std::string{};
            }

            if (got->string() == nullptr) throw std::runtime_error{label + ": '" + key + "' is not a string."};

            return *got->string();
        };

        Command made;

        made.text = string_at("text", true);
        made.key = string_at("key", false);
        made.when = string_at("when", false);
        made.chosen = string_at("chosen", false);

        const talcite::json::Value* run = talcite::json::member(one, "run");

        if (run == nullptr || run->array() == nullptr || run->array()->empty())
            throw std::runtime_error{label + " has no 'run' list."};

        for (const talcite::json::Value& line : *run->array()) {
            if (line.string() == nullptr)
                throw std::runtime_error{label + ": a line of 'run' is not a string."};

            made.run.push_back(*line.string());
        }

        if (const talcite::json::Value* view = talcite::json::member(one, "view"); view != nullptr) {
            if (view->boolean() == nullptr) throw std::runtime_error{label + ": 'view' is not a boolean."};

            made.view = *view->boolean();
        }

        commands_.push_back(std::move(made));
    }
}

// Where the user's handbook lives: the user puts it there, and messages name this place. Reading
// also looks next to the program (`paths::fetched`), but that is the pool's job, not this one's.
stdfs::path Handbook::where() { return paths::user() / named; }

// The commands whose `when` condition the scene meets, in the file's order.
std::vector<const Handbook::Command*> Handbook::shown(const Scene& scene) const {
    std::vector<const Command*> made;

    for (const Command& one : commands_)
        if (fits(one.when, scene)) made.push_back(&one);

    return made;
}

// The default command: the first shown one whose `chosen` condition holds; when none does, the
// first shown one.
const Handbook::Command* Handbook::preferred(const Scene& scene) const {
    const std::vector<const Command*> these = shown(scene);

    for (const Command* one : these)
        if (!one->chosen.empty() && fits(one->chosen, scene)) return one;

    return these.empty() ? nullptr : these.front();
}

}
