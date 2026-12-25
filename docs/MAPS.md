# Making and editing a map

This is the guide to PROTEKT's maps: how to write one in a text editor, how to change one with the mouse in the
game's edit mode, and how to save it. Every number and key below comes from the code as of G21 (the edit mode)
and G20 (the round trip). The format's own reference is the comment at the top of
`include/protekt/app/map_file.hpp`, and every flag is in [`CLI.md`](CLI.md).

**The short version:**

```sh
cp assets/maps/proving_ground.map /tmp/mine.map         # edit a COPY: a save writes over the file it edits
./build/protekt-game --mapfile /tmp/mine.map --edit       # shape it with the mouse; Ctrl+S saves
./build/protekt-map check /tmp/mine.map                   # does it load, and what is in it
./build/protekt-map draw /tmp/mine.map                    # a picture of it: /tmp/mine.png
./build/protekt-game --mapfile /tmp/mine.map              # play on it
```

You can do the same with a new map: `./build/protekt-map gen --seed 7 --out /tmp/new.map` writes the ground that
seed grows. **`gen` writes the whole world, 256 x 256 tiles** -- the very world, bases and all, that
`protekt-game --seed 7` plays, so `gen --seed 7` then `--mapfile` is the same game. `--size N` writes a smaller
square (2 to 256); a smaller map is honoured as it is -- the game says `world 40x40 tiles` when it loads one, and
past its edge is crater. **`gen` writes over `--out` without asking.**

---

## Part 1: writing a map by hand

### The ground rules

- **A map is a grid of TILES**, `width` across and `height` down, from 2 to 256 each way. A tile is **2 m**.
- **x is the column, counted from 0 at the west edge; y is the row, counted from 0 at the NORTH edge.** So the
  first row in every raster is the north edge, and tile (0, 0) is the north-west corner.
- **Heights are whole numbers from -512 to 512**, in *height units*: **32 to a metre**, so 64 is one tile's
  width. A height of 120 is 3.75 m up.
- **What a thing DOES is decided by the SECTION it is in, never by its name.** A `[[place]]` called
  `"the wall"` stops nothing: places are labels. A tile is impassable because it is `#` in `[solid]`, or because a
  `[[volume]]` covers it. The `name` in `[map]` and in `[[place]]` is only a label, for you and for the picture.
- **The reader is strict.** An unknown section, an unknown key, a key given twice, a row of the wrong width or a
  number out of range is refused with its line number (`protekt-map: FILE: line N: ...`). Nothing is guessed.
- **Comments go at the TOP of the file only**, before `[map]`. A `#` line anywhere after `[map]` still loads (the
  game plays it), but **a save refuses the file**, because a save would lose the comment (see "Saving" below). A
  comment at the end of a line (`x = 5  # here`) is not a comment at all: it is refused as a bad value.

### The Proving Ground, section by section

Open `assets/maps/proving_ground.map` beside this. It is the shipped map, it is in canonical form (what a save
writes), and everything in it is something you can drive to.

#### The comment block

```
# PROTEKT map: the Proving Ground. Hand-authored; every feature below is a place you can drive to.
# ...
# solid: # impassable, . open.  Row 0 is the north edge; column 0 the west.
```

Every `#` line before `[map]` is kept **exactly as you wrote it** by every save. This is where your notes go.

#### `[map]` -- the header

```
[map]
name = "Proving Ground"
seed = 0
width = 64
height = 64
climate = "temperate"
```

