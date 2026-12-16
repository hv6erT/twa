#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"
#include "measured.hpp"
#include "seen.hpp"
#include "shelving.hpp"

namespace {

using Clock = std::chrono::steady_clock;

// The arguments in UTF-8 (`worded`, at the end, where the system's headers do not reach the
// rest), the output in UTF-8 too.
std::vector<std::string> worded(int count, char** given);

// The folder `given` names, made absolute against the working folder when it is not.
tal::Path absolute(const std::string& given) {
    const tal::Path said{given};

    if (said.absolute()) return said;

    const std::u8string whole = std::filesystem::absolute(std::filesystem::path{std::u8string{given.begin(), given.end()}}).generic_u8string();

    return tal::Path{std::string{whole.begin(), whole.end()}};
}

// The milliseconds since `from`.
long long since(Clock::time_point from) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count()); }

// Writes `line` and an end of line.
void say(const std::string& line) {
    (void)std::fputs(line.c_str(), stdout);
    (void)std::fputc('\n', stdout);
    (void)std::fflush(stdout);
}

// What `files` counted, in a line.
std::string counted(const twa::Counts& counts) {
    return "  operations: " + std::to_string(counts.lists) + " lists, " + std::to_string(counts.walks) + " walks, " + std::to_string(counts.looks) + " looks, " +
           std::to_string(counts.reads) + " reads (" + std::to_string(counts.bytes / 1024) + " KiB), " + std::to_string(counts.opens) + " opens; at most " +
           std::to_string(counts.most_at_once) + " at once; " + std::to_string(counts.refused) + " writes refused";
}

// The library `folder` is in, read from its `.twa`, or a library of films at `folder` itself.
std::pair<tal::Path, twa::Library> library_of(tal::Loop& loop, const tal::Port<tal::fs::Files>& files, const tal::Path& folder) {
    std::optional<std::pair<tal::Path, twa::Shelf>> found;

    try {
        found = tal::wait(loop, twa::shelf_of(files, folder));
    } catch (const tal::Trouble&) {
    }

    if (found && found->second.found == twa::Found::library) {
        say("library: " + found->first.text() + (found->second.library.holding == twa::Holding::music ? " (music)" : " (films)"));

        return {found->first, found->second.library};
    }

    say("library: none found, measured as one of films at the folder");

    return {folder, twa::Library{}};
}

// Recognizes `entries` of `folder` from the disk, as a folder card does, `reads` at once (`again`:
// past what was seen of the disk, `seen.json`), and says how long it took and what it found.
void recognize_folder(tal::Loop& loop, const std::shared_ptr<twa::Measured>& measured, const tal::Path& root, const twa::Library& library, const tal::Path& folder,
                const std::vector<tal::fs::Entry>& entries, int reads, bool again, const std::string& run) {
    measured->reset();

    twa::Recognition recognition{tal::Port<tal::fs::Files>{measured}, root, library};
    const Clock::time_point start = Clock::now();

    recognition.set_reads(twa::Reads{reads, reads});
    recognition.start(folder, entries, again);

    while (recognition.running())
        if (!loop.turn()) loop.pause();

    std::string tally;

    for (const twa::Standing one : twa::tallied) {
        static constexpr const char* names[] = {"waiting", "placed", "moving", "deciding", "unknown"};

        tally += " " + std::to_string(recognition.counted(one)) + " " + names[static_cast<int>(one)];
    }

    say("recognized " + std::to_string(recognition.done()) + " of " + std::to_string(recognition.total()) + " (" + run + ") in " + std::to_string(since(start)) + " ms:" + tally);
    say(counted(measured->counts()));
}

}

// Measures the folder the argument names: its list, a part at a time, and its recognition from the
// disk with 8, 1, 4, 8 and 16 entries read at once (the first time, then with what the system
// cached), and with what the library's seen.json says, reading only; nothing on the disk is
// changed.
int main(int count, char** given) {
    const std::vector<std::string> arguments = worded(count, given);

    if (arguments.size() != 2) {
        say("Usage: twa-measure <folder>");
        say("Measures the list of the folder and its recognition from the disk, reading only: nothing on the disk changes.");

        return 2;
    }

    tal::Loop loop;
    const auto measured = std::make_shared<twa::Measured>(tal::fs::Files::builtin(), false);
    const tal::Port<tal::fs::Files> files{measured};
    const tal::Path folder = absolute(arguments[1]);

    try {
        say("folder: " + folder.text());

        const auto [root, library] = library_of(loop, files, folder);

        measured->reset();

        const Clock::time_point start = Clock::now();
        const tal::fs::Listing listing = files->listing(folder);
        std::vector<tal::fs::Entry> entries;
        long long first = -1;

        while (true) {
            std::vector<tal::fs::Entry> portion = tal::wait(loop, listing.next());

            if (portion.empty()) break;

            if (first < 0) first = since(start);

            entries.insert(entries.end(), std::make_move_iterator(portion.begin()), std::make_move_iterator(portion.end()));
        }

        say("listed " + std::to_string(entries.size()) + " entries in " + std::to_string(since(start)) + " ms, the first " + std::to_string(std::min<std::size_t>(entries.size(), 256)) +
             " in " + std::to_string(std::max(first, 0LL)) + " ms");
        say(counted(measured->counts()));

        bool seen = true;

        try {
            (void)tal::wait(loop, files->look(twa::seen_file(root)));
        } catch (const tal::Trouble&) {
            seen = false;
        }

        recognize_folder(loop, measured, root, library, folder, entries, 8, true, "8 at once, the first time");
        recognize_folder(loop, measured, root, library, folder, entries, 1, true, "1 at once");
        recognize_folder(loop, measured, root, library, folder, entries, 4, true, "4 at once");
        recognize_folder(loop, measured, root, library, folder, entries, 8, true, "8 at once");
        recognize_folder(loop, measured, root, library, folder, entries, 16, true, "16 at once");
        recognize_folder(loop, measured, root, library, folder, entries, 8, false, seen ? "with seen.json of the library" : "no seen.json in the library: read again");
    } catch (const tal::Trouble& one) {
        say(std::string{"trouble: "} + one.what());

        return 1;
    }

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
