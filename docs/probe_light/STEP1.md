# Probe Light step 1: First light

Breakdown of step 1. Each piece builds on its own and leaves the image unchanged until piece 4.

| # | Piece | Contents | Checked by |
|---|-------|----------|------------|
| 1 | Switches and scene | `r_rt` (default 0), `r_rt_gi_strength`. Our level scene code from `rt-reflections`, cut down to the builder. It reads `level.geom` itself when `r_rt` turns on, so the level loader is untouched and nothing is kept in memory while off. | Engine builds, log line with triangles, memory and build time |
| 2 | Compute queue | Own D3D12 compute queue on the Present Bridge device, four shared result slots, timestamps for the scene build and the trace. DX11 never waits for ray tracing; with no free slot the frame skips a trace. | Log line with GPU time per trace |
| 3 | Probes | Two grids around the camera (near and far). Each probe stores bounced light, the share of sky it sees, and distances to walls. Lit by sun with a shadow ray, sky, and the previous probe result for further bounces. | Shaders compile, trace time in the log |
| 4 | Resolve and patch | One pass per view (main, PiP Scope) turns the G-buffer and the newest slot into a screen texture. `hmodel.h` is patched in memory for a second copy of the combine shader; the stock copy stays loaded and is the one used while `r_rt` is 0. SSS indirect light and the Atmospherics sun bounce are skipped while on. | Offline compile of every affected shader against the `RTX TEST` files, stock and patched |
| 5 | Test | Install as `AnomalyDX12_probelight.exe`, smoke test, doorway test in the main view and through a scope, FPS and trace time. | Walter |

## How the light enters the image

The probe result has two parts: bounced light (a colour) and sky visibility (0 to 1). In `hmodel.h` the shader keeps its
own sky colour and flat ambient, multiplied by the traced sky visibility instead of the baked one, and adds the bounced
light in place of its fake ground bounce. Open ground sees the whole sky, so it keeps the stock brightness.
Ambient occlusion, skin and leaf response are applied afterwards by the shader as before.

## Checks

- `rt/shaders/compile.py` after any change in `rt/shaders`; it writes the two generated headers.
- `rt/shaders/shader_check.py <modlist.txt> <work folder>` compiles every affected shader against an installed mod list, stock and patched.
- `rt/tests/run.ps1` runs the tracer without the game: doorway light, sky, probes inside walls, camera moves, sun off.
- In game, `r_rt_debug 1` logs the trace time every 5 seconds.

If anything fails (no ray tracing support, MSAA on, a shader that does not compile), a `[RT]` line in the log says why and the game continues with the stock image.
