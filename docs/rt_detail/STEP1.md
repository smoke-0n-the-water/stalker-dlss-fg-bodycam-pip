# Detailed room light, step 1 (2026-12-28)

`r_rt_detail 1` (default 0, needs `r_rt 1`; `2` shows the light of the room alone, on white surfaces).

## How it works

- `probe_light::TraceView` (was `TraceSun`) copies the G-buffer once for the sun's rays and these. Each has its own command list, so the sun's
  result does not wait for this one. Works at night and with `r_rt_sun 0`.
- `detail_trace.hlsl`: one ray of 2 m for each pixel of the half picture. Hits send the light `ShadeHit` gives them, people a dark grey in
  the light of the probes. Then the mean over up to 32 frames: the same place in the picture before, found from the two cameras,
  checked by plane and normal. No motion vectors, so a moving person starts anew where their surface moved off its old plane.
- `detail_blur.hlsl`: two passes of 5 x 5 pixels, only along the same surface and only between places about as open.
- `probe_resolve.hlsl` raises it to the whole picture and puts it into the probes' texture: light = probes x open share + light of the hits.
- `hmodel.h`: the installed corner shading (`ssfx_ao`) stays, and the darker of the two counts. The resolve pass writes what share of the light the
  rays left (brightness with and without them); the installed shading only adds what it finds beyond that, so nothing is darkened twice.
  What shines gets the darker of the installed shading and the rays' near openness (0.8 m).
- Changed after Walter's first test (2026-12-28): "r_rt_detail 0 somehow looks darker and better". Before, `ssfx_ao` was drawn for hands and
  gun only, and the rays alone were paler: they know no bumps of the textures and give back light from what they hit. That build also cost
  no FPS that could be told from the noise (9.2 to 9.8 ms with and without, the same place indoors); the installed shading's cost now comes back.
- Without `r_rt_reflections 1` people and objects do not count: their models come with the reflections.
- PiP Scope: probes and installed corner shading, as before.

## Limits

- Rays fade out from 70 to 100 m.
- Leaves: nothing closer than 35 cm counts, they sway.
- A person who leaves takes their shading along slowly: a good half of it is gone after 30 frames.

## Measured (test program, RTX 5080, 2258 x 1270)

| Scene | Rays | Cleaning | In all |
|---|---|---|---|
| Ground with a few boxes | 0.07 ms | 0.13 ms | 0.20 ms |
| 6000 small boxes | 0.13 ms | 0.13 ms | 0.26 ms |
| Forest | 0.05 ms | 0.13 ms | 0.18 ms |

- How open the ground is next to the boxes, against 20,000 rays for each of 796 spots: 0.008 off on average, 0.019 at worst; while walking
  0.008 and 0.034.
- Grain when standing still: 0.001 on average between two pictures 41 frames apart, 0.062 at worst.
- CPU 0.06 to 0.08 ms. Video memory 38 MB, as much as the sun shadows.
- Not measured: grain in motion on real walls and leaves.
