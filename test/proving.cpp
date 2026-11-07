#include "talcite/digest.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

#include "proving.hpp"

#include "talcite/host.hpp"
#include "talcite/root.hpp"
#include "talcite/fs.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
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
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>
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

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__))

// One loaded module of the program: where it lies and its name.
struct Loaded {
    DWORD64 base = 0;
    DWORD64 size = 0;
    std::string name;
};

// The modules of the program, read from the process's own list (psapi), which takes no lock of
// the loader: a hang at the end of a run may hold that lock.
std::vector<Loaded> loaded() {
    const HANDLE self = GetCurrentProcess();

    std::vector<HMODULE> handles(1024);
    DWORD needed = 0;

    if (!K32EnumProcessModules(self, handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed)) return {};

    handles.resize(std::min<std::size_t>(handles.size(), needed / sizeof(HMODULE)));

    std::vector<Loaded> made;

    for (const HMODULE one : handles) {
        MODULEINFO about{};
        char name[MAX_PATH] = {};

        if (!K32GetModuleInformation(self, one, &about, sizeof(about))) continue;

        (void)K32GetModuleBaseNameA(self, one, name, MAX_PATH);

        made.push_back(Loaded{static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(about.lpBaseOfDll)), about.SizeOfImage, name});
    }

    return made;
}

// An address as module and offset, or bare when no module holds it.
std::string placed(const std::vector<Loaded>& modules, DWORD64 at) {
    char made[MAX_PATH + 32] = {};

    for (const Loaded& one : modules)
        if (at >= one.base && at < one.base + one.size) {
            std::snprintf(made, sizeof(made), "%s+0x%llx", one.name.c_str(), static_cast<unsigned long long>(at - one.base));

            return made;
        }

    std::snprintf(made, sizeof(made), "0x%llx", static_cast<unsigned long long>(at));

    return made;
}

// Reads `size` bytes of the program's own memory at `at`; false where nothing is mapped there.
bool fetched(DWORD64 at, void* into, std::size_t size) {
    SIZE_T got = 0;

    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(at)), into, size, &got) &&
           got == size;
}

#if defined(_M_IX86) || defined(__i386__)

// The return addresses of a stopped thread, at most 32, along the chain of frame pointers (EBP):
// 32-bit code has no tables to unwind by. The system's libraries keep the chain; the program's own
// optimized code may not, and then the chain skips or ends early, so `scanned` adds what the stack
// holds.
std::vector<DWORD64> unwound(const CONTEXT& context) {
    std::vector<DWORD64> made{context.Eip};
    DWORD64 frame = context.Ebp;

    for (int depth = 1; depth < 32 && frame != 0; ++depth) {
        DWORD pair[2] = {};

        if (!fetched(frame, pair, sizeof(pair)) || pair[1] == 0) break;

        made.push_back(pair[1]);

        if (pair[0] <= frame) break;

        frame = pair[0];
    }

    return made;
}

// Whether the code just before `at` is a call (E8 with four bytes; FF /2 with two, three, six or
// seven bytes), so that `at` may be where one returns.
bool called(DWORD64 at) {
    unsigned char before[7] = {};

    if (at < sizeof(before) || !fetched(at - sizeof(before), before, sizeof(before))) return false;

    const auto indirect = [&](std::size_t op) { return before[op] == 0xFF && (before[op + 1] & 0x38) == 0x10; };

    return before[2] == 0xE8 || indirect(0) || indirect(1) || indirect(4) || indirect(5);
}

// The words on the top 8 KiB of a stopped thread's stack that point into a loaded module just
// after a call, at most 40: the return addresses among them, with some left over from earlier
// calls. It needs no tables and no frame pointers, so it holds where the chain does not.
std::vector<DWORD64> scanned(const CONTEXT& context, const std::vector<Loaded>& modules) {
    std::vector<DWORD64> made;

    for (DWORD64 at = context.Esp; at < context.Esp + 8192 && made.size() < 40; at += sizeof(DWORD)) {
        DWORD word = 0;

        if (!fetched(at, &word, sizeof(word))) break;

        const bool inside = std::any_of(modules.begin(), modules.end(),
                                        [&](const Loaded& one) { return word >= one.base && word < one.base + one.size; });

        if (inside && called(word)) made.push_back(word);
    }

    return made;
}

