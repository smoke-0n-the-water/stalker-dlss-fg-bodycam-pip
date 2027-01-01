# Step 2: lamps, fires and the player's flashlight

Console: `r_rt_fog_lamps` 0 to 5, default 0.15 since v0.8.2 (0.35 before); `r_rt_fog_flashlight` 0 to 5, default 1. 0 = off, the installed beams come back.
Both need `r_rt_fog 1`. Neither depends on `r_rt_fog_density`: a thin haze keeps its lamp halos.

## How it works

- **Lamps and fires:** the 32 lamps Probe Light uses. In every fresh cell the two that count most get a shadow ray each, the
  others are taken to be as visible as those two (as in mirrors: no chance, no grain). A third texture remembers the result.
- **Flashlight:** worked out again for every cell and frame, without memory, or the beam would trail behind the hand. No shadow
  ray: it starts right beside the eye, so it reaches what the eye sees.
- **Installed beams** (`accum_volumetric`) are skipped in the main view for exactly the lights that have a traced one. NPC
  flashlights and the scope keep the installed ones. NPC flashlights get no traced beam (Walter's decision).

## Cheaper than step 1

- 40 cells instead of 48: the first now covers 0 to 0.9 m, where ten thin ones were.
- The Probe Light in the air is asked for every second time a cell gets new light; it changes slowly.

## Checks

`tests/run.ps1 fog`, 20 in all: halo in the lamp's colour, still picture (0.4%), spot beam, no halo through a wall, 32 lamps
(cost 0.11 ms, still), flashlight beam, gone at once when switched off. In the test level the grid went from 0.145 to 0.095 ms
without lamps. Not measured in the game yet.

## White edge on the sky beside trees (Walter's video, 2026-12-27)

Two causes, both dusty indoor air where there is none:

- Air within the probes' reach but seen by none of them counted as a closed room. It is clear now.
- Behind a wall or a leaf the grid went on to 80 m with the last air in front of it, and an edge that is hit in one frame and
  missed in the next remembered that as real. The dust and the lamps now fade within a few metres behind the wall, in the
  memory too.

Check: a post under a roof in front of the open sky. Brightest against average sky: 0.86 / 0.40 before, 0.27 / 0.23 now.
