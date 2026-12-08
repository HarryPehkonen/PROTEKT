#!/usr/bin/env bash
# pipeline_test.sh -- tests for protekt-plan/tools/pipeline.sh, the ledger that records every slice.
#
# Every test runs in a scratch PROTEKT_PLAN ($(mktemp -d)) with a STUB notes command, so nothing here
# can touch the real protekt-plan/ledger.tsv or Note 180.  The last assertions prove it: the real
# ledger's hash is taken before and after.
#
#   tools/pipeline_test.sh            # PIPELINE_SH=<path> to test another copy of the script
#
# Each assertion is a `check`; the run ends "N assertions, F failed" and exits non-zero on any failure.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REAL_PLAN=$(cd "$HERE/../.." && pwd)/protekt-plan
PIPELINE_SH=${PIPELINE_SH:-$REAL_PLAN/tools/pipeline.sh}

N=0
FAILED=0
check() { # check <description> <command...>   -- passes when the command succeeds
  local d=$1
  shift
  N=$((N + 1))
  if "$@" > /dev/null 2>&1; then
    printf '  ok    %s\n' "$d"
  else
    FAILED=$((FAILED + 1))
    printf '  FAIL  %s\n' "$d"
  fi
}
section() { printf '\n== %s\n' "$1"; }

real_hash() { sha256sum "$REAL_PLAN/ledger.tsv" 2> /dev/null | cut -d' ' -f1; }
REAL_BEFORE=$(real_hash)

if [ ! -f "$PIPELINE_SH" ]; then
  echo "pipeline.sh is missing: $PIPELINE_SH"
  N=1
  FAILED=1
  printf '\n%d assertions, %d failed\n' "$N" "$FAILED"
  exit 1
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
STUBDIR=$TMP/stub
mkdir -p "$STUBDIR"

# The stub notes command.  `set ID --body-file F` stores F and logs the call; `show ID --raw` prints it
# back -- unless STUB_MODE=corrupt, when it prints a DIFFERENT body, as a server that mangled the write would.
cat > "$STUBDIR/notes" << 'STUB'
#!/usr/bin/env bash
echo "$*" >> "$STUB_DIR/calls.log"
case "$1" in
  set)
    [ "$3" = "--body-file" ] || exit 2
    cp "$4" "$STUB_DIR/stored"
    echo "note $2 updated"
    ;;
  show)
    [ "$3" = "--raw" ] || exit 2
    if [ "${STUB_MODE:-}" = corrupt ]; then printf 'not what you wrote\n'; else cat "$STUB_DIR/stored"; fi
    ;;
  *) exit 2 ;;
esac
STUB
chmod +x "$STUBDIR/notes"
export STUB_DIR=$STUBDIR NOTES_CMD=$STUBDIR/notes PROTEKT_NOTE_ID=4242

newplan() { # a fresh plan dir with two briefs; sets P and PROTEKT_PLAN
  P=$(mktemp -d "$TMP/plan.XXXXXX")
  mkdir -p "$P/briefs"
  printf 'brief A\n' > "$P/briefs/A-thing.txt"
  printf 'one subject line for A\n\nbody\n' > "$P/briefs/A-msg.txt"
  printf 'brief B\n' > "$P/briefs/B-thing.txt"
  printf 'brief C\n' > "$P/briefs/C-thing.txt"
  printf 'brief D\n' > "$P/briefs/D-thing.txt"
  export PROTEKT_PLAN=$P
}
pl() { bash "$PIPELINE_SH" "$@"; }

HEADER=$(printf 'letter\tsubject\tstate\tcommit\tgate\tnote\tupdated')
header_ok() { [ "$(head -1 "$P/ledger.tsv")" = "$HEADER" ] && [ "$(grep -c '^letter	subject	' "$P/ledger.tsv")" = 1 ]; }
rows() { tail -n +2 "$P/ledger.tsv" | grep -c .; }
col() { # col <letter> <n>  -- field n (1-based) of that letter's row
  awk -F'\t' -v l="$1" -v n="$2" '$1 == l { print $n }' "$P/ledger.tsv"
}
has() { grep -qF -- "$2" "$1"; }

# ---------------------------------------------------------------------------------------------------
section "1. status on an empty ledger"
newplan
OUT=$(pl status 2>&1)
RC=$?
check "status exits 0" [ "$RC" = 0 ]
check "status prints a zero for queued" grep -Eq 'queued[: =]+0' <<< "$OUT"
check "status prints a zero for landed" grep -Eq 'landed[: =]+0' <<< "$OUT"
check "status prints a zero for failed" grep -Eq 'failed[: =]+0' <<< "$OUT"
check "status leaves the header exactly once" header_ok

