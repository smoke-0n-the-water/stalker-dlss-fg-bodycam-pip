// Probe Light: turns one view's G-buffer and the newest probe result into a screen texture.
// Target 0: rgb = bounced light, a = visible share of the sky this surface could see. Target 1: r = how far to use it, g = within the reach of the probes,
// b = how open the place is for what shines, a = what the rays left of the light (r_rt_detail).
#include "common.h"
#include "lmodel.h"
Texture2D<float3> s_probe_torch;
uniform float4 probe_torch; // x: the flashlight is on, y: the held gun mirrors the room
#define PROBE_TORCH s_probe_torch
#define PROBE_TORCH_ON (probe_torch.x > 0.0)
#include "probe_common.hlsli"

Texture2D<float4> s_rt_detail; // detail_trace.hlsl: rgb light from things close by, a = share of the probes' light that stays
Texture2D<float> s_rt_detail_ao;
uniform float4 probe_detail; // x: they are this frame's, yzw: the light of the whole sky

// The four rays around a pixel of the whole picture, only those of its own surface.
float4 DetailAt(int2 pix, float4 G, float3 P, float3 n, out float open)
{
	const int2 low = pix >> 1;
	const float2 f = float2(pix & 1) * 0.5;
	float4 sum = 0.0;
	float weight = 0.0;
	open = 0.0;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		const int2 o = int2(i & 1, i >> 1);
		const int2 at = min((low + o) * 2, int2(screen_res.xy) - 1) & ~1;
		const float4 g = s_position.Load(int3(at, 0));
		const float3 p = float3(g.z * ((at + 0.5) * pos_decompression_params.zw - pos_decompression_params.xy), g.z);
		const float2 b = lerp(1.0 - f, f, float2(o));
		const float off = abs(dot(n, p - P)) / (0.02 + G.z * 0.004), turn = saturate(dot(n, gbuf_unpack_normal(g.xy)));
		const float w = (g.z > 0.01) * (b.x * b.y + 0.001) * (exp2(-min(off * off, 40.0)) * turn * turn + 1e-6); // when none fits, the closest
		sum += s_rt_detail.Load(int3(at >> 1, 0)) * w;
		open += s_rt_detail_ao.Load(int3(at >> 1, 0)) * w;
		weight += w;
	}
	open = weight > 0.0 ? open / weight : 1.0;
	return weight > 0.0 ? sum / weight : float4(0.0, 0.0, 0.0, 1.0);
}

// The light of tracer rounds (streak_trace.hlsl). Four pixels side by side looked at four parts of the line of light: these weights
// put them together, on the surface of this pixel only.
Texture2D<float4> s_rt_streaks;
uniform float4 probe_streaks; // x: 1 / r_rt_gi_strength, 0 = none this frame

float3 StreaksAt(int2 pix, float4 G, float3 P, float3 n)
{
	float4 sum = 0.0;
	[unroll] for (int i = 0; i < 9; ++i)
	{
		const int2 o = int2(i % 3, i / 3) - 1;
		const int2 at = clamp((pix >> 1) + o, 0, (int2(screen_res.xy) - 1) >> 1);
		const float4 g = s_position.Load(int3(at * 2, 0));
		const float3 p = float3(g.z * ((at * 2 + 0.5) * pos_decompression_params.zw - pos_decompression_params.xy), g.z);
		const float off = abs(dot(n, p - P)) / (0.02 + G.z * 0.004), turn = saturate(dot(n, gbuf_unpack_normal(g.xy)));
		const float w = (g.z > 0.01) * (o.x ? 0.5 : 1.0) * (o.y ? 0.5 : 1.0) * (exp2(-min(off * off, 40.0)) * turn * turn + 1e-6);
		sum += float4(s_rt_streaks.Load(int3(at, 0)).rgb, 1.0) * w;
	}
	return sum.rgb / max(sum.w, 1e-9);
}

Texture2D<float4> s_probe_atlas;
Texture2D<float2> s_probe_dist;

