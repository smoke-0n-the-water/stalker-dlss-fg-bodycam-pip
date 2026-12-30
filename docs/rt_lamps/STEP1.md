# Ray traced flashlight shadows, step 1

`r_rt_lamps` 0 / 1, 2 paints the traced shadows pink. Off by default. Needs `r_rt 1` and `r_rt_reflections 1` (the textures for holes in leaves
and fences). Only the player's own flashlight; NPC flashlights, lamps and fires keep their maps.

## How

- The rays of the sun shadows with another aim: `sun_trace.hlsl` is compiled a second time with `LAMP` (`lamp_trace_cs.h`), `sun_blur.hlsl` too
  (`lamp_blur_cs.h`). In `probe_tracer.cpp` what belonged to the sun is now a `Shade`, one for the sun and one for the flashlight. The people posed for the
  first of the two serve the other and the mirrors as well.
- One ray to the middle of the lamp, for what is inside its cone and reach and faces it. The soft edge is that of a glass 3 cm wide, so it
  grows with the distance between thing and shadow.
- The player's body casts none (the lamp is on it), nor does anything within 10 cm of the lamp. Hands and gun get none: the lamp is beside them.
- `accum_base.ps` is patched in memory (`patches.LAMP`) and compiled for the texture of the flashlight in use. DX11's queue waits for the rays
  just before the flashlight is lit.
- `lights_render.cpp`: the flashlight's map is not drawn any more, but for the grass within `ssfx_grass_shadows`. It is drawn in full while the PiP Scope
  is in use, and with `r_rt_fog 0` or `r_rt_fog_flashlight 0` if the flashlight has an installed beam.

## Cost in the game: `r_rt_lamps 3`

Rays and shadow map take turns, 2 seconds each, and `flashlight compared` in the log tells how much longer a frame with the rays is. Stand still with
the flashlight on and frame generation off. Turning the light off or opening a menu throws the running pair away, not what was counted before;
another value of `r_rt_lamps` starts afresh.

## Log (`r_rt_debug 1`)

- `flashlight shadows GPU ...` the rays and the blur.
- `lamps in view: ...` how many have shadow maps, how many maps, how many shine without a shadow, and the CPU time of drawing the maps. With
  `r_rt_lamps` 0 as well, to compare and to plan step 2. The graphics card's time for the maps is not in it.

## Half the size (2026-12-28)

Walter: "the performance lost is too much". `r_rt_lamps 3` said +0.33 ms a frame (+- 0.16, on the move), the middle one of 8 was +0.44.
Now rays and blur work at half the width and height, and the patched `accum_base.ps` brings that to full size: of the four pixels around, those
count that lie as deep as the one being lit, so shadows do not run over the edges of things.

In the test program (`run.ps1 lamp`, 2258 x 1270, RTX 5080), a wood with leaves down to the ground, the hard case:

| | rays | blur | together |
|---|---|---|---|
| before | 0.25 ms | 0.29 ms | 0.54 ms |
| half the size | 0.08 ms | 0.07 ms | 0.15 ms |

Bringing it to full size happens in the game's own shader and is not in these numbers; `r_rt_lamps 3` has it. 10 MB of video memory in place of 38.

The price: 8 m away on the ground an edge is 10 cm wide where it was 5. Edges narrower than a pixel of the half size picture still take a
little of their neighbours; left hard, as for the sun, all shadows sat 2 cm too close to the lamp there (the test looks for that now).

Tried and dropped: rays for one pixel of four and the rest only at edges, with a small blur at full size. 0.30 ms and grain on leaves.
Rays only where the beam is bright: at the edge of the picture little would be saved, and in a dark cellar light would show through walls.

## Known limits

- The rays start 2 to 3 cm above the surface, as the sun's do. A very low light therefore ends a shadow a little early: 11 cm in 8 m in the test.
  Seen from beside the lamp that is hard to notice.
- The blur is as wide along the ground as across it. In truth a low light stretches it.
- Up to 1.5 cm behind a wall thinner than 25 cm can stay light, as with the sun.
- Grass comes from the map and has its edges.

## Rails close to a wall (2026-12-30)

Within 25 cm of a wall only faces turned to the ray counted. Rails and pipes often have no side towards the wall, so light came through their
shadow (stairs in Agroprom Underground). Now backs count too, from 5 cm in front of the surface on; the ground keeps its rule (1 m).
`run.ps1 lamp` and `sun` test it; cost: 0.350 -> 0.355 ms (three lamps, flashlight, sun, 60 people), sun 0.340 -> 0.344 ms.

## Rail shadows that flicker (12-30)

Not the rays: Atmospherics' `combine_1.ps` smooths the noise of its sun bounce. In dark, dim places every pixel takes over light
from places up to 30 cm away, other ones each frame, four frames in turn (`atmos_bnc_denoise`). In the narrow black shadow of a
rail that light jumped to and fro. Probe Light has taken that bounce out, so `COMBINE_CALM` skips the smoothing too.
`tests/calm_dark_test.py` runs the installed function: 49 percent swing before, 0 after. With `r_rt 0` nothing changes.
