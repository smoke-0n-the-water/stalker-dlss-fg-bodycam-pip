# Probe Light step 3: Indoors

| Part | How |
|------|-----|
| Lamps | Up to 32 (`ProbeTracer::kMaxLamps`), the strongest around the camera, with the falloff of the game's shaders. At each ray hit all are weighed without shadows, then one is picked by its share and gets the shadow ray. |
| Which lights count | Lit point and spot lights that stayed in one place for 0.5 s. Left out: the player's flashlight, HUD lights, static lights the renderer does not draw, and the weaker second light most lamps carry to imitate bounced light. A lamp that blinks off for less than 2 s counts again at once. |
| Doors | The collision box of the bones `door`, `door_left` and `door_right`, up to 64 within 40 m. A leaf made of planks counts as the box around them when they cover at least 80% of it. Cupboard-sized leaves are mostly skipped, barred and see-through doors always. The top level is rebuilt only when a leaf moved. |
| Changes | For one second after a door moves or a lamp switches within 25 m, probes keep 70% instead of 92% of their old light. |
| Leaks | Far-grid probes stand 5 m apart, often behind a wall. They now count only as far as they see the surface (`probe_common.hlsli`, `open`). |

`r_rt_debug 1` logs each door found, lamps, doors, scene updates and the CPU time of the search.

## Offline measurements (RTX 5080)

Trace time, 2 spots per level:

| Level | No lamps | 32 lamps | 32 lamps and a door that never stops |
|-------|----------|----------|--------------------------------------|
| Rostok | 0.135 ms | 0.155 ms | 0.282 ms |
| Garbage | 0.140 ms | 0.153 ms | 0.279 ms |
| Red Forest | 0.156 ms | 0.178 ms | 0.314 ms |
| Marsh | 0.121 ms | 0.136 ms | 0.275 ms |

Against a path-traced exact result with the level's real lamps, 8 walkable spots per level (4 of the Rostok ones in the 100 Rads), one grey for every surface, doors left out. Excess light is the mean over all pixels; a leak is a pixel more than twice too bright and visibly so.

| Level | Exact | Before | Now | Excess before | Excess now | Leaks before | Leaks now |
|-------|-------|--------|-----|---------------|------------|--------------|-----------|
| Rostok | 0.2999 | 0.3108 | 0.3084 | 0.0167 | 0.0154 | 1.98% | 1.85% |
| Lab X18 | 0.0016 | 0.0016 | 0.0015 | 0.0003 | 0.0003 | 0.31% | 0.29% |
| Agroprom underground | 0.0066 | 0.0066 | 0.0056 | 0.0018 | 0.0008 | 1.56% | 0.76% |

Left over: thin bright lines in a few corners and faint spots on one X18 corridor wall. Large leaks appeared only at two spots 4 to 5 m from any walkable point.

## Measured in game (build 8, 2026-12-25, Military and Rostok)

- The player confirmed the look: a campfire now lights the ceiling and beams of its hall.
- Trace 0.19 to 0.35 ms on average with 10 to 32 lamps. Two single traces on Military took about 5 ms; the player had turned DLSS 5 on in that run and names it as the cause (the log does not record it); the next worst was 1.1 ms.
- Lamp and door search on the CPU: 0.007 to 0.030 ms per frame on average, 0.29 ms worst, with 10 to 115 lights around.
- `r_rt` was switched off and on more than ten times without an error.

Not seen in game yet: doors (the GAMMA mod Rostok Mutant Arena Remover deletes the three arena doors of Rostok, and build 9 skipped the plank gate at the Duty post), the 100 Rads and X18 leak check, and FPS with `r_rt 0` against `r_rt 1`.

## Video options

Video > Basic has two rows, Probe Light (`r_rt`, off by default) and its strength (`r_rt_gi_strength`). Both apply at once. They show only when `r_upscaler_support` contains `rt=1`: DXR 1.1, shader model 6.5 and installed shaders that Probe Light knows. The default strength is 1, chosen by the player on 2026-12-25.

## Doors in game (build 10, 2026-12-25)

Cordon, a hut with a plain wooden door: 2 doors found and logged with place and size, up to 35 scene updates in 5 s while a door moved. Trace 0.22-0.29 ms average, 0.87 ms worst; lamps and doors 0.010 ms CPU average, 0.16 ms worst. Four `r_rt` toggles there without an error. The look is confirmed by the player. Not seen in game: the plank gate at the Duty post in Rostok, X18, lift doors.

## Step 3 result (build 10, 2026-12-25)

- FPS: about 110 with `r_rt 1` and the same with `r_rt 0`, read by the player from the counter. Frame generation, frame cap and V-Sync were off in the saved settings. The log gives 100-112 FPS for the fastest `r_rt 1` stretches.
- Trace 0.17-0.24 ms average, 0.75 ms worst (Military, Rostok).
- Leaks: none seen so far. The log shows Military and Rostok only, so X18 is still to be checked, in step 4.
- The rows in the video options show up.
- Up to 23% of frames skipped their trace in the last 15 s of the log. This happens when the GPU still reads the older results; the picture then keeps the last light for a frame. Nothing visible was reported.
