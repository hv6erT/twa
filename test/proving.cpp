#include "talcite/digest.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

#include "proving.hpp"

#include "talcite/host.hpp"
#include "talcite/fs.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>

#endif

namespace proving {

namespace {

std::string called;

// The file name without its folders, as `__FILE__` may carry either kind of separator.
[[nodiscard]] std::string_view bared(std::string_view file) {
    const std::size_t at = file.find_last_of("/\\");

    return at == std::string_view::npos ? file : file.substr(at + 1);
}

}

// All trials registered by `TRIAL`, in the order of registration.
std::vector<Trial>& gathered() {
    static std::vector<Trial> held;

    return held;
}

// The path this test binary was started with, so that a trial can run the binary again.
const std::string& mine() { return called; }

// Fails the running trial with the place in the source and the description.
void fell(std::string_view file, int line, const std::string& said) {
    throw Failed{std::string{bared(file)} + ":" + std::to_string(line) + "  " + said};
}

}

namespace {

using proving::Trial;

// The file name without its folders, for listing and choosing trials by file.
[[nodiscard]] std::string_view bared(std::string_view file) {
    const std::size_t at = file.find_last_of("/\\");

    return at == std::string_view::npos ? file : file.substr(at + 1);
}

// Writes the text to the stream and flushes it at once, so that the reading side sees it in order.
void said(std::FILE* into, const std::string& what) {
    if (!what.empty()) std::fwrite(what.data(), 1, what.size(), into);

    std::fflush(into);
}

#ifdef _WIN32

// A wide Windows string as UTF-8.
std::string narrowly(const std::wstring& what) {
    if (what.empty()) return {};

    const int much = WideCharToMultiByte(CP_UTF8, 0, what.c_str(), static_cast<int>(what.size()),
                                         nullptr, 0, nullptr, nullptr);

    std::string made(static_cast<std::size_t>(much), '\0');

    WideCharToMultiByte(CP_UTF8, 0, what.c_str(), static_cast<int>(what.size()), made.data(), much,
                        nullptr, nullptr);

    return made;
}

// A UTF-8 string as a wide Windows string.
std::wstring widely(const std::string& what) {
    if (what.empty()) return {};

    const int much =
        MultiByteToWideChar(CP_UTF8, 0, what.c_str(), static_cast<int>(what.size()), nullptr, 0);

    std::wstring made(static_cast<std::size_t>(much), L'\0');

    MultiByteToWideChar(CP_UTF8, 0, what.c_str(), static_cast<int>(what.size()), made.data(), much);

    return made;
}

#endif

// The arguments in UTF-8 from talcite: on Windows `main` gets them converted to the ANSI code page,
// and the trials compare bytes. The wide-character route lives in `talcite::arguments`; here we only
// take from it.
std::vector<std::string> worded(int count, char** given) { return talcite::arguments(count, given); }

// The value of an environment variable in UTF-8, or "<none>" when it is not set.
std::string around(const std::string& name) {
#ifdef _WIN32

    std::wstring room(32767, L'\0');

    const DWORD much =
        GetEnvironmentVariableW(widely(name).c_str(), room.data(), static_cast<DWORD>(room.size()));

    if (much == 0) return "<none>";

    room.resize(much);

    return narrowly(room);

#else

    const char* told = std::getenv(name.c_str());

    return told == nullptr ? std::string{"<none>"} : std::string{told};

#endif
}

// The current folder in UTF-8.
std::string here() {
#ifdef _WIN32

    return narrowly(std::filesystem::current_path().wstring());

#else

    return talcite::fs::to_string(std::filesystem::current_path());

#endif
}

// The helper program lives in the tests, not in the library, the same rule as for the servers. The
// test binary can pretend to be another program and runs itself, so checking how programs are
// started does not depend on whether the machine happens to have a shell, `echo` or `cmd`.
//
// Called before anything else in `main`, so that pretending does not drag the gathering of trials
// along with it.
int pretending(const std::vector<std::string>& given) {
#ifdef _WIN32

    // Without this, Windows would turn every \n into \r\n and comparing bytes would stop meaning
    // anything.
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);

#endif

