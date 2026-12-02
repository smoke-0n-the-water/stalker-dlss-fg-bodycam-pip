# Slop-Ray Engine: S.T.A.L.K.E.R. GAMMA Bodycam + PiP + DLSS + Frame Gen

**Latest release: [v0.7.4-dev](https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases/tag/v0.7.4-dev)** (older versions: [all releases](https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases))

## What's new in v0.7.4-dev

A stability release for v0.7.3-dev, with about 30 crash and safety fixes from a full read-through of the core engine. Run the installer again to update; it keeps your own settings. Items marked *needs confirmation* were built and checked by tests but not yet seen working in a real game.

## Install

1. **Model Drop 15** installed and ticked in MO2 (link in `READ ME FIRST.txt`).
2. Close the game and MO2.
3. Extract the Full Pack **to a short folder, for example `C:\SlopRay`** (a "Destination Path Too Long" box means Windows skipped files and the installer will stop), then double-click **`INSTALL - double-click me.bat`**. Check what it says it will do and any `[note]` lines, then type **Y**.
   - More than one G.A.M.M.A., or it picked the wrong one? Use **`INSTALL - choose folder.bat`** and paste your G.A.M.M.A. folder.
   - Updating from an older pack? Just run the installer again. It replaces the old mods and keeps your originals and your own settings.
   - Want DLSS 5 (RTX, experimental, costs fps)? Run **`INSTALL + DLSS 5 (RTX, experimental).bat`** (OptiScaler 0.1.35) or **`INSTALL + DLSS 5 - OptiScaler 0.1.38 (newer, untested).bat`** (adds "Model resolution") instead.
4. **NVIDIA App: Smooth Motion OFF** for Anomaly. **Windows: Hardware-accelerated GPU scheduling ON** (Settings > System > Display > Graphics).
5. MO2 dropdown: **Anomaly (DX12 + Frame Gen)** > Run. The first launch rebuilds shaders and looks frozen for a few minutes.

PiP scopes: the installer sets the PiP settings this release was tuned with, once (see below). Change them any time in F11 > PiP scope.

## Which file do I want?

| File | For |
|---|---|
| `GAMMA v0.7.4-dev + DLSS 0.721 + Frame Gen - Full Pack.zip` | **Everyone.** New install, or update from any older pack (v0.3 to v0.7.3). CLICK HERE TO DOWNLOAD https://github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip/releases/download/v0.7.4-dev/GAMMA.v0.7.4-dev.+.DLSS.0.721.+.Frame.Gen.-.Full.Pack.zip |
| `AnomalyDX12-v0.7.4-dev-pdb.zip` | Debug symbols for the DX12 exe. Only for crash reports. |
| `AnomalyDX11AVX-v0.7.4-dev-pdb.zip` | Debug symbols for the DX11 exe. Only for crash reports. |
<img width="2944" height="1656" alt="ss_player_12-02-26_11-01-28_l10_red_forest_optimized_10000" src="https://github.com/user-attachments/assets/f07bd15f-111b-4df5-9c4d-7da5c45eeadf" />


**Highlights**

