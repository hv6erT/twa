#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "tal/path.hpp"
#include "tal/text.hpp"

#include "library.hpp"

// The corpus of names (W10g): what twa reads from the name of each film, episode and folder of a
// list of paths, as a table, or how that differs from a table made before, so that a change of the
// parsing of names shows every name it changes. A tool for development, outside the release; the
// list stays outside the repository.

namespace {

// The arguments in UTF-8 (`worded`, at the end, where the system's headers do not reach the
// rest), the output in UTF-8 too.
std::vector<std::string> worded(int count, char** given);

// A row of the table: its columns by name, in the order of `columns`.
using Row = std::map<std::string, std::string>;

// The columns of the table, the kind and the path first.
const std::vector<std::string> columns{"kind", "path", "title", "also", "year", "last_year", "season", "episode", "last_episode", "episode_title", "part", "edition", "tail", "dated", "episodic"};

// Writes `line` and an end of line.
void said(const std::string& line) {
    (void)std::fputs(line.c_str(), stdout);
    (void)std::fputc('\n', stdout);
}

// The lines of the file `given` (UTF-8, with or without a mark of its order, ends of lines of
// Windows too), none empty; none when it cannot be read or is not UTF-8, `why` saying so.
std::optional<std::vector<std::string>> lines_of(const std::string& given, std::string& why) {
    std::ifstream in{std::filesystem::path{std::u8string{given.begin(), given.end()}}, std::ios::binary};

    if (!in) {
        why = "cannot read " + given;

        return std::nullopt;
    }

    std::ostringstream whole;

    whole << in.rdbuf();

    std::string text = whole.str();

    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);

    if (!tal::text::valid(text)) {
        why = given + " is not in UTF-8";

        return std::nullopt;
    }

    std::vector<std::string> made;
    std::istringstream reading{text};

    for (std::string line; std::getline(reading, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (!line.empty()) made.push_back(std::move(line));
    }

    return made;
}

// `number` as text, or empty for none.
std::string written(const std::optional<int>& number) { return number ? std::to_string(*number) : std::string{}; }

// Whether the last part of `name` is an ending of a file: a dot and two to four letters or digits.
bool ended(const std::string& name) {
    const std::size_t dot = name.rfind('.');

    if (dot == std::string::npos || name.size() - dot - 1 < 2 || name.size() - dot - 1 > 4) return false;

    for (std::size_t at = dot + 1; at < name.size(); ++at)
        if (!std::isalnum(static_cast<unsigned char>(name[at]))) return false;

    return true;
}

// The row of `line`, a path of the list, in the year `now`: a film or an episode by its file, a
// folder by its name as twa reads the name of a folder of a film; none for another file.
std::optional<Row> row_of(const std::string& line, int now) {
    std::string place = line;

    for (char& one : place)
        if (one == '\\') one = '/';

    while (place.starts_with('/')) place.erase(0, 1);

    const tal::Path path{place};
    const std::string name{path.name()};
    std::string kind;
    twa::Named made;

    if (twa::video(name)) {
        kind = "film";
        made = twa::named(path, now);
    } else if (!ended(name)) {
        kind = "folder";
        made = twa::named(tal::Path{place + ".mkv"}, now);
    } else {
        return std::nullopt;
    }

    std::string also;

    for (const std::string& one : made.also) also += (also.empty() ? "" : " | ") + one;

    return Row{{"kind", kind},
               {"path", line},
               {"title", made.title},
               {"also", also},
               {"last_episode", written(made.last_episode)},
               {"edition", made.edition},
               {"year", written(made.year)},
               {"last_year", written(made.last_year)},
               {"season", written(made.season)},
               {"episode", written(made.episode)},
               {"episode_title", made.episode_title},
               {"part", written(made.part)},
               {"tail", made.tail},
               {"dated", made.dated ? "1" : ""},
               {"episodic", made.episodic ? "1" : ""}};
}

// `row` as a line of the table, its columns apart by tabs.
std::string line_of(const Row& row) {
    std::string made;

    for (const std::string& column : columns) {
        if (!made.empty()) made += '\t';

        const auto found = row.find(column);

        made += found == row.end() ? std::string{} : found->second;
    }

    return made;
}

// The rows of a table written before (`lines`, its first the names of its columns), by path; its
// columns as it named them, so that a table with columns of its own compares by those it shares.
std::map<std::string, Row> table_of(const std::vector<std::string>& lines) {
    std::map<std::string, Row> made;

    if (lines.empty()) return made;

    const auto parts = [](const std::string& line) {
        std::vector<std::string> cut;
        std::size_t from = 0;

        for (std::size_t tab = line.find('\t'); tab != std::string::npos; tab = line.find('\t', from)) {
            cut.push_back(line.substr(from, tab - from));
            from = tab + 1;
        }

        cut.push_back(line.substr(from));

        return cut;
    };
    const std::vector<std::string> named = parts(lines.front());

    for (std::size_t at = 1; at < lines.size(); ++at) {
        const std::vector<std::string> cells = parts(lines[at]);
        Row row;

        for (std::size_t column = 0; column < named.size() && column < cells.size(); ++column) row[named[column]] = cells[column];

        made[row["path"]] = std::move(row);
    }

    return made;
}

// The year now, by the clock of the system.
int this_year() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm parts{};

#ifdef _WIN32
    (void)gmtime_s(&parts, &now);
#else
    (void)gmtime_r(&now, &parts);
#endif

