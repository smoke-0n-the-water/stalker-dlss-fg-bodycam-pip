# Probe Light step 2: Full scene

| Part | How |
|------|-----|
| Colour per triangle | When `r_rt` turns on, one compute pass averages the base texture over every triangle (64 points). Colour, solid share and normal take 8 bytes per triangle. Rays read no textures, and positions and indices are freed after the build. |
| Fences, nets, glass, small bushes | A ray stops at a triangle with a chance equal to its solid share. Alpha-tested and blended surfaces count as two-sided; the reversed copy of each triangle is dropped. |
| Trees | Each shape is stored once and placed by a top-level instance. With 64 or more leaf triangles the solid share is settled at build time: a tree keeps that much leaf area as solid leaves. Testing each leaf per ray cost about 40% of the trace for the same light. |
| Left out | Grass, moving objects, additive or multiplied decals, distortion. Trees do not sway in the ray tracing scene. |
| Compaction | Every structure is compacted into one buffer. |

## Offline measurements (RTX 5080, 2 spots next to trees per level, flat colours, all see-through surfaces half solid)

Trace time without trees and with every surface solid, compared with step 2. In game the times are higher because the GPU is shared.

| Level | Before | Step 2 | Tree shapes / placed | Structures |
|-------|--------|--------|----------------------|------------|
| Red Forest | 0.096 ms | 0.155 ms | 362 / 12223 | 25 MB |
| Garbage | 0.091 ms | 0.137 ms | 317 / 8472 | 40 MB |
| Rostok | 0.101 ms | 0.127 ms | 484 / 4784 | 31 MB |
| Marsh | 0.094 ms | 0.120 ms | 358 / 10973 | 57 MB |
| Brain lab | 0.072 ms | 0.074 ms | 32 / 50 | 10 MB |

In game, `[RT] level read` and `[RT] level scene` log the real size, memory and build time of a level.

## Measured in game (build 7, 2026-12-24 and 25, RTX 5080, DLSS with 4x frame generation)

| Level | Trees placed | Triangles | Structures + triangle data | Scene build | Whole start | Average trace |
|-------|--------------|-----------|----------------------------|-------------|-------------|---------------|
| Military | 5943 | 1.81 M | 39.7 + 13.8 MB | 56 to 120 ms | 0.30 to 0.54 s | 0.20 to 0.27 ms |
| Rostok | 4192 | 1.34 M | 29.1 + 10.2 MB | 48 to 160 ms | 0.24 to 0.37 s | 0.30 to 0.33 ms |
| Dark Valley | 8452 | 1.83 M | 42.6 + 14.0 MB | 55 to 57 ms | 0.29 to 0.30 s | 0.24 to 0.26 ms |
| Garbage | 7657 | 1.31 M | 38.8 + 10.0 MB | 41 to 45 ms | 0.22 to 0.23 s | 0.25 to 0.34 ms |
| Lab X18 | 0 | 0.54 M | 10.9 + 4.2 MB | 17 to 19 ms | 0.11 to 0.13 s | 0.18 to 0.21 ms |

The probes take another 75.9 MB on every level. The worst single trace was 1.34 ms. The player confirmed the look.
Not measured: FPS with `r_rt 0` against `r_rt 1`, because the frame cap held 56 rendered FPS.
