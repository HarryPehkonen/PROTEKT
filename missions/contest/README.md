# contest: two sides that change their minds

Each side opens with a recycler, a factory, two scavengers and three tanks. It digs in, builds an
army, comes for the other, goes home when it is beaten, and comes again. The war ends when a
recycler dies.

    protekt-game --scenario missions/contest             # you are the human, the aliens are managed
    protekt-game --scenario missions/contest --alien     # the other chair
    protekt-game --scenario missions/contest --watch     # nobody drives: each side's state and why
    protekt-map check missions/contest                   # the rules, read back in words

Add `--script-trace -` when you play, to see the enemy's mind (not with `--watch`, which shows it).

In your chair, expect the first attack to leave its base after four and a half minutes and to reach
you a minute later: five tanks. Three turrets and your own tanks beat it. The next leaves about five
minutes after that. If you do nothing at all, you have lost in under seven minutes.

## What it does (`states/`, one set a side)

| state | what it does | it goes there when |
|---|---|---|
| `10_open` | recycler down, scavengers digging | the start |
| `20_fortify` | turrets (humans 3, aliens 1), an army of seven | the economy stands; an attack is over |
| `30_defend` | all at home answer; an attack already out goes on | your guns are near its base (2 for the aliens, 4 for the humans) |
| `40_assault` | five tanks go, two stay | seven tanks are home |
| `50_last_stand` | everybody to the yard, turrets first | one of its buildings is hit |

## Change these three first

1. `army` in `mission.toml` (7): how many tanks must be home before it attacks. Lower is sooner and
   weaker. Higher needs `tank` in that side's `20_fortify` raised with it, or it never attacks.
2. `turret` in `20_fortify` (aliens 1), with one more `"turret"` in the hold under it: how hard its
   base is. Do the same in `30_defend` and `40_assault`, or it stops keeping them there.
3. the last `delay` in `40_assault` (3600, two minutes): how long an attack stays at your base.

In five watched battles of 22 minutes the aliens won one and four were undecided: both sides raid
two to four times and are beaten off. (With two turrets and an army of six, the humans lost their
base to the first attack in three of five.) The managed humans have yet to break anything in the
alien base. You can.
