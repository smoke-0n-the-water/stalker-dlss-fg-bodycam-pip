# Probe Light step 5: the player's flashlight (parts 1 and 2 built 2026-12-26, not seen in the game yet)

Goal: the lit spot of the player's own flashlight sends soft light back into the room. Today it is left out (step 3) because it moves.

## Why it cannot simply join the lamps
A near probe is traced again every 8th frame and keeps 92 % of its old light. At 72 frames a second it takes 0.9 s to follow half of a
change and about 3 s to follow 90 %. Even with the faster 70 % setting it is 0.7 s. The light would trail behind the beam.

## How
1. Each frame 64 rays go out from the flashlight, spread by the brightness of its own light texture (GAMMA: 110 degree cone, bright
   middle, dark well before the edge). Each hit is a small light: place, normal, colour of the surface.
2. All 6912 near probes add up those small lights each frame, in a texture of their own (2304 x 192, 1.7 MB for each of the four
   slots) that keeps half of the last result. 8 shadow rays per probe, one for 8 neighbouring points, keep the light from passing
   through walls.
3. The resolve reads that texture next to the probes' light (`PROBE_TORCH` in `probe_common.hlsli`), so the scope gets it as well.
4. In reflections the flashlight becomes one more lamp, so what they show is lit by it too.

Only the player's own headlamp or hand-held light. Not: NPC lights, muzzle flashes, a second bounce, anything beyond the near probes
(about 10 to 13 m, fading out).

## Checked by calculation (tests/flashlight_sim.cpp, closed grey rooms, the real light texture, one bounce)
Error in % of the room's mean light, average / worst 5 % of the points start at. Jump: change per frame beyond the exact one while the
beam turns 0.3 degrees a frame.

| Room | Probes, 64 points | Probes, 256 points | Jump | Added up per pixel, 64 points, no shadows |
|------|------|------|------|------|
| Small room 4 x 3 x 5 m | 20 / 78 | 21 / 76 | 0.9 | 5 / 27 |
| Hall 10 x 4 x 14 m | 13 / 41 | 12 / 42 | 1.1 | 9 / 36 |
| 0.7 m from a wall | 25 / 116 | 25 / 116 | 0.1 | 0 / 0 |
| At the floor | 14 / 68 | 15 / 67 | 0.1 | 1 / 3 |

So 64 points are enough, and the light stays calm without old light to smooth it. What is left is the 1.25 m between probes: too soft
close to the lit spot. If that shows, the small lights can be added up per pixel near the spot. The calculation has no obstacles,
so it says nothing about leaks.

## Part 1, measured (RTX 5080)

`torch_points.hlsl` and `torch_probes.hlsl`, switched on by `ProbeTracer::Light::torch`.

| Trace time | Without | With the flashlight, turning |
|------|------|------|
| Rostok, 32 lamps | 0.145 ms | 0.168 ms |
| Red Forest, 32 lamps | 0.170 ms | 0.190 ms |
| Garbage, 32 lamps | 0.154 ms | 0.174 ms |
| Lab X18, no lamps | 0.103 ms | 0.126 ms |

Against an exact one-bounce result on the real level meshes, 8 walkable spots each, one grey for every surface. Error is the mean over
all pixels in % of the mean light, a leak is a pixel more than twice too bright and visibly so, flicker is the change per frame beyond a
steady one while the beam turns 0.3 degrees a frame.

| Level | Exact | Ours | Error | Leaks | Too dark | Flicker |
|------|------|------|------|------|------|------|
| Lab X18 | 0.00435 | 0.00404 | 27% | 0.45% | 3.1% | 2.3% |
| Rostok | 0.00314 | 0.00288 | 28% | 0.65% | 1.9% | 5.0% |
| Agroprom underground | 0.00321 | 0.00254 | 37% | 0.37% | 3.6% | 3.2% |

- 4, 16 and 64 shadow rays gave almost the same picture; they only change the flicker (Rostok 7.0% with 4, 3.9% with 16).
- Keeping half of the last result cut the flicker from 12.5% to 5.0% on Rostok. 90% of a change is there after 4 traces.
- Too dark is mostly what lies beyond the near probes: no bounce more than 10 to 13 m from the player. The far probes could carry it, at
  2.25 times as many probes (estimate 0.05 ms and 26 MB in all instead of 7).
- The light hangs 0.3 m behind the player's eyes, so its rays pass the inner side of a wall behind them.
- Tests (`run.ps1 light`): stays inside walls and a shut door, passes an open one, turns within four traces, on and off at once, still
  while the beam is still, stays in place when the grid moves.
- Not covered: colours and brightness against the game's own flashlight, cards other than the RTX 5080.

## Part 2, in the game

- `r_rt_flashlight` 0 to 20 (default 1), only with `r_rt 1`: 0 off, 1 true to the beam, more is stronger by taste. It scales the bounced
  light only, not what reflections show of the beam.
- First look (X18, 2026-12-26): at 1 Walter could hardly tell on from off. The bounce averages about 0.004 there, an estimated 1 to 2% of
  the lit spot. Hence the strength. Walter tried 5, then chose 1 as the default.
- Trace with it in X18: 0.11 to 0.24 ms, the same range as without. The strength is one factor and costs nothing.
- NPC lights are ordinary lamps (step 3): traced only while they hold still, at true strength, without their texture.
- `ProbeObjects::Flashlight`: the brightest lit spot light marked as the player's, within 5 m of the camera (a torch keeps the mark when
  someone else carries it later).
- `probe_cookie.hlsl` shrinks the light's texture to 32 x 32, read back once for each texture. Its angle is the game's projection, the
  cone plus 3.5 degrees. The log says `[RT] flashlight: texture ...` when it is ready.
- In reflections it is a round lamp with the texture's mean brightness.
- `r_rt_debug 1`: the "trace GPU" line ends with the number of traces that had the flashlight.

## Order
1. **Offline first.** The two passes in the tracer, tests: follows a turned beam within 2 frames, nothing through a wall or a closed
   door, dark at once when switched off, cost. Go on only when the extra cost is at most 0.2 ms on the RTX 5080.
2. **In the game.** Find the light, read its texture, add the layer. `r_rt_flashlight` 0/1 for comparing, part of Probe Light (`r_rt 1`).
3. **Look.** X18 and a small room, on and off. Then reflections, then a second test on ordinary levels.

## Risks
- The held gun and hands do not take probe light, so they stay as they are.
- "Keep it dark" still holds: a sealed room without the flashlight on must look as it does now.
- Limit for all ray tracing together stays 1 ms on average, else stop and ask. Now, from the logs: probes 0.11 to 0.23 ms, reflections
  0.03 (nothing reflects) to 0.7 ms (rainy village). 0.7 + 0.2 + 0.2 would be just over it: measure that place.
