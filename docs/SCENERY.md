# Scenery (G49a)

Plants and stones in a map: **drawn, and nothing else.** A `[[scenery]]` table puts a kind on a tile; the scene
draws it; no unit, bolt, radar or sim hash knows it is there. Blocking is a later slice and the field for it is
reserved now (below).

## In a map file

```
[[scenery]]
kind = "tree"          # "tree" | "rock" | "shrub" | "grass"; anything else is refused by name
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
| shrub | three overlapping lumpy olive-green mounds (3 x 20) with nine blades of grass leaning out from its foot | 69 | ~1.1 m across, ~0.9 m high |
| grass | a tuft of fourteen blades, one triangle each, leaning outward from a small ring, dark at the root and yellow-green at the tip | 14 | ~0.6 m across, ~0.7 m high |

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
  **A frame with scenery makes one extra draw call per kind in view (at most 4); it was 3 draw calls in all
  (the world, the filter, the HUD) and is 3 + kinds.** 400 plants cost the same number of draw calls as 6
  (`RenderTest.SceneryIsOneInstancedDrawPerKindHoweverManyPlants`).
- Scenery goes in the world pass, so it is depth-tested against the world and smoothed by the filter. It is NOT
  tinted by the hit flash or muzzle flash (those recolour `Scene::vertices`).
- Measured: see `docs/FRAMECOST.md`, "G49a: what scenery costs".
