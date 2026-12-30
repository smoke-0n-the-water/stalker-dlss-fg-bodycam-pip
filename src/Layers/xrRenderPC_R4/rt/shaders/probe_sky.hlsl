// Probe Light: one texel, the light an upward surface under open sky gets from the installed shaders' own ambient
// (sky cube + flat ambient). The trace lights what its rays hit with it.
#include "common.h"
#include "lmodel.h"
#include "hmodel.h"

float4 main(p_screen I) : SV_Target0
{
	float3 env_col, amb_col;
	hm_weather_colors(env_col, amb_col);
	const float3 up = SRGBToLinear(hm_env_sample(float3(0.0, 1.0, 0.0), CUBE_IRR_MIP));
	return float4(up * env_col * hm_cube_neutral_from(up) + amb_col, 1.0);
}
