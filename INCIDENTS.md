# Incidents

Edits to `tools/ci.sh` (the AI-DEV-STARTER gate copy), with the reason, as that file's own header
asks.

## 2026-10-17 — `asan` stage passes LSAN_OPTIONS

The stage ran with `ASAN_OPTIONS=detect_leaks=1` and no suppression file, so a leak inside libdrm
reached through `SDL_Init(SDL_INIT_VIDEO)` (DRM device enumeration) failed the gate with all 134
tests passing. The stage now points `LSAN_OPTIONS` at `.ci/lsan.supp` when that file exists. One
entry, `leak:drmModeObjectGetProperties`, scoped to the function rather than the library so a leak
anywhere else still fails. Nothing else about the stage changed.

## 2026-10-20 — `format` skips `third_party/`

The vendored stb headers (`third_party/stb/*.h`) matched the format stage's source filter, so it
reported them as drifted from `.clang-format` -- code that is not ours to reformat. The stage's file
list now drops paths under `third_party/`. (Tidy needs no change: it only takes `.cpp` files, and
`.clang-tidy`'s header filter does not cover `third_party/`.) Nothing else about the stages changed.

## 2026-10-25 — `tidy` analyses only what the change can reach

`tidy` was the single largest stage: 618s of the full tier's 1606s. It has no incremental mode, so
it analysed all 119 translation units on every push, including a push that touched no C++ at all.
The stage now narrows its list first (`ci_tidy_scope`, `CI_TIDY_SCOPE=1`): the changed `.cpp` files,
plus every TU whose depfile in `build/` names a changed header. Nothing is guessed -- the depfiles
are the compiler's own record of what included what. Three outcomes are stated explicitly: a
smaller list, a SKIP when the change reaches nothing tidy reads, and the whole list when the set
cannot be computed. A set smaller than the truth would be a lie.

Measured on this 4-core machine: whole corpus 618s; a docs-only or `ci.sh`-only change SKIPs in
0.099s; a one-`.cpp` change 1.1s; a change to `include/protekt/world/world.hpp` (96 depfiles, 89 in
the universe) ~910s under contention and FAILED with 25 distinct findings, as it must. The
`--write-tidy-baseline` writer forces `CI_TIDY_SCOPE=0`, because a baseline captured from a partial
run would report the rest as new.

A defect was found while testing this and fixed in the same change: "computed and the change reaches
nothing" and "could not compute" both returned non-zero, so a clean tree was analysed in full
instead of skipped. They are now separate (0 with empty output vs 2), because exit status is the
only channel between them. Verified: a clean tree SKIPs in 0.099s instead of sweeping all 119.

## 2026-12-02 — the long replays run only where they earn their minutes (`tools/ci.sh`)

`51685a4` added six recorded battles (`tests/data/g30/`, 3.2 MB, 8 000 to 25 000 ticks) that
`tests/test_trace.cpp` and `tests/test_ledge.cpp` replay. There is one ctest test, so every stage
re-ran every replay: the full gate went from 11 603 s to 21 400 s, and (G35) the fast tier -- which
runs the same `tests` stage -- cost the wrapper two extra hours on a one-hour slice. `dev`'s promise
was that a pull builds and passes quickly; the dumps broke it.

Change: a test declares its own cost (`PROTEKT_SLOW_TEST()`, `tests/slow_tests.hpp`) and is skipped
when `PROTEKT_SLOW_TESTS=0`; unset, or any other value, it runs. `tools/ci.sh` sets it to 0 in the
**fast tier, tsan, release and pristine** (knob `CI_SLOW_SKIP_STAGES`, default `tsan release
pristine`, plus the `tests` stage when invoked as `fast`), and keeps the replays in the full tier's
`tests` stage and in `asan`. An environment variable and not a `--gtest_filter` because no stage
then needs to know a test's name; not ctest labels because one ctest test cannot be split by label.
The skips are not silent: the stage counts them from gtest's XML, prints their names, and carries
`[N slow replay test(s) SKIPPED ...]` on its line of the summary.

Coverage given up: tsan, release and pristine no longer run five replays (three in test_trace, two
in test_ledge). Nothing was deleted and no assertion changed. The replay path is single-threaded,
so TSan has little to find in it; the optimised configuration still runs the rest of the suite
including the scripted-scenario ledge test (`AScavengerOnHisLedgeIsNotStrandedWhereverItIsSent`).
Measurements are in the G34 report.

## 2026-12-03 — the suite ran on one core of four; the replays were never the cost (G41)

The brief blamed the long replays. Measured (`.ci-logs/tests.log.xml`, the wrapper's own run, 3 240
tests): the `tests` stage took **3 559 s**, and that run had *already* skipped the five replays. The
replays cost **25.6 s** with `PROTEKT_SLOW_TESTS` unset (0.66 s with it set; `Trace.*:Ledge.*` plus
the two unmarked dump tests, `Stall` and `TurretAcquire`, which are 0.2 s and 0.07 s). The cost is
the ~100 whole-battle tests (`GameCliTest`, `Cli`, `Observer`, `Sim`, `Commander`, `ScriptedRoles`,
`PauseCliTest`, `UtilityBattle` -- 2 820 s of 3 558 s), which run a battle twice to compare bytes,
in a Debug (-O0) build. Top 10 tests = 1 636 s; top 100 = 3 328 s.

Cause: ctest saw ONE test (`protekt_tests`), so `-j 4` could do nothing for it: 4 cores, 1 busy.
Change: `CMakeLists.txt` registers `PROTEKT_TEST_SHARDS` (default min(cores, 4); 1 = old behaviour)
ctest tests, each the same binary with gtest's `GTEST_TOTAL_SHARDS`/`GTEST_SHARD_INDEX`, its own
`TMPDIR` (three tests write a fixed temp file name) and its own XML (`<build>/gtest-shard-<i>.xml`).
`tools/ci.sh` run_tests reads all of them to count the slow-test skips. No test deleted or weakened,
no stage's slow-test policy changed. Every test is in exactly one shard (gtest's index % N).

