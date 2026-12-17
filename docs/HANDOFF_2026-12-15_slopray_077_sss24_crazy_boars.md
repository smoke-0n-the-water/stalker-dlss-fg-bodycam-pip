# Handoff: SlopRay 0.77 update (sss24DLSS ports, Bodycam 0.4.1 AI, shadow cache removal, crazy boars)

Written 2026-12-15 ~16:30 for continuing in a new chat. Everything below was checked in this session unless marked "not verified".

## 0. Ground rules (from Walter's CLAUDE.md, still apply)

- `Anomaly\db` and `Anomaly\gamedata` are read-only (vanilla). Mods in `GAMMA\mods` may be edited directly.
- Before calling any engine change done: build, install, then run the smoke test **in Walter's terminal** (not the sandboxed shells; MO2 must already be open, started by Walter; each run shows a UAC prompt he approves):
  `python -I -X utf8 "C:\Users\Walter\Tools\gamma_smoke\gamma_smoke.py" launch` (options: `--save "crazy mutant"`, `--exe AnomalyDX11AVX.exe`, `--keep-running`). Paste the stage lines, new error lines and the VERDICT. `--save-baseline` only on Walter's say-so (no baseline exists yet, so every verdict is NO BASELINE).
- Never close the game if Walter is playing. Commit only when he asks.
- Repeated correction: propose a `.claude/checks.json` entry.

## 1. Where things are

