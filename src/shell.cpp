#include "shell.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/random.hpp"
#include "twa/handbook.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

// Running a few lines in the system shell, shared by the user menu and the command line: the lines
// go to a script in the temporary directory, the system shell runs it in a folder, and the script
// goes away after the run.
namespace twa::ui {

// The script goes to a temporary file under a random name and to the system shell: `sh` on POSIX,
// cmd /c on Windows, with @echo off at the top, because without it `cmd` prints every line before
// running it, and with chcp 65001, because the script is in UTF-8 while `cmd` reads the rest of the
// file in the console code page, so without it a path with letters outside ASCII would reach the
// program garbled. The pool writes it, with owner-only rights set before the first byte. The file
// is created only as a new one (`Mode::exclusive`): the name is in the temporary directory, where a
// file or link planted beforehand would take over an ordinary open. The promise yields the path of
// the finished script.
talcite::Promise<std::filesystem::path> scripted(const std::string& body) {
    // The name comes from the system's randomness, not from mt19937 seeded by random_device: on
    // MinGW that can give the same sequence on every run, and two instances of twa would then hit
    // the same name, the second getting a refusal from `Mode::exclusive`.
    std::uint64_t roll = 0;

    for (const std::byte one : talcite::random(8)) roll = (roll << 8) | std::to_integer<std::uint64_t>(one);

#ifdef _WIN32
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".cmd");
    const std::string whole = "@echo off\r\nchcp 65001 >nul\r\n" + body;
#else
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".sh");
    const std::string whole = body;
#endif

    const talcite::Bytes bytes = talcite::bytes(whole);

    return talcite::fs::open(where, talcite::fs::Mode::exclusive)
        .then([where](talcite::fs::File file) {
            return talcite::fs::rights(where, std::filesystem::perms::owner_all).then([file] { return file; });
        })
        .then([bytes](talcite::fs::File file) {
            return file.write(0, bytes).then([file](std::size_t) mutable { file.close(); });
        })
        .then([where] { return where; });
}

// After the run the script is removed on the pool; the loop does not wait, so the erasing is let go
// of to finish on its own, and should it fail, the file stays in the temporary directory, just as
// after `Rewrite::drop`.
void cleared(const std::filesystem::path& script) {
    if (!script.empty()) talcite::fs::erase(script).detach();
}

// A pause at the end of a terminal script: after another program the screen repaints at once, and
// its output would vanish before a person reads it. MC has the pause_after_run option for this; we
// always pause, for now. The text comes from `Lang`, but goes into the script, so it is quoted for
// the shell and has no {} placeholder.
std::string paused(const std::string& said) {
#ifdef _WIN32
    return "echo.\r\necho " + said + "\r\npause >nul\r\n";
#else
    return "printf '\\n%s' " + twa::quoted(said) + "\nread twa_pause\n";
#endif
}

// The command that runs the script with the system shell in the given directory, with standard
// error merged into the output.
talcite::Command cooked(const std::filesystem::path& script, const std::filesystem::path& where) {
    talcite::Command made;

#ifdef _WIN32
    // `cmd` from the system directory, not by bare name: Windows looks for a program in the current
    // directory first, and in a file manager that is often someone else's directory with its own
    // cmd.exe.
    std::wstring system(MAX_PATH, L'\0');

    const UINT much = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));

    system.resize(much > 0 && much < MAX_PATH ? much : 0);

    made.program = system.empty() ? std::filesystem::path{"cmd"} : std::filesystem::path{system} / "cmd.exe";
    made.arguments = {"/c", talcite::fs::to_string(script)};
#else
    made.program = "sh";
    made.arguments = {talcite::fs::to_string(script)};
#endif

    made.where = where;
    made.merge = true;

    return made;
}

}
