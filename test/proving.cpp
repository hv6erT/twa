#include "talcite/digest.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

#include "proving.hpp"

#include "talcite/host.hpp"
#include "talcite/fs.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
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

// The path the test program was started with, made absolute while the working directory is still
// the one it was started in, so that a trial that starts the program again finds it wherever the
// trials before it went. A bare name was found through PATH and stays as it is.
std::string started(const std::string& said) {
    if (said.find_first_of("/\\") == std::string::npos) return said;

    std::error_code why;
    const std::filesystem::path made = std::filesystem::absolute(talcite::fs::from_string(said), why);

    return why ? said : talcite::fs::to_string(made);
}

// How long one trial may run before the watch calls it hung: `TWA_TRIAL_LIMIT` in seconds, five
// minutes without it. The slowest honest trial takes a few seconds, a few tens under a sanitizer,
// so five minutes leaves a wide margin; the trial of the watch itself sets one second.
std::chrono::seconds longest() {
    const char* given = std::getenv("TWA_TRIAL_LIMIT");
    const int seconds = given != nullptr ? std::atoi(given) : 0;

    return std::chrono::seconds{seconds > 0 ? seconds : 300};
}

// A watch over the trial that is running. A trial that hangs (a deadlock, a wait without a
// deadline) would otherwise hold the run until the outer timeout of the verify script, two hours,
// and the log would not say which trial it was; on Windows the log even ended several trials
// earlier, with the rest still in the buffer. The watch names the trial, flushes, and ends the
// program at once (`_Exit`): an orderly exit would wait for the hung work.
class Watch {
public:
    // Starts the watching thread; a trial may run for `limit`.
    explicit Watch(std::chrono::seconds limit) : limit_(limit), thread_([this] { watched(); }) {}

    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    // Stops the watching thread.
    ~Watch() {
        {
            const std::lock_guard<std::mutex> lock{guard_};

            done_ = true;
        }

        wake_.notify_all();
        thread_.join();
    }

    // The trial `named` starts now; the time between two trials counts to the next one, and it is
    // only the printing of a verdict.
    void begun(std::string_view named) {
        const std::lock_guard<std::mutex> lock{guard_};

        named_ = std::string{named};
        since_ = std::chrono::steady_clock::now();
    }

private:
    // Looks once a second whether the running trial has run longer than the limit.
    void watched() {
        std::unique_lock<std::mutex> lock{guard_};

        while (!done_) {
            wake_.wait_for(lock, std::chrono::seconds{1});

            if (!named_.empty() && std::chrono::steady_clock::now() - since_ > limit_) {
                std::fflush(stdout);
                std::fprintf(stdout, "  HUNG  %s\n        still running after %d s\n", named_.c_str(),
                             static_cast<int>(limit_.count()));
                std::fflush(stdout);
                std::_Exit(3);
            }
        }
    }

    std::chrono::seconds limit_;
    std::mutex guard_;
    std::condition_variable wake_;
    std::string named_;
    std::chrono::steady_clock::time_point since_{};
    bool done_ = false;
    std::thread thread_;
};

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

// Runs the trials: all of them, those of the files named (--file, as many times as there are
// files; the trials keep their order) or one by name (--only), or lists them (--list). With
// --pretending as the first argument the binary plays a helper program instead.
int main(int count, char** given) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);

    // A program the trials start that cannot load a library (an AddressSanitizer build without its
    // runtime on PATH) ends with a status instead of a system window nobody sees, which would hold
    // the trial until the watch; the programs we start inherit this.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    // Every run writes the same bytes as on other systems: without this Windows would turn every
    // `\n` into `\r\n`, and the trials that read a run's output (the pretended programs, the
    // watch) would compare nothing.
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#else
    // Digests as in the program: from the kernel, and where it has none, from libcrypto (the sharing
    // trials).
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    const std::vector<std::string> words = worded(count, given);

    if (!words.empty()) proving::called = started(words[0]);

    if (words.size() > 1 && words[1] == "--pretending")
        return pretending(std::vector<std::string>{words.begin() + 2, words.end()});

    const int many = static_cast<int>(words.size());

    std::string only;
    std::set<std::string, std::less<>> chosen;
    bool listing = false;

    for (int at = 1; at < many; ++at) {
        const std::string& one = words[static_cast<std::size_t>(at)];

        if (one == "--list") listing = true;
        else if (one == "--file" && at + 1 < many) chosen.insert(words[static_cast<std::size_t>(++at)]);
        else if (one == "--only" && at + 1 < many) only = words[static_cast<std::size_t>(++at)];
        else {
            std::cerr << "Usage: twa-test [--list] [--file <file>]... [--only <name>]\n";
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

    // Static and made before the first trial, so it outlives what the trials leave behind: the
    // pools and loops they start are made later and destroyed first, at the end of the program,
    // with the watch still running. A hang there (a worker that never ends) is named too.
    static Watch watch{longest()};

    for (const Trial& one : held) {
        if (!only.empty() && one.named != only) continue;
        if (!chosen.empty() && !chosen.contains(bared(one.file))) continue;

        ++ran;

        watch.begun(one.named);

        try {
            one.run();
            ++passed;
            std::cout << "  ok    " << one.named << "\n";
        } catch (const proving::Failed& why) {
            std::cout << "  FAIL  " << one.named << "\n        " << why.what() << "\n";
        } catch (const std::exception& why) {
            std::cout << "  FAIL  " << one.named << "\n        threw: " << why.what() << "\n";
        }

        // Each verdict goes out at once: written to a file, the output would otherwise wait in a
        // buffer, and a run that hangs or is stopped would end several trials before the one that
        // hung.
        std::cout.flush();
    }

    std::cout << "\nPassed " << passed << " of " << ran << ".\n" << std::flush;

    watch.begun("the end of the run");

    return passed == ran ? 0 : 1;
}
