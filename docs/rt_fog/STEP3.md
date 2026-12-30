# Step 3: the weather's fog indoors, and the scope

Console: `r_rt_fog_weather` 0 or 1, default 1. Needs `r_rt_fog 1`. 0 = the installed fog everywhere.

## How it works

- The fog of the weather has one colour everywhere, so a dark hall turned grey in the distance. The grid of the light beams
  now also adds up, from the eye outwards, how much of the way has no sky above it, and the Probe Light there (a fourth
  output of `fog_trace.hlsl`, 4.4 MB for each slot).
- The combine keeps the amount of fog. The share of the way under a roof gets the light of the room, the rest keeps the colour of
  the weather. The last blend into the sky fades by the same share. Beyond 80 m the way counts as open.
- A column of the grid that met a wall in front of the pixel does not count, so there is no bright edge beside a pillar.
- Patch `COMBINE` in `patches.py`, for `combine_1.ps`. If it does not fit the installed file, a line in the log says so and only
  this part stays off.
- **Water** needs no change: it fades into the picture behind it, which has the lit fog already.
- **Scope:** the same patch works in its capture shader, and the haze and beams are now laid over the scope picture too, also
  over the one from before tone mapping that the lens shows. Its installed lamp beams and sun shafts are skipped like in the main view.
- Night vision: off, as the beams.

## Checks

`tests/run.ps1 fog`, 27 in all, new: a sealed room, outside, from a room through its door, both sides of a post, a still picture. Errors count as they
show in the thickest fog of the game (1 % for each metre): at the worst pixel of a sealed room 0.4 % of the daylight fog is left and
it moves by at most 0.35 %. Shader checks clean with three mod lists. Not measured in the game yet.

Limits: smoke and other particles keep the installed fog. Fog over partly covered places (under trees) changes in part.

## Blocks behind a tree (2026-12-29)

Walter's video: square patches of fog on a pine seen through the crown of a nearer tree, 26.4 pixels wide at 4K, which is one column of the grid.
The ray that looks for the wall in a column met trees as light rays do, as a few solid stand-ins for the leaves. A column stopped by one took the
air under the tree (no sky above) for all the air up to the pine, the next one did not.

Now that ray meets the trees with every leaf and passes all that has holes; trunks, ground, walls and doors still stop it. Test: under nine trees, a
place 70 m away. The share without sky jumped by up to 0.218 from one pixel to the next and changed by 0.887 while standing still, now 0.005
and 0.007. Such a view now needs light in the air behind the crowns as well: 0.078 to 0.130 ms there. `FOG_TREES=1` runs only this test.
