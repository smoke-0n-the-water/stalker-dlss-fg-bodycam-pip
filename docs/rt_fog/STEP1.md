# Step 1: sun beams and room haze

Console: `r_rt_fog` 0 off (default), 1 on, 2 shows the haze alone. `r_rt_fog_density` 0 to 5, default 0.07 (picked in game). Needs `r_rt 1`.

## How it works

| Part | Where |
|------|-------|
| Grid | 160 x 90 columns over the view (10% wider), 40 cells each to 80 m (48 before step 2), every cell 12% deeper than the one before. `fog_common.hlsli` |
| Trace | `fog_trace.hlsl`, one thread per column, in the probes' own command list: no extra wait for DX11. One ray finds the wall. Every other cell in front of it gets a sun ray and the Probe Light around it, at a new place inside the cell each time; 85% of the old value stays. The rest is moved along from the last grid. Air new in view gets light in every cell. |
| Dust | Without sky above 0.035 per metre, open air 0.0003 (0.0012 until 2026-12-30, it greyed the sky): rooms get beams, the outside stays clear. Smooth in between. |
| Picture | `fog_combine.hlsl`, after glass and particles and before the upscaler. Undoes the tone mapping, dims what is behind and adds the haze, so dark places do not turn grey. |

While it is on, both installed sun shafts (volumetric and screen space) are skipped in the main view. Lamp beams of the
installed shaders stay (step 2). The scope is left out and keeps the installed shafts. Night vision: no haze.

## Found on the way

- Columns that take turns in a checkerboard doubled the cost: all columns have to trace at the same point of the loop.
- Air behind a wall kept the bright light it had when it was last seen, and it shone through at the edge. It now fades to the
  last air in front of the wall.
- A probe outside the corner of a roof seems to see the room (its distances are blurry). A probe much brighter than its
  neighbours now has to prove it with a short ray, up to seven of them.

## Checks

`tests/run.ps1 fog`: beam in the doorway, none beside or above it, still picture, walk, sudden turn, sun off, sealed room,
clear air outside, off and on. `release` also switches the beams on and off while DX11 reads them.

## In the game (2026-12-27, RTX 5080, dry, 80 readings of 5 s)

Beams 0.24 ms on average, 0.32 at most. All ray tracing 0.68 ms on average, 10 of 80 readings over 1 ms (1.11 at most).
Look accepted at density 0.1. Rain not measured with the beams on.
