# AMD DLSS 5 (DLSS-NR) Setup Guide

## Quick Start (One-Click In-Game Option)

Open **Settings → Video → Basic → Upscaling → AMD DLSS 5 / Spoofing Mode** (`r_amd_dlss5_mode`) and pick your mode, then **Apply** (`vid_restart`):

| Option | Console Value | Behavior |
| --- | --- | --- |
| **Off** | `r_amd_dlss5_mode off` | Stock engine behavior (default; NVIDIA unchanged). |
| **Auto (Detect Linux / Windows)** | `r_amd_dlss5_mode auto` | Auto-detects Wine/Proton (Linux) vs Windows at runtime. |
| **Linux (Proton / DLSSNR-AMD)** | `r_amd_dlss5_mode linux` | Configures the underlying cvars for `Overclockers/DLSSNR-AMD` + `OptiScaler-NR` via `dxgi.dll`; keeps `d3d12.dll` on vkd3d-proton. |
| **Windows (NeuralHub / OptiScaler)** | `r_amd_dlss5_mode windows` | Configures the underlying cvars for `danielblnc/DLSS-NR-on-AMD` / NeuralHub + `OptiScaler-NR`, including local `d3d12.dll` proxy loading. |

After enabling `r_amd_dlss5_mode`, select **NVIDIA DLSS** (if using DLSS-NR) or **AMD FSR 4**, set **Sharp scope lens** (`r__svp_lens_after_upscale 1`), and restart the renderer (`vid_restart`).

Use `configure_optiscaler_amd.py` to configure a **copy** of `OptiScaler.ini` in your game `bin\` directory without modifying the repository's NVIDIA defaults (`OptiScaler.ini` / `configure_optiscaler_v08.py`).

## Hardware & Route Matrix

| Profile | GPUs | OS | Executable | Runtime Stack | Expected Overhead |
| --- | --- | --- | --- | --- | --- |
| `rdna4` | RX 9000 (RDNA4) | Linux/Proton & Windows | `AnomalyDX12.exe` | `Overclockers/DLSSNR-AMD` + `OptiScaler-DLSSNR-PreSR-Multipass` | ~3.3 ms @ 1080p |
| `windows_nh` | RX 9000 / 7000 / 6000 (RDNA4/3/2) | Windows 11 | `AnomalyDX12.exe` | `danielblnc/DLSS-NR-on-AMD` v0.8.0 / NeuralHub | Hardware-dependent |
| `dx11_fallback` | Any supported AMD GPU | Windows / Proton | `AnomalyDX11AVX.exe` | `OptiScaler-DLSSNR` + `FakeNVAPI` + DX11-on-12 bridge | +~10% D3D11on12 penalty |

## Note on `nvngx_dlssnr.dll`

`SlopRay v0.7.9-dev/STEP 6/nvngx_dlssnr.dll` (version **310.9.16**) bundles both the newer faster `310.9.16` model (NR `Preset=2` / Optimized) and the older `310.8.0` model. Keep the DLL beside `dxgi.dll` / OptiScaler or the game executable as required by your chosen AMD NR runtime.

## Applying a Profile

Always run against a **fresh copy** of `OptiScaler.ini` (e.g. from `STEP 6/` or `STEP 6/F5 0.1.38/`):

```bash
# Quick OS shortcuts
python3 configure_optiscaler_amd.py --os linux /path/to/Anomaly/bin/OptiScaler.ini
python3 configure_optiscaler_amd.py --os windows /path/to/Anomaly/bin/OptiScaler.ini

# RDNA4 (Linux/Proton & Windows, native DX12 FFX / DX12 DLSS)
python3 configure_optiscaler_amd.py --profile rdna4 /path/to/Anomaly/bin/OptiScaler.ini

# RDNA4 with DXGI vendor spoofing enabled (only if using dlss_12)
python3 configure_optiscaler_amd.py --profile rdna4 --spoof-dxgi /path/to/Anomaly/bin/OptiScaler.ini

