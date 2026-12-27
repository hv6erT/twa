# twa — Twilight Archivist

[Polski](README.pl.md) · [Guide](docs/GUIDE.md)

A file manager for the terminal that keeps libraries of films and music in order, written on
[tal](https://github.com/hv6erT/talcite). The screen is yours to divide: panes on any side, cards
(tabs) in every pane, and a folder, a preview or a card of an item opened where you want it.

## What it does

- **Files.** Panes and cards, folders in columns, marks, filters (masks and regular
  expressions), the preview of texts, images and PDF, the properties of an entry. Copying,
  moving, the trash and deleting for good go through a queue of operations (F7), which can be
  paused, stopped and reordered, the bar of the one under way at the foot of the screen; a name met
  twice asks what to do. Every change goes to the journal (Alt+Z), and Ctrl+Z and Ctrl+Y take it
  back and do it again.
- **Network.** Shares of Windows and Samba in "This computer", reached with the login the system
  keeps or one asked for in a window; a share that stops answering is said, not waited for.
- **Libraries of films.** A folder founded as a library (Alt+B) says of every film and series
  whether it is in place, to be moved, to be decided or not recognized, from the names on the
  disk, the NFO files and, when asked, the sources (TMDB, Wikidata, TVmaze, AniList, IMDb),
  also by a link to its page (TMDB, IMDb, Filmweb, Letterboxd…). The review
  (Alt+U) shows what stands out of the rules, puts it right through the queue and takes it back
  whole. Films pasted into a library come in under their right names, compared with what is
  there. The card of an item (Alt+I), the history of a library (Alt+L), its trash, the prints of
  films (twins, files moved outside twa).
- **Libraries of music.** Albums recognized by their tags, MusicBrainz, the log of the rip,
  AcoustID (with fpcalc) and the Cover Art Archive, weighed album by album and edition by
  edition, tidied file by file; the card of an album writes the tags.
- **Libraries of books.** Audiobooks and e-books in the layout of Audiobookshelf, Jellyfin, Plex or
  Kavita: the narrator, the series and the year from the tags, the names and the catalogue of the
  National Library of Poland, the cover and the description beside the book, the tags of the
  recordings and the metadata in EPUB files corrected on demand.
- **Libraries of comics.** Volumes, issues and manga in the layout Kavita and Komga read, named by
  `ComicInfo.xml` or by their files, with the volumes a series misses shown in its folder; titles
  and numbers from the National Library of Poland, AniList (manga) and Comic Vine (with a key); on
  demand the description written into the file and CBR, CB7 or CBT turned into CBZ.
- **Large folders.** A folder comes in portions; a library of ten thousand films is recognized in
  seconds and, opened again, reads only what changed.
- English and Polish, skins, keys of your own, the layout kept between runs.

## Getting it

The packages of a release (on the page of the releases) are:

- `twa-<version>-windows-x86_64-setup.exe`: an installer for one person, without the rights of an
  administrator (into `%LOCALAPPDATA%\Programs\twa`, with an entry in Start and its uninstaller);
- `twa-<version>-windows-x86_64.zip`: the same files to unpack anywhere;
- `twa-<version>-linux-x86_64.tar.gz`: `bin`, `share` and the documents, to unpack into `~/.local`
  or `/usr/local`;
- `twa-<version>-x86_64.AppImage`: one file to run on Linux (it uses the OpenSSL 3 and libarchive of the system);
- `SHA256SUMS`: `sha256sum -c SHA256SUMS` checks them.

The packages of Linux need of the system its C library (glibc 2.38 or later), OpenSSL 3 and
libarchive 3.4 or later, as Ubuntu 24.04, Debian 13 and Fedora 39 and later have them; the C++
library goes inside.

twa runs in a terminal (Windows Terminal or the console on Windows, a terminal of your choice
elsewhere): start it with `twa`. It opens where it was left, or in the folder the options name.

## Security

- twa keeps no passwords. Those of shares and the key of TMDB go to the store of the system
  (Credential Manager, Keychain, Secret Service), or are not kept at all.
- What would weaken that (digests of its own, a file of secrets, logins remembered by Windows)
  exists in tal only behind switches that are off; a release is refused with any of them on.
- twa changes nothing in a library without a plan you see first, and every plan can be undone.

## Building

twa builds with CMake 3.25 or later, Ninja and a C++20 compiler (MSVC 2022, GCC 14, Clang 17; tal refuses GCC 13, which miscompiles its coroutines). talcite
and talcite-adapters come as git submodules (`external/talcite`, `external/talcite-adapters`),
pinned to the commits twa was tried with. Archives come through libarchive 3.4 or later: on Linux
its development files (`libarchive-dev`, `libarchive-devel`); on Windows through vcpkg, which builds
it from `vcpkg.json` into the program on the first build:

```
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
setx VCPKG_ROOT C:\vcpkg                               # then open a new prompt
```

The script, and CMake itself when nothing gives a toolchain (Visual Studio opening the folder and
configuring from `CMakePresets.json`, or `cmake --preset x64-debug`), then takes vcpkg's toolchain
from `VCPKG_ROOT`, or else from the vcpkg on the PATH, with the static triplet
(`x64-windows-static`, or `x64-mingw-static` for MinGW-w64). Without libarchive, `define
TWA_LIBARCHIVE=OFF` builds a twa that reads only zip, tar and tar.gz; a build for Windows from Linux
is always such. `vcpkg.json` pins the ports to vcpkg 2026.10.16 (`builtin-baseline`), which the
vcpkg of Visual Studio requires; a clone of vcpkg older than that needs a `git pull` first.

```
git clone --recursive https://github.com/hv6erT/twa
cd twa
cmake -P scripts/build.cmake tests                   # build and run the trials
cmake -P scripts/build.cmake package pdfium          # the tarball, or on Windows the zip and installer
cmake -P scripts/build.cmake windows package pdfium  # Windows from Linux: zip and installer
```

The same script runs on Linux and on Windows (there in the x64 Native Tools prompt of VS 2022 for
MSVC, or with MinGW-w64 on the PATH); `cmake -P scripts/build.cmake help` says every word. It
chooses a preset of `CMakePresets.json`, which IDEs (Visual Studio, VS Code, CLion) offer too, and
`cmake --workflow --preset linux-check` (or `x64-check`, `mingw-check`) builds and tries without the
script. PDFium comes only with the word `pdfium`. The installer needs
makensis (NSIS 3), the AppImage appimagetool and the runtime of AppImage (`runtime-x86_64` of
AppImage/type2-runtime), given to the script (`appimage TOOL RUNTIME`) so that nothing is fetched
while it builds. The version
twa says is the project's on its tag (`1.0.0` on `v1.0.0`), else with the commit it was built from
(`1.0.0+1f1d6dc`). [docs/RELEASE.md](docs/RELEASE.md) is the list of what a release goes through.

Two switches help find a frozen window. `-DTAL_LOOP_GUARD=ON` stops the program when a blocking call
of tal runs on the thread of its loop; the trials are built with it. `-DTWA_STALL_DUMP=ON` makes twa
write the stacks of its threads to `stalls.txt` beside its settings when the loop is silent for 5 s.
Both are off by default.

## Licence

twa: the GNU General Public License, version 3 or later (`LICENSE`). tal, PDFium and what PDFium
holds come with their own licences (`licences/`), shown whole under Help → About.

Data of films: TMDB (this product uses the TMDB API but is not endorsed or certified by TMDB),
Wikidata (CC0), TVmaze (CC BY-SA 4.0), AniList, IMDb (Information courtesy of IMDb
(https://www.imdb.com). Used with permission.). Data of music: MusicBrainz (CC0), AcoustID, the
Cover Art Archive. Data of books: the National Library of Poland (CC0), Open Library. Data of
comics: the National Library of Poland (CC0), AniList, Comic Vine.

Co-written by Claude AI (made by Anthropic).
