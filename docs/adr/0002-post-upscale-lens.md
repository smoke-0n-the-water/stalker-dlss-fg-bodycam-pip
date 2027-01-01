# 2. PiP scopes draw a Post-Upscale Lens

Date: 2026-12-16, revised 2026-12-17. Decided by Walter.

Update v0.7.9: `r__svp_lens_after_upscale` is **0 by default**, because the display-size post chain costs FPS on every frame, and it stays 0 (docs/DISTRIBUTION.md, No performance regressions). Since v0.8.0 the upscaler history is kept on aiming in and out in both modes.

Update v0.8.2: `r__svp_lens_after_upscale 2` draws only the lens late. Sunshafts, fog, blur, bloom and DOF stay at render size; the frame is reconstructed between DOF and the LUT, then the lens, the LUT and the installed combine run at display size, on every frame so the order never flips. It needs 6 display-size twins (8 with HDR10). The lens itself is missing from bloom, and particles stay in the scene before the upscaler. Default since v0.8.2 (Walter, 2027-01-01); the v0.8.2 benchmark against v0.8.1-hotfix has to confirm the cost. Mode 1 stays off. With MSAA on or an outdated shader patch it falls back to the order before the upscaler.

## Context

With DLSS or FSR on, our PiP Scopes looked blurry and tree branches and leaves flickered inside the lens. Trohm's sss24DLSS build (Bodycam 0.4.1 + SSS 24 + Streamline DLSS, DX11 only) looked sharp on the same scopes.

Our engine drew a Pre-Upscale Lens: the lens was composited into the render-resolution scene, then the Native Upscaler reconstructed it from synthetic lens motion vectors. The upscaler history was also reset on every aim in and out, and the scope pass inherited the main view's upscaler mip bias.

Trohm draws a Post-Upscale Lens: the upscaler sees the scene, the lens is drawn after it at display resolution, and the post chain (bloom, DOF, LUT, the installed combine) runs after that, so the lens is graded with the rest of the frame.

A first version (2026-12-16) kept our pre-upscale post chain and drew the lens again over the finished frame. It removed the flicker, but the lens then missed the colour grading (flat, grey image), and the Reference image stayed limited to the render resolution, stretched 1.7x at 4K.

Running the post chain after reconstruction only on scoped frames would flip the frame's order each time a scope comes up: the same colour flip that made Walter turn off Laser Fix (`r_upscaler_post_after`) in November.

## Decision

1. With `r__svp_lens_after_upscale 1` every frame runs the post chain after reconstruction (the twins machinery of `r_upscaler_post_after`), scoped or not, so the order never flips.
2. The late lens slot (Reference image, deferred glass image pass, `phase_3DSSReticle`, forward physical glass) runs after reconstruction at display size and before the post chain, so the post chain grades it. The Reference image's intermediates are display-sized there.
3. The reticle glow targets have the size of the frame the lenses are drawn into (display size in this mode).
4. The upscaler history is not reset when aiming in or swapping optics; the scope render gets no upscaler mip bias, and the main view's bias is `log2(render / display)` without `r__tf_mipbias` on top.
5. We keep our Native Upscaler (direct NGX / FidelityFX). Trohm's Streamline `sl.dlss` backend is not ported: it would clash with the Streamline instance frame generation owns on DX12, bypass what OptiScaler hooks, and Trohm's own notes blame it for scope stutter.

## Consequences

- Bloom, DOF, sunshafts, fog scattering and the LUT always run at display size after reconstruction: more GPU time and VRAM (the display-size twins) than the old pre-upscale chain, and the general look can differ slightly from it.
- Frame generation still gets the lens motion: it is written into the scene's motion vectors before reconstruction.
- `r_upscaler_post_after` only matters with `r__svp_lens_after_upscale 0`, which restores the old behaviour (and its colour flip with Laser Fix on).
- Both cvars apply after `vid_restart`.
