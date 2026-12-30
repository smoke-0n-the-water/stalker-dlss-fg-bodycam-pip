# RT Reflections, step 5: shiny surfaces (built 2026-12-26, not yet seen in the game)

Before this step only water and puddles get rays. Atmospherics' gloss pass (`ssfx_ssr_gloss.ps`) already decides for every other pixel
whether it reflects (weight) and how rough it is; its screen-space result fades to the flat weather reflection where the
screen does not show what is mirrored. That gap is what rays fill.

## What gets a ray
World surfaces that are smooth enough to show a picture: wet concrete and tiles in rain (`rain_patch_normal.ps` raises their
gloss), metal, lacquer. Not: the held gun and hands, grass and leaves, cloth, anything rougher than 0.4.
Window glass is drawn later, not in the G-buffer, so it is NOT part of this step.

## How
1. `reflect_input.hlsl`: a third kind (3) next to water (1) and puddle (2), chosen from the packed gloss data.
2. `screenspace_reflections.h` patch, not-ground branch: `scene * HitFade` stays, the ray fills `1 - HitFade`. A ray that
   leaves the level adds nothing: the weather reflection stays, as today.
3. Rays are mirror-sharp, so the share of the ray fades out from roughness 0.2 to 0.4 instead of adding noise.

## Order and limits
- First measure: how many pixels qualify (dry yard, rain, lab) and the time. The rays are capped at half the render size,
  so the ceiling is a picture full of water, which Walter has already played: 0.46 to 0.7 ms average, 1.0 to 1.4 ms worst.
- Limit as before: at most 1 ms average on the RTX 5080, otherwise stop and ask.
- If dry places show no clear difference, keep it for wet surfaces only.

## Built
- `reflect_input.hlsl` picks the pixels and bends a ray that a bump would send into its own surface to just above it
  (the flat normal comes from the depth of the neighbours).
- `ssfx_ssr_gloss.ps` is now patched as well: it dropped every reflection closer than 1 m to spare the held gun, which would
  have emptied a wet floor under a crouched player. Now only the gun itself (its mark in the motion vectors) is dropped.
- Log with `r_rt_debug 1`: "N % of the picture reflects on average". `r_rt_reflections 2` still paints every hit pink.
- Checked: build, shader check on four mod setups, offline trace tests, all without failures. They do not show the look or
  the cost in a real level. More places reflect now, so moving things are prepared nearly everywhere (0.2 ms CPU so far).

## Second round (2026-12-26, after the lab test)
In X18 only 0 to 2 % of the picture got a ray, seen as specks up close: dry tiles, concrete and painted metal are rougher than
0.4, and the installed gloss pass drops everything above 0.65. Now:
- Rays up to roughness 0.75. Above 0.35 only every second pixel gets one, and the lookup averages 12 of them over a cone that grows
  with roughness and distance (20 pixels at most). Above 0.4 the screen is not searched any more where a ray has an answer.
- `r_rt_reflections_strength` (0 to 4, default 2; 1 = what the material says), for all but water, puddles, the held gun, plants and skin.
- The new lookup runs in DX11, so its cost is not in the `[RT] reflections GPU` line: compare the frame time too.

## Third round (2026-12-26): the second round is taken back
In the lab it cost about 1.2 ms per frame (15.0 against 13.8 ms at one spot) and Walter could hardly tell on from off: dry rough
surfaces only give back a faint smear, and the lab is dark. Rays are again for roughness below 0.4 only; the strength setting is gone.
New: where no water or puddle is in view and less than 1 % of the picture is shiny (2 % to start again), the trace only counts
pixels. No rays, no people and objects made ready. The log line "... frames without rays, too little reflects" tells how often.

Run in game 2026-12-26: X18 rests in every frame, 13.97 ms with reflections on and off. At the Military Warehouses less than 0.5 %
of the picture reflected, but any water at all kept the rays awake, for 0.49 ms. So water and puddles now rest below 0.1 % of the
picture too (0.2 % to start again); the log line gives their pixel count.
