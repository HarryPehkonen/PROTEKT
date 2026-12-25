# Scenery (G49a, G49b)

Plants and stones in a map: **drawn, and nothing else.** A `[[scenery]]` table puts a kind on a tile; the scene
draws it; no unit, bolt, radar or sim hash knows it is there. Blocking is a later slice and the field for it is
reserved now (below).

## In a map file

```
[[scenery]]
kind = "tree"          # "tree" | "rock" | "shrub" | "grass" | "bush" | "thicket"; anything else is refused by name
x = 22
y = 14
turned = 1             # optional, 0..3 quarter turns, default 0 (not written when 0)
blocking = "none"      # optional, RESERVED -- see below (not written when "none")
```

`x`, `y` is a TILE of the map (0 .. width-1, 0 .. height-1). It may be a `[solid]` tile and any number of plants
may share a tile. Where in the tile the plant stands (up to 0.35 of a tile either way of the middle), its other
turn and its size (a per-kind range, 0.7x to 1.4x) are a pure function of the tile and `turned`
(`game::scenery_pose`), so a map looks the same on every machine and a row of identical lines is not a row of
identical plants. Scenery is written after the pools, in file order. The format's own documentation is the comment
at the top of `include/protekt/app/map_file.hpp`.

### `blocking` -- PARSED AND STORED, NOT OBEYED

`blocking` is `"none"` (the default) or any of `"vehicles"`, `"bolts"`, `"radar"` joined by commas, each at most
once (`"vehicles,bolts"`); it is written back in that order. **A loaded map with `blocking = "vehicles"` blocks
nothing today.** The field exists so the format needs no second revision when a later slice makes a plant stop
vehicles, bolts or radar. A test pins that the sim a map makes is the same with and without it.

## What each kind is made of

All procedural, flat-shaded low-poly, no assets (`src/game/scenery.cpp`). Every kind is built once, in model space
(metres, foot at the origin, y up), and shared by every plant of that kind. Triangle counts are pinned by a test
(`Scenery.EveryKindIsAMeshOfLitColouredTriangles`).

