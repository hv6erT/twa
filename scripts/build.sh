#!/bin/sh
# Builds twa on Linux (or for Windows from Linux, with MinGW-w64): configures with CMake, builds
# the program (and its trials), runs the trials and makes a package, as the options ask.
#
#   scripts/build.sh [options]
#
#   --debug          a build for debugging (else a release, optimized and stripped in the package)
#   --windows        twa.exe for 64-bit Windows, with cmake/mingw-w64.cmake
#   --tests          builds twa-test as well and runs it from the sources (not with --windows)
#   --package        makes the packages of a release in dist/ (refusing the switches of tal that
#                    weaken security): a tarball, or a zip and, with makensis, an installer for
#                    Windows; SHA256SUMS beside them
#   --appimage TOOL RUNTIME
#                    with --package on Linux, the AppImage too, made by appimagetool at TOOL with
#                    the runtime of AppImage at RUNTIME (runtime-x86_64 of AppImage/type2-runtime)
#   --strict         the warnings of twa's own code as errors (TWA_WERROR)
#   --pdfium [FILE]  PDF previews through PDFium (tal-render-pdfium beside twa): fetched by CMake,
#                    or from the archive FILE (pdfium-<system>.tgz of bblanchon/pdfium-binaries)
#   --tal DIR        another checkout of talcite than external/talcite
#   --version TEXT   the version twa says, in place of the project's with the commit of git
#   --jobs N         how many compilers at once (else as many as there are processors)
#   --build DIR      where to build (else build/<system>-<type>)
#   --help           this text
#
# Needs CMake 3.21 or later, a C++20 compiler (GCC 14, Clang 17) and, when it is there, Ninja. tal
# refuses GCC 13, which miscompiles its coroutines: where CXX is not set and the system's c++ is an
# older GCC, a g++-14 (or newer) beside it is taken. For Windows the generators of tal (tal-texts,
# tal-settings) are built for this system first, with MinGW-w64 of GCC 14 or newer.
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)
type=Release
windows=0
tests=0
package=0
strict=OFF
pdfium=0
archive=
tal=
version=
appimage=
runtime=
jobs=
build=

say() { printf '%s\n' "$*"; }
fail() { printf 'build.sh: %s\n' "$*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --debug) type=Debug ;;
    --windows) windows=1 ;;
    --tests) tests=1 ;;
    --package) package=1 ;;
    --strict) strict=ON ;;
    --pdfium)
      pdfium=1
      if [ $# -ge 2 ] && [ -f "$2" ]; then archive=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift; fi ;;
    --tal) [ $# -ge 2 ] || fail "--tal wants a folder"; tal=$2; shift ;;
    --version) [ $# -ge 2 ] || fail "--version wants a text"; version=$2; shift ;;
    --appimage)
      [ $# -ge 3 ] && [ -x "$2" ] && [ -f "$3" ] || fail "--appimage wants the paths of appimagetool and of the runtime"
      appimage=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
      runtime=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
      shift 2 ;;
    --jobs) [ $# -ge 2 ] || fail "--jobs wants a number"; jobs=$2; shift ;;
    --build) [ $# -ge 2 ] || fail "--build wants a folder"; build=$2; shift ;;
    --help|-h) sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) fail "unknown option $1 (--help says them)" ;;
  esac
  shift
done

command -v cmake > /dev/null || fail "CMake is not installed"

if [ "$windows" = 1 ]; then
  command -v x86_64-w64-mingw32-g++ > /dev/null || fail "MinGW-w64 of GCC 14 or newer is not installed"
  [ "$tests" = 0 ] || fail "--tests runs the trials here; build them for Windows with --windows alone and run twa-test.exe there"
  system=windows
else
  system=$(uname -s | tr '[:upper:]' '[:lower:]')
fi

lowered=$(printf '%s' "$type" | tr '[:upper:]' '[:lower:]')
[ -n "$build" ] || build="$here/build/$system-$lowered"
[ -n "$jobs" ] || jobs=$(getconf _NPROCESSORS_ONLN 2> /dev/null || echo 2)

