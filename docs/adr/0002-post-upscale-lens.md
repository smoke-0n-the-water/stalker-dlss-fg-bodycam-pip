# 2. PiP scopes draw a Post-Upscale Lens

Date: 2026-12-16. Decided by Walter.

## Context

With DLSS or FSR on, our PiP Scopes looked blurry and tree branches and leaves flickered inside the lens. Trohm's sss24DLSS build (Bodycam 0.4.1 + SSS 24 + Streamline DLSS, DX11 only) looked sharp on the same scopes.

Our engine drew a Pre-Upscale Lens: a Scope Image of half the render height was composited into the render-resolution scene, then the Native Upscaler reconstructed it from synthetic lens motion vectors, with bloom, DOF and the LUT already in its input. The upscaler history was also reset on every aim in and out. Thin moving detail inside a magnified image cannot be reconstructed that way.

Trohm draws a Post-Upscale Lens: the upscaler sees only the world, then the lens is drawn at display resolution from a Scope Image sized to the lens on screen (up to display height).

## Decision

1. The lens is drawn after the Native Upscaler (DLSS, FSR3, FSR4), at display resolution, on DX11-AVX and DX12.
2. The Scope Image is sized from the lens's size on screen, not from the render resolution.
3. The upscaler history is not reset when aiming in or out; the scope render gets no upscaler mip bias.
4. We keep our Native Upscaler (direct NGX / FidelityFX). Trohm's Streamline `sl.dlss` backend is not ported: it would clash with the Streamline instance frame generation owns on DX12, bypass what OptiScaler hooks, and Trohm's own notes blame it for scope stutter.

## Consequences

- Frame generation on DX12 sees the finished frame with the lens in it; it keeps its own lens motion vectors and reticle mask.
- The synthetic lens motion vectors no longer feed DLSS-SR or FSR, only frame generation.
- A Scope Image at display resolution costs more GPU time than half render height at high magnification lenses that fill the screen.
