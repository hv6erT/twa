#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"

#include "talcite/fs.hpp"

#include "tal/testing.hpp"

// Comments are the documentation of this code, so a name quoted in one with backticks has to
// exist. A comment that speaks of things that are gone looks true and is therefore worse than
// no comment at all.
//
// A name is checked against the document that defines it, not against the whole text of the
// project:
//
//   C++ name     - the code of twa and talcite, with comments left out
//   skin role    - keys under `styles` and `glyphs` in `skins/*.json` and in the built-in skin
//   `Lang` key   - paths in `lang/en-US.json`
//   settings key - paths in the built-in document in `settings.cpp`
//   skin name    - file names in `skins/`
//   file name    - the files of the project
//
// Comments are left out of the code that names are looked up in; otherwise every quoted name
// would prove itself. For the same reason this file's own code is left out too. A name from
// elsewhere (a Windows function the code does not call, a name from Midnight Commander) is
// written without backticks: why something is not here belongs to the sentence that says so,
// not to a list of exceptions in the test.
//
// A qualified name (`Panel::hold`) is checked harder: it has to appear in the code as written,
// or its member has to appear in the body of the class, its own or inherited.
//
// Headers carry no comments at all: what a name in a header does not say for itself is said
// next to its definition, in the `.cpp` file.
// The exception are headers that hold only inline or template code, listed in
// `inline-headers.txt`: with no `.cpp` file of their own, they explain their code where it is.

#ifndef TWA_TALCITE_DIR
#define TWA_TALCITE_DIR ""
#endif

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;

// Parsed through the same seam the program reads with. Broken text gives null instead of an
// exception, so that the test can say which file is unreadable and go on checking.
Value parsed(std::string_view text) {
    try {
        return twa::codecs::json().decoded(talcite::bytes(text));
    } catch (const talcite::Refused&) {
        return Value{};
    }
}

// The project root, counted from this file: `naming.cpp` lies one directory below it.
stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

// The whole content of a file, or nothing when it cannot be read.
std::string slurped(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

// Whether the text ends with the given tail.
bool ends(std::string_view whole, std::string_view tail) {
    return whole.size() >= tail.size() && whole.compare(whole.size() - tail.size(),
                                                        tail.size(), tail) == 0;
}

// Whether the file is C++ code: a `.cpp` or `.hpp` file.
bool coded(const stdfs::path& one) {
    const std::string ending = talcite::fs::to_string(one.extension());

    return ending == ".hpp" || ending == ".cpp";
}

struct Comment {
    std::size_t line = 0;
    std::string text;
};

struct Split {
    std::string code;
    std::vector<Comment> comments;
};

// Whether the character can be part of an identifier.
bool wordy(char one) { return std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '_'; }

// A source file taken apart into code and comments. Comments become spaces in the code, so that
// line numbers stay; string and character literals, raw strings included, stay code, so that
// `https://` in a string is not a comment. An apostrophe right after a letter or digit is a digit
// separator (`1'000`), not the start of a character literal.
Split split(std::string_view source) {
    Split made;

    made.code.reserve(source.size());

    std::size_t line = 1;
    std::size_t at = 0;

    const auto keep = [&](char one) {
        if (one == '\n') ++line;

        made.code += one;
    };

    while (at < source.size()) {
        const char one = source[at];

        if (source.compare(at, 2, "//") == 0) {
            const std::size_t end = std::min(source.find('\n', at), source.size());

            made.comments.push_back({line, std::string{source.substr(at + 2, end - at - 2)}});
            made.code.append(end - at, ' ');
            at = end;

            continue;
        }

        if (source.compare(at, 2, "/*") == 0) {
            const std::size_t end = std::min(source.find("*/", at + 2), source.size());
            const std::size_t stop = std::min(end + 2, source.size());

            std::size_t from = at + 2;

            for (std::size_t here = from; here <= end && here < source.size(); ++here) {
                if (here == end || source[here] == '\n') {
                    made.comments.push_back({line, std::string{source.substr(from, here - from)}});

                    if (here < end) {
                        ++line;
                        from = here + 1;
                    }
                }
            }

            for (std::size_t here = at; here < stop; ++here) made.code += source[here] == '\n' ? '\n' : ' ';

            at = stop;

            continue;
        }

        const bool after_word = at > 0 && wordy(source[at - 1]);

        if (one == '"' && at > 0 && source[at - 1] == 'R' &&
            (at < 2 || !wordy(source[at - 2]) || std::string_view{"8LuU"}.find(source[at - 2]) != std::string_view::npos)) {
            const std::size_t open = source.find('(', at);

            if (open != std::string_view::npos) {
                const std::string closer = ")" + std::string{source.substr(at + 1, open - at - 1)} + "\"";
                const std::size_t end = std::min(source.find(closer, open), source.size());
                const std::size_t stop = std::min(end + closer.size(), source.size());

                for (std::size_t here = at; here < stop; ++here) keep(source[here]);

                at = stop;

                continue;
            }
        }

        if (one == '"' || (one == '\'' && !after_word)) {
            keep(one);
            ++at;

            while (at < source.size() && source[at] != one && source[at] != '\n') {
                if (source[at] == '\\' && at + 1 < source.size()) keep(source[at++]);

                keep(source[at++]);
            }

            if (at < source.size()) keep(source[at++]);

            continue;
        }

        keep(one);
        ++at;
    }

    return made;
}

// The code with the contents of string and character literals turned into spaces, so that a brace
// inside a literal does not count as a brace.
std::string blanked(std::string_view code) {
    std::string made{code};

    std::size_t at = 0;

    while (at < code.size()) {
        const char one = code[at];

        if (one == '"' && at > 0 && code[at - 1] == 'R' &&
            (at < 2 || !wordy(code[at - 2]) || std::string_view{"8LuU"}.find(code[at - 2]) != std::string_view::npos)) {
            const std::size_t open = code.find('(', at);

            if (open != std::string_view::npos) {
                const std::string closer = ")" + std::string{code.substr(at + 1, open - at - 1)} + "\"";
                const std::size_t end = std::min(code.find(closer, open), code.size());
                const std::size_t stop = std::min(end + closer.size(), code.size());

                for (std::size_t here = at + 1; here + 1 < stop; ++here)
                    if (made[here] != '\n') made[here] = ' ';

                at = stop;

                continue;
            }
        }

        if (one == '"' || (one == '\'' && !(at > 0 && wordy(code[at - 1])))) {
            std::size_t here = at + 1;

            while (here < code.size() && code[here] != one && code[here] != '\n') {
                if (code[here] == '\\' && here + 1 < code.size()) made[here++] = ' ';

                made[here++] = ' ';
            }

            at = here + 1;

            continue;
        }

        ++at;
    }

    return made;
}

// The text without spaces, tabs and line ends on either side.
std::string trimmed(std::string_view text) {
    const std::size_t from = text.find_first_not_of(" \t\r\n");

    if (from == std::string_view::npos) return {};

    return std::string{text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1)};
}