#else

// The return addresses of a stopped thread, at most 32, unwound by the tables of the code itself
// (RtlLookupFunctionEntry, RtlVirtualUnwind), as the system unwinds an exception, with no help of
// dbghelp: a leaf function without a table returns through the address on top of its stack.
std::vector<DWORD64> unwound(CONTEXT context) {
    std::vector<DWORD64> made;

    for (int depth = 0; depth < 32 && context.Rip != 0; ++depth) {
        made.push_back(context.Rip);

        DWORD64 image = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, nullptr);

        if (function == nullptr) {
            DWORD64 back = 0;

            if (!fetched(context.Rsp, &back, sizeof(back))) break;

            context.Rip = back;
            context.Rsp += sizeof(back);

            continue;
        }

        PVOID handler = nullptr;
        DWORD64 establisher = 0;

        (void)RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &handler, &establisher, nullptr);
    }

    return made;
}

// On 64-bit Windows the tables give the whole stack, and nothing needs scanning.
std::vector<DWORD64> scanned(const CONTEXT&, const std::vector<Loaded>&) {
    return {};
}

#endif

// The stacks the watch wrote: every other thread with its return addresses, the words that look
// like ones (`scanned`, 32-bit only), and its registers, from which dbghelp walks it again.
struct Told {
    DWORD id = 0;
    std::vector<DWORD64> frames;
    std::vector<DWORD64> found;
    CONTEXT context{};
};

// Writes every other thread of the program with its stack as module and offset, at once, and
// stops the threads for it; they stay stopped, as the program ends right after. Then it writes the
// same frames with the names of functions through dbghelp, which may itself wait for the loader's
// lock, and so comes second (`threads_named`).
std::vector<Told> threads_told() {
    const DWORD process = GetCurrentProcessId();
    const DWORD mine = GetCurrentThreadId();
    const std::vector<Loaded> modules = loaded();

    std::vector<Told> made;

    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);

    if (snapshot == INVALID_HANDLE_VALUE) return made;

    THREADENTRY32 entry{};

    entry.dwSize = sizeof(entry);

    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != process || entry.th32ThreadID == mine) continue;

        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);

        if (thread == nullptr) continue;

        (void)SuspendThread(thread);

        CONTEXT context{};

        context.ContextFlags = CONTEXT_FULL;

        Told one{entry.th32ThreadID, {}, {}, {}};

        if (GetThreadContext(thread, &context)) {
            one.frames = unwound(context);
            one.found = scanned(context, modules);
            one.context = context;
        }

        std::fprintf(stdout, "        thread %lu\n", static_cast<unsigned long>(one.id));

        for (const DWORD64 at : one.frames) std::fprintf(stdout, "          %s\n", placed(modules, at).c_str());

        if (!one.found.empty()) std::fprintf(stdout, "          found on the stack:\n");

        for (const DWORD64 at : one.found) std::fprintf(stdout, "          %s\n", placed(modules, at).c_str());

        std::fflush(stdout);
        CloseHandle(thread);

        made.push_back(std::move(one));
    }

    CloseHandle(snapshot);

    return made;
}

// One address as module, function and offset where dbghelp knows the function, written as a line.
void name_told(HANDLE self, DWORD64 at) {
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 256] = {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(room);

    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;

    IMAGEHLP_MODULE64 module{};

    module.SizeOfStruct = sizeof(module);

    const char* name = SymGetModuleInfo64(self, at, &module) ? module.ModuleName : "?";
    DWORD64 offset = 0;

    if (SymFromAddr(self, at, &offset, symbol))
        std::fprintf(stdout, "          %s!%s+0x%llx\n", name, symbol->Name, static_cast<unsigned long long>(offset));
    else
        std::fprintf(stdout, "          %s ?\n", name);
}