# RDNA4 / RDNA3 / RDNA2 Windows 11 (danielblnc/DLSS-NR-on-AMD / NeuralHub)
python3 configure_optiscaler_amd.py --profile windows_nh /path/to/Anomaly/bin/OptiScaler.ini

# DX11-only fallback (AnomalyDX11AVX.exe)
python3 configure_optiscaler_amd.py --profile dx11_fallback /path/to/Anomaly/bin/OptiScaler.ini
python3 configure_optiscaler_amd.py --profile dx11_fallback --use-dlss12 /path/to/Anomaly/bin/OptiScaler.ini

# Preview changes without writing
python3 configure_optiscaler_amd.py --profile rdna4 --dry-run /path/to/Anomaly/bin/OptiScaler.ini
```

The script is section-scoped, idempotent, preserves CRLF/LF line endings, and aborts without writing if any required key is missing. Optional keys missing in older OptiScaler builds (such as `WhitePointSource`) print a warning and are skipped.

## Engine `user.ltx` / Console Commands

All four new AMD/DX12 opt-in cvars default to `0` so NVIDIA behavior is unchanged.

### Native DX12 FFX / FSR 4 (`AnomalyDX12.exe`)
```text
r_upscaler fsr4
r_frame_generation fsr
r__svp_lens_after_upscale 1
vid_restart
```

### Native DX12 NGX / DLSS-NR (`AnomalyDX12.exe`)
```text
r_upscaler dlss
r_dlss_dx12 1
r_dlss_allow_non_nvidia 1
r_upscaler_allow_unsigned_proxy 1
r_frame_generation fsr
r__svp_lens_after_upscale 1
vid_restart
```

Optional DX12 loader cvar (only if your runtime requires a local `<exe_dir>\d3d12.dll` proxy ahead of System32):
```text
r_dx12_allow_local_dll 1
```

## Crucial Gotchas

1. **Exposure hazard (`WhitePointSource=3`)**
   Slop-Ray creates its DLSS feature with `IsHDR | AutoExposure` and passes **no** `pInExposureTexture` (`InPreExposure = InExposureScale = 1.0`). Do **not** set `WhitePointSource=1` (game exposure). Keep `WhitePointSource=3` (automatic HDR exposure) — or `[Preprocess] Enabled=1` / `Exposure=auto` when using `DLSSNR-AMD`. If tone-mapping looks blown out or crushed, A/B test `r_dlss_hdr_input 0` vs `1` in the console.

2. **PiP scopes (`r__svp_lens_after_upscale 1`)**
   The engine and the installer ship this **off** (`0`), because it costs FPS on every frame. With AMD DLSS 5, turn it on: menu row **Sharp scope lens, scoped (PiP)**, or `r__svp_lens_after_upscale 1` followed by `vid_restart`. DLSS-NR then runs only on the main scene and never alters the magnified scope glass.
   It also stops the picture flickering when you aim in and out: `r_upscaler_no_ads_reset 1` (the default) keeps the upscaler history across aiming, and it can only do that with the lens setting on. `r_upscaler_no_ads_reset 0` restores the old resets and applies at once.

3. **Linux / Proton launch options**
   - Set `WINEDLLOVERRIDES="dxgi=n,b"` so Proton loads OptiScaler's local `dxgi.dll` ahead of the builtin.
   - Requires Mesa 26.2+ with `VK_KHR_cooperative_matrix` support for `DLSSNR-AMD` on RDNA4.

4. **AMD resource barrier troubleshooting**
   `ColorResourceBarrier` and `MotionVectorResourceBarrier` stay at `auto` by default (Slop-Ray renders DX11 / D3D11on12, not UE5). Only if you see rainbow color corruption on AMD DX12, set:
   ```ini
   [Hotfix]
   ColorResourceBarrier=4
   MotionVectorResourceBarrier=8
   ```

5. **Frame Generation ownership**
   All three profiles pin `[FrameGen]` off (`Enabled=false`, `FGInput=nofg`, `FGOutput=nofg`) because OptiScaler FG crashes GAMMA at boot and the engine owns `r_frame_generation fsr`.
