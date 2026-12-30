# RT sun shadows, step 3: trees in the wind

The rays used a still copy of every tree, so shadows and mirror images of trees stood still while the picture swayed.
`r_rt_tree_sway 1` (default, works with `r_rt_sun` or `r_rt_reflections`) moves them; `0` = as before.

## How

`shaders/tree_wind.hlsl` repeats `ssfx_wind_tree_trunk` and `ssfx_wind_tree_branches` of Screen Space Shaders 24's
`screenspace_wind.h`, with this frame's constants (`MoveTrees` in `probe_light.cpp`) and its flow map `fx\wind_wave`.

1. Every tree on the level leans: its transform gets a shear, the straight line closest to how the trunk bends
   (`ProbeTracer::LeanOf`). At most 17 % of the top's movement is wrong, in the middle of the trunk.
2. The trees near the eye (up to 60 m, 384 pieces, 120,000 triangles, the nearest first) are bent vertex by vertex, leaves
   too, exactly as they are drawn, and their structures are built again. Over the last quarter of that distance this fades
   into the lean, so nothing jumps.
3. The top level is refitted, not sorted again (0.1 ms less with 7,800 trees).

Which of the two movements a tree has comes from its vertex shader's name (`SwayOf`); `deffer_tree_s_*` are wrecks and stand still.

The list is written on a thread of its own and sent before the rays' list, which alone waits for DX11's G-buffer. People and
things are made ready there too now, so both run while DX11 still draws.

## Limits

- Bushes that people push aside are not pushed for the rays.
- The few whole triangles that stand for a crown in light rays only lean.
- Without Screen Space Shaders' branches (`ssfx_branches`) trees stand still.

## Tests

`tests/run.ps1 sun`: the shadow of a mast against the formula at nine heights, the shadow of a leaf against the *installed*
`screenspace_wind.h` run in a D3D11 shader, a far mast, trees at rest again after switching off.
Test forest, RTX 5080, 120,000 triangles in 150 trees: 0.41 ms on the graphics card beside DX11's work,
0.8 ms on the extra thread, about 0.1 ms on the render thread.
