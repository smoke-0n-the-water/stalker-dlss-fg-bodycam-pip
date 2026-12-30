# RT Reflections step 3: people, mutants, objects

Same switches as before: `r_rt 1`, `r_rt_reflections 1` (2 = show the rays), off by default, SSS 24 only.

## What it does
- Every frame that something on the screen reflects, `ProbeMovers` asks the objects within 40 m to draw themselves into a
  collector, so held weapons and attachments come along and invisible bloodsuckers do not. On or off the screen.
- The bind-pose mesh is uploaded once per model. A compute shader (`skin.hlsl`) poses it, then its acceleration structure
  is built again if the pose changed. They have their own small top level: Probe Light and the level scene are untouched.
- Limits: 64 things, 400000 triangles, 96 MB, 150000 triangles posed again per trace (the rest keep their pose a frame or
  two), 1 new thing a frame. Meshes with levels of detail use the finest one below 5000 triangles.
- Nothing of this runs while no pixel reflects (the trace counts them).

## Textures
`ProbePictures` copies them without waiting for the graphics card, and again when the game has loaded a finer version.
Before, the copies kept whatever was loaded at that moment, blurry right after loading a level.
Limits: 48 MB for the level (512 pixels, terrain 2048), 24 MB for moving things (256 pixels).

## Left out
- Of the player in first person: the body while driving, the headlamp and attachments.
- Models without a skeleton, and particles.
- Moving things cast no ray traced shadow and do not change Probe Light.
- A texture the game has never loaded shows as a flat colour.

## Checked without the game (RTX 5080)
- `tests/run.ps1 light` and `release`: failures 0. The D3D12 debug layer is not installed here, so the API use is unvalidated.
- `tests/run.ps1 crowd`, 1280 x 720: 0.05 ms without moving things; 40 things with 392000 triangles, all moving: 0.38 ms
  average, 0.79 ms worst, 23 MB.
- `shader_check.py`: failures 0 for three mod lists.

## In the game (2026-12-26, RTX TEST, RTX 5080, 960 x 540 rays)
Confirmed by Walter: people, bodies and objects reflect. Smoke stages OK, VERDICT: NO BASELINE, no [RT] errors.
- Graphics card: 0.46 ms average, 0.54 ms highest 5 s average, 0.89 ms worst. Up to 43 things, 400000 triangles, 51 MB.
- CPU: 0.05 ms average per trace, 5.7 ms worst: single spikes, probably when a new model is prepared. Open.
- FPS with reflections 0 and 1 not reported. The player's own body is still missing.

## Step 3b: the player's body, no CPU spikes
- `renderable_RenderWhole` (`IRenderable`, `CActor`): in first person the full body of the first-person shadow, where the
  visible legs are, with the held item posed in its hands. It changes nothing of the player. Third person: as drawn.
- A new model is prepared on another thread. Video memory: one new thing, two textures and four frees per frame.
- Crowd test, CPU per trace: 0.25 ms average, 1.7 ms worst (15.6 ms before the limits). Graphics card as before.
- `light`, `release`, `crowd`: failures 0.
- In the game (2026-12-26, RTX TEST): confirmed by Walter. Smoke stages OK, VERDICT: NO BASELINE, no [RT] errors.
  Graphics card 0.46 ms average, 1.01 ms worst (once). Finding and posing: CPU 0.03 ms average, 0.69 ms worst (5.7 before).
- Open: sending the trace takes 0.41 ms of CPU time on average with single spikes to 9.3 ms. It contains the DX11 Flush,
  there since step 1 and never timed before. The spikes of 8 to 9 ms all come in the
  first seconds after turning reflections on, while about 350 textures are copied, so the uploads are the likely cause.
  Later mostly 1 to 3 ms, once 5.8 ms: not explained.
- Open: a 500 ms Streamline fence timeout once per session, with reflections on or off. Cause unknown.
