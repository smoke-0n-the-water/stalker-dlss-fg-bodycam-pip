# Step 2: smoke that adds light, gun smoke, the scope

- **Smoke that adds light** (`particles\alpha_add`): most of these are anomalies, artefacts and flares that use smoke textures as glows. `PlainSmoke()`
  takes a texture named smoke, dust, steam or fog and no hint of an anomaly, monster, flame or glow in either name: 49 of the 1073
  effects active on RTX TEST (bullet dust, shell and barrel smoke, exhausts, indoor fog). The plan guessed 200.
- **Gun smoke** (`bodycam_gun_smoke.vs`, Bodycam patch): `GUN_SMOKE` in `patches.py` puts the light of the grid in the place of its own sun, sky
  and two lamps, as bright as a white wall there. The sun's share still shades the puff from its side and glows against it. When the
  shader is not installed, or another version, only this stays as it is; the log says which.
- **Scope:** the same code draws it with the light of the main view's grid. The log counts its draws. Beyond 64 to 80 m smoke has
  the installed look, in the scope too.
- The line of `r_rt_debug 1` now also counts what adds light, gun smoke and the scope.
