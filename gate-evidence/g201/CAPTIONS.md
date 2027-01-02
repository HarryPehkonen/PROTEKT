# G201 capture sheets: one row a weapon, the same moments in every row

`sheet-noon.png`, `sheet-dusk.png` and `sheet-night.png`. Camera 14 m to the side and 6 m up, level temperate ground.
Columns: **fire** 1 tick after the trigger tick; **flight** 7 ticks on (9 for the two lobs); **impact** 1 tick after the
shell ends; **later** 8 ticks after that. Every gun fires to the right. Point at a row and say "that one is wrong".

| row | weapon | muzzle | trail | impact |
|---|---|---|---|---|
| 1 | tankgun (also the assault tank's) | Crack | None | Small |
| 2 | turretgun | HeavyCrack | None | Medium |
| 3 | minigun (also the APC's) | Stutter | None | Spark |
| 4 | mortar | Thump | Smoke | Splash |
| 5 | rocket | Backblast | Corkscrew | Fire |
| 6 | shotgun | Scatter | None | Spatter |
| 7 | walkergun | Blaze | None | Heavy |
| 8 | towergun | Blaze | None | Heavy |
| 9 | bouncer | Pop | Dulling | Flare |

The names are columns of `kWeaponSpecs` (`include/protekt/sim/spec.hpp`); the sizes and colours are
`include/protekt/game/shot_looks.hpp`.

`drivers-seat.png`: the same shots from the seat of the tank that fires them, in the game itself (`protekt-game
--headless --fire 30 --switch N`), each picture labelled; one is the build before this slice.
