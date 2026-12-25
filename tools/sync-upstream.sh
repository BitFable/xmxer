#!/bin/sh
# Brings in what xess-xmx-linux changed since the commit in ./UPSTREAM. See docs/SYNCING.md.
# usage: tools/sync-upstream.sh [branch, tag or commit; default main]
set -eu
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"
url=${UPSTREAM_URL:-https://github.com/HHHHanasak1/xess-xmx-linux.git}
base=$(cat UPSTREAM)

if [ -n "$(git status --porcelain)" ]; then
   echo "Commit or stash your changes first." >&2
   exit 1
fi
git fetch -q --no-tags "$url" "${1:-main}"
new=$(git rev-parse FETCH_HEAD)
if [ "$base" = "$new" ]; then
   echo "Already up to date."
   exit 0
fi

echo "Upstream commits since the last sync:"
git log --oneline --no-merges "$base..$new"

# the files we carry, plus new source files; the rest of upstream (their driver, installer, hook) is left out
take="" skipped=""
for f in $(git diff --no-renames --name-only "$base" "$new" -- common controllib layer shim tools); do
   if git ls-files --error-unmatch "$f" >/dev/null 2>&1; then
      take="$take $f"
      continue
   fi
   case "$(git diff --no-renames --name-status "$base" "$new" -- "$f" | cut -c1):$f" in
      A:layer/src/* | A:shim/src/* | A:common/*) take="$take $f" ;;
      *) skipped="$skipped $f" ;;
   esac
done
[ -z "$skipped" ] || { echo; echo "Not carried by xmxer, skipped:"; printf '  %s\n' $skipped; }

failed=0
if [ -n "$take" ]; then
   echo
   echo "Applying:"
   printf '  %s\n' $take
   # shellcheck disable=SC2086
   git diff --binary --no-renames "$base" "$new" -- $take | git apply --3way || failed=1
   if [ "$failed" = 1 ] && [ -z "$(git status --porcelain)" ]; then
      echo "Nothing could be applied. UPSTREAM is unchanged." >&2
      exit 1
   fi
fi
echo "$new" > UPSTREAM
git add UPSTREAM

echo
if [ "$failed" = 1 ]; then
   echo "There are conflicts. Fix the files that 'git status' lists, 'git add' them, then test and commit."
   exit 1
fi
echo "Done. Test with 'make test test-layer', then: git commit -m 'sync: xess-xmx-linux $(echo "$new" | cut -c1-9)'"
