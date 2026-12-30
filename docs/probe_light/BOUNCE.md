# Colour of the bounced light (2026-12-30)

`r_rt_bounce` 0 to 2, default 1, needs `r_rt 1`. 0 = as the surfaces are painted. Asked for by Walter: stronger colour bleeding.

- `BounceAlbedo` in `probe_scene.hlsli`: a coloured surface gives back a purer colour at the same brightness, up to where its weakest part is
  nearly gone at 2. Grey stays grey, so the sun's own tint is not raised.
- The sun's light that bounces: x 1.25 (grey) to x 1.75 (coloured) at 1. Direct sunlight itself is the game's and stays as it is.
- For the probes, detailed room light and the flashlight's bounce. Reflections show surfaces in their true colours.
- No more rays. Trace 0.078 -> 0.080 ms, detailed room light 0.262 -> 0.260 ms (test program, RTX 5080).

In front of a sunlit red wall, red to green: 5.4 at 0, 7.1 at 1, 8.1 at 2; brightness x 1.37 and x 1.76. White wall x 1.21 and x 1.42.
A change takes some seconds to settle: the probes let go of old light slowly.
