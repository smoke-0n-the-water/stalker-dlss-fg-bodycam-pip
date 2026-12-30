# RT Reflections step 4: release checks

## CPU spikes
A worker thread (`Worker` in `probe_tracer.cpp`) makes and frees video memory for textures and moving things. The render
thread only records the copies (at most 8 textures a trace). Something new appears a few frames later.
`tests/run.ps1 crowd` now also sends 350 textures, two a frame. Worst CPU time of a trace there:
10.2 ms before, 0.95 ms after. `r_rt_debug 1` logs the worst of each part: textures, things, DX11 flush, start; and the
DX11 half of the texture copies in the "textures copied" line.

## Other graphics cards
Only checked on an RTX 5080 and on Windows' software renderer (`run.ps1 warp`). That one crashed since Probe Light
step 3 (0df51e245), which nobody had noticed. Two causes, both also in Probe Light b12:
- Unused door places in the top level were empty (null) instances. DXR allows them, WARP crashes. Now left out.
- `WaitCpu` shared one event. After a wait that timed out (1 to 2 s) the next one could return early, and memory was freed
  while the card still used it. Only a very slow or stalled card gets there. Now only the fence counts.
WARP after that: no crash, all reflection checks pass.
5 checks of how the light settles fail there: it gets a sixth of the traces. With half of them 3 fail, and the values
move towards those of the RTX 5080 (lamp off: 0.278, then 0.078; RTX 0.014).
Not checked: AMD, Intel, 60-class cards.

## Memory (video)
Reflections, 1280 x 720 rays: 56 MB pictures, 29 MB texture coordinates, 16 MB scratch, textures up to 72 MB, moving things
up to 96 MB: at most about 270 MB. In the game so far (960 x 540): about 145 MB. Probe Light itself: about 150 MB.

## In the game (2026-12-26, RTX TEST, RTX 5080, 960 x 540 rays)
Confirmed by Walter: everything looks right, FPS fine (no numbers; the log shows no change of frame generation or frame
cap, so probably with both on). Smoke stages OK, VERDICT: NO BASELINE, no [RT] errors. 17447 traces:
- Graphics card: 0.46 ms average, 0.60 ms highest 5 s average; worst 1.1 ms but for two single traces of 3.1 and 3.6 ms.
- CPU per trace: 0.23 ms average (0.41 before). 56 of 67 five second periods stayed under 1 ms; worst 6.4 ms.
  Textures and things no longer spike (0.33 and 0.41 ms worst). What is left is the DX11 flush: up to 5.9 ms.
- DX11 half of the texture copies: up to 3.1 ms in single frames after turning reflections on.

## Tried: sending the trace at the start of the next frame
`ID3D11DeviceContext4::Signal` flushes by itself (measured: 1.2 ms with 3000 commands queued, a Flush after it 0.004 ms),
so leaving out only the Flush gains nothing. Tried instead: record the trace where it was, send it at the start of the
next frame. Same session, 5 s periods without a switch in them (2026-12-26, medians):
| | start of the next frame (11) | in the frame, as before (7) |
|---|---|---|
| frame average / 99 % under / worst | 12.50 / 14.61 / 19.99 ms | 12.72 / 14.35 / 16.64 ms |
| CPU per trace, worst of all | 6.1 ms (none of it in a timed part) | 3.0 ms (the signal) |
| graphics card, average | 0.71 ms | 0.54 ms |
| age of a picture | 2 frames | 1 frame |
No smoother, so it is back to sending in the frame. The spikes went to another call instead of away: the driver being busy
at that moment is the likely cause. They do not show in the 99 % frame times. Kept: one signal a frame where there could
be two, and at most 512 KB of textures read a frame (reading still costs up to 2.4 ms once after turning reflections on).

## Tried: handing the trace over on another thread (2026-12-28)
"DX11 signal" in the log timed four calls. Timed one by one in the game (RTX TEST, 960 x 540 rays, frame generation on),
with the three DX12 calls on their own thread for every other 5 s:
| | in the frame, as before | DX12 calls on their own thread |
|---|---|---|
| frames | 10034 | 9969 |
| `ID3D11DeviceContext4::Signal` over 2 ms | 7, worst 3.9 ms | 16, worst 5.6 ms |
| worst of the DX12 calls | 1.5 ms | 1.9 ms |
| frame average / hitches (over 1.4 x the mean) per 1000 | 13.97 ms / 2.6 | 14.06 ms / 1.9 |
Windows with a frame over 300 ms (loading, stalls) are left out of the table. It is the DX11 signal that waits, so the
thread gains nothing and is not kept. The render thread uses 1 to 3 % of the wait: it waits, it does not compute.
A frame with such a wait was longer than the 30 before by 3.1 ms (median, as before), about one every 20 s. The big
hitches are not this: 15 to 40 ms longer with waits of 2.5 to 5.6 ms, and frames of 70 and 150 ms with `r_rt 0`.
Left to try: no signal of its own, the trace goes along with the Present Bridge's at the end of the frame. The picture is
then a frame older, and the attempt above moved the waits to another call.

## Fixed: no own reflection when crouched (Walter's video, 2026-12-26)
- `reflect_input.hlsl` gave no ray to puddles closer than 1.3 m, a guard against the held gun. Crouched and looking down,
  the whole puddle is that close, and at the 1.3 m line traced and untraced water met. The guard is gone: only ground
  counts as a puddle there, so the gun was out already.
- Low crouch switched to the actor's own model, about 0.5 m away and missing until it was prepared. It now keeps the body
  used when standing. The real shadow still switches there, as before.
Confirmed in the game by Walter 2026-12-26 (smoke stages OK, VERDICT: NO BASELINE).

## Combined with 0.8.1 (2026-12-26)
Merged shadow-cache-v3 at 62b657220 (e3efdf6de). Smoke stages OK, VERDICT: NO BASELINE; "all good" by Walter. Two levels
loaded and reflections switched off and on in that session, no [RT] errors. Not in that session: a renderer restart
(upscaler change) with ray tracing on.
Menu: Settings > Video > Basic > Ray tracing has a row for reflections. The engine reports `rt_reflections=1` in
`r_upscaler_support` when it can run them. The old mod "RT Reflections SSR Hook - Walter" does nothing in this engine.

## Open
FPS as numbers. The 500 ms Streamline fence timeout (cause unknown).