#if defined(_M_IX86) || defined(__i386__)

// The stack of a stopped 32-bit thread walked by dbghelp (StackWalk64), at most 48 frames: with the
// symbol file it knows the frames without a frame pointer, which the chain in `unwound` skips.
std::vector<DWORD64> walked(HANDLE self, const Told& one) {
    std::vector<DWORD64> made;
    const HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, one.id);

    if (thread == nullptr) return made;

    CONTEXT context = one.context;
    STACKFRAME64 frame{};

    frame.AddrPC.Offset = context.Eip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Ebp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Esp;
    frame.AddrStack.Mode = AddrModeFlat;

    while (made.size() < 48 && StackWalk64(IMAGE_FILE_MACHINE_I386, self, thread, &frame, &context, nullptr, SymFunctionTableAccess64,
                                           SymGetModuleBase64, nullptr) &&
           frame.AddrPC.Offset != 0)
        made.push_back(frame.AddrPC.Offset);

    CloseHandle(thread);

    return made;
}

#endif

// The frames written before, now with the names of functions where dbghelp knows them (exports of
// the system's libraries, and the program's own with its symbol file). A 32-bit stack is walked
// again by dbghelp, and the words found on it are named after the walk.
void threads_named(const std::vector<Told>& all) {
    const HANDLE self = GetCurrentProcess();

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);

    if (!SymInitialize(self, nullptr, TRUE)) return;

    std::fprintf(stdout, "        the same, named:\n");

    for (const Told& one : all) {
        std::fprintf(stdout, "        thread %lu\n", static_cast<unsigned long>(one.id));

#if defined(_M_IX86) || defined(__i386__)
        const std::vector<DWORD64> frames = one.frames.empty() ? one.frames : walked(self, one);
#else
        const std::vector<DWORD64>& frames = one.frames;
#endif

        for (const DWORD64 at : frames) name_told(self, at);

        if (!one.found.empty()) std::fprintf(stdout, "          found on the stack:\n");

        for (const DWORD64 at : one.found) name_told(self, at);

        std::fflush(stdout);
    }
}

// The thread that writes the stacks, bare and then named, so that the watch can stop waiting for
// it.
DWORD WINAPI told_apart(LPVOID) {
    const std::vector<Told> all = threads_told();

    threads_named(all);

    return 0;
}

#endif

// Ends the program at once with code 3. On Windows `_Exit` still goes through ExitProcess, which
// waits for the loader lock and for the libraries to detach, and so can hang behind the very
// thing that hung; TerminateProcess does not wait for anything.
[[noreturn]] void ended() {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 3);
#endif
    std::_Exit(3);
}

// A watch over the trial that is running. A trial that hangs (a deadlock, a wait without a
// deadline) would otherwise hold the run until the outer timeout of the verify script, two hours,
// and the log would not say which trial it was; on Windows the log even ended several trials
// earlier, with the rest still in the buffer. The watch names the trial, flushes, and ends the
// program at once (`ended`): an orderly exit would wait for the hung work. On Windows (x64 and x86)
// it writes the stacks of the other threads first (`told_apart`), from a thread of its own, given
// twenty seconds, since naming the functions may wait for what hung.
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
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__))
                if (const HANDLE telling = CreateThread(nullptr, 0, told_apart, nullptr, 0, nullptr); telling != nullptr) {
                    (void)WaitForSingleObject(telling, 20000);
                    CloseHandle(telling);
                }

                std::fflush(stdout);
#endif
                ended();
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

    // Every frame of a root is painted whole as well and compared with painting only the changes
    // (`Root::frame`), so a change nobody announced fails the trial that made it.
    talcite::ui::frames_checked(true);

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