// Leading access labels (`public:`) in front of a declaration, or nothing.
std::size_t labelled(std::string_view text) {
    for (const std::string_view label : {std::string_view{"public"}, std::string_view{"private"}, std::string_view{"protected"}}) {
        if (text.substr(0, label.size()) != label) continue;

        std::size_t at = label.size();

        while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\n')) ++at;

        if (at < text.size() && text[at] == ':' && (at + 1 == text.size() || text[at + 1] != ':')) return at + 1;
    }

    return 0;
}

enum class Head : std::uint8_t { none, function, initializing };

// What the text in front of an opening brace is. A function definition is a name with a parameter
// list, then only qualifiers (`const`, `noexcept`, `override`, a trailing return type) or a
// constructor's initializer list. A brace inside an initializer list that is not finished yet
// (`: size_{…}`, `: Dialog(Shape{…})`) is brace initialization of a member or a base. Control
// statements, lambdas, classes, namespaces and other brace initialization are none of these.
Head signature(std::string_view given) {
    std::string text;

    for (std::size_t at = 0; at < given.size();) {
        const std::size_t end = std::min(given.find('\n', at), given.size());
        const std::string line = trimmed(given.substr(at, end - at));

        if (!line.empty() && line.front() != '#') text += line + ' ';

        at = end + 1;
    }

    for (std::size_t at = text.find("[["); at != std::string::npos; at = text.find("[[")) {
        const std::size_t end = text.find("]]", at);

        if (end == std::string::npos) break;

        text.erase(at, end + 2 - at);
    }

    text = trimmed(text);

    while (const std::size_t skip = labelled(text)) text = trimmed(std::string_view{text}.substr(skip));

    std::size_t open = text.find('(');

    if (open == std::string::npos || open == 0) return Head::none;

    const std::string head = trimmed(std::string_view{text}.substr(0, open));

    // `operator()` has its parameter list after its own pair of parentheses.
    if (head.ends_with("operator") && text.compare(open, 2, "()") == 0) open = text.find('(', open + 2);

    if (open == std::string::npos) return Head::none;

    std::vector<std::string> words;
    std::string word;

    for (const char one : head + ' ') {
        if (wordy(one) && !(word.empty() && std::isdigit(static_cast<unsigned char>(one)) != 0)) {
            word += one;
        } else if (!word.empty()) {
            words.push_back(word);
            word.clear();
        }
    }

    constexpr std::string_view keys[] = {"if", "for", "while", "switch", "catch", "return", "else", "do", "sizeof",
                                         "alignof", "new", "delete", "throw", "case", "co_return", "static_assert",
                                         "typedef", "using", "class", "struct", "enum", "union", "namespace", "TRIAL",
                                         "extern"};

    const auto key = [&keys](const std::string& one) { return std::find(std::begin(keys), std::end(keys), one) != std::end(keys); };

    if (words.empty() || key(words.front()) || key(words.back())) return Head::none;
    if (words.front() == "template" && words.size() > 1 && key(words[1])) return Head::none;

    const bool operating = head.find("operator") != std::string::npos;

    if (!operating && head.find_first_of("=[]{}") != std::string::npos) return Head::none;
    if (!operating && !wordy(head.back())) return Head::none;

    std::size_t close = std::string::npos;
    std::size_t deep = 0;

    for (std::size_t at = open; at < text.size(); ++at) {
        if (text[at] == '(') ++deep;
        else if (text[at] == ')' && --deep == 0) {
            close = at;
            break;
        }
    }

    if (close == std::string::npos) return Head::none;

    std::string rest = trimmed(std::string_view{text}.substr(close + 1));

    while (!rest.empty()) {
        if (rest.starts_with("->") || rest.starts_with("requires")) return Head::function;

        if (rest.front() == ':' && !rest.starts_with("::")) {
            const std::string init = trimmed(std::string_view{rest}.substr(1));

            int level = 0;

            for (const char one : init) level += one == '(' ? 1 : one == ')' ? -1 : 0;

            const bool finished = level == 0 && !init.empty() && (init.back() == ')' || init.back() == '}');

            return finished ? Head::function : Head::initializing;
        }

        if (rest.starts_with("noexcept(")) {
            std::size_t level = 0;
            std::size_t at = 8;

            for (; at < rest.size(); ++at) {
                if (rest[at] == '(') ++level;
                else if (rest[at] == ')' && --level == 0) break;
            }

            rest = trimmed(std::string_view{rest}.substr(std::min(at + 1, rest.size())));

            continue;
        }

        bool taken = false;

        for (const std::string_view qualifier : {std::string_view{"const"}, std::string_view{"noexcept"}, std::string_view{"override"},
                                                 std::string_view{"final"}, std::string_view{"mutable"}}) {
            if (rest.starts_with(qualifier) && (rest.size() == qualifier.size() || !wordy(rest[qualifier.size()]))) {
                rest = trimmed(std::string_view{rest}.substr(qualifier.size()));
                taken = true;
                break;
            }
        }

        if (taken) continue;

        if (rest.front() == '&') {
            rest = trimmed(std::string_view{rest}.substr(rest.starts_with("&&") ? 2 : 1));
            continue;
        }

        return Head::none;
    }

    return Head::function;
}

