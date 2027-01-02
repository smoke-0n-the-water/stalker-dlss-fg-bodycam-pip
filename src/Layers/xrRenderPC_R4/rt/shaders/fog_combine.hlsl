// Light beams and haze: lays the traced grid over the finished picture of the main view.
#include "common.h"
#include "atmos_dither.h"
#include "fog_common.hlsli"

Texture2D<float4> s_fog;
Texture2D s_fog_picture;

uniform float4 fog_right; // the view the grid was made from, right and up divided by its half size; w: strength
uniform float4 fog_up;
uniform float4 fog_forward; // w: 1 = show the haze alone
uniform float4 fog_raw; // x: 0 = a finished picture; else the scope's, from before exposure and tone mapping: colours to the power of this

// Shared B-spline weights computed once per pixel and reused across both depth slices.
float4 FogEndWeighted(uint end, float2 g0, float2 g1, float2 a, float2 b) // in front of the end of a cell; 0 = the eye
{
	if (end == 0u)
		return float4(0.0, 0.0, 0.0, 1.0);
	const uint c = end - 1u;
	return (s_fog.SampleLevel(smp_rtlinear, FogUv(c, a), 0.0) * g0.x + s_fog.SampleLevel(smp_rtlinear, FogUv(c, float2(b.x, a.y)), 0.0) * g1.x) * g0.y +
	       (s_fog.SampleLevel(smp_rtlinear, FogUv(c, float2(a.x, b.y)), 0.0) * g0.x + s_fog.SampleLevel(smp_rtlinear, FogUv(c, b), 0.0) * g1.x) * g1.y;
}

// Tracer rounds glow in the haze (docs/rt_tracers/PLAN.md): lines of light, seen along this pixel's ray as far as the picture is open.
uniform float4 fog_streaks; // x: how many, y: how much of their light the haze sends on for each metre
uniform float4 fog_streak_tail[8]; // in the world
uniform float4 fog_streak_head[8];
uniform float4 fog_streak_power[8]; // linear colour for each metre of the line

float3 StreakGlow(float3 eye, float3 dir, float far)
{
	float3 sum = 0.0;
	[loop] for (uint i = 0; i < uint(fog_streaks.x); ++i)
	{
		const float3 a = fog_streak_tail[i].xyz - eye, along = fog_streak_head[i].xyz - fog_streak_tail[i].xyz;
		const float len = max(length(along), 1e-3);
		const float3 t = along / len;
		// where the ray comes closest to it
		const float dt = dot(dir, t), da = dot(dir, a), ta = dot(t, a);
		const float s = clamp((dt * da - ta) / max(1.0 - dt * dt, 1e-4), 0.0, len);
		const float z0 = clamp(dot(a + t * s, dir), 0.0, far);
		const float s1 = clamp(z0 * dt - ta, 0.0, len);
		const float width = max(length(a + t * s1 - dir * z0), 0.4);
		const float from = atan(-z0 / width), to = atan((far - z0) / width);
		float light = 0.0;
		[unroll] for (uint j = 0; j < 8; ++j)
		{
			const float x = tan(lerp(from, to, (j + 0.5) / 8.0));
			const float3 p = dir * (z0 + width * x) - a;
			const float at = dot(p, t);
			const float d = sqrt(max(dot(p, p) - at * at, 0.0025));
			light += (atan((len - at) / d) + atan(at / d)) / d * (1.0 + x * x);
		}
		sum += fog_streak_power[i].rgb * (light * width * (to - from) / 8.0);
	}
	return sum * fog_streaks.y;
}

float4 main(p_screen I) : SV_Target
{
	const float3 img = s_fog_picture.Load(int3(I.hpos.xy, 0)).rgb;
	float depth = s_position.Load(int3(I.hpos.xy, 0)).z;
	if (depth <= 0.01)
		depth = 10000.0; // sky
	const float3 ray = mul((float3x3)m_inv_V, float3(I.hpos.xy * pos_decompression_params.zw - pos_decompression_params.xy, 1.0));
	const float forward = max(dot(ray, fog_forward.xyz), 1e-3);
	const float2 ndc = float2(dot(ray, fog_right.xyz), -dot(ray, fog_up.xyz)) / forward;
	const float2 texel = (ndc * 0.5 + 0.5) * kFogSize;
	const float cell = clamp(FogCell(depth * forward), 0.0, float(kFogCells));
	const uint c0 = uint(cell);
	const float fr = frac(cell);
	// Near/HUD pixels before slice 0 have zero fog and transmittance 1; skip all taps and tonemap round-trip.
	[branch] if (c0 == 0u && fr <= 0.0 && fog_streaks.x <= 0.0 && fog_forward.w <= 0.5)
		return float4(img, 1.0);
	const float2 t = texel - 0.5, i = floor(t), f = t - i, f2 = f * f, f3 = f2 * f;
	const float2 omf = 1.0 - f;
	const float2 w0 = omf * omf * omf / 6.0, w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0, w3 = f3 / 6.0, w2 = 1.0 - w0 - w1 - w3;
	const float2 g0 = w0 + w1, g1 = w2 + w3, a = i - 0.5 + w1 / g0, b = i + 1.5 + w3 / g1;
	float4 fog = FogEndWeighted(c0, g0, g1, a, b);
	// Sky and distant pixels (>= 80 m) clamp to kFogCells with fr == 0; skip the redundant 4-tap second slice.
	[branch] if (fr > 0.0)
		fog = lerp(fog, FogEndWeighted(min(c0 + 1u, kFogCells), g0, g1, a, b), fr);
	[branch] if (fog_streaks.x > 0.0)
		fog.rgb += StreakGlow(mul(m_inv_V, float4(0.0, 0.0, 0.0, 1.0)).xyz, normalize(ray), min(depth * length(ray), 200.0));

	if (fog_raw.x > 0.0)
	{
		const float3 light = SRGBToLinear(pow(max(img, 0.0), 1.0 / fog_raw.x)) * (fog_forward.w > 0.5 ? 0.0 : saturate(fog.a));
		return float4(pow(LinearTosRGB(light + max(fog.rgb, 0.0)), fog_raw.x), 1.0);
	}
	const float scale = s_tonemap.Load(int3(0, 0, 0)).x;
	const float3 behind = tonemap_sRGB_inv(SRGBToLinear(img), PBRN_WHITE);
	const float3 add = max(fog.rgb, 0.0) * scale;
	if (fog_forward.w > 0.5)
		return float4(tonemap_sRGB(add, PBRN_WHITE), 1.0);
	const float3 sum = tonemap_sRGB_delta(img, behind, behind * saturate(fog.a) + add, PBRN_WHITE);
	return float4(saturate(sum + atmos_tpdf(I.hpos.xy) / 255.0 * saturate(dot(add, 1.0) * 50.0)), 1.0);
}
