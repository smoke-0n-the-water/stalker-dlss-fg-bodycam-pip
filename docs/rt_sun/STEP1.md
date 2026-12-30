# Ray traced sun shadows, step 1: built to compare (2026-12-28)

Walter: "Turn off whatever the sun shadow stock engine, and replace it with ray tracing sun shadow", to compare look and FPS.

## Settings

- `r_rt_sun` 0 (default) / 1 / 2 = traced shadows painted pink. Needs `r_rt 1`, `r_rt_reflections 1` (its textures cut out leaves and
  fences) and `r_rt_fog 1` (see below).
- `r_rt_sun_soft` 1 = the real sun, 0 = hard edges, up to 5. Default 0.3 since 2026-12-30: at 1, shadows of trees lost their leaves with a low sun.
- `r_rt_sun_maps` 0.4 = the blur left on what still comes from the shadow maps, 1 = as installed.

## Who makes which shadow

| Caster | From |
|---|---|
| Buildings, terrain, props, fences, trees with every leaf | Rays, at any distance |
| People, mutants, objects, doors, grass, and level meshes the scene leaves out | Shadow maps, up to 160 m as before |

- While the rays run, the maps leave out what the rays know (`dxRender_Visual::rt_scene`, `g_smap_static_filter` 3).
- **Not** while the PiP Scope is up, nor with `r_rt_fog 0`: the scope's view and the installed sun shafts look walls up in the maps.
  Then both draw them, which costs more and blurs edges again.
- Glass casts none. Trees sway, their shadows do not (they do since STEP3.md). Leaves ignore what is closer than 35 cm, which may be the leaf itself.

## How

- One ray per pixel to the middle of the sun at render size (`sun_trace.hlsl`), no chance in it, so no grain. `sun_blur.hlsl` softens in two
  passes, as wide as the distance to the caster asks for, at most 32 pixels, only along the same surface.
- The rays belong to the frame that shows them. They start when the G-buffer is done and run while DX11 draws the shadow maps. DX11's
  queue on the graphics card waits for them before the sun is lit; the CPU does not.
- `accum_sun_near.ps`, `accum_sun_far.ps` and `shadow.h` are edited in memory (patches.py). The darker of rays and maps wins.

## Checked

- `run.ps1 sun`: edges within 1.5 cm of where they belong, 6 mm soft at the wall and 7 cm at 5 m, no light under a wall, open ground under a
  low sun does not shade itself. RTX 5080, 2258 x 1270: 0.52 ms in a dense forest, 0.28 ms in the open.
- `run.ps1 release` starts and drops sun traces mid-frame, in two sizes.
- In the game (12-28, 2258 x 1270, RTX 5080): 0.43 to 1.19 ms, mostly about 1.0; CPU 0.11 to 0.20 ms; one hitch of 0.12 s when it is
turned on. No FPS comparison was made. Walter: "the shadow is a lot sharper, like significantly sharper".
