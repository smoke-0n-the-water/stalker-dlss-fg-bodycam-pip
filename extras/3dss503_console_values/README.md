# 3DSS 5.03 console values

Ships inside STEP 2 mod 1 (`1 - Bodycam-GAMMA-Patch-*.zip`) as
`gamedata/scripts/slopray_3dss_console_values.script`. Not a separate mod.

GAMMA's December 2026 update installs 3DSS 5.03. On an exe with the shader bus (Slop-Ray), 5.03 sends its
scope values only over bus lanes and stops writing `s3ds_param_1..4` / `markswitch_*`. Mod 1's scope
shaders read those console values, so every 3DSS scope read stale numbers.

The script puts 3DSS on its own fallback for an exe without the bus: `z_3d_scopes.shaders_read_bus()`
returns false and the `s3ds_ready` lane holds 0, so 3DSS writes the console values and 5.03's own shaders
read them too. It runs when the module loads (axr_main loads every script before any `on_game_start`).

- 3DSS 5.02 / 4.x: no `shaders_read_bus`, the script returns without touching anything.
- No shader bus: returns, 3DSS already uses the console values.
- Lane owned by someone other than "3D Shader Scopes": `try_register` gives nil, a warning is printed, no fatal.

Check in a log: on 5.03, `[SHADER-BUS] s3ds_param_1 written from ...z_3d_scopes.script:428` (5.03's
fallback branch). The script's own `printf` lines do not show with GAMMA's Log spam remover.

Tested in game 2026-12-03 on 3DSS 5.03 and 5.02 (ROMEO): scopes work on both.

What 5.03 players do not get with this, compared with 5.03 on its bus: separate mark lanes for a canted
sight, the flattened-reticle colour (no GAMMA config uses it), 5.03's exposure helper. A full rebase of
mod 1's 11 scope shaders onto 5.03's `S3DS_*` macros would bring those back.
