# Slop-Ray Engine: S.T.A.L.K.E.R. GAMMA Bodycam + PiP + DLSS + Frame Gen

**Latest release: [v0.8.0-dev](https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases/tag/v0.8.0-dev)** | **[Download the Full Pack (about 1 GB)](https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases/download/v0.8.0-dev/GAMMA.v0.8.0-dev.%2B.DLSS.0.721.%2B.Frame.Gen.-.Full.Pack.zip)** | [All releases and older notes](https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases)

**[Join the Slop-Ray Engine Discord](https://discord.gg/4rSgYBhhA5)** for help, bug reports and news.

**v0.8.0 was made with a lot of help from Jundolla.**

- **Jundolla:** DLSS 5 on AMD Radeon cards, no more DLSS flicker when you aim in and out of a PiP scope, Linux testing.
- **Also new:** GPU blood, and a long list of PiP scope and shader fixes.

One download for every card. Extract it and run the one that fits you:

| Your card | Run |
|---|---|
| NVIDIA, Intel, or not sure | `INSTALL - Standard (no DLSS 5).bat` |
| NVIDIA RTX and you want DLSS 5 (experimental, costs fps) | `INSTALL - DLSS 5 (NVIDIA RTX).bat` |
| AMD Radeon | `INSTALL - AMD.bat` (FSR; it asks if you want DLSS 5 too) |

## Requirements

| Requirement | Needed for | Notes |
|---|---|---|
| **LATEST S.T.A.L.K.E.R. G.A.M.M.A.** with Mod Organizer 2 | Everything | https://github.com/Grokitach/Stalker_GAMMA |
| **3DSS for GAMMA (3D Shader Scopes) 5.03 or newer**, ticked in MO2 | All scopes, PiP, pack mod 1 | The latest G.A.M.M.A. installs 5.07 for you as `410- 3DSS for GAMMA`. Missing or older? Run the G.A.M.M.A. update, or [download it from ModDB](https://www.moddb.com/mods/stalker-anomaly/addons/3d-shader-scopes-for-gamma). Tick only one 3DSS mod. |
| **Windows 10 or 11, 64-bit** | The installer | Linux / Proton: follow `READ ME - Linux manual install.txt` instead. |
| **GPU with DirectX 12** | `AnomalyDX12.exe` (frame gen) | 8 GB VRAM or less with big texture packs: DX11AVX is the safer choice. |
| **A supported shader setup** (see below) | Shaders, DLSS motion vectors | The installer reads yours and stops on a mix that cannot compile. |
| **Model Drop 15**, installed and ticked in MO2 | The pack's mods | [Download](https://drive.google.com/file/d/195WmxK30YISaWb1KCi32TAeUC3DHR3_Q/view?usp=sharing). The only thing not in the pack. |
| **Hardware-accelerated GPU scheduling ON** | DLSS frame generation (RTX 20-50) | Windows Settings > System > Display > Graphics. FSR frame gen works on any DX12 GPU. |

## Which file do I want?

| File | For |
|---|---|
| `GAMMA v0.8.0-dev + DLSS 0.721 + Frame Gen - Full Pack.zip` | **Everyone**, any card (about 1 GB). New install, or update from any older pack (v0.3 to v0.7.9).  CLICK HERE TO DOWNLOAD https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases/download/v0.8.0-dev/GAMMA.v0.8.0-dev.+.DLSS.0.721.+.Frame.Gen.-.Full.Pack.zip|
| `AnomalyDX12-v0.8.0-dev-pdb.zip` | Debug symbols for the DX12 exe. Only for crash reports. |
| `AnomalyDX11AVX-v0.8.0-dev-pdb.zip` | Debug symbols for the DX11 exe. Only for crash reports. |
### Shader setups

| Setup | Screen Space Shaders | Atmospherics | Glossy Puddles |
|---|---|---|---|
| **A** (G.A.M.M.A. since its December 2026 update) | 24 | RC8.3 (G.A.M.M.A.'s own `290- ... Latest`) or none | 3.x (3.1 tested) |
| **B** (older G.A.M.M.A.) | 23.5 | none, stock, RC7.5-RC7.71, RC8 Hotfix 4, RC8.1, RC8.2 | up to 2.7 |

These mixes do not compile, and the installer stops and says what to change: SSS 24 with an RC8.2-or-older Atmospherics, Atmospherics RC8.3 with SSS 23.5, Glossy 3.x with SSS 23.5, Glossy 2.7 or older with RC8.3, and SSS 23.5 and 24 both ticked.

## Install

1. **Model Drop 15** installed and ticked in MO2 (link in `READ ME FIRST.txt`).
2. Close the game and MO2.
3. Extract the Full Pack **to a short folder, for example `C:\SlopRay`** (a "Destination Path Too Long" box means Windows skipped files and the installer will stop), then double-click the **INSTALL** file for your card (table at the top). Check what it says it will do and any `[note]` lines, then type **Y**.
   - More than one G.A.M.M.A., or it picked the wrong one? Type **F** when it asks "Right folder?" and paste your G.A.M.M.A. folder.
   - Updating from an older pack? Just run the installer again. It replaces the old mods and keeps your originals and your own settings.
   - DLSS 5 off again: run UNINSTALL, then `INSTALL - Standard (no DLSS 5).bat`.
4. MO2 dropdown: **Anomaly (DX12 + Frame Gen)** > Run. The first launch rebuilds shaders and looks frozen for a few minutes.


<img width="2944" height="1656" alt="ss_player_12-23-26_12-16-57_l07_military_optimized_10000" src="https://github.com/user-attachments/assets/af9f72f9-9324-496e-8796-f3875f4f12b2" />

## What's new in v0.8.0-dev

Run the installer again to update; it keeps your own settings.

The installer prints its SHA-256 at the top: this release is `D09E6069F217`.

**AMD (Jundolla)**

- **DLSS 5 on Radeon**, through AMDNR by 3zwr1 (https://github.com/3zwr1/AMD-NR---OptiScaler) and Mochi by mochizuki0323. **Linux with an RX 9000 card: tested. Windows: experimental, not tested on an AMD card yet.** `INSTALL - AMD.bat` asks first, builds the model on your PC, checks it, and falls back to plain FSR if anything is wrong. Linux steps: `STEP 8\READ ME - AMD DLSS 5.txt`.
- New setting **AMD DLSS 5 / Spoofing Mode** (Settings > Video > Basic), Off by default. For AMD cards only; RTX players leave it Off.

**PiP scopes**

- **No more DLSS / DLSS 5 flicker when you aim in and out** (Jundolla).
- Soft blur of the barrel and laser close to the eye, `r__svp_near_blur 0.02`. 0 turns it off.
- Lasers show in the scope, canted scopes line up, thermal scope batteries work, and there are switches for scope rain, scope effects and PiP itself.
- **Fixed: crash at load** when 3DSS wins over pack mod 1 or that mod is unticked. PiP now turns itself off and the log says why (found by Lin).

**Blood and visuals**

- **GPU blood**: wounds stay on bodies. The installer adds it to the shaders you already use; where it can't, the old blood is used. Settings > Video > GPU blood. Bigger wounds: tick mod 9 (Blood Decals) in MO2.
- New setting **Gun smoke** (Settings > Video > Basic). Off gains fps in gunfights.
- Fixed: puddle seams with DLSS, green trees, missing shadow without an outfit, laser flicker, smearing after a load with Smooth Motion on DX11.

**Crash and bug fixes**

- From the Bodycam 0.4.2 engine and xray-monolith 2026.12.21: crashes on key presses during a tutorial, scripts using the physics of an object whose bone was hidden, and changing hands while a scope is in use.
- **SVU Nimble no longer disappears when you load a save.** v0.7.9 dropped it, and some map decorations, on every load. If yours is gone, load a save made before you lost it.
- Mixed shotgun shells are kept on save and load. No camera jump after a video change. NPCs find their smart cover reliably, and patrol points with missing values get safe defaults.
- Jerky reload animations fixed (FixAnimations), silent footsteps fixed (found by VeranoZombie).

**Simpler pack**

- **3 installers instead of 5**, and their scripts moved out of sight into `Installer files`. OptiScaler F5 0.1.38 is the only version now.
- **17 patch add-ons are now 5.** You don't need every add-on for a stable game: the installer picks only what fits your mods, and each file only goes on the mod version it was made for.
- Works with the G.A.M.M.A. update of 23 December: 3DSS 5.07, Screen Space Shaders 24 Hotfix 2, Atmospherics RC8.3, and its own Jack Harris's Anti Lag (no add-on needed).
- Old engine archives you renamed by hand (`.old.db0`) silently won over the new one. The installer moves them to the backup.

## Uninstall

Close the game and MO2, then double-click **`UNINSTALL - Slop-Ray Engine.bat`** in your G.A.M.M.A. folder. It puts your original files, MO2 mod list, launch entry and video settings back, and keeps anything you changed after installing. Players an older pack switched from SSS 24 to 23.5 get SSS 24 back. Launch the normal DX11 entry afterwards.

## Known issues

- **Updating resets `OptiScaler.ini`** to the pack's settings. Your old file is moved to `.slopray\recovery` in your GAMMA folder.
- **FPS against v0.7.9, DX12, one PC (4K DLSS Balanced):** within about 1% in Rostok. Jupiter varied too much between runs to give a number. DX11 and gunfights have not been measured. GPU blood is new work in fights with many wounded bodies; if fps drops there, turn it off in Settings > Video > GPU blood and tell us.
- **AMD DLSS 5 on Windows is untested.** Crash or black screen: rename `Anomaly\bin\dxgi.dll` to `dxgi.dll.off`, and please report your card and the log. An antivirus may block `dlssnr_extract_model.exe`; the installer then installs plain FSR.
- If a lamp shadow ever looks stale, `r__light_shadow_cache 0` turns the static shadow cache off.
- **Tested here on setup A (SSS 24 + RC8.3 + Glossy 3.1), DX12 and DX11-AVX.** Setup B (SSS 23.5) compiles with every listed Atmospherics, but has not been played on this engine yet, and Atmospherics RC7 has not been compile-tested this release. Please report anything on SSS 23.5.
- **Glossy Puddles is one MO2 mod folder shared by all your profiles.** Updating it to 3.x breaks every SSS 23.5 profile that ticks it (shader error at start). Keep a separate Glossy 2.x mod for SSS 23.5 profiles.
- **Saves made before the G.A.M.M.A. 3DSS update** crash on load (`Can't find variable class in [ado_x]`) unless pack mod 1 is ticked: it carries the fix. Install with the installer, not by hand.
- Smart Frame Cap on a fixed-refresh monitor without G-SYNC / FreeSync can look less smooth than no cap. Leave it Off there. Using OptiScaler's own FPS limit too? Reset one of them.
- Steam Audio on costs FPS in big levels (Jupiter). It is off by default; the separate Steam Audio Cache mod switches it on, so the installer unticks that mod once.
- DX12 can crash when VRAM or RAM runs out (big texture packs on 8 GB cards, or a nearly full C: drive). DX11 is the safer choice there.
- FSR 4 is untested on AMD cards so far. AMD and RTX 30-series: OptiScaler may need setting up by hand (see `STEP 6\TROUBLESHOOTING.md`).
- Frame generation is DX12 only, needs the upscaler on and VSync off. DLSS 5 (OptiScaler Neural Rendering) costs about 3 ms per frame.
- If the G.A.M.M.A. update's downloads failed, some mods are left empty (missing-section crashes). Re-run the G.A.M.M.A. update, or reinstall those mods.
- Linux / Proton: the installer is Windows-only. Follow `READ ME - Linux manual install.txt`.
- Dev build: tested on one machine. If anything breaks, post the `crash_<date_time>` folder (or `Anomaly\appdata\logs\xray_<name>.log`) and the installer log from `.slopray\logs` in your G.A.M.M.A. folder.

## Credits

- **Jundolla**: AMD DLSS 5, aim flicker fix, Linux testing.
- **AMDNR by 3zwr1** - https://github.com/3zwr1/AMD-NR---OptiScaler. **Mochi** by mochizuki0323, **lmxxf** by Kien, **RenoDX** by clshortfuse. **OptiScaler F5** by janblade.
- Engine fixes: **asuparabekon** (Immersive Bodycam), **themrdemonized** (xray-monolith), Riabkov, NLTP_ASHES, TheLostInPlace, DissidentEast, vacwave.
- **FixAnimations** (reload animation fix). Bug reports: **Lin**, **VeranoZombie**.
- Full list in `READ ME FIRST.txt`. Licences are inside the pack.

**Engine code this build is forked from and merged from:**

- **GSC Game World**: the X-Ray engine (S.T.A.L.K.E.R.)
- **Anomaly team**: S.T.A.L.K.E.R. Anomaly engine
- **themrdemonized**: [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith), the engine G.A.M.M.A. ships, and its MT branch
- **asuparabekon**: [Immersive Bodycam engine](https://github.com/asuparabekon/xray-monolith-bodycam) 0.4.2, G.A.M.M.A. patch 2.1.1, grass 2.1.1
- **TheLostInPlace**: bodycam 0.3.1 grass renderer
- **m1RAGE5**: [PiP bodycam + DLSS merge](https://github.com/m1RAGE5/xray-monolith-pip-dlss), original DLSS-FSR3 compatibility patch
- **brodrigz**: [native DLSS/FSR upscaling, DX12 presentation bridge and frame generation](https://github.com/brodrigz/xray-monolith), compatibility patch 0.721 (Atmos fixes)
- **Quark Engine team**: [Quark Engine](https://github.com/quark-engine-stalker/quark-engine) 1.5.1 fixes and optimisations
- **noisethanks**: [MM engine](https://github.com/noisethanks/xray-monolith) research (TBB job system, texture streaming)
- **Bodycam community**: Bodycam DLSS Scope Fix

**Bundled tools:** OptiScaler F5 (janblade, GPL-3.0), RenoDX (ShortFuse), DLSS 5 Manager (NODIX-TECH), and NVIDIA, AMD and Microsoft runtimes under their licences (`STEP 6\Licenses`, `STEP 7\Licenses-DX12`).

**Bug reports and fixes in earlier releases:**

- **ProgWalrus**: found the major offline A-Life bug (frozen squads, empty smart terrains, broken delivery quests)
- **Totalwipeout**: delivery quest report
- **Corrado**: found the RTX 20/30/40 frame gen unlock recipe