uniform float4 probe_grid0;
uniform float4 probe_grid1;

struct probe_out
{
	float4 light : SV_Target0;
	float4 cover : SV_Target1;
};

probe_out main(p_screen I)
{
	probe_out O;
	O.light = float4(0.0, 0.0, 0.0, 1.0);
	O.cover = float4(0.0, 0.0, 1.0, 1.0);

	const float4 G = s_position.Load(int3(I.hpos.xy, 0));
	[branch] if (G.z <= 0.01)
		return O;

	const float2 pix = I.hpos.xy - ssfx_jitter.xy * (float2(screen_res.x, -screen_res.y) * 0.5);
	const float3 P = float3(G.z * (pix * pos_decompression_params.zw - pos_decompression_params.xy), G.z);
	float3 world = mul(m_inv_V, float4(P, 1.0)).xyz;
	float3 N = normalize(mul((float3x3)m_inv_V, gbuf_unpack_normal(G.xy)));
	const float3 V = -normalize(mul((float3x3)m_inv_V, P));

	const float3 eye = mul(m_inv_V, float4(0.0, 0.0, 0.0, 1.0)).xyz;

	// The held gun: what it mirrors, at the eye, because the gun itself can reach into a wall. hmodel.h uses it for that only.
	const float mtl = gbuf_unpack_mtl(G.w);
	const bool gun = !SSFX_IS_TERRAIN(mtl) && abs(mtl - MAT_FLORA_SENTINEL) > MAT_FLORA_SENTINEL_E && atmos_is_hud_mtl(mtl); // as hm_material
	[branch] if (probe_torch.y > 0.5 && gun)
	{
		N = reflect(-V, N);
		world = eye;
	}

	// leaves and grass carry a value of their own there, not the sky their place sees
	const float baked = abs(mtl - MAT_FLORA_SENTINEL) <= MAT_FLORA_SENTINEL_E ? 1.0 : gbuf_unpack_hemi(G.w);
	float coverage, range;
	const float4 light = ProbeSample(s_probe_atlas, s_probe_dist, smp_rtlinear, probe_grid0, probe_grid1, world, N, V, eye, baked, coverage, range);
	O.light = float4(max(light.rgb, 0.0), saturate(light.a / max(0.5 + 0.5 * N.y, 0.1)));
	O.cover = float4(coverage, range, 1.0, 1.0);
	[branch] if (probe_detail.x > 0.5 && !gun)
	{
		float open;
		const float4 detail = DetailAt(int2(I.hpos.xy), G, float3(G.z * (I.hpos.xy * pos_decompression_params.zw - pos_decompression_params.xy), G.z), normalize(gbuf_unpack_normal(G.xy)), open);
		const float whole = dot(O.light.rgb + probe_detail.yzw * max(light.a, 0.0), float3(0.2126, 0.7152, 0.0722));
		O.cover.w = saturate(detail.a + dot(detail.rgb, float3(0.2126, 0.7152, 0.0722)) / max(whole, 1e-5));
		O.light = float4(O.light.rgb * detail.a + detail.rgb, O.light.a * detail.a);
		O.cover.z = saturate(open);
	}
	[branch] if (probe_streaks.x > 0.0 && !gun)
	{
		const float3 add = StreaksAt(int2(I.hpos.xy), G, float3(G.z * (I.hpos.xy * pos_decompression_params.zw - pos_decompression_params.xy), G.z), normalize(gbuf_unpack_normal(G.xy)));
		if (dot(add, 1.0) > 1e-5)
		{
			// hmodel.h takes this light by its cover, so where no probe reaches it gets the least there is. In steps of its 8 bits.
			if (O.cover.x <= 0.0)
				O.light = float4(0.0, 0.0, 0.0, 1.0);
			O.cover.x = max(round(saturate(O.cover.x) * 255.0), 5.0) / 255.0;
			O.light.rgb += add * (probe_streaks.x / O.cover.x);
		}
	}
	return O;
}
