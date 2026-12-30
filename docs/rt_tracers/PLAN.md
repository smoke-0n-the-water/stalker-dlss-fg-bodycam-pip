# Tracer rounds that give light

Asked for by Walter on 2026-12-29: a visual spectacle when a bullet flies out, not for every bullet, as an option that the preset Maximum turns on.
The muzzle flash was "not now" and is not part of this.

Console (live, off by default, needs `r_rt 1`):

- `r_rt_tracers` 0 or 1.
- `r_rt_tracers_light` 0 to 5, default 1: how bright they are.
- `r_rt_tracers_haze` 0 to 2, default 0.3: how strongly the haze around them glows, 0 = not at all. The first build had 1, too much for Walter.

Menu: "Tracer rounds", "Tracer brightness" and "Tracer haze" in the live window, on in the preset Maximum only. The rows show when the engine reports `rt_tracers=1`.

## Which rounds

With the option on, the first and then every fifth tracer round of a weapon glows, single shots included. The others fly without a streak. Ammunition
without tracers (`tracer = off`: pistols, shotguns) stays without. `g_use_tracers off` turns it all off. With the option off nothing changes.

## How

`CBulletManager::CommitEvents` lists the way each tracer round came in the last frame (`g_rt_streaks`). A round makes about 8 metres in a frame, so it
is a line of light, not a point. The streak drawn at the end of the frame is the same line that lit it. A round starts to glow two metres out. Where it
ends, the last metre glows on for 0.08 seconds. The light of a round is the same at any frame rate: the shorter the line, the brighter each metre.

The renderer takes the eight lines closest to the eye.

- Surfaces: `streak_trace.hlsl`, half size, only in frames with a round in flight. The light of the whole line is worked out exactly, one ray to a spot on
  it tells whether something is in the way. Four neighbours take four spots, and `probe_resolve.hlsl` puts them together. Walls, people and doors block it.
- Haze (`r_rt_fog 1`): `fog_combine.hlsl` adds the glow around the line. It takes no rays, so there it shines past thin things.
- Puddles, water, wet ground (`r_rt_reflections 1`): `reflect_trace.hlsl` shows the line itself, one frame late like all of the reflections.

Left out: the held gun and hands, light that bounces on, and the PiP Scope (it shows the streak and the haze, not the light on walls).

## Cost

Lab, RTX 5080, 2258 x 1270: 0.05 ms with one round, 0.33 ms with eight. Nothing in frames without one. `r_rt_debug 1` logs it every 5 seconds.

## To look at in game

- Flicker with frame generation or Smooth Motion: a round is in the picture for a few frames only.
- Bursts, several shooters, rain with puddles, a dark room with haze.

Test: `rt/tests/run.ps1 streak`.
