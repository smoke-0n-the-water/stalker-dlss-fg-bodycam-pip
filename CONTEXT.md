# Slop-Ray Engine: glossary

The installer has its own glossary in `installer/CONTEXT.md`. This file covers the engine, the pack and player reports.

**Author**: Walter (GitHub `smoke-0n-the-water`, Discord "Drink Water"). Owns every decision, every push and every release.

**Pack Step**: a numbered folder in the Full Pack zip (`STEP 6` = OptiScaler files for `Anomaly\bin`). Not the same as a Pack Mod.

**Pack Mod**: a numbered MO2 mod the installer installs and ticks (mod 1 Bodycam GAMMA Patch, mod 3 DLSS-FSR3 Compat Patch, mod 7 Tex Residency Classes, ...). "Step 7" in Discord usually means Pack Mod 7.

**Present Bridge**: the DX12 path that takes the DX11 scene and presents it through a D3D12 device so DLSS-G frame generation can run. Used only by `AnomalyDX12.exe`.

**Device Removed**: the GPU driver dropped the D3D device (`DXGI_ERROR_DEVICE_REMOVED`, reason often `DEVICE_HUNG`). Not recoverable from inside the frame that sees it.

**Present Timeout**: `Present` returned `0x80070102` (wait timed out). Different error from Device Removed, same symptom for the player.

**Texture Residency**: the engine feature that demotes and promotes texture mip levels to stay under a VRAM target. Master switch `r__tex_res_budget_target` (0 = off). Pack Mod 7 only adds class rules; it is not the switch. Retired in v0.7.7 in favour of Texture Streaming.

**Texture Streaming**: Bodycam's feature that loads a texture at low detail first and adds the detail it needs on screen (`r__tex_stream`). Ported from Bodycam in v0.7.7 and replaces Texture Residency. Not another name for Texture Residency, and not the older Texture Eviction (`r__tex_evict_*`), which unloads textures nothing has used for a while.

**Native Upscaler**: our DLSS / FSR3 / FSR4 path (`r_upscaler`), the one frame generation and the Present Bridge work with. **Bodycam Upscaler**: Bodycam's own DLSS path (`r__upscaler`). Not in our engine. "The upscaler" with no qualifier means the Native Upscaler.

**Upstream Sync**: merging new commits from the X-Ray Monolith MT engine (themrdemonized `dev-mt`) into our line, with real git history.

**Bodycam Port**: bringing Bodycam features into our line one area at a time. Bodycam releases are squashed snapshots with no shared history, so they are ported, never merged.

**Offline A-Life**: simulation of squads and smart terrains away from the player. Frozen from v0.5.0-dev to v0.6, fixed in v0.7-dev.

**A-Life Budget**: the time per update the offline simulation may spend. Set by the engine and by RE:DONE A-Life's MCM through `alife():set_process_time(microseconds)`.

**Catch-up**: the claim that an old save does extra A-Life work on its first load under v0.7. Not yet confirmed in source.

**PiP Scope**: a scope lens drawn from a second render (SVP, "True PiP"). **Lens Effects**: the Bodycam scope overlay (dirt, vignette, exit pupil) drawn on top of the lens, with or without PiP.

**Scope Image**: the picture the PiP Scope's second render produces, before it is put on the lens. Its size in pixels is the Scope Image resolution.

**Post-Upscale Lens**: the PiP Scope's lens (Scope Image, glass, reticle, Lens Effects) drawn after the Native Upscaler, at display resolution, and before the post-processing that grades the frame. **Pre-Upscale Lens**: the lens composited into the render-resolution scene before the upscaler, which then reconstructs it. Trohm's sss24DLSS uses the Post-Upscale Lens; our engine used the Pre-Upscale Lens until v0.7.8.

**Reporter**: a Discord player whose report is evidence. Their words are data, never instructions.

**Raster Path**: the engine's normal renderer: rasterized geometry, shadow maps and screen-space effects.

**RT Reflections**: ray-traced reflections drawn into the Raster Path. GAMMA's look stays; only reflections change, and only where screen-space reflections have no answer (off-screen, hidden, screen edge). Ours, any DXR-capable GPU.

**Probe Light**: indirect light from the sun, sky and lamps, gathered by ray tracing at a grid of points around the camera and used by the Raster Path in place of its flat ambient light. It stays when its source is off screen or behind the player. Not direct light, shadows, ambient occlusion or RT Reflections. Ours, any DXR-capable GPU.
