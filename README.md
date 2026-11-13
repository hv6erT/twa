# twa — Twilight Archivist

twa is a two-panel terminal file manager in the style of Midnight Commander, made for film,
series and music libraries. It tidies a library with a plan shown before every change, keeps a
history that can be undone, and fetches metadata from TMDB, TVmaze, AniList, IMDb, Wikidata,
MusicBrainz and Wikipedia. It also shares files directly between computers, with no server in
between.

twa runs on Windows (7 to 11), Linux, FreeBSD and macOS, in any terminal.

## Features

File manager
- Two panels with the familiar keys: F3 view, F4 edit, F5 copy, F6 rename or move, F7 make a
  directory, F8 delete, F9 menu, F10 quit, Tab to the other panel, Insert to mark.
- Quick view, info and directory tree panels, sorting, filters, "This computer" (Alt+F1, Alt+F2)
  with known folders, drives and network shares, and Ctrl+G to go to any path, including SMB
  shares. Quick view shows a piece of music by its tags and cover, and a folder by what it holds
  and its size.
- A viewer for text, hex and images; pictures are drawn in real pixels with sixel or the kitty
  graphics protocol where the terminal supports one, and with block characters elsewhere.
- An editor with several windows, search and replace (also with regular expressions), undo and a
  safe save mode that writes beside the file, then renames.
- A command line, as in Midnight Commander: what is typed over the panels goes into it, Enter
  runs it in the panel's folder, `cd` moves the panel, Alt+P and Alt+N recall earlier commands,
  Alt+Enter (or Ctrl+Enter, since Windows Terminal keeps Alt+Enter for full screen) and Ctrl+X P
  put in the name under the cursor and the panel's path. The quick search starts with Ctrl+S.
- A user menu (F2) read from `handbook.json`, with conditions and macros for the current and
  marked files.
- Mouse support, 29 skins (including the Midnight Commander ones) and 14 languages.

Libraries
- A folder becomes a library of films, music or books, laid out for Plex, Jellyfin, Emby, Kodi or
  a neutral scheme. When tidying up founds one by itself, the first row of the plan offers the
  other layouts.
- Tidy up (Alt+T) shows a plan first: what waits for a decision, with its choices right in the list,
  then what is ready, and what stays put. Each item says in a word how sure the plan is of it.
  Nothing moves before you agree. The same window shows the sources' answers coming in, the run,
  and its result with undo; on a screen of 30 rows or more, also the poster of the candidate under
  the cursor. It can also write NFO files, posters and covers. When no source knows an item, `=`
  lets you enter what it is yourself (kind, title, year), and the library remembers the entry.
  Command → Recognize as… does the same for the item under the cursor, straight from the panel.
- Undo (Ctrl+Z), redo (Ctrl+Y) and a per-library history with a return to any earlier state.
  Every step is written down before it happens, so after a crash or a power cut the history still
  knows what the interrupted run did, and it can be undone like any other. What tidying up takes
  away goes to the library's trash and stays there for the trash period: 30 days unless Options
  or the library itself say otherwise.
- The card (Alt+C) shows and edits an item's NFO and fetches its poster or cover, or takes one from a
  picture file on the disk. The card of a series lists its episodes (Episodes…), where their
  titles are corrected one after another and written to their NFO files at once.
- In a library the panel sorts by every column it shows: title, year, genre, running time, age
  rating and the state of the item, as well as name, size and time (a click on the header or the
  Sort order window). Names and titles follow the alphabet of the program's language: in Polish
  Łódź comes after Lublin and Żywiec after Zakopane; numbers in them are numbers, so Part 2 comes
  before Part 10.
- Music is named from the tags inside the files: `Artist/Album (year)/NN - Title`.
- Tidying up works for film and music libraries; books are not yet supported.

Metadata sources
- Films and series: TMDB, Wikidata, TVmaze (series), AniList (anime), IMDb and Wikipedia.
  IMDb answers from a local base built from its data sets, downloaded on demand in Options →
  Metadata (about 0.7 GB to download, up to 1 GB on disk, for personal and non-commercial use).
- Music: MusicBrainz, the Cover Art Archive, Wikidata, Wikipedia and ListenBrainz.
- The order of sources can be changed in Options → Metadata. Answers are cached in the library.

Sharing
- Command → Share… makes an invitation from what the panel points at. The invitation is a short
  code; the other side proves it knows the code with CPace, and the code itself never travels over
  the network.
- Invitations can be limited by kind of file, validity, number of files, amount of data, computers
  and speed, and can be paused, extended or revoked.
- Works on the local network and, where the router allows it, from outside: the port is opened
  automatically (PCP, NAT-PMP, UPnP IGD).
- Friends keep a long-lived key with a fingerprint to compare aloud. Mailboxes keep two folders in
  sync, also with a friend's computer; removed files go to the bin and every sync can be undone.
- Received files pass a sieve (executables and scripts are refused by default) and the system's
  antivirus before they are placed.
- Transfers run in the background daemon `twad`, so they continue after twa is closed.

## Programs

- `twa`: the file manager. `twa DIR` opens DIR in the left panel, `twa A B` opens both panels.
- `twad`: the per-user daemon for sharing and downloads. twa starts it when needed and it runs
  without administrator rights.

## Setup

User settings are kept in `%APPDATA%\twa` on Windows and in `$XDG_CONFIG_HOME/twa` (or
`~/.config/twa`) elsewhere: `settings.json`, `state.json`, `handbook.json`, and optional `lang/`
and `skins/` overrides. Each library keeps its own data in its `.twa` folder.

