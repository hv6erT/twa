#!/bin/sh
# Moves talcite in external/talcite to the newest commit of a branch of talcite on GitHub, and
# records it in twa as the commit twa is built with (a commit of its own, only when it changed).
# Stops, changing nothing, when the checkout of talcite has changes of its own or twa has the pin
# changed already but not committed.
#
#   scripts/update-tal.sh [BRANCH]
#
#   BRANCH   the branch of talcite to follow (else the one .gitmodules names, else main)
#
# Needs git on the PATH and the network to reach GitHub.
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)
module=external/talcite

say() { printf '%s\n' "$*"; }
fail() { printf 'update-tal.sh: %s\n' "$*" >&2; exit 1; }

[ $# -le 1 ] || fail "give at most a branch"

cd "$here"
command -v git > /dev/null || fail "git is not installed"

branch=${1:-$(git config -f .gitmodules --get "submodule.$module.branch" || true)}
branch=${branch:-main}

git diff --cached --quiet -- "$module" || fail "the pin of $module is changed already and not committed"
git submodule update --init -- "$module"
[ -z "$(git -C "$module" status --porcelain)" ] || fail "$module has changes of its own; commit or put them away first"

before=$(git -C "$module" rev-parse HEAD)
git -C "$module" fetch origin "$branch"
git -C "$module" checkout -q --detach FETCH_HEAD
after=$(git -C "$module" rev-parse HEAD)

if [ "$before" = "$after" ]; then
  say "talcite stays at $(git -C "$module" log --oneline -1) ($branch)"
  exit 0
fi

git add -- "$module"
git commit -q -m "talcite: $(git -C "$module" rev-parse --short HEAD) of $branch" -- "$module"
say "talcite moved to $(git -C "$module" log --oneline -1) ($branch), recorded in $(git log --oneline -1)"