| key | required | what it is |
|---|---|---|
| `name` | yes | a label, in double quotes. Inside it, write `\"` for a quote and `\\` for a backslash; nothing else is an escape |
| `seed` | yes | a whole number, 0 or more. The world seed the battle uses for everything the file does NOT say: the biometal pools when the map names none, the litter, the sim's random streams. `protekt-game --seed N` overrides it for one run |
| `width`, `height` | yes | the map's size in tiles, 2 to 256. Every raster below must be exactly this size |
| `climate` | no | the LOOK of the map (ground, sky, fog), never a rule: `"temperate"`, `"sand"`, `"ice"` or `"regolith"`. Left out, it is `"temperate"`; a save always writes it |
| `time_of_day` | no | WHEN in its day the map is lit (G50), a look and never a rule: `"dawn"`, `"morning"`, `"noon"`, `"afternoon"`, `"dusk"` or `"night"`. The sun, the moon, the sky, the fog and how bright the shade is all follow from the name, from ONE table in the game, so `"dusk"` is the same dusk on every map -- send the map and the other person sees it. Left out, it is `"noon"`, which is exactly the picture every map had before this key; a save writes the key only when it is not `"noon"`. `"night"` is dark on purpose, and **headlights are for that** (G52a): every tracked or wheeled vehicle, the one you drive and everyone else's, throws a cone ahead of its hull at `"night"` and `"dusk"` (fading in as the sun sets; none by day). A lamp is a look: it hides nothing, shows the AI nothing, casts no shadow and lights through a wall. `docs/time_of_day_night_headlights.png` is `docs/time_of_day_night.png` from the same camera with them on. Nothing is hidden from anybody by the dark. `protekt-game --time-of-day NAME` looks at the map at another time WITHOUT changing the file (CLI.md). Six captures of one map, one per name: `docs/time_of_day_six.png` (and `docs/time_of_day_<name>.png`) |
| `day_length_minutes` | no | how long a full day takes, in game minutes, 0 to 1440. `0` (the default) means the time NEVER moves: the map stays at its `time_of_day`. `N` makes the sun and moon rise and set, one full turn of the clock in `N` minutes, starting from the `time_of_day`. Written only when it is not 0 |

#### `[terrain]` -- what the ground is made of

```
[terrain]
rows = """
ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff
...
fffffffffffffffffffffrffffffffrffffffrffffffffrfffffffffffffffff
"""
```

`height` rows of `width` letters, one per tile: **`f` flat, `r` rough, `R` ridge, `c` crater**. The Proving Ground
is flat, with rough rims round its valley and its pit, and a crater floor in the pit at x 9..11, y 44..46.
Required.

#### `[height]` -- how high each corner is

```
[height]
rows = """
   0    0    0 ...
"""
```

`height` rows of `width` whole numbers from -512 to 512, separated by spaces. Required.

- **Each number is the height of a CORNER, not of a flat tile:** the number at column x, row y is the height of
  the lattice corner (x, y), the north-west corner of tile (x, y). The ground is drawn and driven as a surface
  stretched between corners, so neighbouring numbers make a slope.
- **A slope a vehicle can climb rises at most 3 in 5: about 38 height units from one corner to the next.** A
  bigger step than that between neighbours is a CLIFF -- you can drive (fall) down it but not up it, and
  `protekt-map draw` outlines it in black.
- Any spacing reads. A save writes every number right-aligned in a 4-wide column with one space between, which
  is why the Proving Ground's columns line up.

What the Proving Ground does with it:

- **The ramp** (x 16..21, y 28..32) climbs `20 40 60 80 100 110` to the high ground at `120`: 20 a tile, a
  climbable slope.
- **The valley** (x 30..37, y 14..49) steps down `-12 -25 -37 -50` from its north end, under high ground at `120`
  on both sides: its walls drop 132 to 170 in one step, cliffs.
- **The pit** (x 8..12, y 43..47) is `-80` at its rim and `-180` in its floor.

#### `[solid]` -- impassable tiles

```
[solid]
rows = """
................................................................
..............................###...............................
"""
```

