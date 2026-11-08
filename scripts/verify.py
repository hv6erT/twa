#!/usr/bin/env python3
"""Builds twa, talcite (with tal, the core of talcite.next) and talcite-adapters with their tests
and runs them, plainly and under sanitizers.

    python scripts/verify.py [options]

One script on Windows (MSVC), Linux and macOS (GCC or Clang). Each configuration has its own
build folder, built anew only as far as something changed:

    release   an ordinary optimised build
    asan      AddressSanitizer, with UndefinedBehaviorSanitizer where the compiler has it
              (MSVC has only AddressSanitizer)
    tsan      ThreadSanitizer; not on Windows, where no compiler has it

Options:
    --configs=release,asan,tsan   which configurations (default: every one this host can build)
    --steps=configure,build,test  which steps, in this order (default: all of them)
    --tests=twa,talcite,tal,adapters  which test programs (default: all four); tal is the core
                                  of talcite.next, adapters are the adapters twa builds on this
                                  system (CNG and Schannel on Windows, libcrypto elsewhere),
                                  with their own vectors
    --out=<dir>                   where the build folders go (default: out/verify next to the sources)
    --logs=<dir>                  where the reports go (default: the TWA_VERIFY_LOGS environment
                                  variable when it is set, otherwise out/verify/logs)
    --jobs=<n>                    how many compile jobs at once (default: the number of cores)
    --timeout=<minutes>           how long one test program may run (default: 120)
    --fresh                       configure the build folders from scratch

On Windows the script finds Visual Studio by itself (vswhere, then vcvars64.bat), so it runs from
any console; in a Developer Command Prompt it uses that one. The talcite sources are taken from
where the twa build looks for them (../talcite by default).

While a test program runs, the console shows every verdict as it comes, numbered, and after
half a minute without one, how long the trial after the last verdict has been running.

The report is one folder per run: summary.txt with the verdict of every step, and the whole output
of every step beside it. The exit code is 0 when everything passed and no sanitizer said anything,
1 when something failed, 2 when the host cannot run what was asked.

Only the Python standard library is needed (Python 3.8 or newer), besides CMake 3.21+ and a
compiler; Ninja is used when it is there.
"""

import argparse
import datetime
import os
import platform
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent
SUPPRESSIONS = SOURCE / "scripts" / "tsan.supp"

CONFIGS = ("release", "asan", "tsan")
STEPS = ("configure", "build", "test")
TESTS = {"twa": "twa-test", "talcite": "talcite-test", "tal": "tal-test", "adapters": "talcite-adapters-test"}

# What a sanitizer writes when it finds something; a report counts even when the test passes.
REPORTS = re.compile(r"ERROR: AddressSanitizer|WARNING: ThreadSanitizer|runtime error:|SUMMARY: UndefinedBehaviorSanitizer")


# The memory one compiler may take under a sanitizer, in MiB (TWA_COMPILE_MEMORY_MIB, which sizes
# the pool of compiling jobs in CMakeLists.txt). Instrumenting every access takes a compiler two to
# three times the memory of a release build, and with the release share (2048) MSVC under
# /fsanitize=address stopped with C1060, out of heap space, on its first large sources.
SANITIZED_MEMORY = 6144


# The setting of one configuration for the compiler family: build type, flags for the compiler
# and the linker (the `_INIT` values, which CMake puts before its own defaults, so the defaults
# stay), the memory of one compiler (nothing: the project's own), and the environment of the test
# programs.
def setting(config, msvc):
    if config == "release":
        return {"type": "Release", "flags": "", "links": "", "memory": None, "env": {}}

    if config == "asan" and msvc:
        # /RTC1 of a Debug build does not go with /fsanitize=address, so the build has
        # optimisation and the /Zi debug information of RelWithDebInfo instead.
        return {"type": "RelWithDebInfo", "flags": "/fsanitize=address", "links": "/INCREMENTAL:NO", "memory": SANITIZED_MEMORY, "env": {}}

    if config == "asan":
        sanitizers = "-fsanitize=address,undefined -fno-omit-frame-pointer"

        return {"type": "RelWithDebInfo", "flags": sanitizers, "links": "-fsanitize=address,undefined", "memory": SANITIZED_MEMORY,
                "env": {"ASAN_OPTIONS": "detect_leaks=0", "UBSAN_OPTIONS": "print_stacktrace=1"}}

    # The one known false alarm of ThreadSanitizer (talcite/CLAUDE.md) is suppressed by name, and
    # a report does not stop the run, so that one run shows all of them.
    return {"type": "RelWithDebInfo", "flags": "-fsanitize=thread", "links": "-fsanitize=thread", "memory": SANITIZED_MEMORY,
            "env": {"TSAN_OPTIONS": "suppressions=" + str(SUPPRESSIONS) + " halt_on_error=0 second_deadlock_stack=1"}}


