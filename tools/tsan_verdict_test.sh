#!/usr/bin/env bash
# tsan_verdict_test.sh -- G46: the gate's tsan verdict says WHOSE race it is.
#   (a) ours    a race with at least one frame of ours in an access stack (default for a mixed stack)
#   (b) system  every frame of every access stack is in a shared object (libvulkan_lvp, libtsan,
#               libstdc++, libc ...): not our code, but still news
# Fixtures: tests/data/tsan/*.log. The incident's own log is lavapipe_only.log.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CI="$HERE/ci.sh"; D="$HERE/../tests/data/tsan"
FAILS=0
ok()  { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; FAILS=$((FAILS+1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
first() { "$CI" --classify-tsan "$1" 2>&1 | head -1; }

check "a lavapipe-only stack is (b) system"        '[ "$(first $D/lavapipe_only.log)" = "system" ]'
check "our own stack is (a) ours"                  '[ "$(first $D/ours.log)" = "ours" ]'
check "a mixed stack defaults to (a) ours"         '[ "$(first $D/mixed.log)" = "ours" ]'
check "one ours report among system ones is ours"  '[ "$(first $D/two_reports.log)" = "ours" ]'
check "a failed test without a race is wrong-answer" '[ "$(first $D/wrong_answer.log)" = "wrong-answer" ]'
check "a clean log is none"                        '[ "$(first $D/clean.log)" = "none" ]'
check "a thread-creation stack of ours does not make a lavapipe race ours" \
      '[ "$(first $D/lavapipe_only.log)" = "system" ]'
OUT=$("$CI" --classify-tsan "$D/lavapipe_only.log" 2>&1)
check "system verdict names the library"           'echo "$OUT" | grep -q libvulkan_lvp.so'
check "system verdict prints the report in full"   'echo "$OUT" | grep -q "pthread_mutex_destroy"'
check "system verdict says it is not our code, and that it is news" \
      'echo "$OUT" | grep -qi "not our code" && echo "$OUT" | grep -qi "news"'
check "a missing log is an error, not a verdict"   '! "$CI" --classify-tsan /nonexistent >/dev/null 2>&1'
# G48: the asan verdict says WHAT it saw -- a real sanitizer finding, or only a failed assertion.
A="$HERE/../tests/data/asan"
afirst() { "$CI" --classify-asan "$1" 2>&1 | head -1; }
check "asan: a heap overflow is a sanitizer finding, named" \
      '[ "$(afirst $A/heap_overflow.log)" = "sanitizer: AddressSanitizer: heap-buffer-overflow" ]'
check "asan: a UBSan runtime error is a sanitizer finding, named" \
      '[ "$(afirst $A/ubsan.log)" = "sanitizer: UBSan: shift exponent 40 is too large for 32-bit type '"'"'int'"'"'" ]'
check "asan: a leak is a sanitizer finding, named" \
      '[ "$(afirst $A/leak.log)" = "sanitizer: LeakSanitizer: detected memory leaks" ]'
check "asan: a failing assertion with no report is a test failure (what 3303471 logged)" \
      '[ "$(afirst $A/test_failed.log)" = "wrong-answer" ]'
check "asan: a clean log is none"                  '[ "$(afirst $A/clean.log)" = "none" ]'
check "asan: a missing log is an error"            '! "$CI" --classify-asan /nonexistent >/dev/null 2>&1'
[ "$FAILS" = 0 ] && { echo "all ok"; exit 0; }
echo "$FAILS failed"; exit 1
