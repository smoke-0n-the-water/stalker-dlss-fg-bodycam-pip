# RT Reflections step 2: real textures

What water and puddles reflect shows its texture instead of one colour per triangle. Same switch as step 1 (`r_rt_reflections`).

- `CollectProbeScene` also keeps the texture coordinates of each triangle and the texture of each mesh, in main memory (about 30 MB per level). Turning reflections on uploads them.
- `ReadProbeTextures` copies the small mips of the level's textures from DX11: all together at most 48 MB, up to 512 pixels each (terrain more, one texture covers the level). Over the budget, every texture is halved until it fits. This waits once for the graphics card: a short hitch when reflections are turned on or a level starts.
- The mip follows the distance the ray has gone. Fences and leaves are cut out by the texture itself instead of by chance.
- Probe Light still uses the flat colours, its look and cost do not change.
- A texture in an unusual format, or one that is not loaded, keeps the flat colour. The log says how many are used.
- Detail textures, bump maps and shine are not in it.

## Checks

- `rt/tests/run.ps1 light` and `release`: 38 checks, failures 0. New: a wall with four colours, a hole in a texture.
- `shader_check.py` on `RTX TEST`: failures 0.

## Result on the RTX 5080, 2026-12-26

Look confirmed by Walter at swamp water on `RTX TEST`, smoke stages OK, no `[RT]` errors.

- 0.04 ms average, 0.10 ms in the most expensive 5 seconds, 0.35 ms worst, no skipped frames.
- 281 to 295 textures, all but one or none used, read in 11 to 37 ms. Video memory: 16 to 53 MB textures (the 48 MB limit counts the data, each texture is rounded up when it is placed), 28 to 29 MB coordinates, 32 MB pictures.
- FPS about 223 with reflections off and on, but that is the 240 Hz frame limit with frame generation: it only shows that the limit is still reached.

## Open

- The copies are made of what DX11 has loaded at that moment. Right after loading a level some textures were still coarse (25.6 MB against 36 MB later), and they stay so until reflections are turned off and on.
- Once, about when a screen recording started and shortly after reflections were turned off, Streamline reported a 500 ms fence timeout. Two other switches off in the same session did not. Cause not known.
- Not looked at: puddles on their own, other cards.