# The environment of a Visual Studio console: the current one when the compiler is already on the
# path, otherwise the one vcvars64.bat of the newest Visual Studio with the C++ tools makes.
# Nothing when there is no Visual Studio.
def msvc_environment():
    if shutil.which("cl"):
        return dict(os.environ)

    installer = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
    vswhere = installer / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"

    if not vswhere.is_file():
        return None

    found = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                           capture_output=True, text=True)
    lines = found.stdout.strip().splitlines()

    if found.returncode != 0 or not lines:
        return None

    vcvars = Path(lines[0]) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"

    if not vcvars.is_file():
        return None

    # cmd.exe runs the batch file and prints the environment it leaves; the console's code page
    # is what `set` writes in.
    dump = subprocess.run('"' + str(vcvars) + '" >nul && set', shell=True, capture_output=True, encoding="oem", errors="replace")

    if dump.returncode != 0:
        return None

    made = {}

    # Names in a Windows environment do not depend on case, and `set` writes them as they were
    # made ("Path"); they are kept in capitals, as Python keeps `os.environ` there.
    for line in dump.stdout.splitlines():
        name, sign, value = line.partition("=")

        if sign and name:
            made[name.upper()] = value

    return made if "INCLUDE" in made else None


# A program found on the path of the given environment (the one of Visual Studio on Windows, not
# necessarily this process's), as a full path; nothing when it is not there.
def program(name, env):
    return shutil.which(name, path=env.get("PATH"))


# A value a build folder's cache keeps, as written there; nothing for a folder never configured or
# a value it does not have.
def cached(folder, wanted):
    cache = folder / "CMakeCache.txt"

    if not cache.is_file():
        return None

    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        name, sign, value = line.partition("=")

        if sign and name.split(":")[0] == wanted:
            return value

    return None


# Whether two paths name one program, written either way (C:/ or C:\, any case on Windows).
def same_program(one, other):
    return os.path.normcase(os.path.normpath(one)) == os.path.normcase(os.path.normpath(other))


# The command arguments that configure one build folder. MSVC is named by its full path, so that
# the folder's cache, which keeps the full path, sees the same compiler at every run.
def configure_command(cmake, config, folder, msvc, fresh, env, compiler=None):
    made = setting(config, msvc)

    command = [cmake, "-S", str(SOURCE), "-B", str(folder)]

    if fresh:
        command.append("--fresh")

    # With Ninja (Visual Studio brings it along) MSVC is named outright; the Visual Studio
    # generator, used without Ninja, picks its compiler by itself and has the build type in
    # `--config`.
    if program("ninja", env):
        command += ["-G", "Ninja"]

        if msvc:
            named = Path(compiler).as_posix() if compiler else "cl"

            command += ["-DCMAKE_C_COMPILER=" + named, "-DCMAKE_CXX_COMPILER=" + named]

    command += ["-DCMAKE_BUILD_TYPE=" + made["type"], "-DTWA_TESTS=ON", "-DTALCITE_TESTS=ON", "-DADAPTERS_TESTS=ON",
                "-DTALCITE_DEMOS=OFF"]

    # The checks CMake compiles while configuring use the same build type, not Debug: with Debug,
    # MSVC refuses /fsanitize=address next to /RTC1 and the compiler counts as broken. The
    # checks run only when a folder is configured for the first time, and CMake warns about a
    # variable nothing used, so a folder configured before does not get it again; its cache keeps it.
    if fresh or not (folder / "CMakeCache.txt").is_file():
        command.append("-DCMAKE_TRY_COMPILE_CONFIGURATION=" + made["type"])

    if made["flags"]:
        command += ["-DCMAKE_C_FLAGS_INIT=" + made["flags"], "-DCMAKE_CXX_FLAGS_INIT=" + made["flags"]]

    if made["links"]:
        command += ["-DCMAKE_EXE_LINKER_FLAGS_INIT=" + made["links"], "-DCMAKE_SHARED_LINKER_FLAGS_INIT=" + made["links"]]

    # Given at every configure, since the cache of a folder made before keeps the old value.
    if made["memory"]:
        command.append("-DTWA_COMPILE_MEMORY_MIB=" + str(made["memory"]))

    return command


