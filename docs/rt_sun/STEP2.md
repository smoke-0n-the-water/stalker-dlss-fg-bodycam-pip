# RT sun shadows, step 2: everything by rays, stock maps off

`r_rt_sun 1` now has rays for people, mutants, objects, doors and the player's own body too. The stock sun shadow maps are not
drawn any more, except:

- while the PiP Scope is in use (its picture has no rays of its own), and with `r_rt_fog 0` (the installed sun shafts read them).
  The main picture does not use them even then.
- with `r__enable_grass_shadow on`, for the grass alone.

## How

- `ProbeMovers::Update` runs in `probe_light::TraceSun`, before the reflections, with a longer reach (85 m, 128 things, 800000
  triangles). `BuildBodies` writes into the sun's own command list. The reflections of that frame find the bodies ready.
- 150000 triangles at most are posed again per frame: the near ones first, the far ones of a crowd every few frames.
  (Since 12-29 that limit is only for structures built from scratch, see CHEAPER.md.)
- `sun_trace.hlsl` asks the level first, then the moving things. What is within 12 cm counts only from its front, since people are
  traced with fewer triangles than drawn. The player's body does not shade his own hands and gun. Those are told apart by the
  depth buffer (rmNear keeps them nearer than 0.02): `held_mark.hlsl` turns their z below zero in the copy the rays read. The first
  version went by material and distance, and cut the player's own shadow off 1.5 m from the eye on some ground. `r__actor_shadow off` removes his shadow.
- `R_sun.cpp`: no traverse and no drawing while the rays do it all. The maps are cleared once.

## Cheaper rays

Rays go to every second pixel, as on a chessboard. The other half asks its four neighbours, and sends a ray only where they
disagree or the surface is not flat there. A shadow thinner than one pixel can get lost that way.

## Measured in the test level (`run.ps1 sun`, 2258 x 1270)

- forest: 0.52 ms before, 0.38 now
- the same with 60 people of 6500 triangles, all moving: 0.65 ms, 0.27 of it building the people, which the reflections did before

## Known limits

- Things without a skeleton cast no sun shadow (the log counts them: "without a skeleton left out").
- Farther than 85 m, or smaller than about 1 % of their distance: no shadow from people and things.
- A new kind of person or thing casts its shadow a few frames after it appears.

## In the game (12-28, 2258 x 1270, RTX 5080)

- Same spot, standing still: 8.33 to 8.39 ms with `r_rt_sun 0`, 9.03 to 9.09 with 1, so +0.7 ms (120 to 110 FPS).
- The sun list takes 1.25 ms, 0.47 of it posing 27 people and things (585000 triangles). The mirror then takes 0.09 instead of 0.53.
- DX11 used to draw the maps meanwhile. Now it has nothing to do and waits: posing people before the G-buffer is done, and other
  lights before the sun, would hide part of that.
- Tried and dropped: a new pose for far things only every third frame. 0.244 to 0.230 ms with 20 people: the cost is not per triangle.
