// Probe Light: the texture of the player's flashlight, 32 x 32 and linear, for ProbeTracer::AimTorch.
#include "common.h"

Texture2D s_probe_cookie;

float4 main(p_screen I) : SV_Target0
{
	const float2 corner = floor(I.hpos.xy);
	float3 sum = 0.0;
	[loop] for (uint i = 0u; i < 64u; ++i)
	{
		const float2 uv = (corner + (float2(i & 7u, i >> 3u) + 0.5) / 8.0) / 32.0;
		sum += pow(saturate(s_probe_cookie.SampleLevel(smp_rtlinear, uv, 0.0).rgb), 2.2);
	}
	return float4(sum / 64.0, 1.0);
}