# ---------------------------------------------------------------------------------------------------
section "2. queue"
newplan
pl queue A briefs/A-thing.txt briefs/A-msg.txt > /dev/null 2>&1
RC=$?
check "queue A exits 0" [ "$RC" = 0 ]
SL=$(ls "$P"/queue/*-A.slice 2> /dev/null | head -1)
check "the .slice exists in queue/" [ -f "$SL" ]
check "the .slice has letter=A" grep -qx 'letter=A' "$SL"
check "the .slice has brief=briefs/A-thing.txt" grep -qx 'brief=briefs/A-thing.txt' "$SL"
check "the .slice has msg=briefs/A-msg.txt" grep -qx 'msg=briefs/A-msg.txt' "$SL"
check "the ledger has exactly one row" [ "$(rows)" = 1 ]
check "that row is queued" [ "$(col A 3)" = queued ]
check "the subject is the message's first line" [ "$(col A 2)" = "one subject line for A" ]
check "header intact after queue" header_ok
pl queue GHOST briefs/NO-SUCH-BRIEF.txt > "$TMP/ghost.out" 2>&1
RC=$?
check "a missing brief is refused (non-zero)" [ "$RC" != 0 ]
check "the refusal says so" grep -qi 'brief' "$TMP/ghost.out"
check "the refused brief left no row" [ "$(rows)" = 1 ]
check "the refused brief left no .slice" [ "$(ls "$P"/queue/ | wc -l)" = 1 ]
check "header intact after a refusal" header_ok

# ---------------------------------------------------------------------------------------------------
section "3. landed"
pl landed A abcdef1234567890 "A landed text" > /dev/null 2>&1
RC=$?
check "landed exits 0" [ "$RC" = 0 ]
check "the row is landed" [ "$(col A 3)" = landed ]
check "the commit is recorded" [ "$(col A 4)" = abcdef1234567890 ]
check "TEXT became the subject" [ "$(col A 2)" = "A landed text" ]
check "the .slice is IN done/" [ -n "$(ls "$P"/done/*-A.slice 2> /dev/null)" ]
check "the .slice is NOT in queue/" [ -z "$(ls "$P"/queue/*-A.slice 2> /dev/null)" ]
check "header intact after landed" header_ok

# ---------------------------------------------------------------------------------------------------
section "4. failed"
pl queue B briefs/B-thing.txt > /dev/null 2>&1
check "B is queued first" [ "$(col B 3)" = queued ]
pl failed B "three tests red" /tmp/cc-B.log > /dev/null 2>&1
RC=$?
check "failed exits 0" [ "$RC" = 0 ]
check "the row is failed" [ "$(col B 3)" = failed ]
check "the reason is recorded" [ "$(col B 6 | grep -c 'three tests red')" = 1 ]
check "the log path is recorded" [ "$(col B 6 | grep -c '/tmp/cc-B.log')" = 1 ]
check "the .slice is IN failed/" [ -n "$(ls "$P"/failed/*-B.slice 2> /dev/null)" ]
check "the .slice is NOT in queue/" [ -z "$(ls "$P"/queue/*-B.slice 2> /dev/null)" ]
check "the slice is not lost: failed/ still names its brief" grep -q 'brief=briefs/B-thing.txt' "$P"/failed/*-B.slice
check "header intact after failed" header_ok
OUT=$(pl status 2>&1)
check "status lists the failed row with its reason" grep -q 'three tests red' <<< "$OUT"

# a claimed slice (taken by the queue runner) is found too
pl queue D briefs/D-thing.txt > /dev/null 2>&1
mkdir -p "$P/claimed/runner-1"
mv "$P"/queue/*-D.slice "$P/claimed/runner-1/"
pl landed D d00dfeed > /dev/null 2>&1
check "a claimed slice is moved to done/ on landed" [ -n "$(ls "$P"/done/*-D.slice 2> /dev/null)" ]
check "and is gone from claimed/" [ -z "$(ls "$P"/claimed/runner-1/*-D.slice 2> /dev/null)" ]

# ---------------------------------------------------------------------------------------------------
section "5. landed twice replaces, not appends"
BEFORE=$(rows)
pl landed A 1111111222222 > /dev/null 2>&1
check "the row count did not grow" [ "$(rows)" = "$BEFORE" ]
check "exactly one A row" [ "$(awk -F'\t' '$1 == "A"' "$P/ledger.tsv" | wc -l)" = 1 ]
check "the second commit replaced the first" [ "$(col A 4)" = 1111111222222 ]
check "the subject survived a landed with no TEXT" [ "$(col A 2)" = "A landed text" ]
check "header intact after landed twice" header_ok

section "5b. landed with no .slice anywhere"
BEFORE=$(rows)
pl landed Z 9999999aaaa "a slice nobody queued" > "$TMP/z.out" 2>&1
RC=$?
check "landed Z does not error" [ "$RC" = 0 ]
check "the row is recorded" [ "$(col Z 3)" = landed ]
check "the commit is recorded" [ "$(col Z 4)" = 9999999aaaa ]
check "one row was added" [ "$(rows)" = $((BEFORE + 1)) ]
check "header intact after a slice-less landed" header_ok

# ---------------------------------------------------------------------------------------------------
section "6. gate"
BEFORE=$(rows)
pl gate cafe1234567 > /dev/null 2>&1
RC=$?
check "gate exits 0" [ "$RC" = 0 ]
check "the gate row is GATE-<commit>" [ "$(col GATE-cafe1234567 3)" = gate ]
check "the gate row has the commit" [ "$(col GATE-cafe1234567 4)" = cafe1234567 ]
check "one row was added" [ "$(rows)" = $((BEFORE + 1)) ]
pl gate cafe1234567 > /dev/null 2>&1
check "the same gate twice is still one row" [ "$(rows)" = $((BEFORE + 1)) ]
check "header intact after gate" header_ok

# ---------------------------------------------------------------------------------------------------
section "7. seed"
newplan
mkdir -p "$P/done" "$P/queue"
printf 'letter=G1\nbrief=briefs/A-thing.txt\nmsg=briefs/A-msg.txt\n' > "$P/done/010-G1.slice"
printf 'letter=G2\nbrief=briefs/B-thing.txt\nmsg=briefs/B-msg.txt\n' > "$P/done/020-G2.slice"
printf 'letter=G3\nbrief=briefs/C-thing.txt\nmsg=briefs/C-msg.txt\n' > "$P/queue/010-G3.slice"
pl seed > /dev/null 2>&1
RC=$?
check "seed exits 0" [ "$RC" = 0 ]
check "three slices, three rows" [ "$(rows)" = 3 ]
check "the done/ ones are landed" [ "$(col G1 3)$(col G2 3)" = landedlanded ]
check "the queue/ one is queued" [ "$(col G3 3)" = queued ]
check "seed read the subject from the message" [ "$(col G1 2)" = "one subject line for A" ]
check "header intact after seed" header_ok
pl seed > /dev/null 2>&1
check "running seed twice adds none" [ "$(rows)" = 3 ]
check "header intact after seed twice" header_ok
SEEDED=$(cat "$P/ledger.tsv")
pl landed G3 5eed5eed > /dev/null 2>&1
pl seed > /dev/null 2>&1
check "seed does not undo a later landed" [ "$(col G3 3)" = landed ]
: "$SEEDED"

# ---------------------------------------------------------------------------------------------------
section "8. note --dry-run"
newplan
pl queue A briefs/A-thing.txt briefs/A-msg.txt > /dev/null 2>&1
pl queue B briefs/B-thing.txt > /dev/null 2>&1
pl queue C briefs/C-thing.txt > /dev/null 2>&1
pl queue D briefs/D-thing.txt > /dev/null 2>&1
pl landed A aaaaaaa1111 "first landed thing" > /dev/null 2>&1
pl landed B bbbbbbb2222 "second landed thing" > /dev/null 2>&1
pl gate ddddddd3333 > /dev/null 2>&1
pl brief C "the queued one, in a sentence" > /dev/null 2>&1
pl failed D "the build broke" /tmp/cc-D.log > /dev/null 2>&1
rm -f "$STUBDIR/calls.log" "$STUBDIR/stored"
LEDGER_BEFORE=$(sha256sum "$P/ledger.tsv")
pl note --dry-run > "$TMP/body.txt" 2> "$TMP/body.err"
RC=$?
check "note --dry-run exits 0" [ "$RC" = 0 ]
check "it printed a body" [ -s "$TMP/body.txt" ]
check "one ticked line per landed slice (2)" [ "$(grep -c '^- \[x\] [0-9a-f]\{7\} ' "$TMP/body.txt")" = 2 ]
check "ticked line: 7-char hash and subject" grep -qx -- '- \[x\] aaaaaaa first landed thing' "$TMP/body.txt"
check "ticked line for the second slice" grep -qx -- '- \[x\] bbbbbbb second landed thing' "$TMP/body.txt"
check "one Long Gate line per gate (1)" [ "$(grep -c '^- \[x\] \*\*Long Gate\*\* -> ' "$TMP/body.txt")" = 1 ]
check "the Long Gate line carries the 7-char commit" grep -qx -- '- \[x\] \*\*Long Gate\*\* -> ddddddd' "$TMP/body.txt"
check "one unticked line per queued slice (1)" [ "$(grep -c '^- \[ \] ' "$TMP/body.txt")" = 1 ]
check "the unticked line carries the brief text" grep -q -- '^- \[ \] .*the queued one, in a sentence' "$TMP/body.txt"
check "the queued slice sits under 'In dev, not yet gated'" bash -c "awk '/^## /{s=\$0} /the queued one/{print s}' '$TMP/body.txt' | grep -q 'In dev, not yet gated'"
check "a failed slice is named as failed" grep -qi -- 'failed.*the build broke\|the build broke.*failed' "$TMP/body.txt"
check "and by its letter" grep -q -- 'D' "$TMP/body.txt"
check "the body ends with exactly one newline" bash -c "[ \"\$(tail -c 2 '$TMP/body.txt' | od -An -c | tr -d ' ')\" != '\\n\\n' ] && [ \"\$(tail -c 1 '$TMP/body.txt' | od -An -c | tr -d ' ')\" = '\\n' ]"
check "--dry-run touched no notes command" [ ! -e "$STUBDIR/calls.log" ]
check "--dry-run left the ledger unchanged" [ "$(sha256sum "$P/ledger.tsv")" = "$LEDGER_BEFORE" ]
check "header intact after note --dry-run" header_ok

# ---------------------------------------------------------------------------------------------------
section "9. note against a stub NOTES_CMD"
pl note > "$TMP/note.out" 2>&1
RC=$?
check "note exits 0 when the read-back matches" [ "$RC" = 0 ]
check "the stub was given 'set 4242 --body-file'" grep -q '^set 4242 --body-file ' "$STUBDIR/calls.log"
check "the stub was then asked 'show 4242 --raw'" grep -q '^show 4242 --raw$' "$STUBDIR/calls.log"
check "set came before show" bash -c "[ \"\$(grep -n '^set ' '$STUBDIR/calls.log' | head -1 | cut -d: -f1)\" -lt \"\$(grep -n '^show ' '$STUBDIR/calls.log' | head -1 | cut -d: -f1)\" ]"
check "what the stub stored equals the --dry-run body, byte for byte" cmp -s "$STUBDIR/stored" "$TMP/body.txt"
check "the success is reported" grep -qi 'verified\|matches\|ok' "$TMP/note.out"
check "a verified push does not say MISMATCH" bash -c "! grep -q MISMATCH '$TMP/note.out'"
STUB_MODE=corrupt pl note > "$TMP/bad.out" 2>&1
RC=$?
check "a stub returning a DIFFERENT body makes note exit non-zero" [ "$RC" != 0 ]
check "and the output says MISMATCH" grep -q MISMATCH "$TMP/bad.out"
STUB_MODE=corrupt pl note --dry-run > "$TMP/bad-dry.out" 2>&1
RC=$?
check "--dry-run never reads back, so a corrupt stub cannot fail it" [ "$RC" = 0 ]
NOTES_CMD=/nonexistent/notes pl note > "$TMP/gone.out" 2>&1
RC=$?
check "a missing notes command is a loud failure, not a silent pass" [ "$RC" != 0 ]
check "header intact after note" header_ok

# ---------------------------------------------------------------------------------------------------
section "10. header integrity, on a hand-built nasty ledger"
newplan
pl queue A briefs/A-thing.txt > /dev/null 2>&1
pl landed A abc1234 "tab	and newline
inside" > /dev/null 2>&1
check "tabs and newlines in TEXT do not add rows" [ "$(rows)" = 1 ]
check "nor columns" [ "$(sed -n 2p "$P/ledger.tsv" | awk -F'\t' '{print NF}')" = 7 ]
check "header intact after hostile text" header_ok
pl failed A "no" > /dev/null 2>&1
pl landed A abc1234 > /dev/null 2>&1
pl gate abc1234 > /dev/null 2>&1
pl seed > /dev/null 2>&1
pl status > /dev/null 2>&1
check "header intact after a long mixed sequence" header_ok
pl bogusverb > /dev/null 2>&1
RC=$?
check "an unknown verb is refused" [ "$RC" != 0 ]
check "header intact after an unknown verb" header_ok

# ---------------------------------------------------------------------------------------------------
section "11. the real plan was never touched"
REAL_AFTER=$(real_hash)
check "the real ledger.tsv hash is unchanged ($REAL_BEFORE)" [ "$REAL_BEFORE" = "$REAL_AFTER" ]
check "the stub, not a real notes command, was the only one called" [ -s "$STUBDIR/calls.log" ]

printf '\n%d assertions, %d failed\n' "$N" "$FAILED"
[ "$FAILED" = 0 ]
