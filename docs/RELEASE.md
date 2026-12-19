# Making a release

What a release of twa goes through, in order. Each step is done on the commit that becomes the
release, with nothing changed beside it.

## 1. The gate

- tal: `tal-test` whole; `tasking.cpp`, `spooling.cpp` and `filing.cpp` under ThreadSanitizer.
- twa: the four programs of trials whole (`twa-test-core`, `-ui`, `-films`, `-music`), under
  AddressSanitizer and under ThreadSanitizer; twenty runs in a row without a failure.
- The mutants of the changes since the last release, every survivor either killed by a trial or
  shown to be equivalent.
- The `twa-test-*.exe` on Windows itself, from the sources.
- The comments within 100 columns; the names in backticks those of the code.

## 2. The version

- `project(twa VERSION x.y.z)` in `CMakeLists.txt` is the version of the release.
- The tree is clean: `git status` says nothing.

## 3. The packages

The tools besides the compilers, each checked by its SHA-256 before use:

| Tool | Where from | SHA-256 |
|---|---|---|
| appimagetool 1.9.0 | github.com/AppImage/appimagetool, `appimagetool-x86_64.AppImage` | `46fdd785094c7f6e545b61afcfb0f3d98d8eab243f644b4b17698c01d06083d1` |
| the runtime of AppImage | github.com/AppImage/type2-runtime, `continuous/runtime-x86_64` (fetched 29.11.2026) | `617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46` |
| NSIS 3 (makensis) | the packages of the system (`nsis`) | |
| desktop-file-validate | the packages of the system (`desktop-file-utils`), which appimagetool runs | |

From a clean checkout (`git clone --recursive`), on Linux:

```
cmake -P scripts/build.cmake package pdfium appimage <appimagetool> <runtime-x86_64>
cmake -P scripts/build.cmake windows package pdfium
```

- Both refuse to build with a switch of tal that weakens security (`TAL_OWN_SUMS`,
  `TAL_WEAK_SUMS`, `TAL_OWN_CURVE`, `TAL_REMEMBER_LOGINS`, `TAL_SECRETS_FILE`); none is turned on.
- `dist/` holds the tarball, the AppImage, the zip, the installer and `SHA256SUMS`;
  `scripts/check-release.sh dist` checks what each holds, the sums, the refusal of every switch
  of step 3 and the version on the tag and off it.
- Off the tag the packages are named `x.y.z+<commit>`; on the tag (step 5) build them again, and
  they are named `x.y.z`.

## 4. On clean systems

- Windows: the installer for one person (no administrator asked), twa from Start, About with the
  version and the licences, a library founded and tidied, the uninstaller from "Apps" leaving the
  settings. The zip unpacked elsewhere runs the same.
- Linux: the tarball unpacked into `~/.local`, the AppImage run; twa, the preview of a PDF, a share
  of the network.
- `twa-measure <a folder of a library>` on the share of the release: no slower than the release
  before.

## 5. Tag and publish

- `git tag -s vx.y.z` on the commit, the packages built again on the tag (step 3), and published
  with the notes of the release and `SHA256SUMS`. This step is the owner's.
