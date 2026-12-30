# Detailed room light: plan (2026-12-28)

Walter picked it on 2026-12-28 as the next big step in looks. Step 1 built the same day: STEP1.md.

## Why

Probe Light stands on a grid of points metres or half metres apart, so its light is smooth: a chair leg, a shelf, a pipe along a wall get the
light of the room but no soft shadow and no colour from what is next to them. The installed `ssfx_ao` (corner shading) and `ssfx_il`
(screen bounce) fill that in from the picture only: they lose what is off the screen or hidden, and leave dark rims around the gun.

## What

For every second pixel each way, one short ray (about 2 m) in a chance direction around the surface's normal:
- it meets something: the light that leaves that spot (`ShadeHit`: sun, lamps, probes, its colour);
- it meets nothing: the light of the probes from that side, as now.

The mean over some frames is the light of the pixel. Where rays are missing or not trusted, today's probe light stays.
`ssfx_il` is off with Probe Light anyway. `ssfx_ao` was off too in the first build; Walter found that paler and worse, so it stays and the
darker of the two counts (STEP1.md).

## How

- Runs like the sun's rays: started when the G-buffer is done, on the compute queue beside DX11's shadow maps, ready before
  `combine_1`. The light belongs to the frame that shows it. Needs the G-buffer copies of `TraceSun` also with `r_rt_sun 0`.
- One ray is grainy. Cleaning: (1) mix with the frames before, found by `s_motion_vectors` and checked by depth and normal; (2) two
  blur passes along the same surface, narrow where the ray met something close; (3) raise to full size by depth and normal.
- The result takes the place of `s_probe_light` for the world (`probe_resolve.hlsl`), so `hmodel.h` needs little more. Held gun and hands: as now.
- PiP Scope: as now (probes only), no rays of its own.
- Setting `r_rt_detail` 0 (default) / 1 / 2 = shows this light alone. Needs `r_rt 1`.

## Cost

Measured 2026-12-28 on the RTX 5080 with a throwaway change of `reflect_trace.hlsl`, 1129 x 635, one ray per pixel, hits shaded:

| Scene | GPU |
|---|---|
| Open ground, nothing within 2 m | 0.03 ms |
| 6000 small boxes, most rays meet something | 0.31 ms |
| Dense forest, rays of 1000 m instead of 2 m | 0.18 to 0.59 ms |

- Cleaning is **not measured**, guess 0.2 ms. Expected in all: 0.25 to 0.55 ms, most of it beside DX11.
- Saved: most of `ssfx_ao` (quality 8), **not measured**. Correction 2026-12-28: `ssfx_il` saves nothing, it was off with Probe Light already.
- Cleaning measured in step 1: 0.13 ms.
- Video memory: about 30 MB (guess).
- Walter's limit: if the frame with it on is more than 0.5 ms longer than with it off, stop and ask.

## Steps

1. Rays, cleaning, console setting, stock AO and IL off. Test: a box on the floor darkens where it should against a reference of
   many rays, no light through a wall, no grain above a set limit when still, no trails behind a moving box. Then Walter: look and FPS, on and off.
2. What step 1 shows in the game: trails, grain in motion, leaves and grass, people and doors as blockers, the flashlight's bounce.
3. Menu rows and the reset button, together with those of sun shadows and tree sway.

## Risks

- Grain or trails on fast turns are the main one: DLSS and frame generation come after it. If cleaning cannot do it, the light goes back to a
  smooth shading term (how open the place is) that only darkens the probe light, which is far less grainy.
- The look was tuned with `ssfx_ao`; rays darken other places than it did. Walter said "Keep it dark", but the look is their call.
