#!/usr/bin/env python3
"""Measures twa against a saved baseline.

The measurements are trials of twa-test (test/benching.cpp) that run only when TWA_BENCH is set.
Each prints `BENCH <name> <milliseconds per repetition>`; under callgrind (where valgrind exists)
each is also the only instrumented stretch, dumped as `<name>/<repetitions>`, which gives an
instruction count that repeats to a fraction of a percent. Times repeat only roughly, so the
verdict rests on the instructions where they exist and on the median time elsewhere. Stretches
that wait for work in the background (the start, a refresh) vary by about one percent, since the
loop turns as often as the waiting takes; the default tolerance is two.

    python scripts/bench.py --build out/build            measure and compare with the baseline
    python scripts/bench.py --build out/build --save     measure and keep the result as baseline

The baseline lives outside the repository by default (out/bench/baseline.json), because both
counts and times belong to one machine and one compiler.
"""

import argparse
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent
BENCH = re.compile(r"^BENCH (\S+) ([0-9.]+)$")
TRIGGER = re.compile(r"^desc: Trigger: Client Request: (\S+)/(\d+)$")
TOTAL = re.compile(r"^totals: (\d+)")


# The test program in a build folder, as CMake places it on every system.
def program(build):
    for name in ("twa-test", "twa-test.exe"):
        for folder in (build / "test", build / "test" / "Release", build / "test" / "Debug"):
            if (folder / name).is_file():
                return folder / name

    sys.exit("bench: no twa-test under " + str(build / "test"))


# The environment of a measuring run: the measurements switched on.
def environment():
    made = dict(os.environ)
    made["TWA_BENCH"] = "1"

    return made


# One run of the measurements without instruments: milliseconds by name.
def timed(test):
    done = subprocess.run([str(test), "--file", "benching.cpp"], cwd=SOURCE, env=environment(),
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    times = {}

    for line in done.stdout.splitlines():
        found = BENCH.match(line.strip())

        if found:
            times[found.group(1)] = float(found.group(2))

    if done.returncode != 0 or not times:
        sys.exit("bench: the measuring run failed\n" + done.stdout[-4000:] + done.stderr[-2000:])

    return times


# One run under callgrind: instructions per repetition by name, or nothing without valgrind.
def counted(test):
    valgrind = shutil.which("valgrind")

    if valgrind is None:
        return {}

    with tempfile.TemporaryDirectory() as folder:
        out = Path(folder) / "callgrind.out"
        done = subprocess.run([valgrind, "--tool=callgrind", "--instr-atstart=no", "--callgrind-out-file=" + str(out),
                               str(test), "--file", "benching.cpp"],
                              cwd=SOURCE, env=environment(), capture_output=True, text=True, encoding="utf-8", errors="replace")

        if done.returncode != 0:
            sys.exit("bench: the run under callgrind failed\n" + done.stdout[-4000:] + done.stderr[-2000:])

        counts = {}

        for dump in Path(folder).glob("callgrind.out*"):
            name, times, total = None, 1, None

            for line in dump.read_text(encoding="utf-8", errors="replace").splitlines():
                trigger = TRIGGER.match(line)

                if trigger:
                    name, times = trigger.group(1), int(trigger.group(2))

                summed = TOTAL.match(line)

                if summed:
                    total = int(summed.group(1))

            if name is not None and total is not None:
                counts[name] = total / times

        return counts


# The change from the baseline in percent, or nothing when there is no baseline value.
def change(now, before):
    if before in (None, 0) or now is None:
        return None

    return (now - before) / before * 100.0


# Measures, prints the table and returns whether nothing got worse than the tolerances allow.
def main():
    parser = argparse.ArgumentParser(description="Measures twa against a saved baseline.")
    parser.add_argument("--build", required=True, type=Path, help="the build folder with test/twa-test")
    parser.add_argument("--runs", type=int, default=5, help="runs without instruments; the median counts")
    parser.add_argument("--baseline", type=Path, default=SOURCE / "out" / "bench" / "baseline.json")
    parser.add_argument("--save", action="store_true", help="keep this result as the baseline")
    parser.add_argument("--instructions", type=float, default=2.0, help="tolerance for instructions, in percent")
    parser.add_argument("--time", type=float, default=25.0, help="tolerance for times without instructions, in percent")
    options = parser.parse_args()

    test = program(options.build.resolve())
    runs = [timed(test) for _ in range(max(options.runs, 1))]
    times = {name: statistics.median(run[name] for run in runs if name in run) for name in runs[0]}
    counts = counted(test)

    before = json.loads(options.baseline.read_text(encoding="utf-8")) if options.baseline.is_file() else {}
    worse = []

    print("%-16s %12s %16s %16s %9s" % ("measurement", "ms", "instructions", "baseline", "change"))

    for name in sorted(times):
        now_count = counts.get(name)
        was = before.get(name, {})
        base = was.get("instructions") if now_count is not None else was.get("ms")
        moved = change(now_count if now_count is not None else times[name], base)

        print("%-16s %12.3f %16s %16s %9s" % (name, times[name],
                                              "%.0f" % now_count if now_count is not None else "-",
                                              "%.0f" % base if base is not None and now_count is not None else
                                              ("%.3f" % base if base is not None else "-"),
                                              "%+.1f%%" % moved if moved is not None else "-"))

        limit = options.instructions if now_count is not None else options.time

        if moved is not None and moved > limit:
            worse.append(name)

    if options.save:
        options.baseline.parent.mkdir(parents=True, exist_ok=True)
        kept = {name: {"ms": times[name], **({"instructions": counts[name]} if name in counts else {})} for name in times}
        options.baseline.write_text(json.dumps(kept, indent=2) + "\n", encoding="utf-8")
        print("bench: baseline saved to " + str(options.baseline))

    if worse:
        print("bench: worse than the baseline: " + ", ".join(worse))
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