struct Definition {
    std::size_t line = 0;
    bool empty = false;
};

// The function definitions of a source file: the line where each one starts (its `template` or
// attribute line, if any) and whether its body is empty.
std::vector<Definition> definitions(std::string_view source) {
    const std::string code = blanked(split(source).code);

    std::vector<std::size_t> lines(code.size() + 1, 1);

    for (std::size_t at = 0; at < code.size(); ++at) lines[at + 1] = lines[at] + (code[at] == '\n' ? 1 : 0);

    std::vector<Definition> made;
    std::size_t last = 0;

    for (std::size_t at = 0; at < code.size(); ++at) {
        const char one = code[at];

        if (one == ';' || one == '}') {
            last = at + 1;
            continue;
        }

        if (one != '{') continue;

        const std::string_view before = std::string_view{code}.substr(last, at - last);
        const bool parenthesized = std::count(before.begin(), before.end(), '(') > std::count(before.begin(), before.end(), ')');
        const Head head = parenthesized ? Head::initializing : signature(before);

        // Braces inside an initializer list or inside parentheses (a default argument `= {}`, a
        // lambda passed as an argument) are skipped, and the text before them goes on.
        if (head == Head::initializing) {
            std::size_t deep = 0;

            for (; at < code.size(); ++at) {
                if (code[at] == '{') ++deep;
                else if (code[at] == '}' && --deep == 0) break;
            }

            continue;
        }

        if (head == Head::function) {
            std::size_t from = last;

            for (;;) {
                while (from < at && std::isspace(static_cast<unsigned char>(code[from])) != 0) ++from;

                if (const std::size_t skip = labelled(std::string_view{code}.substr(from, at - from))) {
                    from += skip;
                    continue;
                }

                if (from < at && code[from] == '#') {
                    from = std::min(code.find('\n', from), at);
                    continue;
                }

                break;
            }

            std::size_t next = at + 1;

            while (next < code.size() && std::isspace(static_cast<unsigned char>(code[next])) != 0) ++next;

            made.push_back({lines[from], next < code.size() && code[next] == '}'});
        }

        last = at + 1;
    }

    return made;
}

// The lines that hold nothing but a comment.
std::set<std::size_t> commented(std::string_view source) {
    std::set<std::size_t> made;

    std::vector<std::string_view> rows;

    for (std::size_t at = 0; at <= source.size();) {
        const std::size_t end = std::min(source.find('\n', at), source.size());

        rows.push_back(source.substr(at, end - at));
        at = end + 1;
    }

    for (const Comment& one : split(source).comments) {
        if (one.line == 0 || one.line > rows.size()) continue;

        const std::string row = trimmed(rows[one.line - 1]);

        if (row.starts_with("//") || row.starts_with("/*") || row.starts_with("*")) made.insert(one.line);
    }

    return made;
}

// The code of the sources, without comments. This file's own code stays out (see the note at
// the top).
std::string gathered(const stdfs::path& from, bool deep = true) {
    std::string whole;

    if (!stdfs::exists(from)) return whole;

    const auto take = [&whole](const stdfs::directory_entry& one) {
        if (one.is_regular_file() && coded(one.path()) && one.path().filename() != "naming.cpp")
            whole += split(slurped(one.path())).code + '\n';
    };

    if (deep)
        for (const auto& one : stdfs::recursive_directory_iterator{from}) take(one);
    else
        for (const auto& one : stdfs::directory_iterator{from}) take(one);

    return whole;
}

// A whole word, not a piece of another: `put` must not count because of `output`.
bool present(std::string_view whole, std::string_view stem) {
    if (stem.empty()) return false;

    for (std::size_t at = whole.find(stem); at != std::string_view::npos;
         at = whole.find(stem, at + 1)) {
        const bool before = at == 0 || !wordy(whole[at - 1]);
        const bool after = at + stem.size() == whole.size() || !wordy(whole[at + stem.size()]);

        if (before && after) return true;
    }

    return false;
}

// The body of a class or struct of the given name and the list of its bases. The word `class` or
// `struct` is looked for before the name, so that a use is not taken for a declaration, and
// forward declarations (`class Panel;`) are skipped, as they have no body.
struct Told {
    std::string body;
    std::vector<std::string> above;
};

