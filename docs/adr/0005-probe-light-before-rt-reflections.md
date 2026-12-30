# 5. Probe Light comes before RT Reflections

Date: 2026-12-23. Decided by Walter.

## Context

RT Reflections (ADR 4) reached the game but showed almost no difference: the puddles mostly mirror trees, which are not in its scene, and screen-space reflections already cover what is on screen. The Path Tracer (ADR 3) looks great, but it is a closed, NVIDIA-only DLL that replaces GAMMA's look and cannot ship without its author's permission.

A research brief (2026-12-22) recommended Probe Light instead: it needs nothing from the current frame, so DX11 never waits for ray tracing, its cost does not depend on resolution, it needs no denoiser, and the PiP Scope can use the same probes.

## Decision

1. Probe Light is the first ray-traced feature meant for players. RT Reflections are parked, with their code kept, and return later lit by the probes. The Path Tracer stays a separate experiment.
2. DX12 build only, DXR 1.1 ray queries, nothing NVIDIA-only.
3. It is proven on Walter's RTX 5080 but designed for 8 GB, 60-class cards. It ships off by default and labelled experimental until testers with a 60-class card and an AMD card report back.
4. The installed shaders are patched in memory as the engine loads them; no shader file is replaced. With shaders the patch does not recognise, the engine logs one line and the image stays stock.
5. Atmospherics 2.69 with SSS 24 has to work first, Atmospherics RC8.2 with SSS 23 before any release.

## Consequences

- The light enters inside `hmodel()` (`hmodel.h`), where the stock ambient is added, not after the call in `combine_1.ps` as the brief proposed. Both Atmospherics versions apply ambient occlusion and the skin and leaf lighting inside `hmodel()`, so replacing its result would erase them.
- Leaves take their ambient from a separate path in `hmodel()` and need their own edit.
- The change is subtler than the Path Tracer: strongest indoors, in doorways and in shade, small on open ground.