- Engine repo: `C:\Users\Walter\Tools\engine_merge\src` (main checkout) with many worktrees.
- **The real 0.77 build tree is `engine_merge\wt-up1127`** (the installed exes' PDB paths point there), not `wt-main077`.
- Work branch: **`sss24-port`** in `wt-up1127`. Not pushed.
- Build (only VS2022 BuildTools installed; projects say v145, so force v143):
  `"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\amd64\MSBuild.exe" engine-vs2022.sln -m -nologo -v:m -p:Configuration=DX12 -p:Platform=x64 -p:PlatformToolset=v143` (run from `wt-up1127\src`; also `-p:Configuration=DX11-AVX`). Output: `wt-up1127\_build\_game\bin_dbg\AnomalyDX12.exe` / `AnomalyDX11AVX.exe` (+ .pdb). Incremental ~1-3 min each.
- Game: `C:\Program Files (x86)\GOG Galaxy\Games\S.T.A.L.K.E.R. GAMMA`, MO2 profile used by the smoke tests: `BENCH BODYCAM` (same monster mods as `CLIKRΔD - ROMEO`).
- Walter's test save for the boar bug: **`crazy mutant`** (Anomaly\appdata\savedgames).

## 2. Commits on `sss24-port` (on top of ec794bb7e = v0.77 release tree)

| Commit | What |
|---|---|
| 75ccd1498 | Shadow light budget only while the static shadow cache is off (Walter's older uncommitted fix; now superseded, see §3) |
| ecaa0c6a0 | Ported from the sss24DLSS archive: DXGI flip latency defaults (swapchain buffers 3, max frame latency 3, 0 = auto 3, light_scissor/light_lean default 1) and texture-stream priority (new cvar `r__tex_stream_priority`, default 1: grass/terrain/animated models first, full detail, 25 s hold) |
| cf272baff | All AI / A-Life / monster / stalker code checked out from tag `v0.4.1-bodycam-mt` (Walter's choice "pure 0.4.1"), plus specific_character, character_info, autosave_manager, Level_start, group_hierarchy_holder, problem_solver, data_storage_bucket_list, member_enemy, safe_map_iterator, script planner wrappers, xrgame_dll_detach, xrCore/perf_character.h. Only edits: `.or()/.and()` -> `bit_or/bit_and`; `dbg_log_spawns` cvar removed |
| ef9bb8ed3 | Re-applied 804d150af (monster run attack: delay after every end, no charge without its animation) |
| b0452f7a1 | Static light shadow cache removed; `r__light_shadow_budget` default 128 |
| 1e25f1f6c | Invalid-motion guard in `CControlAnimation::play_part` |
| ad2a49bac | **Crazy boars root-cause fix** (override animation clear, see §5) |
| (next) | This handoff file, `docs/HANDOFF_2026-12-15_slopray_077_sss24_crazy_boars.md` |

Branch head = the `v077_overridefix` build in §4. Working tree clean. Nothing pushed.

The other 4 sss24 patches (Reflex/alt-tab, PiP scope DLSS isolation, sun/lamp recorder race, CAS sharpening) target code 0.77 does not have; not ported. Checked that 0.4.1 does NOT have the bugs behind the dropped 0.77 fixes (offline A-Life scheduler issue 2, A-Life time units, restrictor paths). Lost: 0.77's autosave "save committed" check.

## 3. Work committed 2026-12-15 16:30 (b0452f7a1, 1e25f1f6c, ad2a49bac; was uncommitted until then)

Patch copy: `Tools\engine_builds\v077_overridefix\uncommitted_nocache_budget128_animguard_overridefix.patch`

1. **Static shadow cache removed** (Walter's decision: "it's been causing all kinds of issues"): per-light cache, copy shader, VRAM logic, `[ShadowCache]` log, cvars `r__light_shadow_cache`, `_mb`, `_vram_pct`; light.cpp size steps/factor2 back to stock; release calls in r4.cpp/r4_loader.cpp; spike-log cache counters. Files: lights_render.cpp, light.cpp, xrRender_console.cpp/.h, r4.cpp, r4_loader.cpp, r4_R_render.cpp. Sun cascade cache (`r__sun_cache_mid/far`) untouched (ask Walter if it should go too).
2. **Shadow budget default 128** (Walter's choice; logged spots want 37-120 maps, the Bar ~130). Walter's own user.ltx set to 128 (backup `Anomaly\appdata\user.ltx.pre_nocache`). **Players' saved `r__light_shadow_budget 24` still overrides the default: the installer needs a written-once step to 128** (not done).
3. **Invalid-motion guard** in `CControlAnimation::play_part` (skip a motion the model does not have; was in the 12-11 diag build, lost with revert ec6ce3347).
4. **Crazy boars ROOT-CAUSE fix** (see §5): `control_animation_base_update.cpp` and `monster_state_attack_on_run_inline.h`.

## 4. Builds on disk and what is installed

| Folder in `C:\Users\Walter\Tools\engine_builds` | Content |
|---|---|
| `v077_sss24port` | ecaa0c6a0 only (render ports) |
| `v077_sss24_ai041`, `..._runattack` | + AI 0.4.1, + run attack |
| `v077_sss24_nocache` | + cache removed, budget 48 |
| `v077_sss24_nocache_animguard` | + budget 128 + invalid-motion guard. **INSTALLED NOW** (DX12 e70b782f, DX11AVX d5847343). Smoke tested OK on "crazy mutant" (DX12) |
| **`v077_overridefix`** | **= branch head ad2a49bac: all of §3 incl. the boar root-cause fix. Built, 0 errors (DX12 fa708123, DX11AVX 7d527180). NOT installed, NOT smoke tested, boars NOT checked in game** |
| `v077_mdiag`, `v077_visdiag`, `v077_movediag`, `v077_homediag`, `author041_diag` | temporary diagnostic builds (can be deleted) |

Rollback to pre-session exes: `Anomaly\bin\AnomalyDX12.exe.pre_sss24`, `AnomalyDX11AVX.exe.pre_sss24` (+ .pdb).

## 5. Crazy boars: what we found (the main investigation)

Symptom: some boars (not all) sprint around non-stop, attacking constantly, zig-zagging; others behave. Players report it too (report #4 "animal AI wonky, zig-zag, really fast").

A/B results on save "crazy mutant":
- Our builds: crazy on DX12 **and** DX11, with 0.77 AI **and** 0.4.1 AI, including the 12-11 "confirmed" diag build (so the 12-11 fixes were not the cause).
- **Bodycam 0.4.1 author exe: normal** (`bin\AnomalyDX11AVX_bc041stock.exe` = author CI build). To run it you must put the overlay `Tools\gamma_bench\bc041_gamedata_romeo\gamedata` (158 files) into `GAMMA\overwrite\gamedata` and rename `bin\dxgi.dll` (OptiScaler) away; remove both afterwards (file list used: `Tools\gamma_bench\bc041_boartest_placed.txt`). Without the overlay it crashes on a SlopRay shader cache entry.
- None of the overlay files touch monsters; difference is the exe.

Diagnostics (temporary log lines, now removed from the tree) showed:
- Boars have `aom_enabled = 1` (Soundscape Overhaul `m_boar.ltx`), so combat runs `eStateAttack_Attack_On_Run` (0x40019 = 262169): charge, hit while passing, run off, turn, repeat. By design, on both engines.
- Speeds normal (<= 8 m/s config), update timing normal, vision normal up close, attack animation length/hit time normal (1.071 s / 0.428 s).
- On raised spots boars correctly treat the player as unreachable (player 1.5-1.8 m off his AI grid vertex, 1.1 m up) and run home (MoveToHomePoint 262165): normal engine behaviour.
- **Decisive:** boar 37376 started only 2 passing attacks but spent 82 of 93 s in `stand_attack_run_right_0`, still 34 s after its last attack, running at 8 m/s. Ours: 325 attack-anim samples vs author 34.

**Root cause:** `ATTACK_ON_RUN_STATE::finalize()/critical_finalize()` clear the attack animation with `object->anim().set_override_animation()` (default `eAnimUndefined = u32(-1)`). `CControlAnimationBase::set_override_animation` did `if (!m_anim_storage[anim]) return;` = reads `m_anim_storage[u32(-1)]`, ~34 GB past the vector (undefined behaviour, in the Anomaly base since 2019). Whether it clears depends on what memory lies there; in our engine it mostly returned without clearing. A boar whose attack state restarts mid-swing (e.g. target switch stalker -> player) then keeps the attack override forever: `update_attack` only ends it while `m_attacking`, which `initialize()` reset to false.

**Fix (uncommitted, in v077_overridefix build):**
- `set_override_animation(eAnimUndefined)` and `set_override_animation_script(eAnimUndefined)` now call `clear_override_animation()`; index bounds-checked against `m_anim_storage.size()`.
- `ATTACK_ON_RUN_STATE::initialize()` clears a leftover AttackOnRun Left/Right override.

**Next steps:**
1. Walter quits the game, MO2 open. Install `v077_overridefix` exes into `Anomaly\bin`, smoke test on `--save "crazy mutant" --keep-running`, Walter fights boars on flat ground. Expected: boars stop sprinting in the attack pose.
2. Smoke test DX11AVX too (`--exe AnomalyDX11AVX.exe`).
3. Already committed (b0452f7a1, 1e25f1f6c, ad2a49bac). If the in-game test fails, fix on top of `sss24-port`.
4. Delete temporary files (§7).

## 6. Other findings / open items

- **User report (Twins, 8 items) on public 0.77**, checked against code:
  1. Lights flicker at default shadow budget: real (budget drops lights to unshadowed). Addressed by budget 128 + cache removal (§3).
  2. Yantar bunker light red/green shift: no code cause found. Test toggles: `r__light_lean 0`, volumetric off.
  3. Stutters, worse in pause menu: menu limiter is fine (timeBeginPeriod 1); frame generation suspends while paused. Needs a frame capture.
  4. Animal AI zig-zag: = the crazy boars bug above.
  5. Spatial Audio foliage thin: by design, `mod_system_steam_audio.ltx` skips materials\bush/grass; no foliage slider. Kute's Spatial Audio Rework mod is also installed.
  6. Spatial Audio GUI crash: ImGui fix 4cda44b14 is in the release; a new crash needs a log.
  7. Shadow flicker with streaming/PiP: cached shadow maps were never rebuilt on texture stream changes. Gone with the cache removal.
  8. Headlamp cut by player/weapon models (PSZ-9KL): headlamp casts shadows and never ignores the actor; `AllowActorShadow` only turns actor shadow off for a detector-slot flashlight. Test `r__actor_shadow 0`. Not fixed.
- **DLSS settings crash** (Walter picked two DLSS settings at once, DX11AVX, 15:56): log + dump saved in `Tools\gamma_smoke\runs\20261215-155621` and `%APPDATA%\QUARK-ENGINE\ERROR`. Log ends in `[SVP-CRASH]` lines, no scope active. Not investigated.
- Installer: written-once `r__light_shadow_budget 128` for existing players (§3.2).
- `user.ltx` had `r__tex_stream 0` for Walter, so texture-stream priority barely affects him.

## 7. Temporary things to clean up

- `Anomaly\bin\AnomalyDX11AVX_author041diag.exe` (author build with diag logging; delete).
- Worktree `engine_merge\wt-author041` (detached at tag v0.4.1-bodycam-mt + diag edits + copied NGX SDK in `src\3rd party\DLSS` and optick in `src\3rd party\optick-git`): `git worktree remove --force ..\wt-author041` from `engine_merge\src` when no longer needed.
- `engine_builds\v077_mdiag/visdiag/movediag/homediag/author041_diag` diag builds.
- Overlay and dxgi.dll are already restored (verified: 0 overlay files left, `bin\dxgi.dll` present).

## 8. Gotchas learned this session

- The author v0.4.1 tree only has `engine-vs2026.sln`; `DLSS` and `optick-git` are empty git submodules there (copy from `engine_merge\src\sdk\DLSS` into `3rd party\DLSS\include` + `lib\Windows_x86_64\x64`, and optick from `wt-qbc041`). Build target `-t:xrEngine` (R1/R2/R3 renderers fail to build and are not needed).
- Smoke script cannot close the game (admin, "Access is denied"): Walter quits by hand.
- The Claude terminal panel allows 6 tabs per session; close old ones.
- Memory notes for this work: `C:\Users\Walter\.claude\projects\C--Program-Files--x86--GOG-Galaxy-Games-S-T-A-L-K-E-R--GAMMA\memory\project-v077-sss24-ai041.md` and `project-crazy-mutants-v076.md` (another account will not see these; this file is the full record).
