# Ray traced shadows for the flashlight, lamps and fires: plan

Asked for by Walter on 2026-12-28, after sun shadows and room light. Nothing built yet.

## What the game does now (RTX TEST)

- A light that casts shadows draws a shadow map: a spot (the flashlight too) one, a lamp that shines all around up to six. `render_lights`
  (`lights_render.cpp`) packs them into an atlas of 1536 x 1536 (`-smap1536`), so many lamps share few texels each: coarse, stepped edges.
- `shadow.h` blurs them, not by how far away the caster is. The bias leaves gaps under things.
- A light without the shadow flag shines through walls and people. Which lamps and fires of the levels have no flag is not known yet: step 1 logs it.
- Still lamps keep the level's part of their map (`r__light_shadow_cache`), so much of the drawing is saved already. What is left of
  it is not measured.
- Lamps the probes use: 10 to 14 in most logs, 32 of 162 in the busiest place. Most shine on little of the picture.

## What rays add

- Edges as sharp as the picture, soft with distance by the size of the lamp. Things stand on the ground without a gap.
- A fence, a table or a man before the flashlight or a fire throws a true, large shadow. This is where it shows most: nights, cellars, labs.
- A lamp that has no shadow today can get one, so it no longer shines through walls. That can make a room darker than the level's makers
  meant: Walter looks first.

## Who casts what

| Caster | Rays | So |
|---|---|---|
| Walls, props, doors, fences, trees | In the scene | Rays |
| People, mutants, objects | Posed in this very frame since the sun shadows, up to 800,000 triangles | Rays; the farthest may lack one in a crowd, as with the sun |
| Grass | Not in the scene | A map that holds only the grass, where the game draws it now (up to 30 m, `ssfx_grass_shadows`) |
| The player | In the scene as a body of its own | Casts for lamps and fires, not for the own flashlight |
| The held gun and hands | Not in the scene | Cast none, as with the sun; lamps do shade them |
| NPC flashlights | | Stay on maps (Walter: save the performance) |

## Way through the frame

As with the sun: the rays start at the end of the G-buffer (`probe_light::TraceView`), run while DX11 draws the maps, and DX11's queue
waits for them before the first lamp is lit. One ray for each pixel of a chessboard to the middle of the lamp, no chance in it, so no grain;
the blur widens the edge by distance. No motion vectors for shadows (docs/dlss_moving_light_ghosting.md).

- One picture with four channels: the flashlight and three lamps, or four lamps. A channel is one lamp's shadow, because each lamp is lit in its own pass.
- `accum_base.ps` gets the channel's number as a constant and takes the darker of rays and map, before `s_noss`. The omni and spot
  shaders include it; the installed mod's copy is patched at load as before.
- Which lamps: the choice in `ProbeObjects::Lamps` (brightness, size, distance, 30 % advantage for those already chosen, only lamps that
  stand still), but only of what the camera sees. A lamp that joins or leaves fades between map and rays, so nothing jumps.
- A traced light then draws only its grass map. The full map stays while the scope is open (it lights its picture from the same maps) and for
  the game's own light beams (`r_rt_fog 0`).

## Measured (2026-12-28, RTX 5080, 2258 x 1270, test program, throwaway shaders)

Rays, chessboard and one blur. Two scenes: a floor with 350 boxes, and a wood whose leaves hang down to the ground (the hard case).

| | Boxes | Wood | Wood, 60 people | Highest single value |
|---|---|---|---|---|
| Flashlight, 40 m, no cone | 0.22 ms | 0.51 | 0.46 to 0.51 | 0.90 |
| 1 lamp of 8 m | 0.20 | 0.18 | 0.18 to 0.19 | 0.59 |
| 4 lamps | 0.29 | 0.59 | 0.58 to 0.59 | 1.01 |
| 8 lamps | 0.37 | 0.71 | 0.71 to 0.75 | 1.16 |

- Posing people is not in it (0.27 ms for 60 in the test, about 0.45 in the game); the sun shadows or mirrors need it anyway.
- Missing: all lamps shared one mask here. A mask for each lamp needs a wider blur pass, so four will cost more than this. Not measured.
- Not measured either: what the maps cost now and how much of it is saved.
- A first try with a floor full of boxes and crowns above the lamps gave lower or meaningless numbers and was thrown away.

## Steps

| # | Step | Contents | Done when |
|---|---|---|---|
| 1 | Flashlight | `r_rt_lamps` 0/1, 2 = pink where rays make the shadow. Only the player's flashlight, inside its cone; grass from its map. The log tells the cost, how many lamps in view have maps, how many have none, and the time the maps take. | Walter likes it in a dark cellar and among trees at night. No gap under things, no shimmer, nothing lit through a wall. |
| 2 | Lamps and fires | The three or four that matter most in the picture. Lamps without a shadow flag separately, so Walter can compare. | No jump when a lamp joins or leaves; fires flicker without flashing shadows; the Bar stays within the limit. |
| 3 | Finish | Menu row and reset, together with those still missing for sun, tree sway and room light. Scope, five levels. | Walter's word. |

## Limits

- Off by default (`r_rt_lamps 0`): no cost, picture unchanged. Needs `r_rt 1`.
- With the sun shadows and room light on, ray tracing is above the 1 ms limit already; Walter knows. So this has its own:
  **step 1 above 0.5 ms or step 2 above 0.8 ms in all, on average in the game, or frames more than 0.5 ms longer: stop and ask.**
- Fallback if it costs too much: fewer lamps, then shorter reach. Not half the picture's size: the sharp edge is the point.

## Risks

- **Two methods side by side:** traced lamps next to lamps on maps, and grass with map edges beside sharp ones.
- **The flashlight sits beside the eye:** little of its shadow is in view while standing still, most is seen at edges and through fences.
  It may impress less than fires and lamps. Step 1 is still first because it is one light and never changes places with others.
- **Darker rooms** where lamps shone through walls until now.
- **Frame generation:** shadows of moving people may judder at 4x as the sun's do (accepted by Walter for those).
- **Trees with every leaf** are the dear case, see the table.
