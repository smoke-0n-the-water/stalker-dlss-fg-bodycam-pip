# Step 1: smoke, dust and debris

Console: `r_rt_particles` 0/1, default 0; 2 paints everything it lights pink. `r_rt_particles_min` 0 to 1, default 0: the least share of the
installed brightness left in the dark. Needs `r_rt 1` and `r_rt_fog 1`.

## How it works

- `fog_trace.hlsl` writes a sixth output per cell while it is on: light from all around, the sun where it gets in, the lamps
  (traced also when `r_rt_fog_lamps` is 0). R11G11B10, 2.2 MB for each of the 4 slots. The grid starts afresh when it is switched.
- One patched copy of the installed `particle.vs` (`PARTICLE` in `patches.py`) looks it up at each corner, adds the flashlight, and turns it
  into the brightness of a white wall there after exposure and tone mapping. At 0.55 or more (`kSmokeShown`, a guess to be judged in the
  game) the colour stays the author's. Beyond 64 to 80 m it fades to the installed look.
- No shader of an effect is made anew: `CParticleEffect::Render` swaps the vertex shader for its one draw. It reads its own buffer
  (b13) and textures (t100, t101) only, so everything the engine bound for the installed one still fits. `shader_check.py` compares
  slots, constants and inputs and outputs of the two.
- Lit: passes that cover their background (`bus_alpha_blend`) with that vertex shader, except distortion and what glows. `Glows()` in
  `probe_light.cpp` tells by the names of texture and effect: tracers, flashes, fire, sparks, explosions, flares, anomaly textures.
- The scope gets it as well, as do smoke drawn after the upscaler and gun smoke that uses `particle.vs`. Night vision: off, as the beams.
- If the patch does not fit or compile, a line in the log says so and only this stays off.

## Checks

`tests/run.ps1 fog`, 8 new: daylight 2.75, sealed room 0.004 at most, sun in a doorway 2.0 against 0.09 beside it, under a lamp 5.4 in
its colour, a strong lamp behind the wall 0.001, still picture within 0.5 %, off again. Shader checks clean with three mod lists.
Cost in the test level: 0.01 ms more (light beams 0.095 to 0.105 ms). The vertex work is not measured; the look is untested in the game.

## Fixed after the first test

Walter saw nothing pink at all (2026-12-28). Shaders of effects are named after the skinning mode of whatever was loaded before them:
`particle_0`, `particle_1`. The engine asked for the name `particle` and passed most smoke over. It now asks for the file (`SVS::source`).
With `r_rt_debug 1` a line every 5 seconds counts the draws that take the light, glow by their name or have a shader of their own.

That was not enough (second test, 0 of 14000 draws lit): particles are never strictly sorted (`r__dsgraph_build.cpp`), so smoke is drawn by
`r_dsgraph_render_graph` with priority 1. The sorted lists, the only ones hooked, hold just the distortion. Both are hooked now; the first
keeps the last shader in a local, which a swapped draw resets.

## Light may lift it

Third test (2026-12-28): pink with 2, but Walter saw no difference between 0 and 1. In the video 1 was only on under a clear noon sky,
where the brightness was held at the author's: the light could darken and tint, never lift, so daylight looked stock by design.
`r_rt_particles_lift` (0 to 2, default 1) lets light above `kSmokeShown` go on, at most 1.8 times the author's colour at 1; 0 is the
old look. `r_rt_particles 3` shows the light alone on the smoke, without the author's colour.
