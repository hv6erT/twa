#include "twa/paths.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include "proving.hpp"

namespace {

namespace stdfs = std::filesystem;

// The user folder as the test sees it: it is substituted in `settling.cpp` before the first trial
// starts, so here we read it from the environment through the same variable the program reads.
stdfs::path told() {
#ifdef _WIN32
    const wchar_t* given = ::_wgetenv(L"APPDATA");

    return given != nullptr ? stdfs::path{given} : stdfs::path{};
#else
    const char* given = std::getenv("XDG_CONFIG_HOME");

    return given != nullptr ? stdfs::path{given} : stdfs::path{};
#endif
}

// Writes a file with this text, creating its folders first.
void planted(const stdfs::path& where, const std::string& text) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << text;
}

}

// The user folder comes from the environment (`%APPDATA%` on Windows, `$XDG_CONFIG_HOME` on
// POSIX) with `twa` appended, because that is the name of the command.
TRIAL("Paths: the user folder comes from the environment with the program name") {
    const stdfs::path base = told();

    ought(!base.empty());
    same(talcite::fs::to_string(twa::paths::user()), talcite::fs::to_string(base / "twa"));
}

// The folder beside the program is the one holding the executable, as the system reports it, not
// from `argv[0]`. The test asks about its own file, because that is the only one it knows for sure.
TRIAL("Paths: beside the program lies the executable") {
    const stdfs::path beside = twa::paths::shipped();

    ought(!beside.empty());
    ought(beside.is_absolute());

#ifdef _WIN32
    ought(stdfs::exists(beside / "twa-test.exe"));
#else
    ought(stdfs::exists(beside / "twa-test"));
#endif
}

// A shipped file is looked for first in the user folder, then beside the program, so the user's
// copy covers the shipped one. When it is nowhere, the promise gives nothing; what that means is
// the caller's business. The pool does the searching and reading.
TRIAL("Paths: fetched prefers the user's file, then the shipped one, and gives nothing without both") {
    const stdfs::path relative = stdfs::path{"twa-proby-found"} / "one.txt";
    const stdfs::path own = twa::paths::user() / relative;
    const stdfs::path beside = twa::paths::shipped() / relative;

    const auto fetched = [&relative] {
        const std::optional<talcite::Bytes> got = twa::paths::fetched(relative).await();

        return got ? talcite::text(*got) : std::string{"<nic>"};
    };

    std::error_code why;

    stdfs::remove_all(own.parent_path(), why);
    stdfs::remove_all(beside.parent_path(), why);

    same(fetched(), std::string{"<nic>"});
    ought(!stdfs::exists(own));

    planted(beside, "shipped");

    same(fetched(), std::string{"shipped"});

    planted(own, "own");

    same(fetched(), std::string{"own"});

    stdfs::remove_all(own.parent_path(), why);
    stdfs::remove_all(beside.parent_path(), why);
}

// After `cmake --install` the program lies in `bin/` and its data in `share/twa` next to it, which
// is the third place searched. The path follows from where the program is, not from a prefix
// written in at build time, so a moved installation still finds its files.
TRIAL("Paths: installed data lies in share/twa next to the program's folder") {
    const stdfs::path from = twa::paths::shipped();

    same(talcite::fs::to_string(twa::paths::installed()),
         talcite::fs::to_string(from.parent_path() / "share" / "twa"));
}

// A file beside the program covers the installed one, and the installed one is enough when there
// is no other.
TRIAL("Paths: fetched reaches for installed data when there is none beside the program") {
    const stdfs::path relative = stdfs::path{"twa-proby-share"} / "one.txt";
    const stdfs::path beside = twa::paths::shipped() / relative;
    const stdfs::path kept = twa::paths::installed() / relative;

    const auto fetched = [&relative] {
        const std::optional<talcite::Bytes> got = twa::paths::fetched(relative).await();

        return got ? talcite::text(*got) : std::string{"<nic>"};
    };

    std::error_code why;

    stdfs::remove_all(beside.parent_path(), why);
    stdfs::remove_all(kept.parent_path(), why);

    planted(kept, "installed");

    same(fetched(), std::string{"installed"});

    planted(beside, "shipped");

    same(fetched(), std::string{"shipped"});

    stdfs::remove_all(beside.parent_path(), why);
    stdfs::remove_all(kept.parent_path(), why);
    stdfs::remove(twa::paths::installed(), why);
    stdfs::remove(twa::paths::installed().parent_path(), why);
}

// A list of names from all three folders: without the extension, in alphabetical order, each name
// once, only files with the given extension; a folder that does not exist is not seen, not even as
// an error.
TRIAL("Paths: listed gathers names from all folders, alphabetically and without repeats") {
    const stdfs::path relative = stdfs::path{"twa-proby-listed"};
    const stdfs::path own = twa::paths::user() / relative;
    const stdfs::path beside = twa::paths::shipped() / relative;
    const stdfs::path kept = twa::paths::installed() / relative;

    std::error_code why;

    stdfs::remove_all(own, why);
    stdfs::remove_all(beside, why);
    stdfs::remove_all(kept, why);

    ought(twa::paths::listed(relative, ".json").await().empty());

    planted(own / "zmierzch.json", "{}");
    planted(own / "brzask.json", "{}");
    planted(own / "notatka.txt", "x");
    planted(beside / "brzask.json", "{}");
    planted(beside / "kolor.json", "{}");
    planted(kept / "kolor.json", "{}");
    planted(kept / "akwarela.json", "{}");
    stdfs::create_directories(own / "katalog.json", why);

    same(twa::paths::listed(relative, ".json").await(),
         (std::vector<std::string>{"akwarela", "brzask", "kolor", "zmierzch"}));

    stdfs::remove_all(own, why);
    stdfs::remove_all(beside, why);
    stdfs::remove_all(kept, why);
    stdfs::remove(twa::paths::installed(), why);
    stdfs::remove(twa::paths::installed().parent_path(), why);
}

// The folder is created separately and explicitly. The program calls this once at the start, so
// that the user has a place to add their own `lang/` and `skins/` before anything is written.
TRIAL("Paths: made creates nested folders and stays silent when they exist") {
    const stdfs::path where = stdfs::temp_directory_path() / "twa-proby-made" / "glebiej";

    std::error_code why;

    stdfs::remove_all(where.parent_path(), why);

    twa::paths::made(where);

    ought(stdfs::is_directory(where));

    twa::paths::made(where);

    ought(stdfs::is_directory(where));

    stdfs::remove_all(where.parent_path(), why);
}
