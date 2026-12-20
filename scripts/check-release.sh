#!/bin/sh
# Checks a release before it goes out: the packages in DIST hold what they must and agree with
# SHA256SUMS, the programs of Linux needing no C++ library of the system; a build of a release
# refuses the switches of tal that weaken security; the version is the project's alone on its tag
# and carries the commit off it. Says every check and fails at the first that does not hold.
#
#   scripts/check-release.sh [--tal DIR] DIST
#
#   --tal DIR   another checkout of talcite than external/talcite
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)
tal="$here/external/talcite"

say() { printf '%s\n' "$*"; }
fail() { printf 'check-release.sh: %s\n' "$*" >&2; exit 1; }

while [ $# -gt 1 ]; do
  case "$1" in
    --tal) tal=$(cd "$2" && pwd); shift 2 ;;
    *) fail "unknown option $1" ;;
  esac
done

[ $# -eq 1 ] || fail "give the folder of the packages"
dist=$(cd "$1" && pwd)
version=$(sed -n 's/^project(twa VERSION \([0-9.]*\) .*/\1/p' "$here/CMakeLists.txt")
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

# Whether the listing of the archive $1 holds every path of $2..., as the end of an entry.
holds() {
  archive=$1
  shift
  cmake -E tar tf "$archive" > "$scratch/listing"

  for wanted in "$@"; do
    grep -q "/$wanted\$" "$scratch/listing" || fail "$(basename "$archive") lacks $wanted"
  done
}

say "sums: SHA256SUMS"
(cd "$dist" && sha256sum -c --quiet SHA256SUMS) || fail "the sums do not agree"

documents="LICENSE README.md README.pl.md GUIDE.md PRZEWODNIK.md licences/tal.txt licences/pdfium.txt"

for tarball in "$dist"/twa-*-linux-*.tar.gz; do
  [ -f "$tarball" ] || continue
  say "contents: $(basename "$tarball")"
  # shellcheck disable=SC2086
  holds "$tarball" bin/twa bin/tal-render-pdfium bin/tal-elevated bin/libpdfium.so share/applications/twa.desktop \
    share/icons/hicolor/256x256/apps/twa.png share/icons/hicolor/scalable/apps/twa.svg \
    $(for one in $documents; do printf 'share/doc/twa/%s ' "$one"; done)
  if command -v objdump > /dev/null; then
    mkdir -p "$scratch/linux"
    tar -xzf "$tarball" -C "$scratch/linux"
    for program in "$scratch"/linux/*/bin/twa "$scratch"/linux/*/bin/tal-render-pdfium "$scratch"/linux/*/bin/tal-elevated; do
      ! objdump -p "$program" | grep -q "NEEDED.*libstdc++" || fail "$(basename "$program") needs the libstdc++ of the system"
    done
  fi
done

for zip in "$dist"/twa-*-windows-*.zip; do
  [ -f "$zip" ] || continue
  say "contents: $(basename "$zip")"
  # shellcheck disable=SC2086
  holds "$zip" twa.exe tal-render-pdfium.exe tal-elevated.exe twa.ico $documents
  setup="${zip%.zip}-setup.exe"
  [ -f "$setup" ] || fail "no installer beside $(basename "$zip")"
  grep -q "$(basename "$setup")" "$dist/SHA256SUMS" || fail "SHA256SUMS lacks $(basename "$setup")"
done

for image in "$dist"/twa-*.AppImage; do
  [ -f "$image" ] || continue
  say "contents: $(basename "$image")"
  [ -x "$image" ] || fail "$(basename "$image") cannot be run"
done

say "security: a release refuses what weakens it"
for unsafe in TAL_OWN_SUMS TAL_WEAK_SUMS TAL_OWN_CURVE TAL_REMEMBER_LOGINS TAL_SECRETS_FILE; do
  if cmake -S "$here" -B "$scratch/unsafe" -DTWA_TAL="$tal" -DTWA_TESTS=OFF -DTWA_RELEASE=ON -D$unsafe=ON > "$scratch/said" 2>&1; then
    fail "a release was configured with $unsafe"
  fi
  grep -q "$unsafe" "$scratch/said" || fail "the refusal of $unsafe does not name it"
  rm -rf "$scratch/unsafe"
done

if cmake -S "$here" -B "$scratch/unsafe" -DTWA_TAL="$tal" -DTWA_TESTS=OFF -DTWA_RELEASE=ON -DCMAKE_CXX_FLAGS=-DTAL_SECRETS_FILE > /dev/null 2>&1; then
  fail "a release was configured with -DTAL_SECRETS_FILE among the flags"
fi
rm -rf "$scratch/unsafe"

say "version: $version on its tag, with the commit off it"
command -v git > /dev/null || fail "git is not installed"
mkdir "$scratch/tree"
(cd "$here" && tar --exclude=./build --exclude=./dist --exclude=./external --exclude=./.git -cf - .) | (cd "$scratch/tree" && tar -xf -)
(
  cd "$scratch/tree"
  git init -q
  git -c user.name=check -c user.email=check@localhost add -A
  git -c user.name=check -c user.email=check@localhost commit -q -m release
  git tag "v$version"
)
cmake -S "$scratch/tree" -B "$scratch/tagged" -DTWA_TAL="$tal" -DTWA_TESTS=OFF > /dev/null
[ "$(cat "$scratch/tagged/version.txt")" = "$version" ] || fail "on its tag the version is $(cat "$scratch/tagged/version.txt")"
printf '\n' >> "$scratch/tree/TODO.md"
cmake "$scratch/tagged" > /dev/null
case "$(cat "$scratch/tagged/version.txt")" in
  "$version"+*-dirty) ;;
  *) fail "with a change the version is $(cat "$scratch/tagged/version.txt")" ;;
esac

say "release: every check holds"
