# Command-line reference

Every binary in `build/`, every flag each one accepts, and what each refuses and says. Everything
here was read out of the parsers and then run; the outputs pasted below are real. A test
(`CliDoc.EveryFlagAParserAcceptsIsInTheDocumentAndNothingElseIs`, in `tests/test_cli.cpp`) fails if a
parser gains or loses a flag and this file does not follow.

Every binary answers `--help` (or `-h`) on stdout, exits 0, and lists what it takes. Each list is
written from the table that tool's own parser checks its words against, and
`tests/test_help.cpp` fails if a parser accepts an option its `--help` does not name. An option a
binary does not have is refused the same way everywhere: one line on stderr naming it, exit 2, no work
done. Real output of an unrecognised option, one per binary:

```
$ protekt-game -x
protekt-game: unknown option '-x'
[exit 2]
$ protekt-sim -x
protekt-sim: unknown option '-x'
[exit 2]
$ protekt-render -x
protekt-render: unknown option '-x'
[exit 2]
$ protekt-atlas-gen -x
protekt-atlas-gen: unknown option '-x' (try --help)
[exit 2]
$ protekt-launcher -x
protekt-launcher: unknown option '-x' (try --help)
[exit 2]
```

Flags belong to ONE binary each. A flag given to the wrong binary is refused, not ignored (except by
`protekt-map`, see its section):

```
$ protekt-game --status-period 60
protekt-game: unknown option '--status-period'
[exit 2]
```