// Every class or struct of the given name found in the code, with its body and bases.
std::vector<Told> told(std::string_view whole, std::string_view name) {
    std::vector<Told> every;

    for (std::size_t at = whole.find(name); at != std::string_view::npos;
         at = whole.find(name, at + 1)) {
        if (at + name.size() < whole.size() && wordy(whole[at + name.size()])) continue;

        std::size_t back = at;

        while (back > 0 && (whole[back - 1] == ' ' || whole[back - 1] == '\t')) --back;

        const bool klass = back >= 5 && whole.substr(back - 5, 5) == "class";
        const bool structure = back >= 6 && whole.substr(back - 6, 6) == "struct";

        if (!klass && !structure) continue;

        Told made;

        std::size_t here = at + name.size();
        std::string bases;

        while (here < whole.size() && whole[here] != '{' && whole[here] != ';') {
            bases += whole[here];
            ++here;
        }

        if (here == whole.size() || whole[here] == ';') continue;

        std::size_t deep = 0;
        const std::size_t from = here;

        for (; here < whole.size(); ++here) {
            if (whole[here] == '{') ++deep;
            else if (whole[here] == '}' && --deep == 0) break;
        }

        made.body = std::string{whole.substr(from, here - from)};

        std::string word;

        for (const char one : bases) {
            if (wordy(one)) {
                word += one;
            } else {
                if (word.size() > 2 && word != "public" && word != "private" &&
                    word != "protected" && word != "virtual")
                    made.above.push_back(word);

                word.clear();
            }
        }

        if (!word.empty() && word != "public" && word != "private" && word != "protected")
            made.above.push_back(word);

        every.push_back(std::move(made));
    }

    return every;
}

// Dotted paths of a JSON document: `{"panel": {"sort": …}}` gives `panel` and `panel.sort`.
void flat(const Value& one, const std::string& at, std::set<std::string>& into) {
    if (one.object() == nullptr) return;

    for (const auto& [key, value] : *one.object()) {
        const std::string here = at.empty() ? key : at + '.' + key;

        into.insert(here);

        flat(value, here, into);
    }
}

// A raw string taken out of a source file: the only place where the built-in skin and the
// document of default values stand. When the marker is not found, the test says so instead of
// quietly checking less.
std::string raw(std::string_view whole, std::string_view tag, std::string_view label) {
    const std::string opener = std::string{"R\""} + std::string{label} + "(";
    const std::string closer = std::string{")"} + std::string{label} + "\"";

    const std::size_t from = whole.find(tag);

    if (from == std::string_view::npos) return {};

    const std::size_t here = whole.find(opener, from);

    if (here == std::string_view::npos) return {};

    const std::size_t upto = whole.find(closer, here + opener.size());

    if (upto == std::string_view::npos) return {};

    return std::string{whole.substr(here + opener.size(), upto - here - opener.size())};
}

struct Named {
    std::set<std::string> roles;
    std::set<std::string> said;
    std::set<std::string> kept;
    std::set<std::string> skins;
    std::set<std::string> files;
    std::string code;
    std::string lib;
    std::string build;
    std::vector<std::string> amiss;
};

// Adds the keys of one part of a skin document (`styles` or `glyphs`) to the set.
void keyed(const Value& one, const char* part, std::set<std::string>& into) {
    const Value* found = talcite::json::member(one, part);

    if (found != nullptr && found->object() != nullptr)
        for (const auto& [key, value] : *found->object()) into.insert(key);
}

// Everything names are checked against, gathered once per test.
Named taken() {
    Named made;

    const stdfs::path here = root();

    for (const char* base : {"src", "sources", "app", "test"}) made.code += gathered(here / base);

    for (const char* one : {"CMakeLists.txt", "CMakePresets.json"})
        made.build += slurped(here / one) + '\n';

    made.build += slurped(here / "test" / "CMakeLists.txt");

    // The release build scripts are part of the build: their functions and variables are names just
    // like CMake options.
    for (const auto& one : stdfs::recursive_directory_iterator{here / "scripts"})
        if (one.is_regular_file() && one.path().extension() == ".cmake") made.build += slurped(one.path()) + '\n';

    const stdfs::path lib{TWA_TALCITE_DIR};

    if (lib.empty() || !stdfs::exists(lib / "talcite" / "include" / "talcite"))
        made.amiss.emplace_back("talcite not found - check TWA_TALCITE_DIR");
    else
        made.lib = gathered(lib / "talcite" / "include" / "talcite") + gathered(lib / "talcite" / "src") +
                   gathered(lib / "tal" / "include" / "tal") + gathered(lib / "tal" / "src");

    for (const auto& one : stdfs::directory_iterator{here / "skins"}) {
        if (!one.is_regular_file() || one.path().extension() != ".json") continue;

        made.skins.insert(talcite::fs::to_string(one.path().stem()));

        const Value said = parsed(slurped(one.path()));

        if (said.object() == nullptr) {
            made.amiss.push_back("unreadable skin: " +
                                 talcite::fs::to_string(one.path().filename()));
            continue;
        }

        keyed(said, "styles", made.roles);
        keyed(said, "glyphs", made.roles);
    }

    made.skins.insert("mono");

    const std::string plain_skin =
        raw(slurped(here / "src" / "mono.hpp"), "mono", "json");

    if (plain_skin.empty()) {
        made.amiss.emplace_back("built-in skin not found in mono.hpp");
    } else {
        const Value said = parsed(plain_skin);

        if (said.object() == nullptr) made.amiss.emplace_back("unreadable built-in skin");
        else {
            keyed(said, "styles", made.roles);
            keyed(said, "glyphs", made.roles);
        }
    }

    const Value told = parsed(slurped(here / "lang" / "en-US.json"));

    if (told.object() == nullptr) made.amiss.emplace_back("no keys found in lang/en-US.json");
    else flat(told, {}, made.said);

    const std::string plain = raw(slurped(here / "src" / "settings.cpp"), "plain_text", "");

    if (plain.empty()) {
        made.amiss.emplace_back("built-in values not found in settings.cpp");
    } else {
        const Value plainly = parsed(plain);

        if (plainly.object() == nullptr) made.amiss.emplace_back("unreadable built-in values");
        else flat(plainly, {}, made.kept);
    }

    for (const auto& one : stdfs::directory_iterator{here})
        if (one.is_regular_file())
            made.files.insert(talcite::fs::to_string(one.path().filename()));

    for (const char* base : {"src", "sources", "app", "test", "skins", "lang", "scripts"})
        for (const auto& one : stdfs::recursive_directory_iterator{here / base})
            if (one.is_regular_file())
                made.files.insert(talcite::fs::to_string(one.path().filename()));

    return made;
}