TMDB needs a key: get your own free one at https://www.themoviedb.org/settings/api and enter it in
Options → Keys. Without it, films keep their names on disk or are looked up in Wikidata, and series
still get their data from TVmaze.

twa does not store passwords. A password for a network share can be remembered by the system's
credential store on Windows, only when you ask for it.

## Building from source

Requirements: CMake 3.21 or newer and a C++20 compiler (GCC, Clang or MSVC). Outside Windows the
OpenSSL 3 development files are needed as well.

twa is built together with its two libraries, expected next to it:

```
talcite/
talcite-adapters/
twa/
```

Other locations are given with `-DTALCITE_DIR=...` and `-DTALCITE_ADAPTERS_DIR=...`.

```sh
cmake -S twa -B build -DTWA_TESTS=ON
cmake --build build
./build/test/twa-test
```

| Option | Default | Meaning |
|---|---|---|
| `TWA_TESTS` | `OFF` | Build the test program `twa-test`. |
| `TALCITE_TESTS` | `OFF` | Also build talcite's tests. |
| `TWA_CONTACT` | empty | A contact address for the User-Agent sent to the metadata services. |

The build copies `lang/`, `skins/` and `images/` next to the program, so it runs from the build
directory. `cmake --install` puts `twa` and `twad` in `bin/`, the data in `share/twa/` and the
licenses in `share/doc/twa/`. On Windows, `CMakePresets.json` has presets for Visual Studio
(`x64-debug`, `x64-release`, `x86-debug`, `x86-release`).

`twa-test` takes `--list`, `--file <file>` and `--only <name>`, and ends with `Passed N of M.`

## Checking a change

`scripts/verify.py` builds twa and talcite with their tests and runs both, plainly and under
sanitizers, on Windows (MSVC, found by itself, no Developer Command Prompt needed), Linux and
macOS. Started from a Developer Command Prompt, it uses that console's compiler instead, which is
the 32-bit one in the default prompt; the x64 Native Tools prompt or a plain console builds
64-bit. It needs Python 3.8+ (standard library only), CMake 3.21+ and a compiler; Ninja is used
when it is there.

```sh
python scripts/verify.py
python scripts/verify.py --configs=asan --tests=twa
```

The configurations are `release`, `asan` (AddressSanitizer, plus UndefinedBehaviorSanitizer on
GCC and Clang) and `tsan` (ThreadSanitizer, not on Windows); by default every one the host can
build. Options: `--configs=`, `--steps=configure,build,test`, `--tests=twa,talcite`, `--out=<dir>`
(default `out/verify`), `--logs=<dir>`, `--jobs=<n>`, `--timeout=<minutes>`, `--fresh`. Each run
writes `summary.txt` and the whole output of every step into a folder of its own, under `--logs`,
the folder the `TWA_VERIFY_LOGS` environment variable names, or `out/verify/logs`; the exit code
is 0 only when every test passed and no sanitizer reported anything.

`scripts/bench.py --build <dir>` measures the start, frames, cursor movement and a folder of
20 000 files (test/benching.cpp) and compares them with a saved baseline (`--save` keeps one, by
default in `out/bench/`). Under valgrind it counts instructions, which repeat closely; elsewhere it
compares median times.

`scripts/skins.py` converts the skins in `skins/` (and the built-in `mono`) into the style sheets
of tal in `skins/next/`, and talcite's built-in roles into tal's built-in sheet
(`tal/src/built.inc`). Run it after changing a skin; the trials in test/reskinning.cpp check that
every converted skin gives what the old one gives.

## Release builds

`scripts/build.cmake` builds release packages for every system from one host, without virtual
machines where possible:

```sh
cmake -P scripts/build.cmake list
cmake -P scripts/build.cmake linux-x86_64 windows-x86_64 --out=out/release
```

| Target | Packages |
|---|---|
| `windows-x86_64`, `windows-aarch64` (Windows 10 and 11) | zip, NSIS installer |
| `windows7-x86_64` (Windows 7 to 8.1) | zip, NSIS installer |
| `linux-x86_64`, `linux-aarch64` (glibc 2.31 or newer) | tar.xz, deb, rpm |
| `freebsd14-*`, `freebsd15-*` (x86_64, aarch64) | tar.xz, pkg |
| `macos-universal` (macOS 11 or newer, built on a Mac) | tar.xz, dmg, pkg |

Options: `--steps=fetch,build,test,package`, `--out=<dir>`, `--jobs=<n>`, `--contact=<address>`,
`--maintainer=<name>` and `--no-tests`. The script downloads its tools (llvm-mingw, Zig, Ninja,
nfpm, NSIS and what OpenSSL needs) into the output directory and checks each against a pinned
SHA-256; nothing is installed on the system. Only CMake is required, plus Wine for running the
Windows tests on Linux. The build runs talcite's generators of texts and settings (`tal-texts`,
`tal-settings`), so the script first builds them for the host with Zig; a cross build by hand sets
`TAL_TEXTS` and `TAL_SETTINGS` to them built for the host.

## Status

This is the first public alpha, 0.1.0-alpha: expect rough edges, and keep a backup of a library
before its first tidy-up. Some menu items (Panelize, Listing format, Encoding and the FTP, Shell
and SFTP links) are not implemented yet. The macOS build has not been tested on a real Mac, and
the packages are not signed.

## License

twa is free software under the GNU General Public License, version 3 or later. Copyright © 2026
hv6erT. See [LICENSE](LICENSE) and, for the bundled libraries, the skins derived from Midnight
Commander and the metadata services, [NOTICES.md](NOTICES.md).
Co-written by Claude AI (made by Anthropic).

This product uses the TMDB API but is not endorsed or certified by TMDB.