`height` rows of `width` characters: **`#` an impassable tile, `.` open.** Only those two characters -- a digit
here is refused (digits belong to a volume's mask, below). Nothing drives onto a `#` tile, and neither a pool nor
an edit-mode spawn may go on one. **Optional**: leave the whole section out and every tile is open. The Proving
Ground's six `#` are **the rockfall**, x 30..32, y 32..33, across the valley floor.

#### `[[spawn]]` -- where each side's base is

```
[[spawn]]
side = "player"
x = 6
y = 6

[[spawn]]
side = "enemy"
x = 57
y = 57
```

`side` is `"player"` or `"enemy"`; `x` and `y` are a tile on the map. **The FIRST spawn of each side is that
side's base**; any later ones are read and used by nothing. A side with no spawn gets one drawn from the seed.
The double brackets mean the section can repeat. All three keys are required.

#### `[[place]]` -- a named rectangle

```
[[place]]
name = "the ambush"
x = 38
y = 36
w = 4
h = 5
```

A rectangle `w` tiles wide and `h` tall (each at least 1) whose north-west tile is (`x`, `y`); it must fit on the
map. **A place is a label and nothing else**: `protekt-map draw` boxes it in yellow so you can find it, and the
game reads it and does nothing with it. The Proving Ground has eight. Note **"the kerb"** (x 30, y 24, 8 x 1): the
place only *names* it -- the kerb itself is the `[[volume]]` at the same spot.

#### `[[volume]]` -- a solid shape with a height

```
[[volume]]
x = 30
y = 24
turned = false
base = 0
top = 40
mask = """
######..
"""
```

A volume is a solid thing standing on the ground -- a kerb, a wall, a block, a slab you can drive under. It is
drawn by its **mask**: a little picture of up to 8 x 8 tiles, laid on the map with its first (north-west)
character on tile (`x`, `y`).

| key | what it is |
|---|---|
| `x`, `y` | the map tile the mask's north-west character lands on |
| `turned` | `true` or `false`. `true` lays the mask a quarter turn (what faced south faces east), so it covers a rectangle as wide as the mask is tall and as tall as it is wide, still from (`x`, `y`). `false` lays it as you drew it -- use `false` unless you mean it |
| `base`, `top` | the heights the solid fills, in height units ABOVE THE GROUND under each tile (not absolute heights), -4096 to 4096; `top` must be above `base` |
| `mask` | 1 to 8 rows, every row the same width, 1 to 8 characters |

**How a mask is drawn:**

- **`#`** -- solid from `base` all the way to `top`;
- **`.`** -- open (no solid on this tile);
- **a DIGIT `0`-`9`** -- a tile of its own height: solid from `base` to `base + d x (top - base) / 9`. So `9` is the
  whole way to `top` (the same as `#`), `1` is a ninth of the way, and `0` is open (the same as `.`). Pick
  `top - base` as a multiple of 9 and every digit is a whole number of height units.

The kerb is `######..`: six solid tiles, 0 to 40 high, then two open ones.

**What stops a vehicle.** A vehicle on the ground fills the heights from **8** (its ride height) to 8 plus its own
body height: about **35.2 more for a bike or an APC, 41.6 for a tank, 80 for the recycler.** A volume stops a
vehicle where the two overlap. So, for a volume with `base = 0`:

- a tile whose top is **8 or less** is driven over by everything;
- anything taller stops everything that drives on the ground (the kerb, at 40, does).

And a volume lifted off the ground lets some things under it:

- **`base = 46`** lets a bike under and stops a tank;
- **`base = 88` or more** lets every vehicle under.

A shape that is wider at the top than at the bottom is several `[[volume]]`s stacked, each with its own `base`.
A map may have any number of volumes. `protekt-map draw` hatches a tile a volume blocks in dark red, and shades
one a grounded vehicle passes (a slab overhead, a low lip) with a thin red line.

#### `[[pool]]` -- a biometal pool

```
[[pool]]
x = 20
y = 12
```

One tile, on the map, not `#` in `[solid]`, and not a tile that already has a pool (each of those is refused,
with the line). A scavenger deploys onto it in the battle; `draw`, the map and the radar show it as a white ring.

**The rule that matters: a map that names ANY pool has exactly those pools and no others. A map that names
NONE plays the pools its `seed` lays.** The Proving Ground names none, which is why its pools come from seed 0.
So the moment you add one pool by hand, the seed's pools are gone -- add every pool you want. (The edit mode
does this bookkeeping for you; see Part 2.)

#### `[[scenery]]` -- a plant or stone, drawn and nothing else

```
[[scenery]]
kind = "tree"
x = 22
y = 14
```

`kind` is `"tree"`, `"rock"`, `"shrub"`, `"grass"`, `"bush"` or `"thicket"`; `x`, `y` is a tile of the map. Optional `turned` = 0..3 adds
quarter turns. **Scenery is only drawn: a unit drives through it, a bolt flies through it, the radar and the sim
ignore it.** It may stand on any tile, solid or not. `blocking` (`"none"`, or `"vehicles"`, `"bolts"`, `"radar"`
joined by commas) is **parsed and stored and NOT YET OBEYED** -- a map with `blocking = "vehicles"` blocks nothing
today; it is reserved for a later slice. What each kind is made of, and what scenery costs a frame, is in
[`SCENERY.md`](SCENERY.md). A `"bush"` is drawn taller than a mortar bike and a `"thicket"` taller than a tank, so from a low camera
one covers the other **in the picture only** -- nothing is hidden from the sim or the AI. **The edit mode paints
and erases scenery** (`P`, then `Tab` for the kind: README.md, "The edit mode"), and keeps what is there through a
save.

### The canonical form, and what a save refuses