// A qualified name either appears in the code as written (`void Panel::hold(...)`), or its member
// lies in the body of the class, its own or inherited: `Select::options` comes from `OptionsMixin`.
bool inherited(const Named& all, const std::string& owner, const std::string& stem, int deep) {
    if (deep > 4) return false;

    for (const std::string* whole : {&all.code, &all.lib})
        for (const Told& one : told(*whole, owner)) {
            if (present(one.body, stem)) return true;

            for (const std::string& up : one.above)
                if (inherited(all, up, stem, deep + 1)) return true;
        }

    return false;
}

// Whether the text is a single C++ identifier.
bool identifier(std::string_view one) {
    if (one.empty() || (!std::isalpha(static_cast<unsigned char>(one[0])) && one[0] != '_'))
        return false;

    return std::all_of(one.begin(), one.end(), wordy);
}

// `Panel` or `Panel::hold`; `name()` counts the same as `name`.
bool cplusplus(std::string_view one, std::string& owner, std::string& stem) {
    const std::size_t colon = one.find("::");

    if (colon == std::string_view::npos) {
        if (!identifier(one)) return false;

        owner.clear();
        stem = std::string{one};

        return true;
    }

    if (one.find("::", colon + 2) != std::string_view::npos) return false;

    if (!identifier(one.substr(0, colon)) || !identifier(one.substr(colon + 2))) return false;

    owner = std::string{one.substr(0, colon)};
    stem = std::string{one.substr(colon + 2)};

    return true;
}

// `twa.panel.status`, `panel.updir`, `panels.cpp`: parts separated by dots, without the characters
// that would make a pattern (`twa.panel.name.*`) or a piece of code out of it.
bool dotted(std::string_view one) {
    if (one.empty() || one.find('.') == std::string_view::npos) return false;

    bool fresh = true;

    for (const char letter : one) {
        if (letter == '.') {
            if (fresh) return false;

            fresh = true;

            continue;
        }

        if (!wordy(letter)) return false;

        fresh = false;
    }

    return !fresh;
}

// Whether the dotted text names a file, judged by its extension.
bool filed(std::string_view one) {
    for (const char* tail : {".cpp", ".hpp", ".json", ".md", ".txt", ".ini", ".c", ".h", ".cmake", ".in", ".symbols"})
        if (ends(one, tail)) return true;

    return false;
}

// Headers that hold only inline or template code have no `.cpp` file to explain it in, so they
// keep their comments. They are listed, one path per line, in `inline-headers.txt`; their
// comments are checked like those of a `.cpp` file.
std::set<std::string> inlined() {
    std::set<std::string> made;

    std::istringstream lines{slurped(root() / "test" / "inline-headers.txt")};
    std::string line;

    while (std::getline(lines, line))
        if (!line.empty()) made.insert(line);

    return made;
}

// Every code file of the project, by its path relative to the root, with `/` as the separator.
std::vector<std::pair<std::string, stdfs::path>> sources() {
    std::vector<std::pair<std::string, stdfs::path>> made;

    for (const char* base : {"src", "sources", "app", "test"})
        for (const auto& one : stdfs::recursive_directory_iterator{root() / base})
            if (one.is_regular_file() && coded(one.path())) {
                std::string relative = talcite::fs::to_string(one.path().lexically_relative(root()));

                std::replace(relative.begin(), relative.end(), '\\', '/');

                made.emplace_back(std::move(relative), one.path());
            }

    std::sort(made.begin(), made.end());

    return made;
}

// What is wrong with one name quoted in a comment, or nothing.
std::string checked(const Named& all, std::string one) {
    if (one.size() > 2 && one.compare(one.size() - 2, 2, "()") == 0) one.resize(one.size() - 2);

    std::string owner;
    std::string stem;

    if (dotted(one)) {
        if (filed(one)) return all.files.contains(one) ? "" : "no such file";

        if (one.rfind("twa.", 0) == 0)
            return all.roles.contains(one) ? "" : "no such role in any skin or in the built-in one";

        if (!all.said.contains(one) && !all.kept.contains(one))
            return "no such key in lang/en-US.json or in the built-in values";

        return "";
    }

    if (!cplusplus(one, owner, stem)) return "";

    if (!owner.empty()) {
        if (present(all.code, one) || present(all.lib, one) || inherited(all, owner, stem, 0)) return "";

        return "not in the code, nor in the body of " + owner;
    }

    if (stem.size() < 3) return "";

    if (present(all.code, stem) || present(all.lib, stem) || present(all.build, stem) || all.skins.contains(stem))
        return "";

    return "not in the code of twa or talcite";
}

}

