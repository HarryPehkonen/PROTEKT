#!/usr/bin/env bash
# ci_history_test.sh -- the witnesses for the gate's history record (tools/ci.sh --history).
# Everything runs against a mktemp log dir; nothing touches the real .ci-logs/history.tsv.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CI="$HERE/ci.sh"
FAILS=0
ok()    { echo "  ok   $1"; }
bad()   { echo "  FAIL $1"; FAILS=$((FAILS+1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
TAB=$'\t'

echo "== the query answers from a synthetic history with a known failure"
H="$T/h.tsv"
{
  printf 'utc\tcommit\ttier\tstage\tresult\tseconds\tload1\tcores\tnote\n'
  printf '2026-12-01T10:00:00Z\taaaa111\tfull\ttsan\tpass\t100\t0.5\t4\t\n'
  printf '2026-12-01T10:00:00Z\taaaa111\tfull\tpristine\tpass\t50\t0.5\t4\t6 slow replay test(s) SKIPPED by PROTEKT_SLOW_TESTS=0\n'
  printf '2026-12-01T10:00:00Z\taaaa111\tfull\ttidy\tskip\t0\t0.5\t4\tnothing this change can reach\n'
  printf '2026-12-02T10:00:00Z\tbbbb222\tfull\ttsan\tfail\t300\t3.9\t4\t\n'
  printf '2026-12-03T10:00:00Z\tcccc333\tfull\ttsan\tpass\t200\t0.2\t4\t\n'
  printf '2026-12-03T10:00:00Z\tcccc333\tfull\tpristine\tpass\t70\t0.2\t4\t6 slow replay test(s) SKIPPED by PROTEKT_SLOW_TESTS=0\n'
} > "$H"
OUT=$(CI_HISTORY_FILE="$H" "$CI" --history 2>&1)
echo "$OUT" | sed 's/^/      | /'
check "history mode exits 0 and prints"        '[ -n "$OUT" ]'
check "tsan: 3 runs, 1 failed, mean 200, max 300" 'echo "$OUT" | grep -E "^ *tsan +3 +1 +0 +200(\.0)? +300" >/dev/null'
check "pristine: 2 runs, 0 failed, mean 60"     'echo "$OUT" | grep -E "^ *pristine +2 +0 +0 +60(\.0)? +70" >/dev/null'
check "tidy: 1 run, 1 skipped"                  'echo "$OUT" | grep -E "^ *tidy +1 +0 +1 " >/dev/null'
check "the failure is listed with commit + date" 'echo "$OUT" | grep "bbbb222" | grep "2026-12-02" | grep tsan >/dev/null'
check "a passing commit is not listed as a failure" '! echo "$OUT" | sed -n "/FAIL/,\$p" | grep cccc333 >/dev/null'
check "skips are named"                         'echo "$OUT" | grep "SKIPPED by PROTEKT_SLOW_TESTS=0" >/dev/null'
OUT1=$(CI_HISTORY_FILE="$H" "$CI" --history 1 2>&1)
check "--history 1 sees only the last run (1 run, no failure)" 'echo "$OUT1" | grep "1 run(s)" >/dev/null && echo "$OUT1" | grep "FAILURES (0)" >/dev/null'
OUT2=$(CI_HISTORY_FILE="$H" "$CI" --history 2 2>&1)
check "--history 2 includes the failure"        'echo "$OUT2" | grep "2 run(s)" >/dev/null && echo "$OUT2" | grep bbbb222 >/dev/null'
OUT3=$(CI_HISTORY_FILE="$T/none.tsv" "$CI" --history 2>&1); rc=$?
check "no file: says so, exit 0, does not invent" '[ $rc = 0 ] && echo "$OUT3" | grep -i "no history" >/dev/null'

echo "== a real gate run appends one line per stage, with the machine's state"
L="$T/logs"
CI_LOG_DIR="$L" "$CI" kitprobes format >/dev/null 2>&1; rc=$?
F="$L/history.tsv"
check "the gate ran"                            '[ $rc = 0 ]'
check "header is self-describing"               'head -1 "$F" | grep -E "^utc${TAB}commit${TAB}tier${TAB}stage${TAB}result${TAB}seconds${TAB}load1${TAB}cores" >/dev/null'
check "one line per stage (2 + header)"         '[ "$(wc -l < "$F")" = 3 ]'
check "commit is git rev-parse HEAD"            'sed -n 2p "$F" | cut -f2 | grep -x "$(git rev-parse HEAD)" >/dev/null'
check "kitprobes recorded as skip, with reason" 'grep -E "${TAB}kitprobes${TAB}skip${TAB}" "$F" | grep "no tools/kit-probes" >/dev/null'
check "cores is nproc"                          '[ "$(sed -n 2p "$F" | cut -f8)" = "$(nproc)" ]'
check "load1 is a number"                       'sed -n 2p "$F" | cut -f7 | grep -E "^[0-9]+\.[0-9]+$" >/dev/null'
check "tier is custom for named stages"         '[ "$(sed -n 2p "$F" | cut -f3)" = custom ]'
CI_LOG_DIR="$L" "$CI" kitprobes >/dev/null 2>&1
check "a second run appends, never rewrites"    '[ "$(wc -l < "$F")" = 4 ]'

echo "== a failed stage is recorded as fail"
CI_LOG_DIR="$T/logf" CI_BUILD_DIR="$T/nobuild" "$CI" tests >/dev/null 2>&1; rc=$?
check "gate failed"                             '[ $rc = 1 ]'
check "the failure is in the record"            'grep -E "${TAB}tests${TAB}fail${TAB}" "$T/logf/history.tsv" >/dev/null'

echo "== an unwritable history never changes the gate, and warns once"
CI_HISTORY_FILE="$T/is-a-dir" ; mkdir "$T/is-a-dir"
OUTW=$(CI_LOG_DIR="$T/logw" CI_HISTORY_FILE="$T/is-a-dir" "$CI" kitprobes kitprobes 2>&1); rc=$?
check "gate still passes (exit 0)"              '[ $rc = 0 ] && echo "$OUTW" | grep "GATE PASSED" >/dev/null'
check "exactly one WARNING, naming the file"    '[ "$(echo "$OUTW" | grep -c "WARNING: .*history")" = 1 ] && echo "$OUTW" | grep "WARNING" | grep "$T/is-a-dir" >/dev/null'
OUTF=$(CI_LOG_DIR="$T/logw2" CI_BUILD_DIR="$T/nobuild" CI_HISTORY_FILE="$T/is-a-dir" "$CI" tests 2>&1); rc=$?
check "a failing gate still exits 1 and warns"  '[ $rc = 1 ] && [ "$(echo "$OUTF" | grep -c "WARNING: .*history")" = 1 ]'

echo
[ "$FAILS" = 0 ] && echo "all ci_history tests passed" || echo "$FAILS FAILED"
exit $((FAILS>0))
