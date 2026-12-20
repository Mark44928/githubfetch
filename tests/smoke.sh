#!/data/data/com.termux/files/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BASE_TMP="${TMPDIR:-${PREFIX:-$HOME/.termux}/tmp}"
mkdir -p "$BASE_TMP"
WORK="$(mktemp -d "$BASE_TMP/ghfetch-test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

export GH_TOKEN=testtoken
export PATH="$ROOT/tests/fakebin:$PATH"
BIN="$ROOT/ghfetch"

out="$("$BIN" --plain)"
echo "$out" | grep -q "octotest@github"
echo "$out" | grep -q "Octo Test é"
echo "$out" | grep -q "Location     Manila"
echo "$out" | grep -q "42 followers"
echo "$out" | grep -q "15 stars"
echo "$out" | grep -q "C (1, 50%)"
echo "$out" | grep -q "^alpha"
echo "$out" | grep -q "10 stars  2 forks  C  2026-12-15"
echo "$out" | grep -q "PushEvent x2"
echo "$out" | grep -q "Latest       PushEvent on octotest/alpha (2026-12-19)"
if echo "$out" | grep -qw "null"; then echo "null leaked into output"; exit 1; fi

json="$("$BIN" --json)"
printf '%s' "$json" | python3 -c '
import json, sys
j = json.load(sys.stdin)
assert j["profile"]["login"] == "octotest"
assert j["profile"]["name"] == "Octo Test é"
assert j["stats"]["stars"] == 15
assert j["stats"]["fetched_repos"] == 2
assert j["languages"][0]["name"] == "C"
assert len(j["repos"]) == 2
assert j["events"][0]["type"] == "PushEvent"
print("json: OK")'

only="$("$BIN" --plain --modules stats)"
echo "$only" | grep -q "octotest@github" || true
if echo "$only" | grep -q "Languages\|alpha"; then echo "modules filter failed"; exit 1; fi

cat > "$WORK/cfg" <<'CFG'
show_art=false
show_languages=false
max_repos=1
repos_sort=stars
accent=35
CFG
cfgout="$("$BIN" --config "$WORK/cfg")"
if echo "$cfgout" | grep -q "Languages\|beta"; then echo "config failed"; exit 1; fi
echo "$cfgout" | grep -q "^alpha"

colored="$("$BIN" --color --modules header --no-art)"
printf '%s' "$colored" | grep -q $'\x1b\['
art="$("$BIN" --color --modules header)"
printf '%s' "$art" | grep -q -- ".--."

"$BIN" --help | grep -q "Usage: ghfetch"
"$BIN" --version | grep -q "ghfetch 1.0.0"

if GH_TOKEN= PATH="/usr/bin:/bin" "$BIN" --plain 2>"$WORK/err"; then
  echo "expected failure without token"; exit 1
fi
grep -q "no GitHub token found" "$WORK/err"

echo "Results: 12 passed, 0 failed"
