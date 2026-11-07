#include "twa/paths.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace twa::paths {

namespace {

namespace stdfs = std::filesystem;

// The name of the program's folder. There is one program, so one name: the command is called twa,
// and so is the folder.
constexpr const char* mine = "twa";

#ifdef _WIN32
// An environment variable straight from Windows, in UTF-16; empty when it is not set. Not
// _wdupenv_s, which does not exist in the older MinGW runtime (msvcrt) and leaves the link without
// the symbol there.
std::wstring around(const wchar_t* name) {
    std::wstring made(256, L'\0');

    for (;;) {
        const DWORD much = GetEnvironmentVariableW(name, made.data(), static_cast<DWORD>(made.size()));

        if (much == 0) return {};

        if (much < made.size()) {
            made.resize(much);

            return made;
        }

        made.resize(much);
    }
}
#else
// An environment variable, empty when it is not set.
std::string around(const char* name) {
    const char* given = std::getenv(name);

    return given != nullptr ? std::string{given} : std::string{};
}
#endif

}

// The folder where the program keeps its files: %APPDATA%\twa on Windows, $XDG_CONFIG_HOME/twa or
// ~/.config/twa on POSIX. It does not create the folder; `made` does that.
stdfs::path user() {
#ifdef _WIN32
    if (const std::wstring roaming = around(L"APPDATA"); !roaming.empty())
        return stdfs::path{roaming} / mine;
#else
    if (const std::string given = around("XDG_CONFIG_HOME"); !given.empty())
        return stdfs::path{given} / mine;

    if (const std::string home = around("HOME"); !home.empty())
        return stdfs::path{home} / ".config" / mine;
#endif

    // The environment said nothing. An empty path would be worse than any other: the file would
    // land in the current folder under a bare name, where nobody would look for it. A folder in
    // the working directory can at least be found.
    std::error_code why;

    const stdfs::path here = stdfs::current_path(why);

    return why ? stdfs::path{mine} : here / mine;
}

// The folder for large data the program can make again (the IMDb base): %LOCALAPPDATA%\twa on
// Windows, which does not travel with a roaming profile, ~/Library/Caches/twa on macOS,
// $XDG_CACHE_HOME/twa or ~/.cache/twa elsewhere. Without those, the program's own folder (`user`).
stdfs::path cached() {
#ifdef _WIN32
    if (const std::wstring local = around(L"LOCALAPPDATA"); !local.empty()) return stdfs::path{local} / mine;
#elif defined(__APPLE__)
    if (const std::string home = around("HOME"); !home.empty()) return stdfs::path{home} / "Library" / "Caches" / mine;
#else
    if (const std::string given = around("XDG_CACHE_HOME"); !given.empty()) return stdfs::path{given} / mine;

    if (const std::string home = around("HOME"); !home.empty()) return stdfs::path{home} / ".cache" / mine;
#endif

    return user();
}

// The folder for what the program keeps of this computer alone (the history of the panels):
// %LOCALAPPDATA%\twa on Windows, which does not travel with a roaming profile, since paths of one
// computer mean nothing on another; ~/Library/Application Support/twa on macOS; $XDG_STATE_HOME/twa
// or ~/.local/state/twa elsewhere. Without those, the program's own folder (`user`).
stdfs::path state() {
#ifdef _WIN32
    if (const std::wstring local = around(L"LOCALAPPDATA"); !local.empty()) return stdfs::path{local} / mine;
#elif defined(__APPLE__)
    if (const std::string home = around("HOME"); !home.empty())
        return stdfs::path{home} / "Library" / "Application Support" / mine;
#else
    if (const std::string given = around("XDG_STATE_HOME"); !given.empty()) return stdfs::path{given} / mine;

    if (const std::string home = around("HOME"); !home.empty()) return stdfs::path{home} / ".local" / "state" / mine;
#endif

    return user();
}