## 2026-12-04 — the gate keeps a record (`--history`)

The per-stage logs are overwritten by every run and nothing recorded timing, so "has tsan ever
failed on the dumps?" and "which stage earns its keep?" had no answer, and this file's header still
claimed tsan "is the only stage that has ever failed" with no incident behind it. Every stage of
every run now appends one line to `.ci-logs/history.tsv` (`utc, commit, tier, stage, result,
seconds, load1, cores, note`; `note` carries what a stage SKIPPED, e.g. the slow replay count), and
`tools/ci.sh --history [N]` reads it back. The write is guarded: a failure to write prints one
WARNING from the EXIT trap and changes no verdict or exit status. The claim in the header is now
marked unverified until the record can confirm it. Test: `tools/ci_history_test.sh`.

## CORRECTION (2026-12-05): the message on `8f323e4` is wrong about its own state

`8f323e4` is titled `wip(build): the stamp -- complete, but one self-referential test fails`.  **The second
half is false.**  `Stamp.TheScriptFollowsTheCommitAndCountsOnlyTrackedEdits` runs the stamp script against the
LIVE repository, so it fails whenever the tree has uncommitted tracked files -- **which is exactly the state it
was run in by hand, and never the state it runs in under a gate**, where the wrapper commits first and the tree
is clean.  The stamp landed green in the gate that promoted `1dd42a3` to `main`.

**The message is not rewritten, because rewriting history to change a message would mint a commit no gate saw
and break `gated hash == hash on main`.**  It is corrected here instead.

**The lesson worth keeping:** a hand-run check and a gated check are not the same check.  A failure observed in
one is not evidence about the other, and reporting it as a defect ("one self-referential test FAILS") was a
conclusion drawn from the wrong condition -- the same fault as a timing quoted without its load.

## 2026-12-31 — a `no-render` stage: no GPU means headless only, not "does not compile" (G193)

On a fresh Debian 13 with no Vulkan headers, CMake said the game "runs --headless only" and
`game_presenter.cpp` then failed to compile: it used the atlas and destroyed a `render::Window` whose
headers it included only when there was a window. Every gate box has Vulkan, a shader compiler and
SDL3, so no stage could see it. `no-render` (full tier, after `build`) configures `build-no-render`
with `-DPROTEKT_ENABLE_RENDER=OFF` and SDL3 hidden, builds `protekt-game`, `protekt-map` and
`protekt-sim` (not the tests: they are the long part), fails if any object read a Vulkan or SDL3
header (this box has them, so a stray `#include` would compile here), and runs all three.