TRIAL("Names: every name quoted in a comment exists") {
    const Named all = taken();
    const std::set<std::string> kept = inlined();

    std::vector<std::string> bad = all.amiss;

    for (const auto& [name, where] : sources()) {
        if (where.extension() != ".cpp" && !kept.contains(name)) continue;

        for (const Comment& comment : split(slurped(where)).comments) {
            const std::string& text = comment.text;

            for (std::size_t at = text.find('`'); at != std::string::npos; at = text.find('`', at + 1)) {
                const std::size_t upto = text.find('`', at + 1);

                if (upto == std::string::npos) break;

                const std::string one = text.substr(at + 1, upto - at - 1);
                const std::string wrong = checked(all, one);

                if (!wrong.empty())
                    bad.push_back("  " + name + ":" + std::to_string(comment.line) + ": " + one + " - " + wrong);

                at = upto;
            }
        }
    }

    if (!bad.empty()) {
        std::string said = "names quoted in comments that do not exist:";

        for (const std::string& one : bad) said += '\n' + one;

        said += "\n\n  A name from elsewhere, or one that is gone, is written without backticks.";

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

TRIAL("Names: headers carry no comments") {
    const std::set<std::string> kept = inlined();

    std::vector<std::string> bad;

    for (const auto& [name, where] : sources()) {
        if (where.extension() != ".hpp" || kept.contains(name)) continue;

        for (const Comment& comment : split(slurped(where)).comments)
            bad.push_back("  " + name + ":" + std::to_string(comment.line));
    }

    if (!bad.empty()) {
        std::string said = "comments in headers - they belong next to the definition, in the .cpp file:";

        for (const std::string& one : bad) said += '\n' + one;

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

// Every function that does something says so in a comment right above it. A defaulted or empty
// function (`= default`, `{}`) needs none, and neither do lambdas, which the comment of their
// enclosing function covers, nor trials, whose name is their description.
TRIAL("Names: every function that does something has a comment above it") {
    const std::set<std::string> kept = inlined();

    std::vector<std::string> bad;

    for (const auto& [name, where] : sources()) {
        if (where.extension() != ".cpp" && !kept.contains(name)) continue;

        const std::string source = slurped(where);
        const std::set<std::size_t> above = commented(source);

        for (const Definition& one : definitions(source))
            if (!one.empty && !above.contains(one.line - 1)) bad.push_back("  " + name + ":" + std::to_string(one.line));
    }

    if (!bad.empty()) {
        std::string said = "functions without a comment right above them:";

        for (const std::string& one : bad) said += '\n' + one;

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

// The list of inline headers names headers that exist, so that a header removed or renamed does
// not leave an exception behind.
TRIAL("Names: the inline headers on the list exist") {
    const std::set<std::string> listed = inlined();

    std::set<std::string> found;

    for (const auto& [name, where] : sources())
        if (where.extension() == ".hpp") found.insert(name);

    std::vector<std::string> bad;

    for (const std::string& one : listed)
        if (!found.contains(one)) bad.push_back("  " + one);

    if (!bad.empty()) {
        std::string said = "headers in inline-headers.txt that are not in the project:";

        for (const std::string& one : bad) said += '\n' + one;

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

TRIAL("Names: function definitions are told apart from statements, lambdas and classes") {
    const std::vector<Definition> found = definitions(
        "namespace x {\n"                                        // 1
        "struct Held : Base {\n"                                 // 2
        "public:\n"                                              // 3
        "    explicit Held(int one) : one_(one) {}\n"            // 4
        "    int one() const noexcept { return one_; }\n"        // 5
        "};\n"                                                   // 6
        "template <typename T>\n"                                // 7
        "[[nodiscard]] auto twice(T one) -> T {\n"               // 8
        "    if (one > 0) { return one; }\n"                     // 9
        "    const auto f = [&](int a) { return a; };\n"         // 10
        "    std::for_each(a, b, [](int c) { (void)c; });\n"     // 11
        "    for (int i = 0; i < 3; ++i) {\n"                    // 12
        "    }\n"                                                // 13
        "    return \"{\" + one;\n"                             // 14
        "}\n"                                                    // 15
        "bool operator==(const Held& a, const Held& b) {\n"      // 16
        "    return a.one() == b.one();\n"                       // 17
        "}\n"                                                    // 18
        "TRIAL(\"name\") {\n"                                   // 19
        "}\n"                                                    // 20
        "}\n");

    SAME(found.size(), std::size_t{4});

    if (found.size() == 4) {
        SAME(found[0].line, std::size_t{4});
        OUGHT(found[0].empty);
        SAME(found[1].line, std::size_t{5});
        SAME(found[2].line, std::size_t{7});
        SAME(found[3].line, std::size_t{16});
        OUGHT(!found[3].empty);
    }

    // Brace initialization in a constructor's initializer list is not a body.
    const std::vector<Definition> built = definitions("A::A(int x)\n    : b_{x}, c_(Shape{x}) {\n    go();\n}\n");

    SAME(built.size(), std::size_t{1});

    if (built.size() == 1) {
        SAME(built[0].line, std::size_t{1});
        OUGHT(!built[0].empty);
    }

    // Neither are braces in a default argument.
    const std::vector<Definition> defaulted = definitions("void f(int a, Mods b = {}) {\n    go();\n}\n");

    SAME(defaulted.size(), std::size_t{1});
}

TRIAL("Names: the split keeps strings and raw strings as code") {
    const Split made = split("int a = 1'000; // one\n"
                             "const char* b = \"https://x\"; /* two\nthree */ char c = '/';\n"
                             "const char* d = R\"j(// not a comment)j\";\n");

    SAME(made.comments.size(), std::size_t{3});

    if (made.comments.size() == 3) {
        SAME(made.comments[0].line, std::size_t{1});
        SAME(made.comments[0].text, std::string{" one"});
        SAME(made.comments[1].line, std::size_t{2});
        SAME(made.comments[1].text, std::string{" two"});
        SAME(made.comments[2].line, std::size_t{3});
        SAME(made.comments[2].text, std::string{"three "});
    }

    OUGHT(made.code.find("https://x") != std::string::npos);
    OUGHT(made.code.find("// not a comment") != std::string::npos);
    OUGHT(made.code.find("one") == std::string::npos);
    SAME(std::count(made.code.begin(), made.code.end(), '\n'), std::ptrdiff_t{4});
}

// path::string() must not appear in twa. Under MSVC it returns the current ANSI code page, not
// UTF-8: file names would reach the screen as CP-1250 bytes, and the library's decoder would
// replace them one by one with replacement characters. From a path to text is
// `talcite::fs::to_string`, back is `talcite::fs::from_string`.
//
// The guard watches the sources, not the behaviour: on POSIX `string()` already is UTF-8, so no
// test run there can see the difference.
//
// The guard is textual and knows no types, while `json::Value::string()` has the same name. A
// test has no business dictating names, so the guard gives way, in a way that needs no types: that
// accessor returns a pointer, so it stands under a star (`*got->string()`), next to `nullptr`
// (`one.string() == nullptr`), feeds a pointer to a string (`const std::string* text =
// one.string()`) or goes on through an arrow (`one.string()->size()`). path::string() returns a
// string and compiles in none of these forms, so a call in such a form cannot be on a path.
bool pointed(const std::string& whole, std::size_t at) {
    std::size_t from = at;

    while (from > 0 && (std::isalnum(static_cast<unsigned char>(whole[from - 1])) != 0 ||
                        whole[from - 1] == '_' || whole[from - 1] == '.' || whole[from - 1] == '>' ||
                        whole[from - 1] == '-' || whole[from - 1] == '(' || whole[from - 1] == ')'))
        --from;

    if (from > 0 && whole[from - 1] == '*') return true;

    const std::size_t line = whole.rfind('\n', from) == std::string::npos ? 0 : whole.rfind('\n', from) + 1;
    const std::string before = whole.substr(line, from - line);

    if (before.find("std::string*") != std::string::npos && before.find_last_not_of(' ') != std::string::npos &&
        before[before.find_last_not_of(' ')] == '=')
        return true;

    std::size_t upto = at + 9;

    while (upto < whole.size() && whole[upto] == ' ') ++upto;

    return whole.compare(upto, 10, "== nullptr") == 0 || whole.compare(upto, 10, "!= nullptr") == 0 ||
           whole.compare(at + 9, 2, "->") == 0;
}

TRIAL("Names: twa does not call path::string, which is not UTF-8 under Windows") {
    const stdfs::path here = root();

    std::vector<std::string> bad;

    for (const char* base : {"src", "sources", "app", "test"})
        for (const auto& one : stdfs::recursive_directory_iterator{here / base}) {
            if (!one.is_regular_file() || !coded(one.path())) continue;

            if (one.path().filename() == "naming.cpp") continue;

            const std::string whole = slurped(one.path());

            std::size_t line = 1;

            for (std::size_t at = 0; at < whole.size(); ++at) {
                if (whole[at] == '\n') {
                    ++line;

                    continue;
                }

                // A dot or an arrow: `held->target->string()` is a path too.
                if (whole.compare(at, 9, ".string()") != 0 && whole.compare(at, 9, ">string()") != 0)
                    continue;

                if (pointed(whole, at)) continue;

                bad.push_back(talcite::fs::to_string(one.path().filename()) + ":" +
                              std::to_string(line));
            }
        }

    if (!bad.empty()) {
        std::string said = "calls of path::string() - under MSVC that is the ANSI code page, not UTF-8:";

        for (const std::string& one : bad) said += "\n  " + one;

        said +=
            "\n\n  From a path to text is talcite::fs::to_string, back is from_string.";

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

// The guard lets a JSON accessor through only in the forms where the pointer cannot be mistaken
// for a string, and in no other: a plain call on a path still fails.
TRIAL("Names: the path::string guard knows four pointer forms and no path") {
    const auto spotted = [](const std::string& code) {
        const std::size_t at = code.find(".string()") != std::string::npos ? code.find(".string()")
                                                                           : code.find(">string()");

        return pointed(code, at);
    };

    OUGHT(spotted("    x = *one.value.string();"));
    OUGHT(spotted("    if (one.value.string() != nullptr) {"));
    OUGHT(spotted("    const std::string* text = one.value.string();"));
    OUGHT(spotted("    n = one.value.string()->size();"));
    OUGHT(spotted("    n = got->string()->size();"));

    OUGHT(!spotted("    const std::string said = where.string();"));
    OUGHT(!spotted("    said += one.path().string() + \"x\";"));
    OUGHT(!spotted("    n = held->target->string().size();"));
}

// The loop thread never waits for the disk: it gets a value or a promise. This test keeps the rule
// in the sources: no file in `src/` calls `std::filesystem` with an effect on the disk, nor opens a
// file stream, unless it is on the list with a reason. A new file is watched from its birth, and an
// exception has to be written down. The disk is reached through `talcite::fs`, by promises run on
// the pool.
TRIAL("Loop: the sources do not touch the disk directly, except the listed files") {
    struct Allowed {
        const char* file;
        const char* why;
    };

    constexpr Allowed allowed[] = {
        {"scan.cpp", "the shelf scan runs only on the pool"},
        {"inspection.cpp", "recognising a folder before the library window runs only on the pool"},
        {"probes.cpp", "reading NFO files for the scan and recognition, only on the pool"},
        {"paths.cpp", "the program's folders are settled at start, before the loop runs"},
        {"history.cpp", "library history (entries, locks, the inventory, the trash) runs only on the pool"},
        {"plan.cpp", "the tidy-up plan runs only on the pool and writes nothing"},
        {"lacking.cpp", "what the items in order lack is read only on the pool and nothing is written"},
        {"recheck.cpp", "what changed in the sources is compared with the disk only on the pool, which writes only the memory"},
        {"pictures.cpp", "where an item's picture lies is looked up only on the pool (the scan, what items lack)"},
        {"serials.cpp", "series in the plan: part of the plan, only on the pool, no writing"},
        {"albums.cpp", "albums in the plan: part of the plan, only on the pool, no writing"},
        {"aired.cpp", "the memory of aired episodes reads and writes only on the pool; writes go through Rewrite"},
        {"inquiry.cpp", "the match memory and file stamps read and write only on the pool; writes go through Rewrite"},
        {"carry.cpp", "the room check reads the disk only on the pool; writes go through talcite::fs"},
        {"episodes.cpp", "the episodes of a series are read only on the pool and nothing is written"},
        {"journal.cpp", "intents and the settling of open entries read the disk only on the pool and write nothing"},
        {"library.cpp", "finding `.twa` and reading library.json run only on the pool; writes go through Rewrite"},
        {"steps.cpp", "a step looks at its place and names a refusal only on the pool; writes go through talcite::fs"},
        {"undo.cpp", "the undo plan reads the disk only on the pool and writes nothing"},
        {"approvals.cpp", "prints, the ledger and its cache read the disk only on the pool; writes go through Rewrite"},
        {"clash.cpp", "comparing the bytes of two files in a clash runs only on the pool and writes nothing"},
        {"shells.cpp", "the startup files of the terminal's shell and the folder its key reads go only on the pool"},
        {"listings.cpp", "the folders of a visit are read only on the pool, by its shelf scan and its lens, and nothing is written"},
        {"facets.cpp", "a thing's time, permissions and attributes are read only on the pool; writes go through talcite::fs"},
        {"unwind.cpp", "the plan that undoes an operation of the panels reads the disk only on the pool and writes nothing"},
    };

    constexpr std::string_view touching[] = {
        "exists(", "is_directory(", "is_regular_file(", "is_symlink(", "file_size(", "remove(",
        "remove_all(", "equivalent(", "last_write_time(", "directory_iterator", "create_directory",
        "permissions(", "rename(", "copy_file(", "status(", "temp_directory_path(", "canonical(", "space(",
    };

    std::vector<std::string> bad;

    for (const auto& one : stdfs::directory_iterator{root() / "src"}) {
        if (!one.is_regular_file() || !coded(one.path())) continue;

        const std::string name = talcite::fs::to_string(one.path().filename());

        bool excused = false;

        for (const Allowed& each : allowed)
            if (name == each.file) excused = true;

        if (excused) continue;

        const std::string whole = slurped(one.path());

        std::size_t line = 1;

        for (std::size_t at = 0; at < whole.size(); ++at) {
            if (whole[at] == '\n') {
                ++line;

                continue;
            }

            bool hit = whole.compare(at, 13, "std::ifstream") == 0 || whole.compare(at, 13, "std::ofstream") == 0;

            for (const std::string_view prefix : {std::string_view{"std::filesystem::"}, std::string_view{"stdfs::"}})
                if (whole.compare(at, prefix.size(), prefix) == 0)
                    for (const std::string_view call : touching)
                        if (whole.compare(at + prefix.size(), call.size(), call) == 0) hit = true;

            if (hit) bad.push_back(name + ":" + std::to_string(line));
        }
    }

    if (!bad.empty()) {
        std::string said = "direct disk access outside the list - the loop stalls until the disk answers:";

        for (const std::string& one : bad) said += "\n  " + one;

        said += "\n\n  Go through talcite::fs, with a promise from the pool; an exception only with a reason on the list.";

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}

// twa does not pass functions around: whoever wants to know that something happened subscribes to
// an event (`on<>`) and stops listening when the hook it got goes; nobody hands another a function
// to call. The rule is kept by the word: `std::function` appears nowhere in `src/`, `sources/` and
// `app/` outside comments. talcite types built on functions (`Box::Wish`, `Feed`, a table's source,
// promise continuations) are the library's own mechanism: twa writes lambdas for them and does not
// name their type.
TRIAL("Events: the sources of twa do not pass functions") {
    std::vector<std::string> bad;

    for (const char* folder : {"src", "sources", "app"}) {
        for (const auto& one : stdfs::recursive_directory_iterator{root() / folder}) {
            if (!one.is_regular_file() || !coded(one.path())) continue;

            const std::string whole = slurped(one.path());
            const std::string name = talcite::fs::to_string(one.path().lexically_relative(root()));

            std::size_t line = 1;
            std::size_t start = 0;

            while (start <= whole.size()) {
                const std::size_t end = std::min(whole.find('\n', start), whole.size());
                const std::string_view text{whole.data() + start, end - start};

                const std::size_t said = text.find("std::function");
                const std::size_t note = text.find("//");

                if (said != std::string_view::npos && (note == std::string_view::npos || said < note))
                    bad.push_back(name + ":" + std::to_string(line));

                ++line;
                start = end + 1;
            }
        }
    }

    if (!bad.empty()) {
        std::string said = "std::function outside a comment - a function passed instead of an event:";

        for (const std::string& one : bad) said += "\n  " + one;

        said += "\n\n  Use an event (on<> and its hook), or a window with value() and CloseEvent, like Search and Question.";

        ::tal::testing::fell(__FILE__, __LINE__, said);
    }
}
