# TODO

What is still to do in twa, before it slips the mind. What is done leaves the list (the trace stays
in the history).

## Before 1.0

- Which keys the terminals let through (`twa-keys` in Windows Terminal and the Windows console):
  Ctrl+C/X/V for the clipboard of files, Ctrl+Shift; the keys twa starts with follow what they let
  through.
- The release run on clean systems (docs/RELEASE.md, step 4).

## After 1.0

- Help → Guide in twa itself (now in docs/GUIDE.md and docs/PRZEWODNIK.md).
- The AppImage with its own OpenSSL, so that it runs where the system has none of version 3.
- On a share, `remove` into the trash refuses a file otherwise than a folder and `trash()` (the
  file stays): why, from `tal-test --file filing.cpp` with `TAL_SHARE`.
- Whether `Files::move` takes a `Progress` (tal); Ctrl+V, which Windows Terminal turns into a
  paste (the paste of the terminal outside the fields, after the probe of the keys).
- The main menu opened by a lone Alt, which needs a key of a lone modifier in tal (and a terminal
  that tells it).
- The rest of the split of the screen: its constructor (the hooks of the workspace and of the
  journal, some 300 lines) and `commanded` in parts of their own; the windows of places
  (`destined`, `aimed`, `browsing`, `going`) and the popups (`delivered`, `contexted`, `carded`)
  are still the screen's.
