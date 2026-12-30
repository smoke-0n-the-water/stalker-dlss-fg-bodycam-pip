# Lamp shadows, step 2: lamps and fires

Console (all live, all off by default, need `r_rt 1` and `r_rt_reflections 1`):

- `r_rt_lamp_shadows` 0 to 3. 1 = the three lamps and fires that light the picture most cast their shadows by rays. 2 paints those shadows
  pink. 3 switches between rays and shadow maps every 2 seconds and logs the difference.
- `r_rt_lamp_shadows_all` 0 or 1. With 1, lamps the game gives no shadow count too, so they stop shining through walls. Console only.

Menu: "Lamp and fire shadows" in the live window, on in the preset Maximum only. The row shows when the engine reports `rt_lamp_shadows=1`.

## Which lamps

`ProbeShadowLamps` (probe_objects) ranks the frame's visible lights by brightness and range over distance. Brightness falls slowly in that
score, so a flickering fire does not lose its place, and a lamp that is in has a 30 % advantage. Out are the player's own flashlight (that is
`r_rt_lamps`), lights on the held weapon, lamps too small for their distance, and lamps that move: a lamp has to rest for 1 second, or 30 once it
was seen moving, which keeps people's flashlights out.

A lamp that joins or leaves while it is in the picture fades between its shadow map and the rays in 0.3 seconds. Its map is still drawn during
the fade. One that comes into the picture starts with rays at once. With the rays alone, the map is drawn for the same reasons as in
step 1 only (grass, PiP Scope, an installed beam).

## How

Flashlight and lamps share one trace: `TraceLamps` takes up to four lights and writes each into its quarter of one picture (every quarter is
half the size of the view). A lamp has two rules of its own:

- Within 1 m of the lamp only faces turned towards it cast a shadow, as in its shadow map. The shade or housing around a bulb would black
  it out otherwise.
- The player's hands and gun receive its shadow. They do not cast one, the player's body does.

## Lab, RTX 5080, 2258 x 1270 view

Worst case (wood with leaves down to the ground, 60 people): flashlight 0.12 ms, three lamps 0.23, all four 0.35.
CPU 0.07 to 0.15 ms. 9.6 MB for the pictures of each light, made when it is first needed.
The limit is 0.8 ms in all, on average, in game.

## Beams

A lamp that shines all around is drawn as six parts, and with `r_rt_fog 1` those kept their installed beams on top of the ray traced ones. Those
beams need the whole shadow map, so with `r_rt_lamp_shadows` on they are skipped like the installed beams of other lamps. The glow around
such lamps can get weaker.
