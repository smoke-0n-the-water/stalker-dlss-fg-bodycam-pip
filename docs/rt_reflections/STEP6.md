# RT Reflections, step 6: the held gun (built 2026-12-26, not yet seen in the game)

`r_rt_gun`, needs `r_rt 1`: 0 as before, 1 the light of the room, 2 (default) rays for the smooth parts as well (`r_rt_reflections 1`).

- 1: `probe_resolve.hlsl` reads the probes in the mirror direction for gun pixels, at the eye. `gun_reflection` in the `hmodel.h`
  patch cuts the weather reflection where there is no sky and adds the light of the room. No pass of its own.
- 2: every pixel of the gun and its sight gets a ray, whatever its gloss (kind 4). First try: only roughness below 0.4, which was
  200 to 500 pixels on most guns and 21000 on one rifle; Walter wanted the whole gun.
- Which pixels: `MarkHudItem` sets stencil bit 0x80 for the primary item and the optic while the weapon HUD draws; hands, lenses and
  scope glass take it away. `DrawGunMark` turns it into a texture and clears the bit, because the lights compare the whole stencil.
- Rays start at the eye (the gun can reach into a wall). No people or objects. Gun pixels do not wake the rest: in a lab only they
  are traced. Where a ray meets nothing, the gun mirrors the sharp sky.
- `r_rt_gun_shine` 0 to 3, default 0.1 (chosen by Walter in the game, 2026-12-26): 0 = as smooth as the textures say, 1 = polished metal (at least 30 to 60 % of the light is
  mirrored, rough parts less), above 1 = brighter than real. Works only where rays arrived (`gun_shine` in `patches.py`).
- `r_rt_reflections 2` paints the hits on the gun pink as well; parts that mirror the sky stay normal. The log line "N % of the
  picture reflects" ends with the gun's pixels.
- In the game (2026-12-26, RTX 5080, RTX TEST): about 70000 gun pixels, 0.08 to 0.09 ms for all reflections while the rest rests;
  frames 16.2 to 16.5 ms with the gun in view and 16.3 to 16.4 without. Walter confirmed the look at shine 0.1.

Wet ground: STEP7.md.
Left out: people (cloth) and grass.
