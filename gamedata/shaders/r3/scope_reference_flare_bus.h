#ifndef SCOPE_REFERENCE_FLARE_BUS_H
#define SCOPE_REFERENCE_FLARE_BUS_H

// Live PiP Scope Lens Flare controls driven via Slop-Ray shader_bus:
//   pip_flare_1: x = threshold, y = knee, z = intensity, w = cap (>= 10 when Lua initialized)
//   pip_flare_2: x = ghost_mult, y = halation_mult, z = blur_spread, w = sun_boost
uniform float4 bus_pip_flare_1;
uniform float4 bus_pip_flare_2;

float pip_flare_threshold()     { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_1.x, 0.01) : 0.80; }
float pip_flare_knee()          { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_1.y, 0.02) : 0.75; }
float pip_flare_intensity()     { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_1.z, 0.0)  : 14.0; }
float pip_flare_cap()           { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_1.w, 1.0)  : 150.0; }

float pip_flare_ghost_mult()    { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_2.x, 0.0)  : 3.0; }
float pip_flare_halation_mult() { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_2.y, 0.0)  : 1.8; }
float pip_flare_blur_spread()   { return bus_pip_flare_1.w > 0.5 ? clamp(bus_pip_flare_2.z, 0.25, 3.0) : 0.90; }
float pip_flare_sun_boost()     { return bus_pip_flare_1.w > 0.5 ? max(bus_pip_flare_2.w, 0.0)  : 28.0; }

#endif