- **No stutter on the first PiP aim after a load or map change.** The scope picture is now built on every loading screen, sized for the biggest lens, instead of mid-aim (up to 2-3 s on a full VRAM). Seen working.
- **Fixed: your gun's shadow drifting out of the shadow's hands** in first person with legs on (`g_legs`), by Alazkhan (GitHub PR #5). Weapons, grenades and bolts. `g_legs_shadow_item_pose 0` gives the old behaviour. Seen working.
- **Fixed: dark patch sliding over the Wearable Devices bracer / PDA** near campfires and lamps on Atmospherics RC8.1 / RC8.2. New `Add-on - Wearable Devices RC8.1+ users`; the installer ticks it only for Wearable Devices with RC8.1 / RC8.2. Seen working.
- **3DSS zoom fix is back for G.A.M.M.A.'s 3DSS 4.x.** Its zoom script never loaded ("Failed to load script": a `/* */` comment Lua cannot read), so scope zoom drifted. The installer now ticks `Add-on - 3DSS zoom fix` only while your copy is broken, and no longer unticks a zoom fix you installed yourself (reported by Fetter Dick Karsch).
- **Main menu and pause no longer hold a CPU core at 100%.** Your CPU can rest (and cool down) while the game is paused or in the background.

**Crashes fixed**

- **A crash right after loading, on the "X-Ray Log Thread"** (read of 0x18). Several threads write the game log, and two of them could take the same last line. *Needs confirmation (rare).*
- **"String Buffer Overflow! Max Capacity: 4096 bytes"** when a mod writes a very long log line (a failed craft listing every ingredient combination). Long lines are now cut in the log.
- **A model could be freed while still in use** when two threads copied it at the same time (a possible random crash).
- **From the engine audit** (*not yet confirmed in play*, most are rare):
  - A mod config list item longer than the engine expects corrupted memory.
  - A script writing or saving a very long ini value overflowed the stack. A saved line is also kept short enough to load again.
  - UI text of 1024 characters or more was a fatal error. It is now cut.
  - A broken, empty or zero-length `.ogg` was a fatal error. It now plays silence and logs a warning.
  - A weather config with an empty thunderbolt collection crashed when the first bolt was due.
  - At exactly in-game midnight the sun direction was read from outside its table (a possible fatal error).
  - A file path of 256 to 259 characters was a fatal error.

**Stability and saves** (*not yet confirmed in play*)

- **Object data that runs short no longer reads random memory.** The missing values read as zero and the log says so (`! NET_Packet: ...`). It shows up on a new game too: some physics objects carry less saved data than they claim, and before this the engine filled the gap with leftover bytes.
- **Scheduler:** an object could end up queued twice (a later crash once it was deleted), an object removing itself from inside its own update hung the game, and the list was not locked between threads.
- **Opening a file while it is deleted or renamed** no longer reads freed memory.

**Smaller fixes**

- **A dot in a folder name broke files named without an extension**, for example 3DSS's `cqbss\7.62_cmr_w` reticles.
- **The previous log is kept** as `xray_<name>.bkp`, so a crash log is not overwritten by the next start. Seen working.
- **Music, UI and your own stereo shots** no longer lose their sound channel first when you are far from the map's centre.
- **`fov nan` and other NaN console values are rejected** instead of being saved to `user.ltx` and coming back every start.
- **READ ME correction:** PiP lens motion is in the DX12 exe only. An older section listed it for DX11 too (reported by Fetter Dick Karsch).
- **Menu and pause** no longer hang or run at 1 FPS on displays that report no refresh rate.
- A camera effect added and removed in the same frame no longer keeps running, a weather effect started in the last hour of the day no longer makes the sky jump, an audio device switch no longer leaks open sound files, an unreadable `.db*` file names itself in the crash message, and `demo_play` finds its `.anm`.
- **Slightly less CPU work:** two debug-output calls per log line, a name built per object per update, and two per-line costs in the config loader (about 120 ms less at startup) are gone.

**Linux / Proton**

- `READ ME - Linux manual install.txt` no longer tells you to set `r__no_ram_textures on`. On 16 GB cards with big texture lists that put every texture in VRAM (one player: 82 FPS). It now explains when to use `r__no_ram_textures off` (the same player: 194 FPS).
- The `3 - DLSS-FSR3 Compat Patch remerged` zip stored its paths with Windows backslashes, so Linux unzip and MO2 under Wine showed "No valid game data". Repacked; the pack build now checks every zip for this.

## Also in this pack, from v0.7.3-dev

Run the installer again to update; it keeps your own settings. Items marked *needs confirmation* were built and checked by tests but not yet seen working in a real game.

**Scopes (PiP)**

- **Fixed: scope shader compile error with Atmospherics RC8.1 / RC8.2** ("undeclared identifier METALNESS_THRESHOLD", X3004). Seen working with RC8.2 + Glossy Puddles 2.7 on DX12 and DX11. *RC8.1 needs confirmation.*
- **Fixed: EOTech + magnifier (G33): the magnified reticle was never drawn when fully aimed**, so you only saw the 1x dot and night vision hid it.
- **No more stutter when you change scopes or flip a magnifier.** The scope picture now has one fixed size (`r__svp_adaptive_res 0`, set once by the installer; 1.2 = the old behaviour), is built at level start, and is reused for smaller lenses. It costs some GPU.
- **Fixed: flipping a magnifier or swapping a scope while aimed no longer zooms in and eases back out** (purpl.ball). *Needs confirmation.*
- **Fixed: scope effects stayed off after you died or quit while aimed** (black or plain scope lens next session).
- **Holo and red dot reticles stay sharp below native resolution** (drawn after the upscaler, brodrigz 0.73). *Needs confirmation.*
- **Bodycam scope effects show on night-vision scopes when not aimed** (Chromba). *Needs confirmation.*
- **PiP scope defaults:** the installer sets the PiP settings this release was tested and tuned with, once: true PiP on (`r__svpscope 2`), Super Sampling 1.51, Scope Resolution Performance, sharpen 0.5, roll stabilise on, and the scope's own bloom, motion blur and volumetrics off (all 14 values are listed in `READ ME - Linux manual install.txt`). If you tuned your PiP settings before, check F11 > PiP scope after updating. A later re-run keeps what you change.

**Graphics and memory**

- **Fixed: grass flickering where sun rays pass through it** with DLSS / FSR. The sunshaft mask is now smoothed over time.
- **Fixed: sunlit grass pulsing about once a second** with DLSS / FSR below DLAA (Performance was worst). Atmospherics RC8.1 / RC8.2's sun contact shadows read the depth buffer without the upscaler's jitter. Fixed in `Add-on - Atmospherics RC8.2 users`, which the installer picks for RC8.1 / RC8.2. Seen working with RC8.2.
- **Fixed: memory piling up on every map change.** Unused models and all their textures from the previous map were never freed: process memory went 19 > 29 > 31 GB over two map changes, now 19.2 > 19.5 > 20.3 GB. Two related model-pool race fixes too. Seen working.
- **Fixed: the hitch when you swap weapons or open a stash** with 3DSS. Mod scripts asking for a weapon's HUD shaders no longer build its whole HUD model when it is not in your hands (from Quark 1.5.2, wider). Worst call 107 ms > 11 ms. Seen working.
- **Shaders are created on the loading screen** (`r__shader_prewarm 1`) instead of the first time you see them. The hitches right after a load went from 405 / 537 ms to 138 / 56 ms. Seen working.
- **Texture Residency trims textures that were never drawn** during the VRAM spike while a map loads. *Needs confirmation.*
- **Faster loading:** string tables and dialogs load faster, a memory cleanup runs in one pass, and Lua scripts get `device()` from a cache.
- **Texture Residency is ON again by default.** The installer ticks `7 - Tex Residency Classes` once. To turn it off, untick that mod in MO2: the engine only runs it while the mod is ticked.
- **A map change frees the previous map's models and textures** (`r__clear_models_on_unload` / `r__clear_resources_on_unload` on, set once by the installer). Less VRAM and RAM build-up across map changes; loads take a little longer and some textures can pop in right after a load. *Needs confirmation.*
- **AMD FSR runtime 2.4.0** (MADMANCHILLMAN): FSR 4.1.2 on Radeon RX 6000 / 7000 / 9000 and Ryzen AI APUs, FSR 3.1.x elsewhere (an NVIDIA card shows FSR 3.1, as expected). *FSR 4 needs confirmation on AMD; FSR frame gen needs confirmation.*
- **Atmospherics RC8.1 / RC8.2**: upscaling setup bound for them (brodrigz), plus a new add-on, `STEP 3\Add-on - Atmospherics RC8.2 users.zip`. The installer recognises RC8.1 / RC8.2 and tells you which add-on to use. *The add-on needs confirmation in game.*
- **Checked with every Atmospherics and Glossy Puddles version:** every shader (756-763) was compiled with the pack on top of no Atmos, stock Atmos 2.68, RC7.71, RC8 Hotfix 4, RC8.1 and RC8.2 (Atmospherics and SSS feature picks), each with no Glossy, Glossy 1.2, 2.5 and 2.7. All of them compile when Glossy's own install options match your Atmospherics ones (weathers and SSR), except one pair the pack cannot fix:
  - **Glossy Puddles before 2.7 does not work with RC8.1 / RC8.2** (Glossy 2.5 replaces RC8.1+'s terrain shader). The installer warns you. Use Glossy Puddles Overhaul 2.7 (PBR Shader Based Weathers).
- **Silencer Overheat users on RC8.1 / RC8.2:** the pack now carries 8BitCat's "[PATCH] Silencer Overheat - Atmos RC8.1 PBR Compatibility" as `Add-on - Silencer Overheat RC8.1+ users`. The installer ticks it only when you use Silencer Overheat with RC8.1 / RC8.2, and unticks it if you go back to an older Atmospherics (the patch breaks those).

**Crashes**

- **Fixed: crash on fast travel or a level change.** Several NPCs looking at the same character at once (their vision runs on several threads) rebuilt that character's hit-bone list together and corrupted memory. It came with an earlier engine merge, so older Slop-Ray packs have it too. Tested: fast travel works on DX12 and DX11.
- **Fixed: crash at start / new game with the Better Beef's NVGs add-on** when Better Beef's NVGs itself is not the winning NVG mod. *Needs confirmation.*
- **Fixed: crash on a quest turn-in when a quest mod calls an effect that does not exist.** The effect is skipped and the log names it: `! [condlist guard] xr_effects.<name> does not exist`. *Needs confirmation.*
- **Crash fixes from upstream:** smart cover on 64-bit (DissidentEast), leg IK on distant NPCs (vacwave), and from themrdemonized's November builds: the physics contact allocator reusing freed blocks (a lead for the "NearCallback" crash), a sound emitter use-after-free, an NPC group's agent manager deleted while its members were alive, and zone / stalker updates running before the player spawns.
- **Crash logs now say "SLOP-RAY ENGINE"** and the xray log says `Slop-Ray Engine v0.7.3-dev`. Report Slop-Ray crashes here, not to the Quark team.

**Sound**

- **Stereo first-person shots play straight to left / right** (`snd_direct_stereo 1`), closer to the original files. 0 = the old sound. `snd_gain_limit` (1-4, default 1) lets a sound play above its file level. *Needs confirmation.*

**Console and log**

- **Less log spam:** the `[LSS] Spawning object` lines are off unless you turn on `dbg_log_spawns 1`, and Streamline's repeated VRAM warning is rate-limited.
- **New console commands** (diagnostics, off by default): `lua_record start [us] | stop`, `lua_binder_profile on|off|dump|reset`, `r__shader_prewarm 0|1`, `r__tex_holder_diag 0|1`.

**Installer and reports**

- Warns when your engine is from a pack before v0.7 (older saves).
- GitHub has a bug / crash report form now: it asks for the details we always need.





## Uninstall

Close the game and MO2, then double-click **`UNINSTALL - Slop-Ray Engine.bat`** in your G.A.M.M.A. folder. It puts your original files, MO2 mod list, launch entry and video settings back, and keeps anything you changed after installing. Launch the normal DX11 entry afterwards.

## Known issues

- DX12 can crash when VRAM or RAM runs out (big texture packs on 8 GB cards, or a nearly full C: drive). DX11 is the safer choice there.
- One map-change crash is fixed in this release (see Crashes). If you still get a crash on a map change, send the `crash_<date_time>` folder.
- FSR 4 is untested on AMD cards so far.
- AMD and RTX 30-series: OptiScaler may need setting up by hand (see `STEP 6\TROUBLESHOOTING.md`).
- Both exes need a CPU with **AVX** (Intel Core 2nd gen / AMD FX or newer). The installer checks and warns you.
- Frame generation is DX12 only. DLSS frame gen needs an RTX 20-50 with HAGS on; FSR frame gen works on any DX12 GPU. Upscaler on and VSync off.
- DLSS 5 (OptiScaler Neural Rendering) costs about 3 ms per frame.
- 3DSS stays on G.A.M.M.A.'s 4.10 for this release.
- Linux / Proton: the installer is Windows-only. Follow `READ ME - Linux manual install.txt` (it lists every setting the installer would set).
- Dev build: tested on one machine so far. If anything breaks, post the `crash_<date_time>` folder (or `Anomaly\appdata\logs\xray_<name>.log`) and the installer log from `.slopray\logs` in your G.A.M.M.A. folder.

## Credits

**Fixes and reports for this release:** Alazkhan (first-person gun shadow fix, PR #5), Fetter Dick Karsch (3DSS zoom fix and README reports), a friend of the project (base engine audit, three passes), purpl.ball (magnifier flip fix, sound and PiP findings), Chromba (night-vision scope effects), MADMANCHILLMAN (FSR SDK 2.4.0), Jundolla (VRAM and FSR testing), 84651359 (Atmospherics RC8.1 scope report), brodrigz (0.73 patch: reticles after the upscaler, RC8.1 / RC8.2 setup), 98torino and Cacaodemon (grass flicker reports), DissidentEast and vacwave (upstream crash fixes), themrdemonized (November upstream fixes), the Quark Engine team (1.5.2 deferred HUD materials), 8BitCat (Silencer Overheat RC8.1 patch), Sulik, Jeremussy & Wiarubane (Wearable Devices), Erandis (Glossy Puddles).

**Engine code this build is forked from and merged from:**

- **GSC Game World**: the X-Ray engine (S.T.A.L.K.E.R.)
- **Anomaly team**: S.T.A.L.K.E.R. Anomaly engine
- **themrdemonized**: [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith), the engine G.A.M.M.A. ships, and its MT branch
- **asuparabekon**: [Immersive Bodycam engine](https://github.com/asuparabekon/xray-monolith-bodycam) 0.3.1, G.A.M.M.A. patch 2.0.1, grass 5.0.0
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