// The folder of the executable, where the files shipped with the program lie (lang/, skins/), like
// /usr/share/mc next to mc. The path comes from the system, not from argv[0], which may be a bare
// name found through PATH. Empty when the system does not tell.
stdfs::path shipped() {
#ifdef _WIN32
    std::wstring made(MAX_PATH, L'\0');

    for (;;) {
        const DWORD got = ::GetModuleFileNameW(nullptr, made.data(), static_cast<DWORD>(made.size()));

        if (got == 0) return {};

        if (got < made.size()) {
            made.resize(got);

            return stdfs::path{made}.parent_path();
        }

        made.resize(made.size() * 2);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;

    (void)::_NSGetExecutablePath(nullptr, &size);

    std::string made(size, '\0');

    if (::_NSGetExecutablePath(made.data(), &size) != 0) return {};

    made.resize(std::strlen(made.c_str()));

    std::error_code why;

    const stdfs::path whole = stdfs::canonical(made, why);

    return why ? stdfs::path{made}.parent_path() : whole.parent_path();
#elif defined(__FreeBSD__) || defined(__DragonFly__)
    // FreeBSD does not mount /proc by default; sysctl tells the program's path.
    int asked[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};

    std::size_t size = 0;

    if (::sysctl(asked, 4, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};

    std::string made(size, '\0');

    if (::sysctl(asked, 4, made.data(), &size, nullptr, 0) != 0) return {};

    made.resize(std::strlen(made.c_str()));

    return stdfs::path{made}.parent_path();
#else
    std::error_code why;

    const stdfs::path told = stdfs::read_symlink("/proc/self/exe", why);

    return why ? stdfs::path{} : told.parent_path();
#endif
}

// The data folder after installation: share/twa next to the bin/ that holds the program. This is
// how cmake --install lays out the files (/usr/local/bin/twa and /usr/local/share/twa/lang), and on
// Windows C:\Program Files\twa\bin and ...\share\twa. Empty when it is unknown where the program
// started from.
stdfs::path installed() {
    const stdfs::path from = shipped();

    return from.empty() ? stdfs::path{} : from.parent_path() / "share" / mine;
}

// The documents folder after installation: share/doc/twa next to the bin/ that holds the program,
// where cmake --install and every package put the license (/usr/local/share/doc/twa/LICENSE, and
// on Windows C:\Program Files\twa\share\doc\twa). Empty when it is unknown where the program
// started from.
stdfs::path documents() {
    const stdfs::path from = shipped();

    return from.empty() ? stdfs::path{} : from.parent_path() / "share" / "doc" / mine;
}

namespace {

// The places for a shipped file, in order of precedence: the user's folder, the folder next to the
// program (a build or an unpacked archive), the data folder after installation. Empty places, when
// the system does not tell where the program started from, drop out instead of meaning the current
// folder.
std::vector<stdfs::path> places() {
    std::vector<stdfs::path> made{user()};

    for (const stdfs::path& one : {shipped(), installed()})
        if (!one.empty()) made.push_back(one);

    return made;
}

// Reads the first of the paths from index `at` that exists; nothing when none does.
talcite::Promise<std::optional<talcite::Bytes>> first_of(std::shared_ptr<const std::vector<stdfs::path>> among,
                                                         std::size_t at) {
    if (at >= among->size())
        return talcite::ready(std::optional<talcite::Bytes>(std::nullopt));

    const stdfs::path here = (*among)[at];

    return talcite::fs::kind(here).then([among, at, here](talcite::fs::Kind kind) {
        if (kind == talcite::fs::Kind::none) return first_of(among, at + 1);

        return talcite::fs::read(here).then(
            [](talcite::Bytes given) { return std::optional<talcite::Bytes>{std::move(given)}; });
    });
}

}

// A file shipped with the program or added by the user: the relative path is looked up in the
// places from `places` in turn, so the user's file covers the shipped one, and the one next to the
// program covers the installed one. It runs on the pool, like every disk access, never on the loop.
// Nothing means "nowhere"; the caller knows what that implies (without English there is no
// program, without the chosen language English stays). A rejection is a file that exists but
// cannot be read.
talcite::Promise<std::optional<talcite::Bytes>> fetched(const stdfs::path& relative) {
    auto among = std::make_shared<std::vector<stdfs::path>>();

    for (const stdfs::path& one : places()) among->push_back(one / relative);

    return first_of(std::move(among), 0);
}

// The text of the program's license, LICENSE: next to the program (a build, where CMake copies it)
// or in the documents folder (`documents`). Unlike the files from `fetched`, the user's folder is
// not asked: the license is what was shipped, and no file of the user's may stand in for it.
// Nothing means "nowhere"; a rejection is a file that exists but cannot be read.
talcite::Promise<std::optional<talcite::Bytes>> license() {
    auto among = std::make_shared<std::vector<stdfs::path>>();

    for (const stdfs::path& one : {shipped(), documents()})
        if (!one.empty()) among->push_back(one / "LICENSE");

    return first_of(std::move(among), 0);
}

// The names of the files with the given extension in all the places from `places`, without the
// extension, in alphabetical order, the same name in several places counted once: the lists of
// skins and languages. A folder that is missing or unreadable adds nothing rather than an error,
// since the list tells what lies on disk. The pool reads each folder into its own vector, so there
// is nothing to guard.
talcite::Promise<std::vector<std::string>> listed(const stdfs::path& relative, std::string_view extension) {
    const std::string wanted{extension};

    std::vector<std::shared_ptr<std::vector<std::string>>> found;
    std::vector<talcite::Promise<void>> reads;

    for (const stdfs::path& one : places()) {
        auto into = std::make_shared<std::vector<std::string>>();

        found.push_back(into);

        reads.push_back(talcite::fs::list(one / relative).then([wanted, into](std::vector<talcite::fs::Entry> seen) {
            for (const talcite::fs::Entry& entry : seen) {
                if (entry.kind != talcite::fs::Kind::file && entry.kind != talcite::fs::Kind::link) continue;
                if (talcite::fs::to_string(entry.where.extension()) != wanted) continue;

                into->push_back(talcite::fs::to_string(entry.where.stem()));
            }
        }));
    }

    return settled(std::move(reads)).then([found](const std::vector<talcite::Outcome<void>>&) {
        std::vector<std::string> made;

        for (const auto& one : found) made.insert(made.end(), one->begin(), one->end());

        std::sort(made.begin(), made.end());
        made.erase(std::unique(made.begin(), made.end()), made.end());

        return made;
    });
}

// Creates the folder. This is separate and explicit, because it is a matter of the program, not of
// a document; reading a store never creates it. The program calls this once at startup, so that
// the user has somewhere to add their own lang/ and skins/ before anything is saved;
// `Store::Disk::write` calls it for itself, because without the folder there is nowhere to write.
// It stays silent when the folder already exists or could not be made: it is a best effort, not a
// promise.
void made(const stdfs::path& where) {
    if (where.empty()) return;

    std::error_code why;

    stdfs::create_directories(where, why);
}

}
