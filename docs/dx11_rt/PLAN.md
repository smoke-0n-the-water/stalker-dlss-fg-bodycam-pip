# Ray tracing and HDR in the DX11 exe: plan

Why: many players stay on AnomalyDX11AVX.exe because they use NVIDIA Smooth Motion there (Walter, 2026-12-29).

## What is there today
- Both exes draw the game in D3D11. The DX12 exe adds the Present Bridge (D3D12 swap chain, frame generation).
- `rt/` is compiled only with `XR_DX12_BRIDGE`, but takes one thing from the bridge: its `ID3D12Device`
  (`probe_tracer.cpp`, `Supported()` and `Create()`). Queue, fences and shared textures are already its own.
- The hooks in the shared renderer call `probe_light::` in both builds; DX11 gets empty stubs.
- HdrOutput is D3D11 code; only its caller is the bridge.
- The DX11 exe keeps its own D3D11 swap chain in this plan. That is what Smooth Motion works on.

## Test first (no build): Smooth Motion on the DX12 exe
NVIDIA lists DX12 as supported. Our "Smooth Motion must be off" rule comes from crashes on 2026-10-16 with OptiScaler's
frame generation, not from our exe with `r_frame_generation off` (a plain swap chain). If that works, players can
already have both. It does not replace the steps below unless Walter says so.

## Steps, each on Walter's word
1. **Ray tracing on DX11, same picture.** New define `XR_RT` for `rt/` and its stubs, set in the DX12 and DX11-AVX
   configurations; `XR_DX12_BRIDGE` keeps meaning the presentation only. A small owner of the device: the bridge's device
   if there is one, else its own, created on the game's adapter with d3d12.dll loaded at run time.
   Test exe: AnomalyDX11AVX_rt.exe; the live AnomalyDX11AVX.exe is not touched.
2. **Smooth Motion.** On and off with all RT settings, alt-tab, vid_restart, resolution change, `r__smooth_motion_reset`.
3. **HDR on DX11.** The game draws into a plain 8-bit texture, HdrOutput converts it into a 10-bit swap chain. Every reader
   of the back buffer (screenshots, PDA, scopes) must read the 8-bit texture. Comes after HDR is confirmed on DX12.
4. **Menu.** The rows already ask the engine what is supported; check them on DX11.

Step 1 built 2026-12-29 (branch dx11-rt, `XR_RT`, `RayDevice` in `probe_tracer.cpp`): the lab gives the same 121 checks on the
tracer's own device (`tests/run.ps1 -Dx11`). Not yet seen in game.

## Promises
- `r_rt 0`: no D3D12 device kept, no video memory, no measurable cost, same picture.
- Same ray tracing budget as DX12. Total cost on DX11 must be within 0.2 ms of DX12, else stop and ask.
- Cards without DXR 1.1, or Windows without D3D12: the settings stay unavailable, one log line, no crash.
- Ships off.

## Risks
- Smooth Motion hooks the driver's present layer; a D3D12 device in the same process is untested with it. This is why
  step 2 comes before anything else is built on top.
- Smooth Motion makes frames from the finished picture only, so fine reflections and shadow edges may smear more than with
  DLSS frame generation. Not something the engine can fix.
- Smooth Motion with a 10-bit HDR swap chain is untested here.
- AnomalyDX11.exe without AVX stays without ray tracing.
- Other sessions edit `rt/`: do this in an own worktree and branch, and merge.