| kind  | made of | triangles | size |
|-------|---------|-----------|------|
| tree  | a tapering seven-sided trunk with a slight lean (14 triangles) under a crown of FOUR lumpy blobs: a broad main mass, two lower side masses that wrap the trunk's top, and a small top (3 x 80 + 20). Brown trunk; the crown is dark green at the bottom of each blob and light at the top, each face a little different | 274 | ~5 m tall, ~3 m across |
| rock  | a boulder and two smaller stones, each a lumpy solid (an icosphere with every vertex pushed in or out by a hash of its place), squashed flat and sunk into the ground. Grey-brown, lighter on top | 180 | ~1.6 m across, ~0.7 m high |
| shrub | three overlapping lumpy olive-green mounds (3 x 20) with nine blades of grass leaning out from its foot | 69 | 1.95 m across, 0.76 m high (measured G49b; G49a's "~1.1 / ~0.9" was an estimate) |
| grass | a tuft of fourteen blades, one triangle each, leaning outward from a small ring, dark at the root and yellow-green at the tip | 14 | ~0.6 m across, ~0.7 m high |
| bush (G49b) | a broad main mound (80) with five smaller mounds round its foot and one on its shoulder (6 x 20): dense and lumpy, no blades, a blue-leaning green | 200 | 2.72 m across, 1.53 m high |
| thicket (G49b) | three big dark mounds (3 x 80), four lumps on the crown (4 x 20) and eight dead brown twigs poking out of the top (8 x 1) | 328 | 4.21 m across, 2.06 m high |

## Bush and thicket: the two heights, and what "hide" means (G49b)

Harri: *"Bush too ... Two heights of bush. The height that will hide mortar bikes, and one that will hide tanks."*

**WHAT "HIDE" MEANS: a bush hides a vehicle in THE PICTURE ONLY. The camera looks down at an angle, so a bush
covers a bike from a low view, covers less as the camera rises, and covers nothing from straight overhead; there is
no occlusion test, nothing is hidden from the sim or the AI, and `blocking` is still not obeyed.**

**The numbers are read from the drawing, not typed** (`Scenery.ABushStandsAboveAMortarBikeAndAThicketAboveATank`
prints them): a vehicle's drawn top is its hull's drawn height `game::shape_extent(kind).up_max`
(`src/game/vehicle_shape.cpp`) on top of the ride height the hull stands at, `sim::kRideHeight`, 8 units = 0.25 m
(`include/protekt/sim/units.hpp`; the sim's `body_height_of` is the same drawing in millimetres: 960 and 1300).

| | `up_max` | + ride height = top above the ground | smallest plant drawn | margin |
|---|---:|---:|---:|---:|
| mortar bike | 0.9596 m | **1.210 m** | bush: model top 1.533 m x 0.92 = **1.410 m** | +0.20 m |
| tank | 1.300 m | **1.550 m** | thicket: model top 2.056 m x 0.92 = **1.891 m** | +0.34 m |

**The two vehicles are NOT nearly the same height: the tank is 0.34 m taller than the mortar bike** (1.55 against
1.21 m), so two bushes are two bushes, not one with a margin. (Note too that a bush hides a bike only up to the
height of the bike: a TANK, 1.55 m, stands over the smallest bush by 0.14 m, which is why the thicket exists.)
The "slightly above" is the margin column: a bush level with a turret hides nothing. **Both kinds have a narrow
size range, x0.92 to x1.12, so the SMALLEST one a map can make is the one checked**; a tree or shrub has 0.7 to 1.4.
The test also asserts both are wider than tall (1.3x) and that the shrub's 0.76 m hides nothing.
Not measured: the barrels. A raised barrel can stand above its kind's `up_max` (G16 reported that) and above a bush.

Faces carry their own normals (flat shading), so the same light the units get (`scene.frag`) models them; the
distance fog is applied per plant.

## How it is drawn, and what it costs

- `game::build_scene` turns `SceneOptions::scenery` into `Scene::scenery`: ONE BATCH PER KIND that has a plant
  in view (a plant is in view when its tile is inside the terrain's own `radius_tiles` window), each batch the
  kind's mesh (a view of the shared one) plus a list of 24-byte instances: foot (x, y, z in metres; y is the drawn
  ground, through the terrain's memo), turn, size, fog.
- **The scenery is never in `Scene::vertices`.** It is not in the baked terrain, not smoothed with it, and a
  change of scenery does not invalidate a single baked tile (`Scenery.ChangingTheSceneryDoesNotInvalidateTheBakedGround`).
- The renderer draws a batch with **one instanced draw call**: the mesh is the per-vertex stream, the instances the
  per-instance one (`shaders/scenery.vert`, a second pipeline that shares the layout, the render pass and
  `scene.frag`). The meshes are copied to the GPU only when the set of them changes; the instances once per frame.
  **A frame with scenery makes one extra draw call per kind in view (at most 6 since G49b); it was 3 draw calls in all
  (the world, the filter, the HUD) and is 3 + kinds.** 400 plants cost the same number of draw calls as 6
  (`RenderTest.SceneryIsOneInstancedDrawPerKindHoweverManyPlants`).
- Scenery goes in the world pass, so it is depth-tested against the world and smoothed by the filter. It is NOT
  tinted by the hit flash or muzzle flash (those recolour `Scene::vertices`).
- Measured: see `docs/FRAMECOST.md`, "G49a: what scenery costs".

## The editor's brush (G49b)

`P` takes the plant brush in the edit mode and `Tab` chooses the kind (G129: **NONE** first, then the six kinds);
left click stands one plant on a free tile under the brush (the same `[` `]` radius as the ground tools) and, held,
drips one after another, scattered, until the brush is full (G160: one each 0.25 s in a 5-wide brush, more often in a
wider one); with NONE chosen it erases the plants under the brush at once, as a right click does; the plant a click
will stand is previewed, exactly, before the click. The whole of it is in README.md,
"The edit mode", and the header of `include/protekt/app/map_editor.hpp`. The brush edits the document
(`app::drip_scenery`, `remove_scenery_brush`) and nothing else: no ground, pool or spawn, no sim.