A save -- `protekt-map save`, or the edit mode's -- always writes the file in one fixed shape, the CANONICAL
FORM. A file already in it comes back byte for byte. A file that is not comes back with the same meaning and
the canonical spelling, and `protekt-map save` tells you the first line it changed. The shape:

1. your comment block from the top, verbatim, then one blank line;
2. `[map]`, `[terrain]`, `[height]`, `[solid]`, then every `[[spawn]]`, `[[place]]`, `[[volume]]`, `[[pool]]` and `[[scenery]]`
   in the order you gave them -- **pools, then scenery, last**, so a pool or a plant you append to the end of a
   file is already canonical;
   one blank line between sections;
3. keys in the order the tables above list them, written `key = value`; `climate` always written (`time_of_day` and `day_length_minutes` only when they are not `"noon"` and 0, right after it); a scenery's
   `turned` only when it is not 0 and its `blocking` only when it is not `"none"`; `[solid]`
   always written (all `.` if you left it out);
4. heights right-aligned in a 4-wide column, one space between;
5. strings in double quotes, with only `\"` and `\\` escaped;
6. a mask of `#` and `.` stays in those; **a mask with any digit is written all in digits** (`#` as `9`, open as
   `.`, except that a digit mask with nothing solid writes its first tile `0`).

You may write the file any way the reader accepts -- keys in any order, sections in any order, no spaces round
`=`, Windows line endings -- and a save tidies it.

**A save is REFUSED, and nothing is written, when:**

- the file does not load (the reason and its line);
- the file has a comment line after `[map]` -- `line N: a comment after [map] would be lost by a save (move it into
  the comment at the top of the file)`. Do exactly that;
- the written text would not read back as the same map (a writer bug, checked rather than trusted);
- the file cannot be written (`cannot write PATH`).

A save writes the whole file beside itself (`PATH.saving`) and then renames it over `PATH`, so a failed save
never leaves half a map behind.

```sh
./build/protekt-map save /tmp/mine.map                 # write it back in place
./build/protekt-map save /tmp/mine.map --out /tmp/b.map  # or somewhere else
```

It prints `protekt-map: saved PATH (unchanged)` or `protekt-map: saved PATH (rewritten in canonical form from line N)`.

### Worked examples on a copy of the Proving Ground

Start every one from a copy, and check after each edit:

```sh
cp assets/maps/proving_ground.map /tmp/mine.map
# ... edit /tmp/mine.map in your text editor ...
./build/protekt-map check /tmp/mine.map
# /tmp/mine.map: "Proving Ground" seed 0 64x64, 2 spawns, 8 places, 1 volumes, 0 pools
./build/protekt-map draw /tmp/mine.map        # look at /tmp/mine.png
```

**Rename it.** Change the header's `name = "Proving Ground"` to `name = "My Ground"`. Only the label changes.

**Change the look.** `climate = "ice"`. The ground, sky and fog change; nothing plays differently.

**Change the hour.** Add `time_of_day = "dusk"` under `climate`. The light, the sky and the fog change; nothing plays
differently, and anyone you send the map to sees the same dusk. Add `day_length_minutes = 10` to let the day run.

**Move your base.** In the first `[[spawn]]` (the `side = "player"` one), set `x = 10` and `y = 20`.

**Place pools.** Append to the very end of the file:

```
[[pool]]
x = 10
y = 10

[[pool]]
x = 50
y = 10
```