if [ -z "$tal" ] && [ ! -f "$here/external/talcite/CMakeLists.txt" ]; then
  if command -v git > /dev/null && [ -d "$here/.git" ]; then
    say "talcite: git submodule update --init"
    (cd "$here" && git submodule update --init)
  else
    fail "no talcite in external/talcite; give one with --tal"
  fi
fi

talcite="$here/external/talcite"
[ -z "$tal" ] || talcite=$(cd "$tal" && pwd)

generator=
if command -v ninja > /dev/null; then generator="-G Ninja"; fi

# The system's c++ when it is a GCC tal takes, else the newest g++-N beside it (N from 14 on).
if [ -z "${CXX:-}" ] && command -v c++ > /dev/null && c++ --version 2> /dev/null | grep -q "Free Software Foundation"; then
  major=$(c++ -dumpversion | cut -d. -f1)

  if [ "$major" -lt 14 ]; then
    for one in 16 15 14; do
      if command -v "g++-$one" > /dev/null; then
        CXX="g++-$one"
        export CXX
        say "compiler: $CXX (the system's c++ is GCC $major, which tal refuses)"
        break
      fi
    done
  fi
fi

if [ "$windows" = 1 ]; then
  host="$build-host"
  say "configure: $host (the generators of tal for this system)"
  # shellcheck disable=SC2086
  cmake -S "$talcite" -B "$host" $generator -DCMAKE_BUILD_TYPE=Release -DTALCITE_TESTS=OFF -DTALCITE_DEMOS=OFF > /dev/null
  cmake --build "$host" --target tal-texts tal-settings --parallel "$jobs"
fi

set -- -S "$here" -B "$build" -DCMAKE_BUILD_TYPE="$type" -DTWA_WERROR="$strict"

if [ -n "$generator" ]; then set -- "$@" -G Ninja; fi
if [ "$windows" = 1 ]; then set -- "$@" -DCMAKE_TOOLCHAIN_FILE="$here/cmake/mingw-w64.cmake" -DTAL_TEXTS="$host/bin/tal-texts" -DTAL_SETTINGS="$host/bin/tal-settings"; fi
if [ "$pdfium" = 1 ]; then set -- "$@" -DTAL_PDFIUM=ON; fi
if [ -n "$archive" ]; then set -- "$@" -DTAL_PDFIUM_ARCHIVE="$archive"; fi
if [ "$tests" = 1 ]; then set -- "$@" -DTWA_TESTS=ON; else set -- "$@" -DTWA_TESTS=OFF; fi
if [ -n "$tal" ]; then set -- "$@" -DTWA_TAL="$talcite"; fi
if [ -n "$version" ]; then set -- "$@" -DTWA_VERSION_TEXT="$version"; fi
if [ "$package" = 1 ] && [ "$type" = Release ]; then set -- "$@" -DTWA_RELEASE=ON; else set -- "$@" -DTWA_RELEASE=OFF; fi

say "configure: $build ($type, $system)"
cmake "$@"

targets=twa
if [ "$tests" = 1 ]; then targets="$targets twa-test"; fi
if [ "$pdfium" = 1 ]; then targets="$targets tal-render-pdfium"; fi

for one in $targets; do
  say "build: $one"
  cmake --build "$build" --target "$one" --parallel "$jobs"
done

if [ "$tests" = 1 ]; then
  say "trials: twa-test"
  (cd "$here" && "$build/twa-test")
fi

if [ "$package" = 1 ]; then
  mkdir -p "$here/dist"
  say "package: dist/"
  (cd "$build" && cpack -C "$type" -B "$here/dist" > /dev/null)
  rm -rf "$here/dist/_CPack_Packages"
  set -- -DBUILD="$build" -DDIST="$here/dist" -DSOURCE="$here"
  if [ -n "$appimage" ]; then set -- "$@" -DAPPIMAGETOOL="$appimage" -DAPPIMAGERUNTIME="$runtime"; fi
  cmake "$@" -P "$here/cmake/package.cmake"
  ls -1 "$here/dist"
fi

program="$build/twa"
[ "$windows" = 1 ] && program="$build/twa.exe"
say "done: $program"