# The test program of that name in a build folder, wherever the generator put it (bin/, test/, a
# configuration's subfolder); nothing when it was not built.
def test_program(folder, name):
    wanted = {name, name + ".exe"}

    for found in sorted(folder.rglob(name + "*")):
        if found.name in wanted and found.is_file() and "CMakeFiles" not in found.parts:
            return found

    return None


# Runs one command with its whole output going to the log file; the exit code, or nothing when it
# ran out of time. Output goes straight to the file, so nothing is lost when a program crashes; it
# stays a file and not a pipe even while it is shown, since a test program's end behaves
# differently with a pipe on Windows. `shown`, when given, gets every line the file gains while
# the command runs (`followed`).
def ran(command, log, env, cwd=None, timeout=None, shown=None):
    with open(log, "wb") as out:
        out.write(("$ " + " ".join(command) + "\n\n").encode())
        out.flush()

        finished = threading.Event()
        follower = threading.Thread(target=followed, args=(log, out.tell(), finished, shown), daemon=True) if shown else None

        if follower:
            follower.start()

        try:
            return subprocess.run(command, stdout=out, stderr=subprocess.STDOUT, env=env, cwd=cwd, timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            return None
        except FileNotFoundError as why:
            out.write(("\n" + str(why) + "\n").encode())

            return 127
        finally:
            finished.set()

            if follower:
                follower.join(timeout=5)


# Reads the log as it grows, from `start`, and hands every whole line to `shown`; once `finished`
# is set it hands over what is left and ends. Twice a second is often enough for a person.
def followed(log, start, finished, shown):
    at = start
    rest = b""

    while True:
        done = finished.is_set()

        try:
            with open(log, "rb") as source:
                source.seek(at)
                fresh = source.read()
        except OSError:
            fresh = b""

        at += len(fresh)
        rest += fresh

        *lines, rest = rest.split(b"\n")

        for line in lines:
            shown(line.decode("utf-8", errors="replace").rstrip("\r"))

        if done:
            if rest:
                shown(rest.decode("utf-8", errors="replace"))

            return

        finished.wait(0.5)


# What the console shows of a running test program: every verdict as it comes, numbered, and,
# when no verdict came for half a minute, how long the trial after the last one has been running,
# so that a stuck program shows as stuck. The verdicts' second lines (the place of a failure, a
# hung trial's threads) go out as they are.
class Progress:
    # A program `name` of the configuration `config`.
    def __init__(self, config, name):
        self.config = config
        self.name = name
        self.count = 0
        self.last = "the start"
        self.since = time.monotonic()
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.beat = threading.Thread(target=self.waited, daemon=True)
        self.beat.start()

    # One line of the program's output.
    def __call__(self, line):
        with self.lock:
            verdict = line.startswith("  ok ") or line.startswith("  FAIL ")

            if verdict:
                self.count += 1
                self.last = line[6:].strip()
                self.since = time.monotonic()

            if verdict or line.startswith("  HUNG ") or line.startswith("Passed "):
                print("%s %s %5d %s" % (self.config, self.name, self.count, line.strip()), flush=True)
            elif line.startswith("        ") and line.strip():
                print("%s %s       %s" % (self.config, self.name, line.strip()), flush=True)

    # Every half minute without a verdict, a line that says so.
    def waited(self):
        while not self.stop.wait(30):
            with self.lock:
                quiet = time.monotonic() - self.since

                if quiet >= 30:
                    print("%s %s       ... %s since the last verdict (%s)" % (self.config, self.name, spoken(quiet), self.last), flush=True)

    # The program ended.
    def ended(self):
        self.stop.set()


# What a test program's output says: the line "Passed X of Y.", the names of the trials that
# failed, the trial the program's watch found hung, and how many sanitizer reports there are.
def tested(log):
    text = log.read_text(encoding="utf-8", errors="replace")

    passed = re.findall(r"Passed (\d+) of (\d+)\.", text)
    failed = [line.strip()[len("FAIL"):].strip() for line in text.splitlines() if line.strip().startswith("FAIL ")]
    hung = [line.strip()[len("HUNG"):].strip() for line in text.splitlines() if line.strip().startswith("HUNG ")]

    return {"passed": passed[-1] if passed else None, "failed": failed, "hung": hung, "reports": len(REPORTS.findall(text))}


# The configurations this host can build: every one except ThreadSanitizer on Windows.
def available(msvc):
    return [one for one in CONFIGS if not (msvc and one == "tsan")]


# A list option split at commas and checked against what is allowed.
def listed(given, allowed, what):
    made = [one.strip() for one in given.split(",") if one.strip()]

    for one in made:
        if one not in allowed:
            print("verify: unknown " + what + " '" + one + "' (allowed: " + ", ".join(allowed) + ")", file=sys.stderr)

            sys.exit(2)

    return made


# The folder for this run's report, under the folder given, the one TWA_VERIFY_LOGS names, or
# out/verify/logs.
def report_folder(given):
    stamp = datetime.datetime.now().strftime("%Y-%m-%d_%H%M%S")
    chosen = given or os.environ.get("TWA_VERIFY_LOGS")

    if chosen:
        return Path(chosen).expanduser() / stamp

    return SOURCE / "out" / "verify" / "logs" / stamp


# Minutes and seconds of a duration.
def spoken(seconds):
    return "%d:%02d" % (seconds // 60, seconds % 60)


# Configures, builds and tests what was asked, writes the report and gives the exit code.
def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--configs", default=None)
    parser.add_argument("--steps", default=",".join(STEPS))
    parser.add_argument("--tests", default=",".join(TESTS))
    parser.add_argument("--out", default=None)
    parser.add_argument("--logs", default=None)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--fresh", action="store_true")
    options = parser.parse_args()

    # Names of trials have characters a Windows console's code page lacks; they show as "?"
    # rather than end the run.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")

    msvc = platform.system() == "Windows"
    env = msvc_environment() if msvc else dict(os.environ)

    if env is None:
        print("verify: no Visual Studio with the C++ tools was found (vswhere, vcvars64.bat)", file=sys.stderr)

        return 2

    # The compiler speaks English, so that the logs read the same everywhere and do not come out in
    # the console's code page; without the English language pack MSVC keeps its own language.
    if msvc:
        env["VSLANG"] = "1033"

    cmake = program("cmake", env)

    if cmake is None:
        print("verify: CMake was not found on the path", file=sys.stderr)

        return 2

    configs = listed(options.configs, CONFIGS, "configuration") if options.configs else available(msvc)
    steps = listed(options.steps, STEPS, "step")
    tests = listed(options.tests, tuple(TESTS), "test program")

    if msvc and "tsan" in configs:
        print("verify: ThreadSanitizer does not exist on Windows; run tsan on Linux or macOS", file=sys.stderr)

        return 2

    out = Path(options.out).expanduser().resolve() if options.out else SOURCE / "out" / "verify"
    logs = report_folder(options.logs)

    logs.mkdir(parents=True, exist_ok=True)

    # ThreadSanitizer's shadow memory does not fit with a randomised address space on newer Linux
    # kernels; setarch -R turns the randomising off for the test program alone.
    setarch = program("setarch", env) if platform.system() == "Linux" else None
    unrandom = [setarch, platform.machine(), "-R"] if setarch else []

    lines = ["twa, talcite and talcite-adapters: " + str(SOURCE) + "  (" + platform.system() + ", " + ("MSVC" if msvc else "GCC/Clang") + ")", ""]
    good = True

    for config in configs:
        folder = out / config
        made = setting(config, msvc)
        healthy = True

        for step in steps:
            if not healthy:
                break

            began = time.monotonic()

            print("verify: " + config + " " + step + "...", flush=True)

            if step == "configure":
                # CMake compares the compiler given with the one its cache keeps letter by letter,
                # and on any difference drops the cache and configures again without the options
                # given here, the tests among them. Windows spells one path several ways
                # (Hostx64\cl.exe, HostX64\cl.EXE), so the compiler is given as the cache spells
                # it when it is the same program. Another compiler (Visual Studio updated), or a
                # folder that already lost the options that way, is configured anew.
                fresh = options.fresh
                compiler = program("cl", env) if msvc else None
                before = cached(folder, "CMAKE_CXX_COMPILER") if msvc else None
                tested_before = cached(folder, "TWA_TESTS")

                if compiler and before and same_program(compiler, before):
                    compiler = before
                elif compiler and before:
                    fresh = True
                    lines.append("%-8s compiler   changed, configured anew: %s" % (config, compiler))

                if tested_before is not None and tested_before.upper() not in ("ON", "TRUE", "1") and not fresh:
                    fresh = True
                    lines.append("%-8s cache      lost its options, configured anew" % config)

                code = ran(configure_command(cmake, config, folder, msvc, fresh, env, compiler), logs / (config + "-configure.log"), env)
                healthy = code == 0
                lines.append("%-8s configure  %s  (%s)" % (config, "ok" if healthy else "FAILED", spoken(time.monotonic() - began)))
            elif step == "build":
                targets = [TESTS[one] for one in tests]
                command = [cmake, "--build", str(folder), "--config", made["type"], "--parallel", str(options.jobs), "--target"] + targets

                # Ninja goes on after a failed file, so one run shows every file that does not
                # compile, not only the first.
                if (folder / "build.ninja").is_file():
                    command += ["--", "-k", "0"]
                code = ran(command, logs / (config + "-build.log"), env)
                healthy = code == 0
                lines.append("%-8s build      %s  (%s)" % (config, "ok" if healthy else "FAILED", spoken(time.monotonic() - began)))
            else:
                for one in tests:
                    begun = time.monotonic()
                    binary = test_program(folder, TESTS[one])

                    if binary is None:
                        lines.append("%-8s %-10s not built" % (config, one))
                        healthy = False

                        continue

                    log = logs / (config + "-" + one + ".log")
                    runs = env.copy()

                    runs.update(made["env"])

                    command = (unrandom if config == "tsan" else []) + [str(binary)]
                    progress = Progress(config, one)
                    code = ran(command, log, runs, cwd=folder, timeout=options.timeout * 60, shown=progress)

                    progress.ended()
                    told = tested(log)
                    passed = code == 0 and told["passed"] is not None and not told["failed"] and told["reports"] == 0

                    # A trial that runs too long is named by the program's own watch, which then ends
                    # the program; the run goes on with the next program.
                    if code is None:
                        verdict = "TIMED OUT after " + spoken(options.timeout * 60)
                    elif told["hung"]:
                        verdict = "HUNG in " + told["hung"][0]
                    elif told["passed"] is None:
                        verdict = "CRASHED (exit code " + str(code) + ")"
                    else:
                        verdict = ("ok" if passed else "FAILED") + "  passed " + told["passed"][0] + " of " + told["passed"][1]

                    if told["reports"]:
                        verdict += ", sanitizer reports: " + str(told["reports"])

                    lines.append("%-8s %-10s %s  (%s)" % (config, one, verdict, spoken(time.monotonic() - begun)))
                    lines += ["           FAIL " + name for name in told["failed"]]
                    healthy = healthy and passed

            good = good and healthy

    lines += ["", "verdict: " + ("everything passed" if good else "something failed; the logs are beside this file")]

    summary = "\n".join(lines) + "\n"

    (logs / "summary.txt").write_text(summary, encoding="utf-8")

    print()
    print(summary, end="")
    print("report: " + str(logs / "summary.txt"))

    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
