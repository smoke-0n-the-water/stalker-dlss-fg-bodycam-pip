# RT Reflections step 1: water and puddles

Water and puddles of the main view reflect the level outside the screen. `r_rt_reflections 1`, default 0, needs `r_rt 1` (Probe Light), DX12 and Screen Space Shaders 24 with Atmospherics 2.69. `2` paints every traced hit pink. `r_rt_debug 1` logs the cost every 5 seconds.

## How it works

1. After the installed puddle pass, DX11 draws the reflecting surfaces (world normal, depth, water or puddle) at half the render size, at most 1280 x 720 pixels: `reflect_input.hlsl`, `reflect_water.hlsl`. The installed gloss pass decides what is a puddle.
2. The Probe Light queue waits for that picture and traces one ray per pixel in the Probe Light scene (`reflect_trace.hlsl`). A hit is shaded like in Probe Light: colour per triangle, sun and one lamp with shadow rays, probes for the rest.
3. The next frame reads the result. Since 2026-12-28 DX11 waits for it on the graphics card, the CPU never does: before, only results the CPU knew to be finished were shown, 3.8 frames old in the game without frame generation, and people trailed behind in the mirror. `rt_refl_lookup` in `patches.py` finds a pixel's place in the older picture by following the mirror image, not the surface.
4. In-memory copies of `ssfx_ssr` and `ssfx_water_ssr` use it in place of the sky and cover guess. Where the screen shows what is reflected, the screen-space result stays. No shader file is changed.

Off: nothing exists and the installed shaders run. A failure turns only the reflections off, Probe Light goes on.

## Not in this step

Textures on what is reflected (step 2), people, mutants, objects and grass (step 3), scopes, other wet or shiny surfaces, a menu row.

## Limits

- Target: at most 1 ms on the RTX 5080 in game, otherwise stop and ask Walter. The offline test level (about 220 triangles) takes 0.04 ms for 1280 x 720, which says nothing about a real level.
- Memory: 64 bytes per ray pixel, at most 56 MB, plus the Probe Light scene.
- Rays start again behind a surface met from its back, up to 5 times (parallax ground lies below its triangles).

## Checks

- `rt/tests/run.ps1 light` and `release`: red and white wall, distance, sky, sunken ground, lamp room, every trace seen, release in flight.
- `shader_check.py` on `RTX TEST`: failures 0, also with the puddle header of Glossy Puddles and of Atmospherics.

## Result on the RTX 5080, 2026-12-26

On `RTX TEST` with real levels (two loads, 1.8 and 1.9 million triangles), look confirmed by Walter at swamp water, also with `r_rt_reflections 2`.

- 0.02-0.07 ms average at 960 x 540, 0.27 ms worst, no skipped frames, 31.6 MB. Well below the 1 ms limit.
- Smoke stages all OK, no `[RT]` errors, switched on and off several times without trouble.
- Not measured: FPS with `r_rt_reflections` 0 against 1, puddles on their own, a lake that fills the screen, other cards.