    const std::string what = given.empty() ? std::string{} : given[0];
    const std::string rest = given.size() > 1 ? given[1] : std::string{};

    if (what == "said") {
        said(stdout, rest);

        return 0;
    }

    if (what == "moaned") {
        said(stderr, rest);

        return 0;
    }

    if (what == "both") {
        said(stdout, "output");
        said(stderr, "error");

        return 0;
    }

    if (what == "echo") {
        char room[4096];

        for (;;) {
            const std::size_t got = std::fread(room, 1, sizeof(room), stdin);

            if (got == 0) break;

            std::fwrite(room, 1, got, stdout);
        }

        std::fflush(stdout);

        return 0;
    }

    if (what == "much") {
        // More than a pipe holds. A reader that forgot to read both streams at once would get stuck
        // here and never finish.
        const std::string one(1000, 'x');

        for (int at = 0; at < 300; ++at) {
            said(stdout, one);
            said(stderr, one);
        }

        return 0;
    }

    if (what == "code") return rest.empty() ? 0 : std::atoi(rest.c_str());

    if (what == "sleeping") {
        std::this_thread::sleep_for(std::chrono::milliseconds{rest.empty() ? 0 : std::atoi(rest.c_str())});

        return 0;
    }

    if (what == "where") {
        said(stdout, here());

        return 0;
    }

    if (what == "around") {
        said(stdout, rest.empty() ? std::string{"<none>"} : around(rest));

        return 0;
    }

    if (what == "args") {
        std::string made;

        for (std::size_t at = 1; at < given.size(); ++at) {
            made += given[at];
            made += '\n';
        }

        said(stdout, made);

        return 0;
    }

    std::fprintf(stderr, "Unknown pretending: %s\n", what.c_str());

    return 2;
}

}

// Runs the trials: all of them, those of one file (--file) or one by name (--only), or lists them
// (--list). With --pretending as the first argument the binary plays a helper program instead.
int main(int count, char** given) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#else
    // Digests as in the program: from the kernel, and where it has none, from libcrypto (the sharing
    // trials).
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    const std::vector<std::string> words = worded(count, given);

    if (!words.empty()) proving::called = words[0];

    if (words.size() > 1 && words[1] == "--pretending")
        return pretending(std::vector<std::string>{words.begin() + 2, words.end()});

    const int many = static_cast<int>(words.size());

    std::string only;
    std::string chosen;
    bool listing = false;

    for (int at = 1; at < many; ++at) {
        const std::string& one = words[static_cast<std::size_t>(at)];

        if (one == "--list") listing = true;
        else if (one == "--file" && at + 1 < many) chosen = words[static_cast<std::size_t>(++at)];
        else if (one == "--only" && at + 1 < many) only = words[static_cast<std::size_t>(++at)];
        else {
            std::cerr << "Usage: twa-test [--list] [--file <file>] [--only <name>]\n";
            return 2;
        }
    }

    std::vector<Trial>& held = proving::gathered();

    if (listing) {
        for (const Trial& one : held) std::cout << bared(one.file) << "  " << one.named << "\n";

        return 0;
    }

    std::size_t passed = 0;
    std::size_t ran = 0;

    for (const Trial& one : held) {
        if (!only.empty() && one.named != only) continue;
        if (!chosen.empty() && bared(one.file) != chosen) continue;

        ++ran;

        try {
            one.run();
            ++passed;
            std::cout << "  ok    " << one.named << "\n";
        } catch (const proving::Failed& why) {
            std::cout << "  FAIL  " << one.named << "\n        " << why.what() << "\n";
        } catch (const std::exception& why) {
            std::cout << "  FAIL  " << one.named << "\n        threw: " << why.what() << "\n";
        }
    }

    std::cout << "\nPassed " << passed << " of " << ran << ".\n";

    return passed == ran ? 0 : 1;
}