(`--status-period` is `protekt-sim`'s.)

| binary | what it is for | reach for it when |
|---|---|---|
| `protekt-game` | the game: a window, or `--headless` frames | you want to play, or capture a frame of the real game (HUD, units, sky) |
| `protekt-launcher` | a window that lists the missions, the devices and the options, shows the `protekt-game` command they make, and runs it | you do not remember the flags, or a device's exact name |
| `protekt-sim` | the battle with no picture: prints the battle log, records and replays | you want the text log, a determinism check, or to watch the AI fight |
| `protekt-render` | one terrain frame, straight from the renderer, to a PPM | you are testing the renderer or a GPU, not the game |
| `protekt-map` | one chunk of the world as ASCII, plus a region hash | you want to see a seed's terrain, or check that two processes agree on it |
| `protekt-measure` | the commander measurement: scripted vs utility AI, over ten seeds | you want "is the AI better" as a number |
| `protekt-meshcost` | a timing probe for the radar wireframe | you are tuning the radar mesh; it is run by hand and asserts nothing |
| `protekt-atlas-gen` | writes the texture atlas as a PNG | the atlas pixel builder changed |
| `protekt-framecost` | the frame's time by phase, in milliseconds (`--help` lists its modes and two options) | you are chasing a frame-rate complaint; it validates its words, and refuses an unknown one with exit 2 |

`protekt-render` is only built when the renderer is (`PROTEKT_RENDER`), and `protekt-launcher`
only when SDL3 is found (it needs no Vulkan, to build or to run); the others always are.

## Determinism, in three lines

1. The seed owns the world: terrain, both bases, where the enemy sits.
2. The world is a pure function of `(seed, chunk)`: `protekt-map --seed 42 --size 8` prints the same
   bytes in every process.
3. The same seed plus the same commands is the same battle (`protekt-sim` prints the state hash on its
   last line to prove it).

The honest caveat on (3) is in [Replay a battle](#4-replay-a-battle).

## Exit codes

They are not a uniform 0/1/2. Each was produced by the command shown.

| code | meaning | produced by |
|---|---|---|
| 0 | success | `protekt-sim --seed 42 --ticks 300` |
| 1 | failed at the end, after starting; or nothing to list (`protekt-map missions` on a directory with no mission) | `protekt-game --headless --frames 1 --capture /nonexistent/x.ppm` ("could not write"); `protekt-game` on a scenario with no player tank; `protekt-sim --ticks 10 --replay-out /nonexistent/x.replay`; `protekt-sim --dump FILE` whose replay does not match the dump's hash; `protekt-render --out /nonexistent/x.ppm` |
| 2 | usage: the command line was refused before any work | `protekt-game -x`, `protekt-sim --seed abc`, `protekt-map --seed abc`, `protekt-render --width 0`, `protekt-game --gpu check nosuch`, `protekt-map missions /nonexistent`, `protekt-measure abc`, `protekt-atlas-gen -x`; and `protekt-game --scenario FILE`, `--mapfile FILE` or `--load FILE` when the file is unreadable or invalid |
| 3 | an input or output file was refused | `protekt-sim --replay /nonexistent.replay` and `--replay` of a file that is not a replay; `protekt-sim --dump` of a file that cannot be read, is not a dump, or cannot be replayed; `protekt-atlas-gen --out /nonexistent/a.png` |
| 4 | no usable Vulkan device or window | `protekt-game` with no display and no `--headless`; `protekt-game --headless --frames 1 --gpu nosuch`; `protekt-render --gpu nosuch`; `protekt-render --list-gpus` with no Vulkan driver; `protekt-game --gpu check` on a device that cannot present, or with no Vulkan driver; and in a build with no renderer (G193), `protekt-game` without `--headless`, or with `--gpu` or `--capture` |

Printed output of the 4s:

```
$ protekt-game --headless --frames 1 --gpu nosuch
protekt-game: no Vulkan device matches 'nosuch'; available: 'llvmpipe (LLVM 19.1.7, 256 bits)'
[exit 4]
$ protekt-game        # DISPLAY and WAYLAND_DISPLAY empty
protekt-game: SDL_Vulkan_CreateSurface failed: Vulkan can't find a valid physical device (gpu).
protekt-game: no window, no game; try --headless to run without a display
[exit 4]
$ VK_ICD_FILENAMES=/nonexistent VK_DRIVER_FILES=/nonexistent protekt-render --list-gpus
protekt-render: no Vulkan device: VK_ERROR_INCOMPATIBLE_DRIVER (-9) (on Nouveau/NVK try --gpu intel ...)
[exit 4]
```

A build configured without Vulkan (or with `-DPROTEKT_ENABLE_RENDER=OFF`) says so before it reads any file:

```
$ protekt-game
protekt-game: this build has no renderer (it was configured without Vulkan) and no window; run it with --headless --frames N
[exit 4]
```

On a first run from a directory with no `assets/`, `protekt-game` and `protekt-render` also print two
`protekt: no usable assets/...; using the embedded ...` lines to stderr. They are noise, not
failures. The outputs below were run from the repo root, where they do not appear.

---

## protekt-game

```
protekt-game [flags]
```

Defaults: seed 42, 1280x720, one tick per frame. With no `--frames` it runs until the window closes,
which needs a display; **`--headless` always needs `--frames N`**:

```
$ protekt-game --headless
protekt-game: --headless needs --frames N (there is no window to close)
[exit 2]
```

A run with `--frames N` is a scripted run: exactly `N` frames, no wall clock, so a capture is
reproducible. Nothing is written unless `--capture` is given.

Every flag that takes a value, given as the last argument with nothing after it, prints
`protekt-game: <flag> needs a value`; the numeric ones then ALSO print their own `wants` line (two
lines, exit 2). `--seed`, `--scenario`, `--capture` and `--gpu` print only the first. The tables give
the `wants` line (the refusal for a bad value). All refusals are exit 2 unless noted.

"Frame" arguments are 1-based: frame 1 is the first frame drawn.

### World and determinism

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--seed` | `N` (unsigned 64-bit) | the world seed (default 42) | `protekt-game: --seed wants a number, got 'abc'` |
| `--scenario` | `FILE` | play the composition in a TOML file instead of the built-in one; there is no search path; `protekt-map scenario --out FILE` writes a template to start from. G161: **a DIRECTORY is a mission** (`--scenario missions/easy`): its `map.map` is the ground and its plan is the scenario -- `active.toml` when it exists, else the one `.toml` in `scenarios/` -- and the battle is the one `--mapfile DIR/map.map --scenario DIR/<plan>` plays, to the hash. Every other flag means what it means beside those two files (`--edit` edits the mission's map, `--watch-script` watches the plan). `mission.toml` may be left out; when it is there it must parse, and of what is in it only `[thresholds.human]` and `[thresholds.alien]` are applied (G172: [the situations](#the-situations-and-the-numbers-that-tune-them)); its `[look]` is not; a `[doctrine.human]` or `[doctrine.alien]` gives that side a MANAGER, unless you drive it (G176: [the doctrine](#the-doctrine-which-plan-next)); an `[objectives.human]` or `[objectives.alien]` says what winning means to that side (G189: [the objectives](#the-objectives-what-winning-means)) | `protekt-game: --scenario FILE: <reason>` (exit 2, before any window opens). A directory: `--scenario DIR takes no --mapfile: a mission directory carries its own ground, map.map`; `the mission has no ground: looked for 'DIR/map.map'`; `the mission has no plan: looked for 'DIR/active.toml', then for a .toml file in 'DIR/scenarios'`; `the mission has 2 plans in 'DIR/scenarios' (1_start.toml, 2_next.toml) and no 'DIR/active.toml' to say which is played`; `DIR/mission.toml: line N: <reason>` |
| `--watch-script` | (none) | G81: while playing, look at the `--scenario` file once a second of game time and apply its script between two ticks when it changes; a file that does not parse is refused by name and the previous script stays live; each applied version is recorded in the dump. G158: **beside `--watch` one save re-arms BOTH commanders**, `[script.human]` the humans' and `[script.alien]` the aliens', at the same tick -- or, when either half is refused (a line that does not parse, a point off the ground, a section gone, an `after` naming a wave its own side never sent), NEITHER: both keep the plan they had and the reason stands on the notice line for 15 s of game time as well as on stderr. Only the scripts are read again: units, fog, piles, objectives and the mission's own values are the opening's, and the light is not the scenario's to say. What the OLD plan had set going: a wave already sent keeps its orders and its name, and sends nobody more -- G174: a repeating `from = "built"` wave STOPS, and what it had claimed and not yet sent is the new plan's; one of the same name in the new file is a new wave with its own clock; a unit a dropped `hold` had goes back to the tile it opened on (one built since stands where it is, a turret not yet deployed stops where it is); the economy is kept when the new plan has no `[script.economy]` table | `protekt-game: --watch-script watches the --scenario file, and none was given` (exit 2). G176: refused by name (exit 2) beside a mission whose doctrine a manager would run: two hands on one plan |
| `--load` | `FILE` | G149: **PLAY ON FROM A DUMP** (the file `P` writes, G23). Its command log is replayed from tick zero to its own tick -- by the replay `protekt-sim --dump` runs, before any window opens -- and play goes on from there. **No other file is read**: the dump carries the map's text, the scenario's text, the seed, the forced layout, the side and the fog. A long battle takes a while (about 10 s per 45,000 ticks), so stdout says `protekt-game: replaying: tick T of N` every 9,000 ticks. You start in the unit the dump was driving, facing and looking as you were; if it is dead or gone, in the scenario's own seat, else your first living vehicle, and a line says so. The enemy commander thinks along with the replay, so its script goes on where it was. G176: so does its manager, held to the plans the save says it chose; one that would have chosen otherwise is a `WARNING` naming the tick, once a side, and the save's choice stands. **The dump of a `--watch` loads as a watch**: both sides think along, and nobody is driven. **A save by another build WARNS and plays**: `protekt-game: WARNING: written by A, read by B: this save was written by another build; the battle you get is not the battle that was saved`; so does a state hash this build does not reach (both hashes are named), and the HUD holds a short warning for 10 seconds. (`protekt-sim --dump` still exits 1 on that hash, and names the first state line that differs.) Not in a dump, so not restored: nav marks, the selection, the function keys' groups (G186: every `F` key starts EMPTY, stdout says so once, and a vehicle goes on one when you select it and press shift and the key), the camera position (`V`), the weapon up, `--time-of-day` and `--day-length` (give them again). `F12` edits nothing in a loaded battle | `protekt-game: --load FILE: cannot read 'FILE'`, `protekt-game: --load FILE: <reason>` for a file that is not a dump or whose map, scenario or commands this build cannot read, `protekt-game: --load takes no --seed: the dump carries its own map, scenario, seed, side and fog` (also `--mapfile`, `--scenario`, `--layout`, `--alien`, `--fog`, `--no-fog`, `--edit`, `--watch`, `--watch-script`); all exit 2, before any window opens |
| `--layout` | `NAME` | G85: play this layout of the `--scenario` script's `[script.layouts.NAME]` instead of the one the seed picks (the seed's pick is `((seed ^ kLayoutSalt) * kLayoutMul)` folded and taken modulo the layout count); a forced layout rides the dump as `layout NAME` and its replay | `protekt-game: --scenario F: --layout 'x' is no layout of the script: it has 'a', 'b'` or `... but the script has no layouts` (exit 2) |
| `--fog` | (none) | G86: the knowledge model ON. **Since G116 it is on by default**, so alone this changes nothing; what it still does is force it on over a scenario's own `[fog] enabled = false`. You see an enemy only while a living unit of yours (or a friend's -- radars are shared, G115) has it in radar reach (a vehicle 40 tiles, a scout 80, a turret or gun tower 20, every other building none): it is neither drawn, picked, aimed at nor on the `3` attack list beyond that, and the list is no longer bounded by the driven craft's own radar. The scripted commanders read the same sightings, so it changes what the AI decides, not what the sim allows. A dump says which mode it played under in its `fog` header line | `protekt-game: --fog and --no-fog contradict each other: give one` (exit 2) |
| `--no-fog` | (none) | G116: **the old everything-visible game.** The knowledge model OFF for this battle, whatever the scenario's `[fog]` says: every enemy is drawn, pickable and known to the scripted commander, as before G86. Without it a battle is fogged unless its scenario says `[fog] enabled = false`. Does not touch the map editor, which never has fog. A dump written under it says `fog 0` | `protekt-game: --fog and --no-fog contradict each other: give one` (exit 2) |
| `--mapfile` | `FILE` | play ON a map written by `protekt-map` (`--map FRAME` is a different flag: a scripted key press). The map's heights and terrain are the ground, its `[solid]` mask stops units, its first player and first enemy `[[spawn]]` are the two bases, its `[[volume]]`s stand, and its `[[pool]]`s are the battle's pools (none named: the seed lays them). Every solid tile and every volume's footprint is drawn in `protekt-map draw`'s red hatch, on the ground and (flat red) on the R map, so nothing that stops a unit is invisible. Outside the file the world is impassable. The seed is the map's own recorded one unless `--seed` is given; the seed owns what the file does not say (pools when it names none, litter, the sim's streams). `[[place]]` names and any further spawns are read and unused. | `protekt-game: --mapfile FILE: line N: <reason>` for a malformed file, `protekt-game: --mapfile FILE: cannot read FILE` for a missing one (exit 2, before any window opens) |
| `--time-of-day` | `NAME` | look at the map at `dawn`, `morning`, `noon`, `afternoon`, `dusk` or `night` instead of the time its file says (G50; the file's own is `time_of_day` under `[map]`). **FOR LOOKING ONLY: it changes the picture, is NEVER written back (an `--edit` save writes the file's own `time_of_day`, not this), and changes nothing the sim or the AI sees.** With a map whose `day_length_minutes` is not 0 the day starts from this time and runs. Without `--mapfile` it has no map to override and the built-in noon stays. `protekt-map` draws a flat plan, not a lit view, so it has no such switch | `protekt-game: --time-of-day wants one of dawn, morning, noon, afternoon, dusk, night, got 'NAME'` (exit 2) |
| `--day-length` | `MINUTES` (whole, 1 to 1440) | **let the day pass** (G66): `MINUTES` of play is one whole day, midnight to midnight, so the sun, moon, sky and fog turn while you play. It is the RATE only: the day starts at the map's `time_of_day`, or at `--time-of-day` if given, so `--time-of-day dusk --day-length 20` starts at dusk and the night comes in about ten minutes. Over the map's own `day_length_minutes`; without the flag that is the map's (0, a day that stands still, unless the map says otherwise). The clock is the sim's tick (30 a second), so a paused game does not move the sun and a recording replays under the same sky; with `--ticks-per-frame N` game time runs N times faster than the wall. **LOOK ONLY: nothing the sim or the AI sees changes, the dark hides nothing, and nothing is written back.** A dump written during a day says the time in its `day-time` header line. 0, negative, fractional or non-numeric is refused, not clamped. Without `--mapfile` the start stays noon (as `--time-of-day` does) | `protekt-game: --day-length wants whole minutes from 1 to 1440 for one full day (midnight to midnight), got 'X'; leave the flag out for a day that stands still` (exit 2) |
| `--list-times` | none | G192: prints every `--time-of-day NAME` there is, in order, a line each and ready to paste, then the bounds of `--day-length` (`--day-length 1..1440`), and exits 0. It is what `protekt-launcher` asks | none |
| `--options` | none | G197: prints the flags `protekt-launcher` offers, one a line with a tab between the fields (name, `yes` or `no` for whether it takes a value, values or `from COMMAND`, group, default, description; `-` is nothing), an empty line, then the rules about flags given together (`exactly_one`, `at_most_one`, `excludes` or `requires`, group, flags, the refusal), and exits 0. It is what `protekt-launcher` builds its OPTIONS list from | none |
| `--edit` | -- | start in the **EDIT MODE** (G21) on the `--mapfile` map instead of a battle: no unit, nothing simulated, a free camera, the mouse as a brush (README.md, "The edit mode"). `F12` in it saves through `protekt-map save`'s writer and, if the save was kept, starts a battle on the saved file; `Esc` in it starts that battle WITHOUT saving, the edits discarded (G159; it asks first when there are any); `F12` in a battle on a map file goes back into it. The run's `--frames` count is shared by every phase. Prints `protekt-game: edit mode on FILE -- no battle, nothing simulated`, then `protekt-game: edit: <what it said>` as it says something; a capture's line ends `(WxH, edit mode)` | `protekt-game: --edit needs --mapfile FILE: the map it edits, and where it saves` (exit 2) |
| `--ticks-per-frame` | `N` (positive) | sim ticks per frame in a scripted run (default 1); with no `--frames` it has no effect, play runs on the wall clock at 30 Hz | `protekt-game: --ticks-per-frame wants a positive number` |

### Sides

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--alien` | none | **(one of: human, alien, watch -- one only; the choice is the side you drive, or none)** play on the ALIEN side, with the humans as the enemy: the names, the build lists and the alien kit's shapes all follow from the swap. **G152: on a scenario that names the sides** (`[script.alien]` / `[script.human]`, `[[human.group]]` / `[[alien.group]]`, or a `[human]` / `[alien]` table) **you sit at the ALIEN's base and drive the alien's own units**, and `[script.human]` commands the humans at theirs: the same units on the same tiles as from the human's chair, only whose they are changes. Your seat is the alien unit marked `player = true`, else its first tank, else its first unit that moves (a scavenger, in `missions/easy`). A scenario that names no side (or none) is one composition for both, and there the flag stays names, build lists and shapes, with no hash moved. A dump written from the alien's chair of a side-naming scenario before G152 was another battle and replays with a hash mismatch | none |
| `--watch` | -- | **(one of: human, alien, watch -- one only; the choice is the side you drive, or none)** G98: **WATCH THEM FIGHT.** Both sides run their own script (`--scenario FILE` with `[script.alien]` AND `[script.human]`, G97), nobody is commanded, and the hands reach only a free camera: `WASD` fly level, `Q`/`E` down/up, `Shift` faster, the mouse looks, `Esc` or `Ctrl+Q` leaves -- the edit mode's own flyer (`FlyCamera`), 4x faster (a hull outruns the editor's pace). **No fog for you**: the picture draws every unit (`SceneOptions::see_all`), and so does the map in the corner (the HUMAN side green, the ALIEN side red, steady: no radar sweep); each side's commander keeps its own knowledge (fog, on unless `--no-fog` or `[fog] enabled = false`, still blinds them to each other, never you). `[script.human]` is the Player side's, `[script.alien]` the Enemy's, and `of.human` / `of.alien` mean those bases. The camera starts at the editor's height, pitch and heading, over the midpoint of the two bases. The war ends when a recycler dies (or the scenario's own conditions say so) or a side has nothing alive: the sim stops, the window stays open to fly over the field until you quit; with `--frames N` the run ends on that frame. Prints `protekt-game: WATCH  TICK n  HUMAN a  ALIEN b` (`a` and `b` are each side's LIVING UNITS, buildings and deployed forms among them; a script's `from = "start"` wave units stand from tick 0 and are counted) every 900 ticks and `protekt-game: watch: the HUMAN side wins at tick n, hash h` at the end. With `--watch-script` (G158) a save of the scenario file gives both sides their new plan while you watch. With `--situation-report FILE` (G171) each side's own report goes to `FILE.human` and `FILE.alien`. G176: a side with a [doctrine](#the-doctrine-which-plan-next) has a row under the status line, the state it is in and the rule that chose it (`HUMAN 30 PUSH - WAVE SENT`), and each change is a line on stdout. **`P` writes a dump** here too, and `--load` goes on from it. Takes none of `--edit`, `--alien`, `--script-trace` | `protekt-game: --scenario FILE: --watch plays two scripts against each other and the scenario is missing [script.human]` (exit 2; names `[script.alien]`, `[script.human]` or both); `--watch` with no `--scenario` is exit 2 too |
| `--inspect` | (none) | G118: **FREEZE TIME AND LOOK AROUND.** A development switch that changes no rule and grants no resource -- hence the name `--inspect`, not a word that promises a cheat. It ARMS `Ctrl+I` (plain `I` until G183, which gave that to the info panel; the HUD says nothing of it until it is pressed: Harri, 2026-12-28, "It's not needed"); without the flag the key is nobody's and the frame is byte for byte what it was. Pressed, the battle FREEZES: no tick runs, no order is issued or enqueued (the trigger, the menus, clicks, the selection, `F12`'s edit door and `Esc`'s pause are all dead), nothing is spent, and no sound is derived (sound comes out of a stepped tick, so none is made; what was already playing runs out). The camera is the edit mode's own `FlyCamera` (`WASD`, `Q`/`E`, `Shift`, the mouse), starting where the battle's eye is, and the picture is the observer's (`SceneOptions::see_all`, G98): every unit of both sides is drawn whatever the knowledge model says; the radar, reticle and menus are not (`R` still opens the map, marking the free eye and showing every unit of both sides, his green and the enemy's red). `Ctrl+I` again returns: the battle's own camera was never moved (it is derived from the sim and the session, neither touched), so it is the same position, yaw and pitch, and the battle goes on at the next tick with the **same state hash it had when it froze** (printed on both lines: `protekt-game: inspect: the battle is frozen at tick n, hash h ...` / `back in the battle at tick n, hash h`). The frozen frames still run and are drawn, so `--frames N` COUNTS them (a frozen frame is a frame; the sim just does not step in it) and the capture shows the free camera if the run ends frozen; a run of N frames with k of them frozen is the same battle, hash and dump as a plain run of N-k frames (`--key FRAME ctrl+i` scripts the key). A dump (`P`) taken while frozen is the battle at the tick it froze. In the window, the wall clock spent frozen is thrown away, not paid back as a burst of ticks | `protekt-game: --watch takes no --inspect ...` (exit 2: a watch has no fog to see through) |
| `--afterlife` | (none) | G135: **WHEN THE SEAT HE DRIVES DIES, THE CAMERA IS HIS.** Off by default (the one line that makes it the default is `Options::afterlife`'s initialiser in `src/app/game.cpp`). On, the frame the driven unit is dead the view is the edit mode's and `--inspect`'s own `FlyCamera` (`WASD` fly level along the view, `E` rises, `Q` sinks, `Shift` triples the pace, the mouse looks), starting where the living eye last was. The eye never goes below the ground under it, never off the map (a view radius of zero: no margin past the edge), and never more than 40 m over the ground (`kAfterlifeCeilingMetres`: the drawn world is a disc, and from higher a look straight down shows the void around it). `X` still hops into another of his vehicles: it picks from the free camera's crosshair, takes the hop's one `TakeControl` for the new unit (and no order for the dead hull), and ENDS the afterlife -- the camera is the new seat's from that frame. A dead seat with no living vehicle left leaves him flying. THE BATTLE NEVER STOPS: no pause, no slow-motion, no frozen tick (unlike `--inspect`), and the enemy and the side's own scripted units go on as before. The dead seat issues no order: `Session::spectate` zeroes throttle, turn, boost and the mouse look, and of every key and click only `X` is read (`Interaction::hop_only`) -- no selection, no menu, no stance, no fire; the HUD offers no menu row and no command line. The picture is the SIDE's knowledge (fog and radar as for any seat; a dead seat lends the radar no radius of its own, and the flying camera is given none), and the HUD says `YOU ARE DEAD  SPECTATING  WASD Q E SHIFT FLY  X HOPS INTO A VEHICLE YOU AIM AT`. Without the flag the view stays on the wreck, the mouse still turns the dead turret's look, and every other key does what it did. A view: no sim state, no dump field, no hash changes | `protekt-game: --watch takes no --afterlife ...` (exit 2: nobody is driven in a watch, so no seat can die) |

### Camera and capture

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--headless` | none | no window: render offscreen. Needs `--frames`. Must come BEFORE `--fullscreen` | `protekt-game: --headless needs --frames N (there is no window to close)` |
| `--frames` | `N` (0 = until the window closes) | run exactly `N` frames | `protekt-game: --frames wants a number` |
| `--width` | `N` (positive) | frame width in pixels (default 1280); in a window, the window may override | `protekt-game: --width wants a positive number` |
| `--height` | `N` (positive) | frame height in pixels (default 720) | `protekt-game: --height wants a positive number` |
| `--capture` | `FILE` | after the last frame, write it as a binary PPM (P6) and print `wrote FILE (WxH, tick T, hash H)` | `protekt-game: could not write FILE` (exit 1); `protekt-game: nothing was rendered, so there is nothing to capture` (exit 1) |
| `--look-up` | `N` (unsigned, hundredths of a radian) | tilts the view up by `N/100` rad on the first frame. UNSIGNED: it cannot look down | `protekt-game: --look-up wants hundredths of a radian` |
| `--look-yaw` | `N` (signed, hundredths of a radian) | turns the camera `N/100` rad from where the turret points, on every frame; negative is left. Camera only: the sim hash does not change | `protekt-game: --look-yaw wants hundredths of a radian` |
| `--look-level` | `FRAME` (0 = never) | on that frame, brings the view down by exactly what `--look-up` raised it | `protekt-game: --look-level wants a frame number` |
| `--no-fxaa` | none | turn the world's edge smoothing off (it is on by default). The HUD is never smoothed either way. With it, the frame is byte-identical to the renderer before the pass existed; the state hash is unchanged by it. 114453 of 921600 pixels differ from the default at seed 42, 3 frames, 1280x720 (max channel delta 80) | none |
| `--no-radar` | none | no radar (34102 pixels differ from the default at seed 42, 3 frames) | none |
| `--no-radar-mesh` | none | keep the radar but drop its terrain wireframe (14945 pixels differ) | none |
| `--pulse` | `PCT` (0 to 100) | hold the reticle's pulse at that percentage (1396 pixels differ at 50, seed 42, 3 frames) | `protekt-game: --pulse wants a percentage from 0 to 100` |
| `--gpu` | `NAME`, `list` or `check [NAME]` | G72: NAME picks the DRIVER first, before the Vulkan instance and so before the window's surface, then the device among that driver's devices (case-insensitive part of the name: `intel`, `llvm`). Every ICD manifest is loaded alone and asked what it exposes; the first that has a match and can enable the window's extensions is given to the loader (never chosen by file name). `list` prints every device with its driver and manifest and, indented under each, the line to paste that picks it: `--gpu "NAME"`, and a whole command that also pins the driver with `VK_ICD_FILENAMES` (G179). A device whose name an earlier one's contains gets only the second, because `--gpu` takes the first match. `*` marks the device a run with no `--gpu` picks. It needs no window. A `VK_ICD_FILENAMES` / `VK_DRIVER_FILES` you set WINS: the driver choice is skipped and the name only selects among that set's devices. G192: `check [NAME]` says whether that device (with no NAME, the one a run with no `--gpu` gets) can PRESENT here: [below](#can-this-device-present) | `protekt-game: no Vulkan driver exposes a device matching 'NAME'; available: '...'` (exit 4); never a fallback |
| `--cursor` | `X Y` (integers) | **accepted and validated, and has no effect**: see [Discrepancies](#discrepancies-between-a-flags-name-or-comment-and-what-it-does) | `protekt-game: --cursor wants two numbers: pixels from the left and the top` |

### Scenario and replay

`--scenario` and `--log-spawns` are the scenario flags and are listed here for lookup; the world
table above lists `--scenario` too.

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--log-tile` | `X Y` (integers; repeatable) | print what the running game reads at that tile, once, before frame 1: `tick 0 tile X Y height H terrain T passable P` (`P` is the sim's `tile_passable`: 0 for a crater, a solid-mask tile, or anywhere off the map) | `protekt-game: --log-tile wants two numbers: a tile's x and y` |
| `--log-spawns` | none | print every spawned unit once, after the world is built and before frame 1, in the battle log's own `tick 0 status unit ...` grammar | none |

`protekt-game` takes no replay FILE (`protekt-sim --replay`'s): what it writes is a dump (`P`), and
what it plays on from is a dump (`--load`, in the world table above). See
[Replay a battle](#4-replay-a-battle).

### Orders and gestures

Scripted input for a run with nobody at the keyboard. Within one frame the keys arrive in a fixed
order: `--autodrive`'s W, then `--nav`, `--go`, `--map`, `--targets`, then `--digit`s, then `--key`s.

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--autodrive` | none | holds W for the whole run (the sim hash changes) | none |
| `--switch` | `N` (0 = none) | a right click on each of the first `N` frames: switches weapon (gun, rocket, mortar, bouncer, shotgun) | `protekt-game: --switch wants a number of weapon-key presses` |
| `--fire` | `FRAME` (0 = never) | a left click on that frame: pulls the trigger. What happens depends on the weapon: with the mortar just selected, `--fire 6` printed `protekt-game: the mortar is reloading.` and left the hash unchanged | `protekt-game: --fire wants a frame number` |
| `--nav` | `FRAME` (repeatable) | presses N on that frame: arms nav placement | `protekt-game: --nav wants a frame number (1-based)` |
| `--go` | `FRAME` (repeatable) | presses G on that frame; answer it with a `--digit` on a later frame | `protekt-game: --go wants a frame number (1-based)` |
| `--map` | `FRAME` (repeatable) | presses R on that frame: opens the map, closes it on a second use | `protekt-game: --map wants a frame number (1-based)` |
| `--targets` | `FRAME` (repeatable) | presses the menu's `3` (ATTACK) on that frame: arms the attack list; needs a selection, since with none `3` is the top menu's and does nothing | `protekt-game: --targets wants a frame number (1-based)` |
| `--digit` | `FRAME N` (repeatable; `N` 0 to 9) | presses the number key `N` on that frame | `protekt-game: --digit wants a frame number (1-based) and a key 0-9` |
| `--key` | `FRAME NAME` (repeatable) | presses a named key on that frame; `NAME` is `space`, `tab`, `tilde`, `t` (the assist-targetting), `v` (rotate the camera), `escape`, `f1` to `f10`, `f12` (the edit mode's door), `minus` and `equals` (the edit mode's brush radius), `m` (the edit mode's smoothing brush, G74) `p` (the dump, G23) `i` (the info panel, G183; it prints `protekt-game: info: ...` when it opens and `info closed at tick N` when it closes) or `ctrl+i` (the inspect key, G118: dead unless `--inspect` armed it), lower case only. A selection is made this way: the digits cannot select a vehicle | `protekt-game: --key wants a frame number (1-based) and one of space, tab, tilde, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, t, v, escape, f12, minus, equals, p, m, i, ctrl+i` |
| `--dump-dir` | `DIR` | where `P` writes its dump (G23): `DIR/protekt-dump-seed<S>-tick<T>.txt`, with `-2`, `-3`... rather than overwrite one already there. Default: the current directory | none at parse time; a dump that cannot be written prints `protekt-game: P, but the dump could not be written to PATH` and the game plays on |
| `--slow-frame-ms` | `N` | G54: logs ONE line to stderr for each frame that took `N` ms or more, and for each of the first 20 frames whatever they took: the tick, the frame's total and the period since the last frame, then its phases (poll, command, sim step, scene prep, the scene build's own split, the present and the renderer's split, the ground bake's tiles built and overlay changes, the dump). `0` is off and reads no clock. Default: 50 in a window played until it closes, and 50 with `--headless` (G64: there the `present` column is the offscreen resolve, not a presentation -- no swapchain, so `resize`, `acq` and `show` are 0; in a window `acq` is the wait for a swapchain image and `show` the queue-present, and `rb` and `blit` are 0 unless a capture asked for the frame, G182); off with `--frames` in a window (a scripted run adds nothing to what its caller reads) unless given. A dump (`P`) also says how long it took, on stdout | `protekt-game: --slow-frame-ms wants a number of milliseconds (0 is off)` |
| `--situation-report` | `FILE` | G83: every 300 ticks, write to `FILE` (replaced) what the scripted commander knows and plans -- its scrap, its units, the pools, the script's phase, waves and holds. **G171, version 2 (`protekt-situation 2`): it says only what the side KNOWS.** The other side's units are `contact ID KIND X Y hp HP seen TICK stale TICK state seen\|stale`: one its radars reach is `seen`; one they lost is `stale`, at the place and with the hit points it was last seen with, and has no row once the tick is past `stale` (30 seconds after `seen`); one never reached has none. With `--no-fog` every living enemy is `seen`. (The file is renewed every 10 seconds, so read `stale` against `tick`.) The side's own counts are `event hits_taken N`, `event built N`, `event destroyed N`, `event base_hits N`; its minimums `maintain KIND have N want M`; **G172:** `situation NAME 0\|1`, one for each of the six [situations](#the-situations-and-the-numbers-that-tune-them); its task groups `group slots N filled N state home\|out units ID... name NAME`; the units nothing owns `reserve N`. **With `--watch`** there is one for each side, `FILE.human` and `FILE.alien` (`side player` and `side enemy`), each what that side alone knows. The whole grammar is in `include/protekt/app/situation_report.hpp`. G136: `own-count NAME N deployed M` lines (one per kind it holds, enum order) count an asset under its plain kind -- a deployed turret is a `turret` with `deployed` raised -- before the unchanged per-unit `own ID KIND ...` rows. Plain lines, fixed order, no floating point: readable by a person and parseable by a machine |
| `--script-trace` | `FILE` | G90: WHY NOTHING HAPPENED. Every think of the alien scripted commander (every 30 ticks) writes one plain line per script thing -- each wave, each hold, the economy's deploy, mine and build -- saying what it is waiting for: `[4140] wave "the flank" after "first probe"  blocked: that wave has not started` (G95: a wave sent `when = "alien_seen"` says `waiting (nothing sighted, tick 4120)`). `-` is standard error. A thing that has ended (a wave sent, a wave whose units died, a hold full, the recycler deployed) says so once; a reload and a refused reload are in it (G128: a reload also says once what became of the economy -- `economy: kept (no table)`, `economy: build stopped (empty list)` or `economy: build [scavenger, tank]`; G169: and of the minimums -- `maintain: kept (no table)`, `maintain: stopped (empty table)` or `maintain: scavenger 2, tank 6`). G187: a turret given a `stance` says once that it has none -- `stance: turret 12 ignores the side's "seek": a turret stands` (or `its group's`). G150: with `--afterlife`, one line a frame while the seat is dead -- the keys the free camera was given (scancodes, `+` pressed, `-` let go), the keys it holds, the seconds it flew by, the eye, and what the reader of `X` was given and answered. G97: the first line says which script is live (`script: alien side scripted, human side ignored (you are playing human)`). G164: a scavenger or a recycler whose ground a unit stands on says so once a second for as long as it waits: `deploy waits: the spot (17,150) is held by unit 11: unit 14 at tile (16,150)`. G190: a producer with no room for the unit it has finished says who it moves -- `sweep: scavenger 12 (182,147) -> (182,150) for tank at (184,146)` -- or, once, who will not go: `sweep: refused, deployed scavenger 12 holds (182,147): tank waits for room at factory 14`. Integers only, fixed order. Off (no flag): nothing is written and the battle is byte-identical G195: a standing service truck that turns to a new patient says so, once per change of patient: `repair: truck 12 turns to face tank 7` |
| `--click` | `FRAME left\|right` (repeatable) | a mouse button pressed and released on that frame (1-based), at the crosshair: in the edit mode, a brush stroke or a placement with nobody at the mouse | `protekt-game: --click wants a frame number (1-based) and left or right` |
| `--look` | `FRAME DX DY` (repeatable) | that much mouse motion, in pixels (right and down positive), on that frame (1-based): turns the edit mode's free camera, or the view in a battle, to another patch of ground | `protekt-game: --look wants a frame number (1-based) and two numbers: the mouse's motion right and down, in pixels` |
| `--wheel` | `FRAME N` (repeatable) | turns the mouse wheel `N` notches on that frame (1-based; negative turns it down), so a capture can change a tool's kind with nobody at the wheel -- in the edit mode a wheel step picks the height the flatten tool sets, and the scenery or ground kind the brush paints (G78) |

### Sound and window

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--fullscreen` | none | start in full screen | `protekt-game: --fullscreen needs a window; --headless has none` (only when `--headless` came earlier on the line) |
| `--no-sound` | none | never open the sound device. Headless runs never open one anyway, so there it changes nothing | none |
| `--press` | `f11`, `ctrl+q` or `alt+enter` | presses that key; `ctrl+q` quits at once: `protekt-game: Ctrl+Q, so quitting at frame 0, tick 0` (exit 0). See the discrepancy note: the key is pressed on EVERY frame | `protekt-game: --press wants one of f11, ctrl+q, alt+enter` |

### Can this device present

`--gpu list` knows which devices there are; only a window finds out whether one can put a picture on this
desktop. `--gpu check [NAME]` (G192) opens a HIDDEN window on the device, makes a swapchain as a game would,
and says what happened on stdout. It needs no mission and starts no battle, and it runs in a child process,
so a driver that crashes or hangs (60 s) is an answer too. Nothing is presented: it proves the swapchain, not
that a person sees the frame.

```
$ protekt-game --gpu check
OK: llvmpipe (LLVM 19.1.7, 256 bits) can present
$ protekt-game --gpu check 1060       # a driver that refuses this session
FAILED: NVIDIA GeForce GTX 1060: vkCreateSwapchainKHR failed: VK_ERROR_INITIALIZATION_FAILED (-3) -- the driver would not make a swapchain
It draws without a window, so what fails is presenting to this desktop: try SDL_VIDEO_DRIVER=x11 before the command (an X11 client), or another --gpu
[exit 4]
$ protekt-game --gpu check nosuch
protekt-game: --gpu check: no Vulkan device matches 'nosuch'; there are: 'llvmpipe (LLVM 19.1.7, 256 bits)'
[exit 2]
```

The second line is there only when the device draws without a window; under X11 it names another `--gpu`
alone. With no Vulkan at all the answer is `--gpu list`'s, and exit 4.

### Diagnostics

`--log-spawns` (above), `--capture` (above) and `--gpu` (above) are the diagnostics. The line
`protekt-game: headless on llvmpipe (LLVM 19.1.7, 256 bits)` names the device a headless run used, and
`protekt-game: wrote ... hash H` carries the sim's state hash: two runs with the same seed, the same
flags and the same frame count print the same hash.

Unknown flag (exit 2): `protekt-game: unknown option '-x'`.

---

## protekt-launcher

```
protekt-launcher                      the window
protekt-launcher --print [SELECTIONS] the command line, and nothing else
protekt-launcher --list-missions
protekt-launcher --list-gpus
```

G191. It COMPOSES a `protekt-game` command line and runs it. It has no option of its own for the game,
reads and writes no settings file, and starts the same every time. What it knows it learns by running the
two binaries beside it (G192): `protekt-map missions` for the `missions/` of the working directory, else the
one next to the executable; `protekt-game --gpu list`; and `protekt-game --list-times`. It links SDL3 and no
Vulkan. G194: each of them has 2 seconds to answer, in the window and in the text modes alike; one that has
not is stopped, and what it would have said is "not known". The window is up and takes keys meanwhile (`Enter`
waits for the missions). With no list of times, TIME OF DAY and DAY LENGTH are grey and say why.

**In the window**: up/down or `J`/`K` move, `Tab` goes from missions to devices to options, left/right
change the option the keys are on, `Enter` launches, `X` turns the X11 client on and off, `V` checks the
device, `C` prints the command on stdout, `Esc` quits. The command under the lists is the one `Enter` runs, and it is printed
first: `protekt-launcher: running: <the line>`. While the game runs the launcher takes no keys; told to
quit, it goes when the game does. A game that ends with anything but 0 leaves its last ten lines of
stderr on the screen under its command until a key is pressed (they are on the terminal too).

**`MODE`** (G196) is the first option: `human`, `alien` and `watch` are all on the row, the chosen one in
brackets (`[human] alien  watch`; `<human>` while the keys are on the row). `human` adds no flag, `alien`
adds `--alien` and `watch` adds `--watch`.

**`V`** (G194) runs `protekt-game --gpu check NAME` for the device that is selected (no NAME for the game's own
pick), with the driver that would be pinned and as an X11 client if that is on, and shows the answer in a strip
over the command: `OK: ... can present`, or the driver's words and what to try. `no answer` means that it did
not end in 2 seconds; a card that was asleep may answer the second time, and the same command typed in a
terminal waits for longer. The strip goes when another device or client is chosen, for it says nothing of that one.

**The X11 client** is `SDL_VIDEO_DRIVER=x11` in the game's environment, for NVIDIA's own driver, which can
refuse to make a swapchain on Wayland. The launcher says so when the device it would get is that driver's
and the session is Wayland (`XDG_SESSION_TYPE=wayland`, or `WAYLAND_DISPLAY` set). A device whose name an
earlier one hides gets its driver pinned the same way (`VK_ICD_FILENAMES=...`, as `--gpu list` prints it).

```
$ protekt-launcher --print --scenario missions/contest --watch --time-of-day dusk --x11
SDL_VIDEO_DRIVER=x11 build/protekt-game --scenario missions/contest --watch --time-of-day dusk
$ protekt-launcher --print --scenario missions/atlantis
protekt-launcher: no mission 'missions/atlantis'; there are: missions/contest missions/easy
[exit 2]
```

`--print` opens and starts nothing. It asks `protekt-map` about a `--scenario` and `protekt-game` about a time
of day or a day length; when the one it needs is not there to ask, it prints the line and says on stderr that
nobody checked it. A device's name is passed on as given, so it works on a machine with no Vulkan. Exit status: 0; 1 nothing to list; 2 a bad command line; 4 no window. `--list-gpus`
exits as `protekt-game --gpu list` does.

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--print` | none | opens no window: prints the command the selections below make | none |
| `--list-missions` | none | opens no window: every mission, `[checks clean, watchable]`, `[checks clean, not watchable]` or `[REFUSED]` with `protekt-map`'s complaint, and its `about` and `lesson` | `protekt-launcher: no mission in missions/ of the working directory or next to the executable (DIR)` (exit 1) |
| `--list-gpus` | none | opens no window: every device, `*` on the one a run with no `--gpu` picks, and the command that picks each | the game's own complaint, with its exit code |
| `--scenario` | `DIR` | with `--print`: the mission | `protekt-launcher: no mission 'DIR'; there are: ...` |
| `--alien` | none | with `--print`: play the alien side | `protekt-launcher: --alien and --watch are one choice, and may be given once` |
| `--watch` | none | with `--print`: watch both sides' scripts | as `--alien`; and `protekt-launcher: --watch watches a mission's scripts, and no --scenario was given` |
| `--fog` | none | with `--print`: fog of war on | `protekt-launcher: --fog and --no-fog are one choice, and may be given once` |
| `--no-fog` | none | with `--print`: fog of war off | as `--fog` |
| `--gpu` | `NAME` | with `--print`: the device, not looked up | `protekt-launcher: --gpu wants a device's name; --list-gpus prints them` |
| `--time-of-day` | `NAME` | with `--print`: one that `protekt-game --list-times` prints | `protekt-launcher: --time-of-day wants one of dawn, morning, noon, afternoon, dusk, night, got 'NAME'` |
| `--day-length` | `MINUTES` | with `--print`: in the bounds `protekt-game --list-times` prints (the window offers eight) | `protekt-launcher: --day-length wants whole minutes from 1 to 1440, got 'X'` |
| `--fullscreen` | none | with `--print`: start in full screen | none |
| `--x11` | none | with `--print`: puts `SDL_VIDEO_DRIVER=x11` before the command | none |

A selection without `--print` is refused: in the window they are made in the window.

---

## protekt-sim

```
protekt-sim [--seed N] [--ticks N] [--commander none|scripted|utility]
            [--status-period N] [--replay FILE] [--replay-out FILE]
protekt-sim --dump FILE
```

The built-in skirmish with no picture, printed as a text log on stdout. Every flag takes a value.
Defaults: seed 42, 900 ticks, status every 60 ticks, scripted commander on both sides. Any problem
prints `protekt-sim: <reason>` to stderr and exits 2 (a bad or missing replay file exits 3).

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--seed` | `N` | the world seed (ignored when `--replay` is given: the replay carries its own) | `protekt-sim: bad --seed value 'abc'` |
| `--ticks` | `N` (0 to 1000000) | how many ticks to run | `protekt-sim: bad --ticks value '1000001'` |
| `--commander` | `none`, `scripted` or `utility` | who gives orders. `none`: nobody does. `scripted`: both sides. `utility`: scripted player against the utility AI as the enemy. Ignored when `--replay` is given | `protekt-sim: bad --commander value 'bogus' (none\|scripted\|utility)` |
| `--status-period` | `N` (0 to 4294967295) | a `status unit` line for every unit every `N` ticks; `0` prints events only | `protekt-sim: bad --status-period value '99999999999'` |
| `--replay` | `FILE` | run the battle a replay file describes (its commands stand in for the commanders) | `protekt-sim: cannot read replay 'FILE'` / `protekt-sim: bad replay 'FILE': <reason>` (both exit 3) |
| `--replay-out` | `FILE` | after a live run, write the seed and every order of both sides to `FILE` | `protekt-sim: cannot write replay 'FILE'` (exit 1, after the log was printed) |
| `--dump` | `FILE` | replay a dump `protekt-game` wrote when `P` was pressed (G23): the battle rebuilt from the file's own map and composition, its command log fed in from tick zero, stepped to the dumped tick, and the state hash compared with the file's. Prints `protekt-sim: tick T hash H matches the dump: the same battle` and exits 0; every flag but `--trace-unit`, `--trace-from` and `--trace-out` is ignored | `protekt-sim: tick T hash H does NOT match the dump's H2` and the first state line that differs (exit 1); `protekt-sim: cannot read dump 'FILE'`, `protekt-sim: bad dump 'FILE': <reason>`, `protekt-sim: dump 'FILE' cannot be replayed: <reason>` (exit 3) |
| `--trace-unit` | `ID\|all` | with `--dump` (G30): THE TRACE. One line per tick, from tick zero, for that unit (`all`: every unit): its position, velocity, route (`next`, the waypoint it names, `stall`, `strays`, `fail`), the planner's view of its leg, and every step the mover refused, with the tile and the reason (`impassable`, `drivable`, or a friend). The field list is `trace_line`'s (`include/protekt/sim/trace.hpp`). Off by default, and then costs nothing; the battle and its hash are the same with it on | `protekt-sim: bad --trace-unit value 'X' (a unit id, or all)` (exit 2) |
| `--trace-from` | `N` | with `--trace-unit`: print the trace from tick N on (default 0); the replay still runs from zero | `protekt-sim: bad --trace-from value 'X'` (exit 2) |
| `--trace-out` | `FILE` | with `--trace-unit`: write the trace to FILE instead of standard output (it then does not mix with the replay's own lines) | `protekt-sim: cannot write trace 'FILE'` (exit 3) |

Missing value: `protekt-sim: missing value for --seed`. Unknown argument, including a stray
positional: `protekt-sim: unknown option 'extra'`.

---

## protekt-render

```
protekt-render [--seed N] [--width N] [--height N] [--out FILE] [--gpu NAME] [--list-gpus]
```

One frame of terrain for a seed, rendered with no game around it (no units, no HUD, no camera
control), written as a PPM. It goes through the same edge-smoothing pass as the game's frames and has
no flag to turn it off: to compare, use `protekt-game --no-fxaa`. Defaults: seed 42, 640x400, `frame.ppm`. **There is no camera flag here:
no `--look-yaw`, no `--look-up`.** To aim at the sky, use `protekt-game`.

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--seed` | `N` | the world seed | `protekt-render: --seed wants an unsigned integer, got 'abc'` |
| `--width` | `N` (positive) | frame width | `protekt-render: --width wants a positive integer, got '0'` |
| `--height` | `N` (positive) | frame height | `protekt-render: --height wants a positive integer, got '0'` |
| `--out` | `FILE` | where to write the PPM | `protekt-render: could not write 'FILE'` (exit 1) |
| `--gpu` | `NAME` or `list` | the Vulkan device to use (chosen as in `protekt-game`: driver, then device; `list` = `--list-gpus`) | `protekt-render: cannot create a renderer: no Vulkan device matches 'NAME'; available: '...'` (exit 4) |
| `--list-gpus` | none | print the devices and exit: the same text as `protekt-game --gpu list` (G179) | `protekt-render: no Vulkan device: <reason>` (exit 4) |

Missing value: `protekt-render: --seed needs a value`. Unknown: `protekt-render: unknown option '-x'`.

---

## protekt-map

```
protekt-map [--seed N] [--size N] [--chunk CX CY]
protekt-map gen --seed N [--size N] [--out PATH]
protekt-map draw MAP.map [--out PATH.png]
protekt-map check MAP.map|DIR
protekt-map missions [DIR]
protekt-map save MAP.map [--out PATH]
protekt-map scenario [--out PATH]
```

`save` writes through `app::save_map_file`, which is also what the game's edit mode (`protekt-game --edit`, G21)
saves through: ONE writer, one set of refusals, whichever of the two wrote the file.

Prints `seed 0x..  chunk (cx,cy)  SxS`, then the top-left `S` by `S` tiles of the chunk as ASCII
(`~` deep water, `-` shallow, `.` flat, `+` rising, `^` high), then `hash 0x...`, which is the world's
region hash at `(CX+1, CY+1)`. Defaults: seed 1, size 32, chunk (0,0). A chunk is 64 tiles a side.
Any `int` chunk is accepted, including `2147483647` and `-2147483648`. The hash covers every chunk in
`[0, CX+1) x [0, CY+1)`, so it costs time proportional to that area: a large positive `CX` *and* `CY`
runs for a very long time, while a coordinate of `-1` or below makes the region empty and the run instant.

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--seed` | `N` | the world seed (default 1, not 42) | `protekt-map: --seed wants an unsigned integer, got 'abc'` |
| `--size` | `N` | how many tiles to print per side; clamped to 2..64; when a request above 64 is clamped, ONE line on stderr (stdout stays the chunk) says a chunk is 64 tiles and `--size` is its side, and names `protekt-map gen --seed N --size N --out FILE` for a map document | `protekt-map: --size wants an integer, got 'abc'`; a number that parses is clamped, not refused (`--size 1` prints 2, `--size 9999` prints 64), but one that does not fit an `int` is refused |
| `--chunk` | `CX CY` | which chunk | `protekt-map: --chunk wants two integers, got 'a' 'b'` |
| `--out` | `PATH` | (`gen`, `draw`, `save`, `scenario`) where to write: `gen` writes the map document there (stdout when absent), `scenario` the template scenario (G89: every table and key the scenario parser accepts, each with a comment; it parses, and is the same bytes every time; stdout when absent), `draw` the PNG (default: the map's name with `.png`), `save` the map document (default: back over the file it loaded) | `protekt-map: --out needs a value`; `protekt-map: cannot write PATH` |

### Maps as text (M6)

A map is a document: a TOML-subset header plus rasters of letters and integers, readable and editable
in a text editor (`include/protekt/app/map_file.hpp` is the format). `gen` writes the world of
`--seed` (from tile (0,0), cropped to `--size`, 2..256, default 256: the world `protekt-game --seed N` plays,
its two bases included; `protekt-game` says `world WxH tiles` when it loads one, and a dump's header says `map-size WxH`) with the seed recorded in `[map]`; two runs of
one seed write byte-identical files. `draw` loads a map and writes a PNG, 8 pixels a tile: ground shaded
by height, cliffs (a rise too steep to climb) as black lines, impassable ground hatched red, craters
blue-black, named places boxed yellow, spawns as a green (player) or red (enemy) disc, pools as a white
ring (the in-game map's and the radar's mark for one). `check` loads a map and prints what it holds.
G175: `check DIR` reads a MISSION DIRECTORY as a battle would, refuses what a battle would refuse
(exit 2), and says what each side's doctrine is: [the doctrine](#the-doctrine-which-plan-next).
G192: it says what the game will do with the mission too: `watchable: yes`, or `watchable: no (WHY)` with
the game's own refusal of `--watch`; and `layouts: a, b`, the names `--layout` takes, when its plan has
`[script.layouts.NAME]` (a plan with a script a side says whose: `layouts: a, b ([script.alien])`).

`missions [DIR]` (G192; DIR is `missions` when it is left out) lists every directory in DIR the game can
play, a line each on stdout: its name, the `about` of its `mission.toml`, and `watchable` or `not watchable`,
two blanks between them. A mission needs no `mission.toml`: its line says `(no mission.toml)`. A directory
with a `map.map` or a `mission.toml` that `check` refuses is not listed; the refusal is a line on stderr.
Exit 0; 1 when there is nothing to list; 2 when DIR cannot be read. What it passes is what `check` passes:
a script's points are still held to the ground when the battle opens.

```
$ protekt-map missions
contest  Both sides build, attack, are beaten back, and come again.  watchable
easy  The alien stands up a small economy beside its base, keeps two scavengers digging, and does not attack.  watchable
```

`save` (G20) loads a map and writes it back: THE ROUND TRIP the editor is built on. A file in canonical
form -- what `gen` and `save` write, and what the Proving Ground is -- comes back byte for byte and
`save` says `(unchanged)`. A file that is not (keys out of order, no spaces round `=`, CRLF, a missing
`climate`, a `#` in a digit mask) comes back with the same meaning in canonical form, and `save` says
`(rewritten in canonical form from line N)`. The comment lines that open a file are kept verbatim; a
comment anywhere after `[map]` is something the document cannot hold, so `save` REFUSES the file
(`protekt-map: FILE: line N: a comment after [map] would be lost by a save ...`, exit 2, nothing
written) rather than drop it. The file is replaced whole: written beside itself, then renamed.

A `[[pool]]` (`x`, `y`) is a biometal pool on that tile (G20). A map that names any pool has exactly
those; a map that names none keeps the pools its seed lays, as before. Two pools on one tile, or one on a
`[solid]` tile, are refused with the line. A file that does not load is refused with `protekt-map: FILE: line N: ...` and
exit code 2. `assets/maps/proving_ground.map` is the authored example, with its picture beside it.

An unknown option, a bad number, or an option missing its value is refused with exit code 2 and
nothing on stdout. A missing value reads `protekt-map: --seed needs a value` (likewise `--size`,
`--chunk`), an unknown option `protekt-map: unknown option '-x'`:

```
$ protekt-map --seed abc --size 4 ; echo $?
protekt-map: --seed wants an unsigned integer, got 'abc'
2
$ protekt-map -x --size 3 ; echo $?
protekt-map: unknown option '-x'
2
```

---

## protekt-measure

```
protekt-measure [TICKS]
```

No flags: one optional positional, the tick count (default 2400). It runs five arms (placebo enemy,
scripted, utility enemy, utility player, utility vs utility) over ten fixed seeds and prints units
lost and first contact per seed, then a total per arm. It runs for a while at the default.

```
$ protekt-measure 600
commander measurement, 600 ticks, 10 seeds, scenario skirmish(seed)

placebo enemy -- the enemy side gets NO orders at all
  seed 7  units lost: player 0, enemy 0   first contact 595   first kill never
  seed 11  units lost: player 0, enemy 0   first contact never   first kill never
  ...
  TOTAL: player lost 0, enemy lost 0, seeds where anything was fired at all: 1/10
```

(the other four arms follow; their totals at 600 ticks are 19/16, 18/5, 5/15 and 9/3, player lost / enemy lost.)

A non-number or an empty string prints `usage: protekt-measure [ticks]  (default 2400)` and exits 2;
anything starting with `-` (a negative number included) prints `protekt-measure: unknown option 'X'`
and exits 2. A number followed by junk is accepted (`5x` ran 5 ticks), and a second argument
is ignored.

---

## protekt-meshcost

No flags and no arguments: any arguments are ignored. It times the radar's wireframe at four grid
steps and the whole frame around it, prints the table, and exits 0 (about five seconds here). It
asserts nothing.

---

## protekt-atlas-gen

```
protekt-atlas-gen [--seed N] [--out PATH]
```

Writes the 512x512 texture atlas as a PNG. Defaults: seed 1 (the game's own) and `assets/atlas.png`,
relative to the working directory, so run it from the repo root. The default seed reproduces the
committed `assets/atlas.png` byte for byte (checked with `cmp`).

| flag | argument | what it does | refusal |
|---|---|---|---|
| `--seed` | `N` | picks the camo and metal patterns | `protekt-atlas-gen: --seed needs a whole number` (exit 2) |
| `--out` | `PATH` | where to write the PNG | `protekt-atlas-gen: cannot write PATH` (exit 3) |

Anything else prints `protekt-atlas-gen: unknown option 'X' (try --help)`, and a flag missing its
value `protekt-atlas-gen: --seed needs a value`; both exit 2. Success prints `protekt-atlas-gen: wrote PATH (512x512, seed 1)`.

---

## Recipes

All run from the repo root with `build/` built. The captures here use seed 42 and seed 7.

### 1. Capture a frame, headless

```
$ protekt-game --headless --frames 3 --seed 42 --capture /tmp/f.ppm
protekt-game: headless on llvmpipe (LLVM 19.1.7, 256 bits)
protekt-game: wrote /tmp/f.ppm (1280x720, tick 3, hash 15175589382717783187)
```

The file is a P6 PPM, 2764816 bytes. Run it twice and `cmp` finds no difference. `--width 640
--height 360` gives a 640x360 frame of the same tick and the same hash.

The sky captures below came out identical at `--frames 1`, 2 and 3 (seed 7, moon: 9966 pixels each).
Not re-measured here, and from an earlier slice's notes rather than from this reference's runs: on frame 1
the session turns the spawn heading after the aim is computed, so scripted aiming of ORDERS (`--nav`,
`--key`) on frame 1 may land off-screen; put those on frame 2 or later.

**Aiming at the sky.** The sun and the moon are fixed in the world. `--look-yaw` is an OFFSET from the
camera's own heading, not a compass bearing, and the heading at the start depends on the seed. The
world bearings are 70 degrees for the moon (elevation 28) and -139 degrees for the sun (elevation 58),
so the flag is `bearing in centiradians minus the start heading`. Measured, with the disc counted by
its own colour in the PPM:

| seed | body | flags | disc pixels | bounding box (x0..x1, y0..y1) |
|---|---|---|---|---|
| 7 | moon | `--look-yaw 122 --look-up 49` | 9966 | 586..698, 228..341 |
| 7 | sun | `--look-yaw -243 --look-up 101` | 4378 | 605..679, 245..320 |
| 42 | moon | `--look-yaw 6 --look-up 49` | 10053 | 630..742, 227..340 |
| 42 | sun | `--look-yaw 278 --look-up 101` | 4388 | 602..677, 245..320 |

```
$ protekt-game --headless --frames 3 --seed 7 --look-yaw 122 --look-up 49 --capture /tmp/moon.ppm
protekt-game: headless on llvmpipe (LLVM 19.1.7, 256 bits)
protekt-game: wrote /tmp/moon.ppm (1280x720, tick 3, hash 406304520045208418)
```

Seed 7 starts facing bearing 0 (+z), so the world bearings work directly: 122 and -243 are 70 and -139
degrees in hundredths of a radian. Seed 42 starts facing about 116 centiradians (66 degrees; inferred from where the disc lands), so
the moon is nearly dead ahead at `6` and the sun is `-243 - 116 = -359`, i.e. `278` the other way
round (the yaw wraps). With another seed, sweep `--look-yaw` in steps of 40 and look for the disc;
`--look-up 49` and `101` are the elevations of the moon and sun in the same units.

`--look-up` is unsigned, so the view can be lifted but not lowered: `--look-up -5` is refused. A
negative `--look-yaw` is fine.

### 2. Run a scripted scenario

A scenario is a list of `[[group]]` tables. Each needs `kind` (a quoted name), `count` (1 to 64),
`dx` and `dy` (-32 to 32); all four are required. Both sides get the same list, the alien side mirrored.
There must be a `tank`: the first one is the one you drive. Up to 100 units a side (G132: the one cap, `sim::kMaxSideUnits`, for what a side opens with AND for what it makes -- a producer at the cap idles; G147: only units you can command count, so a deployed turret does and a building or a deployed scavenger does not). The kinds are
`tank`, `turret`, `factory`, `hover_tank`, `mortar_bike`, `rocket_tank`, `scavenger`, `recycler`,
`deployed_recycler`, `scout`.

**Each side its own forces (G99).** Write `[[human.group]]` and `[[alien.group]]` INSTEAD of `[[group]]`
(never both: the file is refused, naming both lines): the same keys, each side its own list, in
written order, 1 to 64 a group and 100 a side. A per-side `dx`/`dy` is measured from THAT side's own
base and is **not** mirrored (the alien's `[[group]]` offsets are). `player = true` marks the unit
the human drives: at most one a side, `count` left out means 1, and the kind must be one that can
move (G101: a `scout`, `scavenger`, `turret`, `recycler`, `rocket_tank`... -- an unarmed seat moves
and does not shoot; a `factory` or `deployed_recycler` is refused by name). It marks the seat on both sides in a shared
`[[group]]`; the alien's seat is an ordinary unit. A side with no mark drives its first tank, and a
`force` class may not replace a marked `tank` (mark a `hover_tank`). `protekt-map scenario` shows
the tables as commented examples.

The two sides are named **`alien`** and **`human`** everywhere in a scenario file (G92): the tables
`[human]` and `[alien]` (how each side opens), and a wave's `to`: `"human"` or `"alien"` (an attack
on the nearest unit of that side; `"human"` may not also be a point's name). G121: `to = "enemy"` is
also a value -- RELATIVE, the side the script's own section is NOT (human in `[script.alien]`, alien
in `[script.human]`, and in `[script]` -- which is the side you are NOT driving -- the side you
drive). A wave that names its OWN side (`to = "human"` in `[script.human]`, or in a `[script]` that
`--alien` made the human's) is **refused** with its line, saying to write `to = "enemy"` or move the
wave; for `[script]` that happens when the battle is built. A point of the same name still wins the
word. The old words `[player]` and `[enemy]` (tables) are **refused**, and the refusal says what the
word is now:

```
protekt-game: --scenario old.toml: line 74: the table '[enemy]' is now '[alien]': the sides are called alien and human in a scenario file
```

`protekt-map scenario` writes a template that uses the new names.

**Two scripts in one file (G97).** A script is what the side you are NOT driving does. Write one per
side, as two sections of the same file, each taking everything `[script]` takes -- `points`
(`[script.alien.points]`, `[script.alien.points.of.alien]`, ...), `economy`, `[[script.alien.waves]]`,
`[[script.alien.holds]]`, `[script.alien.layouts.NAME]`, and the same with `human` for the other:

```toml
[script.alien]                    # runs when you play the human side
[script.alien.points]
ridge = [180, 170]
[[script.alien.waves]]
name  = "probe"
to    = "ridge"
units = ["tank", "tank"]
at    = 900

[script.human]                    # runs when you play with --alien
[script.human.points]
ridge = [30, 30]                  # a name belongs to its own section: the two may reuse one
[[script.human.waves]]
name  = "scouting"
to    = "ridge"
units = ["scout"]
at    = 600
```

**The section for the side you are driving is ignored.** Playing human, `[script.human]` does nothing
and `[script.alien]` runs; with `--alien` it is the other way round. The decision is made in ONE
place, `sim::choose_script` (`src/sim/scenario.cpp`), called where the battle is built, where a dump
is replayed and where a reloaded script is applied; everything downstream reads the one live script.
The sim never sees the ignored section. G152: the same call seats you (`ScenarioData::alien_chair`), so
the script that runs and the units it runs are one decision. A scripted commander's order for a unit of
the other side is refused and said once a unit on the trace (`[30] order refused: the human commander
named unit 5 (recycler), which is the alien side's`); in a `--watch`, on the output. `--script-trace` opens with one line naming which is live:

```
script: alien side scripted, human side ignored (you are playing human)
```

(`script: human side scripted, alien side ignored (you are playing alien)` with `--alien`; a side with
no section says `has no script` / `not scripted`; a file with plain `[script]` says
`script: [script] scripts the alien side (you are playing human)`.)

**`[script]` still works, unchanged:** `[script]`, `[script.points]`, `[script.economy]`,
`[[script.waves]]`, `[[script.holds]]` and `[script.layouts.NAME]` script whichever side you are not
driving, as they always did. A file spells its script ONE way: a header of each spelling in the same
file is refused, naming both lines:

```
line 9: '[script.alien.points]' cannot share a file with '[script]' (line 7): write the script as [script] (the side you are not driving) or as [script.alien] and [script.human] (one section for each side)
```

Each section is checked as `[script]` is: a wave's `after` names a wave of the same section, a point
a point of the same section. Both sections are read and checked when the file loads, whichever side
you drive; the ground checks (a point on the map, a deploy site) are made on the live one. One wart,
G121 fixed `to`: "human" and "alien" are absolute, "enemy" is relative, and naming your own side is
refused. `when = "alien_seen"` is likewise "the scripted side sights
the other", spelled for the alien.

**A plan (G174): a file that is swapped in and never opens a battle.** With `--watch-script`, a file
with no `[[group]]` (nor `[[human.group]]` / `[[alien.group]]`) is read as a PLAN: the script tables
and nothing else. What sets up a battle (`[human]`, `[alien]`, `[fog]`, `[[scrap]]`, a seed, a light)
is refused by name and line, and so is a wave's `at` -- a plan may go live at any moment, so it counts
from that moment, with `delay`. A plan with no wave, hold, task group, layout, economy or minimums is refused too: an empty or
half-written file never disarms a side. In a game it may be `[script]` or the scripted side's own section;
in a `--watch` it needs both sections. `--scenario` refuses to open a battle on one (`the file has no
[[group]]`). A plan with no `[script.economy]` keeps the live economy, as any reload does.

```toml
[script.points]
ridge = [88, 74]

[[script.waves]]
name  = "first probe"
delay = 900            # 30 s after this plan goes live, whenever that is
to    = "ridge"
units = ["tank"]
```

**Minimums (G169): how many to keep, and then stop.** `build = [...]` goes round for ever; the only
end it has is the cap of 100 a side. `[script.maintain]` (`[script.alien.maintain]`,
`[script.human.maintain]`) says how many instead:

```toml
[script.alien.maintain]
scavenger = 3      # the order of the lines IS the priority: the first one short is built first
turret    = 4
tank      = 6
```

An idle producer is given the first line that is short. A side HAS what stands, in either form (a
deployed scavenger is a scavenger, a turret with its gun up is a turret), and what its queues already
hold, so two factories never both fill one gap. One that is lost is built again.

- **A line that waits for scrap is waited for.** Nothing below it is ordered, and nothing of `build`,
  while the bank cannot pay for both: a cheaper kind at a second factory would spend the scrap for ever.
- **A kind dearer than the store can hold is passed over** (a tank is 55, a store with no deployed
  scavenger holds 40), until the store grows. It does not hold up the lines below it or the `build` list.
- **With `build` as well**, the minimums come first and the list runs only while none is short. With no
  `build`, the side stops there.
- **At a reload** the table behaves as `[script.economy]` does, and apart from it: no table keeps the
  live minimums, a table replaces them whole, an empty table stops them.
- A wave `from = "built"` may ask for a kind a minimum makes. What it sends still counts while it lives.
- Refused by name and line: a kind no factory's queue takes (`factory`), a kind twice, a count below 1,
  a total over 100.
- **Another gun (G199)**: `turret:rocket = 2` keeps two turrets that carry a ROCKET, at the rocket's price (45, where the
  turret gun's is 40). It is a line of its own, counted apart: beside `turret = 2` it makes four turrets, and a rocket
  turret is never one of the `turret = 2`. Two kinds have a choice today: a turret (`turretgun`, its own, or
  `rocket`) and, since G200, a mortar bike (`mortar`, its own, or `bouncer`: `mortar_bike:bouncer = 2`);
  any other is refused by name and line: `'turret' cannot carry 'mortar': it may carry turretgun (its own) or rocket`.
  The trace and the situation report (`maintain turret:rocket have 1 want 2`) name the line as written. To START with them,
  write `weapon = "rocket"` in a `[[human.group]]` or `[[alien.group]]`; a shared `[[group]]` does not take it.

`--script-trace` says where it stands, on change only: `maintain: scavenger 1 of 3, building`, then
`maintain: all kept`. The first number is how many STAND. Instead of `building` it may say
`waiting for scrap (55)`, `waiting for a producer`, `waiting: no producer stands` or
`side at its unit cap (100)`; and once, `maintain: tank passed over: it costs 55 and the store holds 40`.

**Task groups (G170): a formation with a name.** (Not your F1-F10 groups.) A plan can say "the strike
group", gather it, and send it as one:

```toml
[script.alien.groups.strike]
units = ["tank", "tank", "tank", "scout"]
home  = "ridge"          # a point; optional

[[script.alien.waves]]
name  = "the push"
delay = 1800
who   = "strike"         # instead of `units` and `from`
to    = "enemy"
why   = "break the turret line before he mounts more"
```

Every unit of the scripted side belongs to ONE of these at a time: a hold, a task group, a wave that
named its `units`, or **the reserve**, which is everybody else.

- **Filling.** Once a think, after the holds, the groups are filled in the order they are WRITTEN: each
  empty slot takes the lowest-id reserve unit of its kind, never one that belongs to something else. A
  member that falls at home is replaced the same way.
- **Home.** A member is sent to `home` once, each to its own place, as a hold's units are. With no
  `home` it guards where it stood when it joined.
- **Going.** The wave sends whoever of the group is alive at its moment: SHORT rather than late, but
  never with nobody. While it is out it takes no new members. When all of it is dead, or a new plan
  goes live, it fills again. A later wave may send the same group on. With `every` it goes again when
  the ticks are up AND every slot is full.
- **`why`** is a line for the reader, on any wave. `--script-trace` and the situation report repeat it;
  it changes no order.
- **When a plan is swapped in**, a group of the same name keeps the units that still fit, and a hold at
  the same point keeps its own. Everybody else -- what lives of the old waves, the units of groups and
  holds that are gone, built units nobody wanted -- is in the reserve, for the new plan's holds and
  groups to take. Until something does, each keeps the order it has: a reload recalls nobody. (A wave
  `from = "built"` takes none that is out in the field.) A group that was out counts as home again, so
  what is left of it is sent to the new plan's `home`.
- Refused by name and line: `who` with `units` or `from`; a `who` that is no group; an unknown `home`;
  a name twice; no `units`; a building; a kind with no gun. A group that nothing in the plan could ever
  fill is not refused, but the trace says so.

The trace says, on change only: `task group "strike"  waiting for units: 2 of 4`, `full: 4 of 4`,
`out with wave "the push": 3 of 4 live`, `0 of 1, and nothing will ever fill it: bomber is in no build
list ...`; and when it goes, `wave "the push"  sent at tick 1800 to "human" with 3 unit(s): strike goes,
3 of 4: break the turret line before he mounts more`. In the situation report such a wave's row has
`who strike` before its `name`, and ends `why "..."`.

**When a wave is sent (G95).** A `[[script.waves]]` entry says exactly one of these, and a
wave that says two (or none) is refused by name and line:

| key | the wave is sent | needs |
|---|---|---|
| `at = 900` | 900 ticks into the battle (a clock) | |
| `after = "probe"` | `delay` ticks after the earlier wave `probe` was sent (a clock again) | `delay` (left out: at once) |
| `delay = 900` alone | 900 ticks after **this script went live** (G174): the battle's start for the one it opened on, the moment it was swapped in for another. With `every`, the first sending | no `at`, `after` or `when` |
| `when = "alien_seen"` | the first think at which the alien side **sights** a human unit (a cause) | nothing else; `delay` is refused |
| `when = "attacked"` | the first think after one of the scripted side's units was **hit** by the other side (a cause, G127) | nothing else; `delay` is refused |
| `when = "unit_built"` | the first think after one of the side's producers **finished a unit** (G162) | nothing else |
| `when = "unit_destroyed"` | the first think after one of the side's units **died** (G162) | nothing else |
| `when = "wave_lost"` | the first think at which every unit the wave named in `after` sent is **dead** (G162) | `after`; `delay` is refused |
| `when = "base_hit"` | the first think after one of the side's **buildings** was hit by the other side (G162) | nothing else |
| `when = "plan_done"` | every wave sent, every hold standing, nothing the plan sent still moving (G162) | nothing else |

`when` takes exactly these seven causes. `wave_sent`, the eighth event, is said with `after`, and a
[situation](#the-situations-and-the-numbers-that-tune-them) sends no wave: each is refused by name. Any
other word is refused with the list (`'when' is one of "alien_seen" (...), "attacked" (...), ... or
"plan_done" (...), got the string "..."`).

`when = "alien_seen"` is the first cause there is. Four things it decides, each of them in the trace:

1. **Once per wave.** A sighting that lasts for ten minutes sends the wave once, not every think.
   (There is no `repeat` yet: a wave that has been sent has no units left to send again.)
2. **A cooldown of 900 ticks (30 s)** between waves sent this way: the wave that goes on a sighting
   starts a clock, and another `when` wave waits it out, in the order the waves are written. So a
   single sighting does not empty the map in one tick. It is per commander, not a table; `at` and
   `after` waves are not held up by it.
3. **Per wave, not global.** Each wave says its own `when`; two waves can wait for the same sighting
   and go 900 ticks apart. A wave may come `after` one that was sent on a sighting.
4. **"Seen" is a SIGHTING:** a human unit one of the alien side's radars reaches now (or that hurt
   one of its units this tick). A human unit only *remembered* from earlier does not count: it is
   where a unit WAS, and a wave sent at a place nobody is in is what a clock already does. With
   fog off (`[fog] enabled = false` or `--no-fog`) every living human unit is known, so the wave goes on the first think. (A scenario
   with no `when` is untouched.)

```toml
[[script.waves]]
name  = "answer"
when  = "alien_seen"
to    = "human"
units = ["tank", "tank"]
```

With fog on (the default since G116), the human side is not attacked on a schedule by such a wave: it comes after a human
vehicle has been seen. `--script-trace` says why it has not gone yet:
`[4120] wave "answer"  when alien_seen  waiting (nothing sighted, tick 4120)` (or `only remembered`,
or `sighted, cooldown ends at tick N`), and when it goes, `sent at tick T ... with N unit(s), once`.

**`when = "attacked"` (G127).** The wave is sent on the first think after a unit of the scripted
side was damaged by the other side -- any unit, a building too, a kill as well as a scratch; which
one is not asked. It is the sim's own record of every hit (the one the `retaliate` and `defend`
stances read), counted per side (`Sim::hits_taken`, derived from the hits every step, so a dump
replays it; not part of the state hash). Once per wave; a hit that came before the wave was loaded
(a script reloaded in a battle already under fire) does not count -- it waits for the next. No
cooldown: two `attacked` waves go on the same hit. There is no `ally_attacked`: for a side's plan
every unit of the side is "us", so it would be this word twice. The trace while it waits:
`[4120] wave "reserve"  when attacked  waiting: nothing has been hit (tick 4120)`.

```toml
[[script.waves]]
name  = "reserve"
when  = "attacked"
to    = "gate"
units = ["tank", "tank"]
```

**The other five (G162).** Each sends its wave once, on the first think after the thing happened, with
no cooldown; what happened before the wave was loaded is not its cause, so after a reload it waits for
the next one. Nothing here is in the state hash: a dump replays them from the battle.

- **`unit_built`**: a factory or a deployed recycler of this side finished a unit. A building a
  Constructor put up is not that. With `from = "built"` the wave still needs a unit of its own kinds.
- **`unit_destroyed`**: a unit of this side was shot dead, by anyone; a building is a unit. One that
  was recycled did not die.
- **`base_hit`**: the other side hit a building of this side (a deployed turret or scavenger is a
  unit, not a building).
- **`wave_lost`**: `after` names the wave, which must be written earlier (or, at a reload, have been
  sent); without one it is refused: `wave "counter" is sent 'when' "wave_lost" and does not say which
  wave: name an earlier one with 'after'`. A wave not yet sent is not lost, and units a built wave
  still holds are not counted. A wave with `every` is lost the first time all it has sent so far are dead.
- **`plan_done`**: every wave has been sent (one with `every`: once), every hold is standing (each of
  its units alive and given its post, each turret with its gun up), and nothing the plan sent
  has moved for two thinks running (one second). A wave that never goes keeps the plan from ever being
  done. Waves that themselves wait for `plan_done`, and what comes `after` them, are not waited for.
  A scavenger out for litter, a scout and a guard in no wave were not sent by the plan and do not
  count. A tank that has stopped to shoot is not moving.

```toml
[[script.waves]]
name  = "counter"
when  = "wave_lost"
after = "first probe"
to    = "enemy"
units = ["tank", "tank"]
```

While they wait the trace says, for example, `[4120] wave "counter" after "first probe"  when
wave_lost  waiting: 1 of its unit(s) live (tick 4120)`.

`duel.toml`:

```toml
# One tank to drive, two turrets, mirrored for the alien side.
[[group]]
kind = "tank"
count = 1
dx = 0
dy = 0

[[group]]
kind = "turret"
count = 2
dx = 4
dy = 0
```

```
$ protekt-game --headless --frames 1 --scenario duel.toml --log-spawns
protekt-game: headless on llvmpipe (LLVM 19.1.7, 256 bits)
tick 0 status unit 1 tank side player pos 25.0 45.0 hp 100 stance idle
tick 0 status unit 2 turret side player pos 29.0 45.0 hp 150 stance idle
tick 0 status unit 3 turret side player pos 28.0 44.0 hp 150 stance idle
tick 0 status unit 4 tank side enemy pos 147.0 166.0 hp 100 stance idle
tick 0 status unit 5 turret side enemy pos 143.0 166.0 hp 150 stance idle
tick 0 status unit 6 turret side enemy pos 142.0 165.0 hp 150 stance idle
```

Exit 0. The second turret was asked for at (4, 0) and stands at (28, 44): the placement rule nudges
each unit to the nearest free passable tile. Without `--scenario` the built-in composition plays
(ten units a side; 22 unit lines are printed at seed 42).

What a bad file does (all before any window opens, exit 2, nothing played):

```
$ protekt-game --headless --frames 1 --scenario bad.toml     # count = 0
protekt-game: --scenario bad.toml: line 3: 'count' is 0, outside 1..64
$ protekt-game --headless --frames 1 --scenario empty.toml
protekt-game: --scenario empty.toml: the file has no [[group]]: a scenario needs units, 1..100 a side
$ protekt-game --headless --frames 1 --scenario missing.toml
protekt-game: --scenario missing.toml: cannot read 'missing.toml'
```

A file that parses but has no tank is the one scenario refusal that is exit 1, after the window
and device are up: `protekt-game: the scenario has no player tank to drive`.

#### The situations, and the numbers that tune them

G172. The alphabet a mission's doctrine will be written in is closed: eight EVENTS, which happen (the
seven causes of `when` above -- `alien_seen`, `attacked`, `unit_built`, `unit_destroyed`, `wave_lost`,
`base_hit`, `plan_done` -- and `wave_sent`), and six SITUATIONS, which are true or false now. There are
no conditions to compose; a mission may only change a number. A situation is
judged from what that side knows: by its manager when a [doctrine](#the-doctrine-which-plan-next) has a
rule for it, and as a `situation NAME 0|1` row of `--situation-report`.

| situation | is 1 while | its number (default) |
|---|---|---|
| `economy_ready` | a recycler is deployed and N scavengers are deployed on pools | `scavengers` (3) |
| `army_ready` | N armed vehicles are in the reserve, or in a task group that is not out. A deployed turret is no vehicle; a unit of a hold, or of a wave that names its `units`, is spoken for | `army` (6) |
| `defences_ready` | the live plan has holds and every slot of every one has a unit standing within 2 tiles of its seat, a turret with its gun up. A hold still waiting for its `from` wave counts too | none |
| `scrap_short` | the bank is under N | `keep_scrap` (40) |
| `base_threatened` | N hostile armed units are SEEN within `base_radius` tiles (30) of the base: the deployed recycler, or the side's base tile while there is none | `base_threatened` (3) |
| `harvester_sighted` | N hostile scavengers, in either form, are SEEN | `harvester_sighted` (1) |

SEEN is a contact whose `state` is `seen`; a `stale` one does not count. The numbers go in the
`mission.toml` of a mission directory, a table a side, every key optional:

```toml
[thresholds.alien]
scavengers = 2
base_radius = 40

[thresholds.human]
army = 10
```

A count is 1..100, `base_radius` 1..256, and `keep_scrap` may be 0 (never short). An unknown name is
refused with the list, before any window opens: `mission.toml: line 2: 'armmy' is no threshold: they are
scavengers, army, keep_scrap, base_threatened, base_radius, harvester_sighted`; a bad number with its
range: `'army' is a whole number 1..100, got '0'`. A battle with no mission directory (`--scenario FILE`)
is judged by the defaults, and so is a `--load`, unless its battle had a manager: such a dump carries them.

#### The doctrine: which plan next

G175, G176. A mission may say, for each side, which PLAN it goes to when. Each SCRIPTED side that has
one is run by a MANAGER: the enemy's in play, both in a `--watch`, never the side you drive. It is a table
a side in `mission.toml`:

```toml
[doctrine.alien]
start   = "10_open"
default = "20_fortify"
dwell   = 900                  # ticks, 30 a second: the least time in a state (900 if not said)
when = [
  "base_hit -> 50_last_stand",
  "attacked -> 30_defend",
  "economy_ready -> 20_fortify",
  "army_ready -> 40_assault",
  "plan_done -> 20_fortify",
]
```

A state is a file, `states/NAME.toml`: a plan (no `[[group]]`, no `at`) written with a plain `[script]`,
so `to = "enemy"` fits whichever side uses it. The manager is asked each time the commander thinks:

1. It begins in `start`, and stays in any state for at least `dwell` ticks, remembering what happens.
2. After that the FIRST rule in written order whose event has happened since the state was entered
   wins. A rule that leads to the state it is in is passed over.
3. An EVENT has happened if it happened since the state was entered (`wave_sent`, `wave_lost`,
   `plan_done`: of this state's plan; `alien_seen`: a hostile came into sight, not one in view all along).
4. A SITUATION has happened if it BECAME true since the state was entered and is still true. Entering
   `default` counts what is true already as having just become true, so a side that comes home with
   its army whole attacks again.
5. A change forgets everything remembered.

`default` is only that: a side goes there when a rule says so, never by itself.

Refused by name: an unknown event (with the list of all 14), a line that is not `event -> state`, two
rules for one event, a missing `start` or `default`, a state with no file, a file in `states/` that is
no such plan. (Only the ground can say that a point is off it, so that is not checked here.)

**In the battle (G176).** The opening plan sets the units, and `start` goes live at tick 0, before the
first think. A change is the reload `--watch-script` makes, so waves already sent keep their orders and the
economy stays when the new plan has none. A state that cannot be applied (a point off the ground) is
said once on stderr: the plan it has stays live, the manager stays in the state it was in, and that rule
is not tried again until another rule has won.

What it does is shown in a `--watch` (a row a side under the status line, and `protekt-game: tick N: HUMAN
goes to 30_push (wave_sent)` on stdout). In play the enemy's state is not shown; `--script-trace` has it, as
`[N] manager: 10_open -> 20_home (attacked), after ...`. A dump carries `mission.toml`, every state's text
and every change, so `--load` needs no mission directory and the manager goes on, dwell and all.

`protekt-map check DIR` reads it back:

```
$ protekt-map check missions/x
missions/x/map.map: "seed 42" seed 42 256x256, 2 spawns, 0 places, 0 volumes, 12 pools
missions/x/active.toml: the plan it opens with
[doctrine.alien]: starts in 10_open, and stays at least 900 ticks (30.0 s) in a state
  then the first of these that has happened since the state was entered decides:
    1. base_hit -> 50_last_stand   (one of this side's buildings is hit)
    2. attacked -> 30_defend   (one of this side's units is hit)
    ...
  states:
    10_open: the start; no rule leads to it
    20_fortify: the default (a situation already true on arrival counts); from economy_ready, plan_done
    ...
```

It names a state no rule leads to, or out of, and warns when `attacked` is written above `base_hit`: a
hit on a building is both, so the lower rule could win only in the state `attacked` leads to.

#### The objectives: what winning means

G189. Without them a side wins by destroying the other's recycler. A mission may say more, a table a side
in its `mission.toml`, each kind at most once in it:

```toml
[objectives.human]
hold    = { at = "gap", for = 180 }   # hold that ground for 180 SECONDS on end
destroy = { kind = "factory" }        # the other side has lost every factory it had

[objectives.alien]
survive = { for = 600 }               # its recycler is alive 600 seconds into the battle
```

- **`hold`**: `at` is a point of THAT side's script in the plan the mission opens with (`[script.human.points]`
  or `.points.of.human`). It is held on a tick when a living ARMED unit of the side stands within 8 tiles of
  the point, east-west and north-south alike (a square: the one a script's hold seats its units in), and no
  armed hostile does. A tick it is not held puts the clock back to nothing. A finished gun tower counts; a
  scavenger, or a building still going up, does not.
- **`survive`**: its recycler, on wheels or deployed.
- **`destroy`**: whether you can SEE one is not asked. A kind the other side never had does not count as
  destroyed; a deployed scavenger is a scavenger.

They are asked every tick in the order written, and before the built-in rule, which stays for both sides: lose
your recycler before your clock is full and you have lost. The FIRST verdict stands, whatever happens after.
`for` is 1..7200 seconds. The driven side's `[script.SIDE]` is not run, but its points are read, so a mission
you win by holding a point has that point in the section of the side you drive.

The line for the side you drive is under the command row: `HOLD THE GAP  2:41 OF 3:00`, and when the clock is
stopped `HOLD THE GAP  0:00 OF 3:00  STOPPED - HOSTILES THERE` (or `- NOBODY THERE`). A `--watch` has both
sides' under its status line, and on stdout every 900 ticks. `--script-trace` has both sides' in a battle, when
a clock starts or stops and once a second while it runs: `[510] objective: human holds the gap, 510 of 1800
ticks`. A dump carries the objectives as they were bound, so `--load` needs no mission directory.

`protekt-map check DIR` says them back in words. Refused, by line of `mission.toml`: an unknown kind of
objective, the same one twice, a `hold` with no `at` or at no point of that side's script (or one off the
ground), a `for` of 0, an unknown unit, and an objective for a side the mission does not script (no
`[script.SIDE]` in its plan and no `[doctrine.SIDE]`; a plain `[script]` names no side).

### 3. Get the battle log out

There are two sources, and only one carries a battle.

**`protekt-sim` is the observer text.** Its log is `sim::BattleLog::to_text` (`src/sim/observer.cpp`)
and carries four kinds of line (counts from a utility-commander run, seed 42, 1800 ticks): `ordered
unit`, `fired unit`, `hit unit`, `killed unit`, then a final `end tick ... hash ...`. The hash is
what to compare between runs.

```
$ protekt-sim --seed 42 --ticks 1800 --commander utility --status-period 0 | tail -3
tick 1785 ordered unit 20 move
end tick 1800 seed 42 units 14 hash 7755221147426015023
```

and the first events:

```
tick 439 fired unit 2 -> unit 13 hp 100
tick 439 fired unit 13 -> unit 2 hp 100
tick 451 fired unit 12 -> unit 2 hp 100
```

With the default `--status-period 60` it also prints every unit's state each 60 ticks, in the
grammar `tick T status unit ID KIND side SIDE pos X Y hp H stance S`.

**`protekt-game --log-spawns` is the same grammar, tick 0 only.** It prints the composition the
scenario produced (recipe 2) and nothing after: `protekt-game` prints no `fired` or `killed` lines, so
it cannot give you a battle log. Use `protekt-sim` for that. `protekt-sim` has no `--scenario`.

### 4. Replay a battle

Only `protekt-sim` records and replays a replay file. (A battle played in `protekt-game` is saved as
a dump with `P`; `protekt-sim --dump` checks one and `protekt-game --load` plays on from one.)

```
$ protekt-sim --seed 42 --ticks 300 --status-period 0 --replay-out a.replay > live.txt
$ protekt-sim --replay a.replay --ticks 300 --status-period 0 > re.txt
$ cmp live.txt re.txt && echo IDENTICAL
IDENTICAL            # 161 lines, ending: end tick 300 seed 42 units 22 hash 13397508810464594858
```

The file is text: a header, the seed, then one line per order of BOTH sides (a replay without the
enemy's orders would replay a different battle):

```
# protekt replay v1
seed 42
0 attack 1 13
0 guard 6 1966080 2752512
...
```

Things to know:

* **The replay records the seed and the commands, and nothing else.** It does not record which
  composition was played. `include/protekt/sim/scenario.hpp:56-58` says it outright: a seed plus a
  command list is the whole battle only for the built-in composition, a battle on any other needs the
  data recorded too, and "the replay format records the seed alone today, so it replays the built-in
  one." So: a battle played in `protekt-game --scenario FILE` cannot be recorded at all (there is no
  recorder there), and a replay file always replays the built-in skirmish. `protekt-sim` has no
  `--scenario`, so today the limit costs nothing there, and it is what stops a scenario battle from
  ever being replayed.
* `--seed` and `--commander` are ignored with `--replay`; the file's seed and commands are used:
  `--replay a.replay --seed 99 --commander none --ticks 300` ended `end tick 300 seed 42 ... hash
  13397508810464594858`, the same as the live run.
* `--ticks` is not in the file. Replay for the same `--ticks` you recorded. The replay holds orders
  only up to tick 300, so at `--ticks 600` the replay ended `units 20 hash 4892124221784215595` where
  a live 600-tick run ended `units 19 hash 9673985124876689061`: the live run kept ordering after tick 300
  and the replay did not.
* A file that is not a replay: `protekt-sim: bad replay 'bad.replay': line 1: missing header '# protekt
  replay v1'`, exit 3.

---

## Discrepancies between a flag's name or comment and what it does

Found by running each flag against its source comment. The table above states what each DOES.

* **`--cursor X Y` does nothing.** Its comment says it places a pointer "for a frame that has no
  mouse: a run that wants to show (or capture) a reticle". The values are validated and stored into
  the scripted input frame, but no code reads them (`cursor_x`, `cursor_y` and `cursor_known` are
  written by the window and the flag and read by nothing; `src/game/aim.cpp` says the cursor means
  nothing to the aim). A capture with `--cursor 100 100` was identical to one without, 0 of 921600
  pixels differing. The README's examples pass it.
* **`--press KEY` presses the key on every frame, not the first.** Its comment says "One key pressed
  on the first frame"; `script_hands` pushes it on every frame (`src/app/game.cpp`, no frame test).
  `ctrl+q` quits at frame 0, so it cannot tell the difference; `f11` and `alt+enter` toggle full screen
  each frame in a window. This was read from the code. It could not be observed here, because there
  is no display.
* **`--switch N` says "weapon-key presses" in its refusal, but there is no weapon key.** It is a right
  click on each of the first `N` frames (the comment says so, the error text predates it).
* **`--fire FRAME` need not fire.** It is a trigger pull, and a weapon that is reloading refuses it
  (see the table).
* **`--no-sound` is a no-op headless.** It only matters when a window is open.
* **`--seed` on `protekt-map` defaults to 1, everywhere else to 42.**
* **`--look-yaw`'s bearings are offsets, not compass bearings.** A commit message that says "-243
  reaches the sun" is true for seed 7 and false for seed 42, where the camera starts facing 116
  centiradians round. See recipe 1.
* **`--headless` then `--fullscreen` is refused; `--fullscreen` then `--headless` is not.** The check
  runs when `--fullscreen` is parsed and looks at whatever came before it.
