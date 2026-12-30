# Cheaper sun shadows (2026-12-29)

In the game before (log of 12-29, 01:28): shadow picture 0.73 to 1.0 ms, people and things 0.45 ms, trees in the wind 0.31 ms.

Test program, RTX 5080, 2258 x 1270, forest; same look:

| | before | now |
|---|---|---|
| rays | 0.22 | 0.22 |
| soft edges | 0.16 | 0.10 |
| 60 people | 0.265 | about 0.085 |
| 150 trees in the wind | 0.41 | 0.20 |

- **People and things:** the structure of a body is moved to the new pose (refit) and built again only after 240 to 450 moves. Refits cost 0.01 to 0.02 ms for 23
  bodies; a single build in a frame costs 0.07. The rays did not get slower with it. The flashlight, room light and mirrors use the same bodies.
- **Trees:** a near tree keeps its place in memory and its structure is only moved, never built again (`SwayPlace`). When the memory is full all
  near trees are built anew in that frame. A list that was not sent forgets the places.
- **Soft edges:** the 16 tiles around are summed once for each tile (`sun_wide_cs.h`) in place of 16 samples for each pixel. Distance and depth are packed
  into one value, so a sample is one read. How far a sample lies off the surface is worked out with a few products. The flashlight has all of it too.

Pictures before and after: 0.01 % of the pixels differ by more than 8 of 255 in the forest.
Rays stop at the first leaf they meet, which depends on the structure: 0.03 % of the pixels have another softness after a walk.

## Shadows of people in every frame

Walter saw shadows of people and of the player behind and at a low frame rate (12-28). That was put down to frame generation. A part of it was ours:
at most 150000 triangles got a new pose per frame, and the game's log of 12-29 has 677000 near, 133000 posed per frame: each thing every fifth frame
on average. In the test program, with 768000 in 60 people, the nearest had a new pose every second frame, the farthest every eleventh.

The limit now counts only structures built from scratch. Moving one is cheap, so up to 1000000 triangles are moved in every frame (`kBodyMoves`), and
a structure whose turn it is to be built waits when there is no room, but is still moved. 0.09 to 0.14 ms for those 60 people.
Mirrors, the flashlight and room light use the same bodies.
Test "no shadow in a crowd lags behind": 0.126 % of the pixels were off before, 0 now.

What frame generation makes of shadows between two real frames is not touched by this.
