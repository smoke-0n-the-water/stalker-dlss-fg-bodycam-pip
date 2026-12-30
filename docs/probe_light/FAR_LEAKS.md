# Probe Light: light through walls at a distance (2026-12-27)

Report: in a hall of the Military Warehouses, the walls of a small dark side room are lit when seen from afar. The light fades while walking closer and returns while walking away.

## Cause

Beyond 10 to 13 m the far grid lights the surface, one probe every 5 m. The points in that room lie between probes of which those inside the building are refused, and those outside hold 23% of the weight. The distance test accepted the outside ones: 6 x 6 texels per probe mix the wall with the open air beside it, so the spread of distances hides the wall. After normalising, that 23% gave all of the light. The room showed 0.07 to 0.16 where the exact result is 0.003 to 0.004.

## Fix (far grid only, `probe_common.hlsli`)

1. The spread of distances is limited to a tenth of the probe spacing.
2. The probes that see the surface must hold a fair share (20 to 50%) of those that are not inside a wall or underground.
3. A second witness: the sky share that the level's own baked light holds for each pixel (hemi in the G-buffer). Far probes that claim more than 3 to 10 times as much sky are not used. Leaves and grass are left out, reflections do not have this value and use 1 and 2 only.

Where the probes are refused the installed light stays, as before. No new texture reads and no new rays.

## Measured

Random surfaces 13 to 48 m away, 8 places per level, against a path-traced exact result with the level's lamps and a low sun. Dark = exact below 0.03. "Good light kept" = weight left on bright surfaces (0.5 and up) where the probes are right.

| Level | Too much light on dark surfaces, before | Now | Good light kept on bright surfaces |
|-------|------|------|------|
| Military | 0.0961 | 0.0147 | 97% |
| Rostok | 0.0647 | 0.0054 | 97% |
| Great Swamps | 0.0656 | 0.0069 | 97% |

The room of the report, from 14 m: 0.157 before, 0.0004 now.

The baked value of lightmapped surfaces was modelled in this test (0.7 of the traced sky share), that of the others was read from the level. The stored values were compared with traced sky on 3 levels: where they say below 0.1, the median traced share is 0.

Left over: some surfaces of medium brightness still get too much (0.06 to 0.11 on average), and 3 to 16% of the dark surfaces still show a visible leak (24 to 48% before).
