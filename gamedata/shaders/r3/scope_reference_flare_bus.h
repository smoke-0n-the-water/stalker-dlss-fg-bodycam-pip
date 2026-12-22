#ifndef SCOPE_REFERENCE_FLARE_BUS_H
#define SCOPE_REFERENCE_FLARE_BUS_H

// Built-in PiP Scope Lens Flare tweaker removed.
// All flare gain multipliers are zeroed to match setting every slider to 0.
float pip_flare_threshold()     { return 0.80; }
float pip_flare_knee()          { return 0.75; }
float pip_flare_intensity()     { return 0.0; }
float pip_flare_cap()           { return 150.0; }

float pip_flare_ghost_mult()    { return 0.0; }
float pip_flare_halation_mult() { return 0.0; }
float pip_flare_blur_spread()   { return 0.90; }
float pip_flare_sun_boost()     { return 0.0; }

#endif
