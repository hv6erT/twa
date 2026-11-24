# twa — Twilight Archivist

A file manager for the terminal, written anew on [tal](https://github.com/hv6erT/talcite). The
screen is yours to divide: split any pane to any side, keep tabs in every pane, and open a folder,
a file or its preview where you want it, not in "the other panel".

This is version 0.2 in the making; 0.1.0-alpha, the first twa, stays on `main` until this one
takes its place.

## What works now (T1)

- Panes split to the left, right, up or down, as many as fit; the borders between them dragged with
  the mouse. Every pane has tabs; a pane goes with its last tab.
- A folder in a tab: its entries in columns (name, size, date), folders first, sorted by a click on a
  column's title; marks by keys and clicks; the way back and forward; a slow folder read with a
  spinner and a button to stop it; the folder read again when it changes on disk.
- Every command in the palette (Ctrl+P), found by a few of its letters.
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
| Ctrl+Q | quit |

The mouse does the same: a click makes a pane active, Ctrl and Shift with a click mark, a double
click opens, the middle button on a tab's name closes it, a pane's edge drags.

## Building

twa builds with CMake 3.21 or later and a C++20 compiler (MSVC 2022, GCC 13, Clang 17), next to
a checkout of talcite:

```
git clone https://github.com/hv6erT/talcite
git clone https://github.com/hv6erT/twa
cmake -S twa -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target twa
```

`TWA_TAL` gives another place of talcite. `twa-test` runs the trials; `TWA_FUZZ` builds the fuzzer
of layouts with Clang.

## License

GNU General Public License, version 3 or later (see `LICENSE`).

Co-written by Claude AI (made by Anthropic).
