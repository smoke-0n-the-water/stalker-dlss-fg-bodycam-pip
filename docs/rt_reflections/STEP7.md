# RT Reflections, step 7: wet ground and roads (built 2026-12-26, not yet seen in the game)

`r_rt_wet` 0 to 5, default 1, needs `r_rt_reflections 1`: 0 = off, 1 = like a film of water, more = stronger.

- The installed gloss pass gives soil without a puddle no weight, so it never reflected. `rt_wet_film` in the `ssfx_ssr_gloss.ps` patch
  gives a weight to upward facing soil, roads and floors while the game's wetness (`rain_params.y`) is above 0 and the baked sky light
  says the place is open. Dry ground gets no ray at all. At most half the strength of a puddle; where a puddle is stronger it stays.
- Left out: walls, people and moving models (motion vector mark), plants, cloth, surfaces smoother than 0.4 (kind 3 has them).
- Told to the passes after it by a colour no sky has (soil: 1, 0, 0) or by roughness 1 of 63 (the rest).
- Kind 5 in the trace: the normal is the lie of the land over about 0.2 m (ReflectGroundNormal), people and objects included.
- `screenspace_reflections.h` returns early for it: no search on the screen and no sky, only what the rays hit.
- Resting: ground counts from 2 % of the picture. The log line has "wet ground N" pixels, part of "N % of the picture reflects".
- First try in the game (2026-12-26): wet ground 0. The terrain shaders write -0.3 (SSFX_MAT_TERRAIN) where others tell that they move,
  so all soil was skipped; rough stone was refused as well. Both fixed. `tests/wet_ground_test.py` runs the installed gloss pass and
  `reflect_input` on a flat plane and showed the same 0 % before the fix.
- The log says how wet the ground is: "weather: ground N % wet". Wetness starts at 0 after every load.
- Second try: ground 0 % wet although it rained. The weather editor pauses the weather, and the wetness only grew inside the paused
  part (`CEnvDescriptorMixer::lerp`). It now grows in `CEnvironment::lerp` in both cases; without the editor nothing changes.
- For testing: `r_rt_debug 2` soaks the ground at once, `r_rt_reflections 2` paints wet ground clearly pink (weight at least 0.6).
- Third try (2026-12-26): Walter saw it work, but grainy while moving. Cost with 45 % of the picture wet: 0.58 ms reflections and
  0.27 ms probes on average. The grain: normals from points 8 pixels away measured pebbles and parallax (neighbours 5.45 degrees
  apart, now 0.37), one lamp picked at random per ray (9.9 % flicker in the test, now 0.8 %: the two strongest lamps get a shadow
  ray each, STEADY_LAMPS), leaves in shadows by chance (now by their texture). The probe trace keeps its random picks.
  The crowd test costs the same, but has no lamps; the second lamp ray has to be measured in the game.
- Fourth try (2026-12-26): grain gone per Walter, but the image broke in a ring around the held gun. ReflectGroundNormal gave up and
  took level ground when a point it measured landed on the gun (up to 7.5 degrees off in the test). Now a plane is fitted through 16
  points and those on the gun do not count (1.5 at worst). Also: ground the gun still covered in the last picture had no ray, the
  lookup now takes the closest traced wet ground.
- Checked: wet_ground_test, tracer tests, three shader setups. Not covered: the look, sparkling while moving, and the cost in rain, which must stay
  below 1 ms on average for all ray tracing. If it does not: fewer rays for kind 5, or leave out people for it.
- Ring and grain confirmed gone by Walter (2026-12-26): 0.69 ms for all ray tracing on wet ground, 0.80 in the worst 5 seconds.
- Video menu: wet ground (r_rt_wet), gun reflections (r_rt_gun), gun shine (r_rt_gun_shine), shown when r_upscaler_support says rt_wet=1 and rt_gun=1.
- 2026-12-27: r_rt_wet default 2 (Walter's pick). The held gun was noisy while moving: rays followed every bump of its texture (neighbours 9.7
  degrees apart in wet_ground_test, now 2.7). Now: mean normal of 8 pixels around, textures as coarse as the curve of the metal asks, 9 rays
  blended in the lookup.
- Moving gun confirmed clean by Walter (2026-12-27). r_rt_gun_shine ends at 0.3, default 0.1. Menu: a button puts the ray tracing section back to
  the engine's defaults (Probe Light and reflections off as well); its values are in ray_tracing_defaults of modxml_dlss_options.script.
- Puddles (Walter's video, 2026-12-27): not as crisp as wet ground, the ripples tore the player's image and the clouds to pieces. Wet
  ground mirrors like a level film. Now `r_rt_puddle_ripples` 0 to 1, default 0.1: how much of the ripples bend the mirror image, 1 = as
  the installed shaders. The rays, the search on the screen and the sky use the same calmer water (RIPPLES in patches.py). Neighbouring
  pixels in wet_ground_test: 1.06 degrees apart before, 0.11 now. The white edge at trees is gone per Walter.
- Trees (Walter's video, 2026-12-27): with calm puddles a tree looked like a few big flat triangles, because the scene keeps only as
  many whole leaf cards as are solid (Probe Light step 2). Now each such tree is there twice: like that for light and shadows (instance
  mask `kLightRays`), and with every leaf card cut out by its texture for the mirror ray itself (`kMirrorRays`). Leaves let half of the
  sun through to their other side. `r_rt_tree_leaves 0` = as before. Test `run.ps1 trees` (900 trees, 100 % and 78 % of a 1129 x 635
  picture reflect): 0.125 to 0.196 ms looking down, 0.125 to 0.371 ms looking far; the light trace stays at 0.101 ms. The trees do not
  sway, and what hides the sun from a leaf are still the whole triangles.