`check` now says `2 pools`, and those two are the only pools in the battle (the seed's are no longer laid).

**Raise a hill.** In `[height]`, rows 2 to 6 (the 3rd to 7th lines inside the block), overwrite the five
numbers in columns 2 to 6 (the 3rd to 7th numbers on each line) with:

```
  20   30   30   30   20
  30   50   60   50   30
  30   60   80   60   30
  30   50   60   50   30
  20   30   30   30   20
```

The surrounding ground is 0, so the edge step is 20 or 30 and every step inside is at most 30: under 38, so the
hill can be climbed from every side. Make the 80 a 200 and its neighbours stay 60 and you have a spike with
cliffs round it.

**Flatten a pad.** Give a block of corners all the same number. A pad at height 40 needs the rows round it to
climb to 40 in steps of 38 or less, or it is a mesa with cliff edges.

**Block a tile.** In `[solid]`, change a `.` to `#`. Nothing drives onto it.

**Add a wall a tank cannot cross, with a gap.**

```
[[volume]]
x = 50
y = 30
turned = false
base = 0
top = 64
mask = """
###.###
"""
```

**Add a slab bikes ride under and tanks do not.**

```
[[volume]]
x = 10
y = 40
turned = false
base = 46
top = 64
mask = """
####
####
"""
```

**Add a stepped block with a digit mask.** `top - base` is 72, a multiple of 9, so each digit is 8 units:

```
[[volume]]
x = 4
y = 54
turned = false
base = 0
top = 72
mask = """
1357
"""
```

Tile by tile its tops are 8, 24, 40 and 56: the `1` (8 high) is driven over by everything; the other three stop
every vehicle on the ground. A save writes this mask back as it is.

**Name a spot.** Append a `[[place]]` with your own `name`, `x`, `y`, `w`, `h`. It is boxed in `draw`'s picture
and does nothing else.

**Then save it** (`protekt-map save /tmp/mine.map`) to put it in canonical form, and play it
(`./build/protekt-game --mapfile /tmp/mine.map`).

---

## Part 2: the edit mode

The edit mode is a mode of `protekt-game`: the map's ground, drawn by the game, with **no unit of either side and
nothing simulated** -- a camera and a brush. It edits the HEIGHTS, the GROUND TYPE (the terrain letters), the two SPAWNS and the POOLS. Everything else
(`[solid]`, volumes, places, the header) is kept exactly as the file had it and is edited by
hand, Part 1.

### Getting in and out

- **Start in it:** `./build/protekt-game --mapfile MY.map --edit`. `--edit` without `--mapfile` is refused:
  `protekt-game: --edit needs --mapfile FILE: the map it edits, and where it saves`. The map's own `seed` is used
  unless you give `--seed N`.
- **From a battle:** press **`F12`** in any battle played with `--mapfile`. The battle is dropped (not saved) and
  the map opens for editing. (In a battle with no map file, F12 only says it needs one.)
- **`F12` in the edit mode SAVES, and if the save was kept, starts a fresh battle on the file as it now is on
  disk.** F12 in that battle brings you back. That is the edit-and-try loop.
- **`Escape` DISCARDS the edits and starts a fresh battle on the file as it is on disk** (G159). It writes nothing.
  With unsaved edits the first press only warns (`unsaved edits: CTRL S saves them, ESC again discards them and
  returns to the game`); a second press does it. With nothing unsaved, one press plays. `Escape` starts a battle even
  when you came in by `--edit` and there was none before.
- **`Ctrl+Q` ends the program.** With unsaved edits its first press warns too (`unsaved edits: CTRL S saves them,
  CTRL Q again discards them and ends the program`). Each key answers only its own warning, a key held down counts as
  one press, and a new edit (or any other message in the warning's place) means the warning is given again.

**Every save writes over the `--mapfile` file.** Edit a copy of a shipped map, never the map itself. And do not
change the file in a text editor while the edit mode has it open: its next save writes the edit mode's copy over
yours.

### Flying

The camera starts 30 m above the map's highest corner, over its south edge, looking north and down.

| input | what it does |
|---|---|
| mouse | look |
| `W` `A` `S` `D` | fly level, along and across the view: 16 m/s |
| `E` / `Q` | rise / sink |
| `Shift` held | three times as fast (48 m/s) |

The camera never goes lower than 2 m over the ground under it, and never more than 64 m past the map's edge.
The view reaches 64 tiles, the whole of a 64-tile map.

### The screen

- **The crosshair is the brush.** Where it meets the ground, a **green grid** shows the square of corners the
  brush can reach; with a placement tool it shows the one tile a click would place on -- **red when the tile is
  `[solid]` and the placement would be refused.**
- **The line along the top** reads `EDIT  <tool>  BRUSH <r>  STEP <s>  CORNER <x> <y>  HEIGHT <h>`, then `UNSAVED`
  once you have changed something, then `-- <message>` for what the last action said (a refusal, `saved ...`).
  A warning about unsaved edits comes FIRST on the line, before `EDIT`, so that it is never off the right edge.
  `STEP` shows the step for the keys you are holding right now.
- **The menu on the left** lists the six tools (the one in hand lit), `- + BRUSH <r>`, `CTRL S SAVE`,
  `F12 SAVE AND PLAY`, `ESC DISCARD EDITS AND PLAY` and `CTRL Q QUIT`. (The HUD's font has no `[` or `]`, so the brush row says `- +`; the keys are
  below.) Green and red beacons mark the player's and the enemy's spawn.

### The tools

Press a number key to pick a tool.

| key | tool | left click | right click |
|---|---|---|---|
| `1` | **RAISE OR LOWER** | raises the corners under the brush | lowers them |
| `2` | **FLATTEN** | sets every corner under the brush to the chosen height | picks up the height of the corner under the crosshair as the chosen height |
| `3` | **PLAYER SPAWN** | moves your base to the tile | nothing |
| `4` | **ENEMY SPAWN** | moves the enemy's base to the tile | nothing |
| `5` | **POOL** | puts a pool on the tile | takes the pool off the tile |
| `6` | **GROUND TYPE** | paints the tiles under the brush with the chosen kind | picks up the kind of the tile under the crosshair |
| `M` | **SMOOTH** (G74) | takes the edge off the ground under the brush | nothing |

`7` FLAT, `8` ROUGH, `9` RIDGE and `0` CRATER choose the kind to paint (and take the paint tool in hand). The menu row reads `PAINT <kind>`, the top line says `PAINT <kind>` and `GROUND <kind of the tile under the crosshair>`, and the preview is the brush's square of tiles drawn in the kind's colour: white flat, orange rough, blue ridge, magenta crater -- so you see what the click will lay before you click. Painting changes only the `[terrain]` letters (never a height), and the game plays the letters the file says: a crater is a crater to the tank and to the picture.

Clicking with the crosshair off the map does nothing and says `the crosshair is not on the map`.

**Hold the button to keep going (the ground brushes only).** With RAISE OR LOWER (either button), FLATTEN, SMOOTH or GROUND TYPE (left
button), the press acts at once; keep the button down and, **after 0.3 s, it repeats ten times a second** --
the same tool, the same brush and the same step the press chose (`Shift`/`Ctrl` at the press). **Move the mouse
while it repeats and it paints**: it acts wherever the crosshair now is, and a brush moved faster than the
repeat also acts every `radius` corners along the way (every corner at radius 0 or 1), so a drag lays an unbroken
ridge, not a row of dabs. Letting go stops it. Moving the mouse inside the first 0.3 s paints nothing, so a
quick click is still one click. Right click with FLATTEN (the pick-up), the spawns and the pools act once.

#### The brush

- **`[` and `]`, or `-` and `=`,** make it one corner smaller or bigger: **radius 0 to 8, starting at 2.**
- Radius 0 is the one corner under the crosshair; 1 is a 3 x 3 square; 2 is a disc 5 corners (10 m) across; 8 a
  disc 17 corners (34 m) across. (Exactly: every corner whose squared distance from the centre is at most
  r x (r + 1).)
- The brush is centred on the CORNER nearest where the crosshair hits; the top line names it and its height.

#### RAISE OR LOWER (`1`)

**One click moves the centre corner 8 height units (a quarter of a metre). `Shift`+click: 32 (a metre).
`Ctrl`+click: 1.** The corners round the centre move less, falling off toward the rim, and every corner under
the brush moves at least 1 -- so clicking again and again builds a HILL, not a cylinder. (8 is a small step
against the 38 a vehicle can climb; it is many clicks, or the Shift step, that make a cliff.)

With the starting brush (radius 2) and a plain click, the 21 corners move:

| corners | how far out | moved |
|---|---|---|
| 1 | the centre | 8 |
| 4 | one step straight out | 8 |
| 4 | one step diagonally | 7 |
| 4 | two steps straight out | 5 |
| 8 | two out and one across | 4 |

(Each corner moves `step x ((r+1)^2 - d^2) / (r+1)^2`, rounded away from zero, `d` its distance from the
centre.) Heights stop at -512 and 512.

#### FLATTEN (`2`) -- level ground

- **Left click sets EVERY corner under the brush to the chosen height** -- no falloff, a crisp edge: a pad, a
  road or a plateau in one click, or a few side by side -- or hold the button and drag to paint a road.
- **Right click picks up** the height of the corner under the crosshair as the chosen height
  (`flatten height N`), so you can match ground that is already there without typing a number.
- **The mouse wheel nudges the chosen height by 8 a notch** (hold `Shift` for 32, `Ctrl` for 1), in ANY tool. It
  stays between -512 and 512, and starts at 0.
- The menu row reads `FLATTEN TO <height>`.

**Remember the cliff rule:** a pad set far above or below the ground round it has cliff edges. To make a pad you
can drive onto, flatten it, then SMOOTH its rim (below), or use RAISE OR LOWER with a small brush on it, or flatten a
ring round it at a height in between.

#### SMOOTH (`M`) -- take the edge off

Hover the brush over the rim of a pad with the left button down: the longer you hold, the more of the sharp edge is
taken out, until the shoulder is a slope a vehicle can drive up from either side.

- **One pass at the press, then one every 0.1 s after the first 0.3 s** -- on the clock, not per frame, so a fast
  machine smooths no more than a slow one. Moving the mouse while it repeats smooths along the way, as the other
  brushes do.
- **Strongest at the centre, easing to nothing at the rim** (`((r+1)^2 - d^2)^2 / (r+1)^2 ^2`, zero in value and
  slope at distance `r+1`), so the brush does not leave a new edge where it ends. The footprint never grows; no
  corner outside the brush's disc is touched. A bigger brush averages over a wider neighbourhood
  (`max(1, (r+1)/2)` corners either way), so it is stronger.
- **It converges to a gentle curve, never to flat.** Ground that bends less than 2 height units a tile^2 is left
  alone, so a hill keeps its shape and a step melts to a ramp and then stops changing.
- **It never makes a drivable tile a wall.** A tile a vehicle could drive into (in any of eight headings, by the
  game's own climb rule) keeps its old corners if a pass would make it a wall.
- Measured on a flat plain with a pad of radius 4: a 1 m or 2 m ledge (32 or 64 units, a wall of 38) has no wall
  tile left after 6 s on each of the pad's four sides (steepest edge 23 and 27); a 3 m or 4 m ledge takes about 20 s.
- The right button does nothing. Heights written are ordinary heights: no new syntax in the file.

#### PLAYER SPAWN and ENEMY SPAWN (`3`, `4`)

Left click **moves that side's FIRST `[[spawn]]`** -- its base -- to the tile, or adds one if the side has none.
Its beacon moves with it. Any later spawns of that side are left alone. Refused on a `[solid]` tile (the tile shows
red).

#### POOL (`5`)

Left click puts a biometal pool on the tile; right click takes one off. Refused on a `[solid]` tile (red), on a
tile that already has a pool (`a pool is already on tile (x, y)`), and, for a right click, where there is none
(`there is no pool on tile (x, y)`).

**The seed's pools.** A map that names no pool -- the Proving Ground, or anything `gen` writes -- plays the pools
its seed lays, and the edit mode shows those. **The first pool you add or take off on such a map writes the seed's
pools into the map first**, so the ones you can see do not vanish. Taking the LAST pool off leaves a map that
names none, and the battle lays the seed's own again; the top line says so.

### Saving

- **`Ctrl+S`** saves. **`F12`** saves and plays.
- Both write through **`app::save_map_file` -- the very writer `protekt-map save` uses**: one writer, one set of
  refusals (listed in Part 1). The file is written in canonical form, your top comment block is kept, and the
  sections the edit mode does not touch come back exactly as they were.
- **A refused save writes nothing**, and the top line says `not saved: <why>`; `F12` then stays in the edit mode.
  The one refusal you are likely to meet: **a comment line after `[map]`.** Move it into the comment block at the
  top of the file (in a text editor, with the game closed) and save again.
- On success the line says `saved PATH` and `UNSAVED` goes away.
- There is no undo of one edit. Save before an experiment: `Escape` twice then drops everything since that save
  (and puts you in a battle; `F12` brings you back).

### Making a map, start to finish

```sh
./build/protekt-map gen --seed 7 --out /tmp/new.map            # or: cp assets/maps/proving_ground.map /tmp/new.map
./build/protekt-game --mapfile /tmp/new.map --edit
```

1. `3`, aim at a tile in one corner, left click: your base. `4`, the far corner: the enemy's.
2. `5`, left click on a few tiles near each base: the pools.
3. `1`, `]` a few times for a wider brush, left click repeatedly on one spot: a hill. Right click digs.
4. `2`, aim at a corner whose height you want and right click to pick it up (or roll the wheel to a number), then
   left click across an area: a flat pad.
5. `Ctrl+S`. Then `F12` to play it, and `F12` again to come back and change it.

Then, outside the game, `./build/protekt-map draw /tmp/new.map` gives you a picture, and the text editor does what
the edit mode does not: terrain letters, `[solid]` tiles, volumes, named places, the name and the climate (Part 1).
