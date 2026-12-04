#!/usr/bin/env bash
# G42 probe: the slice wrapper cannot wait forever, and does not run the unshortened suite.
#   tools/wrapper_probe.sh [path-to-run-slice.sh]     (default: ../protekt-plan/run-slice.sh)
# The wrapper lives outside this repo; this probe extracts its stage() helper and exercises it.
set -u
W="${1:-$(cd "$(dirname "$0")/.." && pwd)/../protekt-plan/run-slice.sh}"
fail=0
bad() { printf 'FAIL: %s\n' "$1"; fail=1; }
[ -f "$W" ] || { echo "no wrapper at $W"; exit 2; }

# 1. no raw, single-process, every-replay suite run
grep -qE '^[^#]*\./build/protekt_tests' "$W" && bad "wrapper runs ./build/protekt_tests directly (no shards, no PROTEKT_SLOW_TESTS=0)"
grep -q 'CI_SLOW_SKIP_STAGES=.*tests' "$W" || bad "wrapper does not shorten the replays for its suite stage"
# 2. the pre-commit hook (ci.sh fast = a third run of build+tests) is not run again by git commit
grep -qE 'git commit .*--no-verify' "$W" || bad "git commit runs the pre-commit hook (~30 min of repeated tests)"

# 3. stage(): bounded, stdin-less, names itself
fn=$(awk '/^stage\(\) \{/{p=1} p{print} p&&/^\}/{exit}' "$W")
[ -n "$fn" ] || { bad "wrapper has no stage() helper"; exit 1; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
TL="$tmp/timing"; V="$tmp/verify"; : > "$TL"; : > "$V"
eval "$fn"
s=$(date +%s); stage hang 2 "$tmp/hang.log" sleep 120; e=$(( $(date +%s) - s ))
[ "$STAGE_RC" = 124 ] || bad "a 120 s sleep under a 2 s bound returned rc=$STAGE_RC, not 124"
[ "$e" -lt 30 ] || bad "the bound took ${e}s to trip"
grep -q 'hang: TIMED OUT after' "$TL" || bad "a tripped bound did not name its stage in the timeline"
grep -q 'WRAPPER BOUND TRIPPED: stage hang' "$V" || bad "a tripped bound did not reach the verdict log"
s=$(date +%s); stage reader 30 "$tmp/r.log" cat; e=$(( $(date +%s) - s ))
{ [ "$STAGE_RC" = 0 ] && [ "$e" -lt 10 ]; } || bad "a stage that reads stdin blocked (rc=$STAGE_RC, ${e}s)"
[ "$fail" = 0 ] && echo "wrapper probe: OK"
exit "$fail"
