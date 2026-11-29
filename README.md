# twa — Twilight Archivist

A file manager for the terminal, written anew on [tal](https://github.com/hv6erT/talcite). The
screen is yours to divide: split any pane to any side, keep tabs in every pane, and open a folder,
a file or its preview where you want it, not in "the other panel".

This is version 0.2 in the making; 0.1.0-alpha, the first twa, stays on `main` until this one
takes its place.

## What works now

- Panes split to the left, right, up or down, as many as fit; the borders between them dragged with
  the mouse. Every pane has tabs; a pane goes with its last tab.
- A folder in a tab: its entries in columns (name, size, date), folders first, sorted by a click on a
  column's title; marks by keys and clicks; the way back and forward; a slow folder read with a
  spinner and a button to stop it; the folder read again when it changes on disk.
- Every command in the palette (Ctrl+P), found by a few of its letters.
- "Open in…" a folder or a file here, in a new tab, in another pane or in a new pane on any side;
  a preview of texts and images and the Info of an entry, which follow the cursor of a folder; the
  menu of the right button; the history of a tab in a menu.
- Tabs carried with the mouse to another pane or to a pane's edge (a new pane there); entries
  carried to a pane's edge or names open there.
- Copying and moving (to a folder chosen in a short window, or by carrying entries to the middle
  of a folder), the trash, deleting for good, renaming and new folders. The operations wait in a
  queue, one at a time on a volume and side by side on different ones; a name met twice asks
  (replace, keep both, merge two folders, skip) in a short window, and the answer may hold for the
  rest. The queue has a view of its own and a line at the foot of the screen; quitting while
  operations go on asks first.
- The layout (panes, tabs, folders, the active pane) kept when twa ends and brought back the next
  time.
- English and Polish, after the language of the system.

## Keys

| Keys | Command |
|---|---|
| Ctrl+P | the palette of commands |
| Tab, Shift+Tab | the next and the previous pane |
| Alt+1 … Alt+9 | the pane of that number |
| Alt+D, then an arrow | split the pane to that side |
| Ctrl+T, Ctrl+W | a new tab, close the tab |
| Ctrl+PgDn, Ctrl+PgUp | the next and the previous tab |
| Enter, Backspace | into a folder, up a folder |
| Alt+Left, Alt+Right | back and forward |
| letters | the cursor to a name starting with them |
| Space, Shift+Up, Shift+Down, Ctrl+A | mark |
| Ctrl+R | read the folder again |
| Alt+O | open in… |
| Alt+V, Alt+I | a preview, the Info, following the folder |
| Alt+H | the history of the tab |
| Alt+C, Alt+M | copy to…, move to… |
| Del, Shift+Del | into the trash, delete for good |
| F2, Ctrl+N | rename, a new folder |
| Alt+J | the operations |
| Ctrl+Q | quit |

The mouse does the same: a click makes a pane active, Ctrl and Shift with a click mark, a double
click opens, the right button opens the menu of an entry, the middle button on a tab's name closes
it, a pane's edge drags, and tabs and entries are carried to other panes.

## Building

twa builds with CMake 3.21 or later and a C++20 compiler (MSVC 2022, GCC 13, Clang 17). talcite
comes with it as a git submodule (`external/talcite`), pinned to the commit twa was tried with.
The scripts in `scripts/` do the whole of it:

```
git clone --recursive https://github.com/hv6erT/twa
cd twa
scripts/build.sh --tests --package          # Linux: build, run the trials, dist/twa-….tar.gz
scripts/build.sh --windows --package        # twa.exe for Windows from Linux (MinGW-w64)
scripts\build.cmd tests package             # Windows: MSVC or MinGW-w64, dist\twa-….zip
```

`scripts/build.sh --help` and `scripts\build.cmd help` say every option: a debug build, the
warnings as errors, another checkout of talcite, the version twa says. Without the scripts:

```
cmake -S twa -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target twa
```

A clone made without `--recursive` gets talcite with `git submodule update --init` (the scripts do
it themselves). `TWA_TAL` gives another checkout of talcite, for working on both at once.
`twa-test` runs the trials from the folder of the sources; `TWA_FUZZ` builds the fuzzer of layouts
with Clang. The version twa says is the project's with the commit of git it was built from
(`0.2.0+1f1d6dc`), or `TWA_VERSION_TEXT`.

## License

GNU General Public License, version 3 or later (see `LICENSE`).

Co-written by Claude AI (made by Anthropic).