    return parts.tm_year + 1900;
}

}

// The table of what twa reads from the names of the list given (`twa-names LIST`), or the
// differences from a table made before (`twa-names --diff OLD LIST`): for each path read otherwise
// its columns before and after, and the paths read only now or only before. `--now YEAR` reads as
// in that year.
int main(int count, char** given) {
    const std::vector<std::string> arguments = worded(count, given);
    std::optional<std::string> old;
    std::optional<std::string> list;
    int now = this_year();

    for (std::size_t at = 1; at < arguments.size(); ++at) {
        if (arguments[at] == "--diff" && at + 1 < arguments.size()) old = arguments[++at];
        else if (arguments[at] == "--now" && at + 1 < arguments.size()) now = std::stoi(arguments[++at]);
        else list = arguments[at];
    }

    if (!list) {
        said("Usage: twa-names [--now YEAR] [--diff OLD.tsv] LIST");
        said("The table of what twa reads from the names of the paths in LIST (UTF-8, one a line),");
        said("or, with --diff, how it differs from a table made before.");

        return 2;
    }

    std::string why;
    const std::optional<std::vector<std::string>> paths = lines_of(*list, why);

    if (!paths) {
        said(why);

        return 1;
    }

    std::vector<Row> rows;

    for (const std::string& line : *paths)
        if (std::optional<Row> row = row_of(line, now)) rows.push_back(std::move(*row));

    if (!old) {
        std::string head;

        for (const std::string& column : columns) head += (head.empty() ? "" : "\t") + column;

        said(head);

        for (const Row& row : rows) said(line_of(row));

        return 0;
    }

    const std::optional<std::vector<std::string>> before_lines = lines_of(*old, why);

    if (!before_lines) {
        said(why);

        return 1;
    }

    std::map<std::string, Row> before = table_of(*before_lines);
    std::size_t changed = 0;

    for (const Row& row : rows) {
        const auto found = before.find(row.at("path"));

        if (found == before.end()) {
            said("+ " + line_of(row));
            ++changed;

            continue;
        }

        std::string differences;

        for (const std::string& column : columns) {
            const auto was = found->second.find(column);

            if (was == found->second.end()) continue;

            if (was->second != row.at(column)) differences += "  " + column + ": \"" + was->second + "\" -> \"" + row.at(column) + "\"\n";
        }

        if (!differences.empty()) {
            said(row.at("path"));
            (void)std::fputs(differences.c_str(), stdout);
            ++changed;
        }

        before.erase(found);
    }

    for (const auto& [path, row] : before) {
        said("- " + path);
        ++changed;
    }

    said(std::to_string(changed) + " of " + std::to_string(rows.size()) + " read otherwise");

    return 0;
}

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#endif

namespace {

// The arguments in UTF-8, the output in UTF-8 too: on Windows the arguments taken again from the
// wide command line, as `main` gets them in the ANSI code page, which has no place for many
// letters.
std::vector<std::string> worded(int count, char** given) {
#ifdef _WIN32
    (void)count;
    (void)given;

    (void)SetConsoleOutputCP(CP_UTF8);

    int many = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &many);
    std::vector<std::string> made;

    if (wide == nullptr) return made;

    for (int at = 0; at < many; ++at) made.push_back(tal::text::narrow(wide[at]));

    LocalFree(wide);

    return made;
#else
    return std::vector<std::string>{given, given + count};
#endif
}

}
