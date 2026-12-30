// RT Reflections: the puddles and shiny surfaces a ray is worth it for. The installed gloss pass has already decided what
// reflects, how much and how sharply. No limit on how close: crouched, the whole floor is within a metre. The held gun is
// told by the mark DrawGunMark made.
#include "screenspace_common.h"
#include "atmos_ssr_pack.h"
#include "probe_common.hlsli"

Texture2D s_gloss_data;
Texture2D s_motion_vectors;
Texture2D s_gun_held;
uniform float4 reflect_input; // x render pixels per pixel of this picture, y 1 = the held gun gets rays, z share of the puddles' ripples

float3 ReflectViewPos(int2 at, float z)
{
	return float3(z * ((float2(at) + 0.5) * pos_decompression_params.zw - pos_decompression_params.xy), z);
}

// Normal of the surface itself, without its bumps, from points s pixels away. 0 = unknown (an edge).
float3 ReflectFlatNormal(int2 at, float3 P, int s, float limit)
{
	const float l = s_position.Load(int3(at - int2(s, 0), 0)).z, r = s_position.Load(int3(at + int2(s, 0), 0)).z;
	const float u = s_position.Load(int3(at - int2(0, s), 0)).z, d = s_position.Load(int3(at + int2(0, s), 0)).z;
	const float3 dx = abs(r - P.z) < abs(l - P.z) ? ReflectViewPos(at + int2(s, 0), r) - P : P - ReflectViewPos(at - int2(s, 0), l);
	const float3 dy = abs(d - P.z) < abs(u - P.z) ? ReflectViewPos(at + int2(0, s), d) - P : P - ReflectViewPos(at - int2(0, s), u);
	if (max(abs(dx.z), abs(dy.z)) > limit * P.z)
		return 0.0;
	const float3 n = cross(dx, dy);
	const float len = length(n);
	return len > 0.0 ? n * ((dot(n, P) > 0.0 ? -1.0 : 1.0) / len) : 0.0;
}

// Normal of the lie of the land, for wet ground: the plane that fits 16 points up to 64 pixels around, about 0.2 m. Closer ones
// would measure the pebbles and the parallax, and every ray would point somewhere else. Points on something else, like the held
// gun, do not count: the others still tell the plane, so the mirror image does not bend next to it.
float3 ReflectGroundNormal(int2 at, float z)
{
	const float3 up = m_inv_V[1].xyz; // world up, seen from the eye
	const float3 ray = ReflectViewPos(at, 1.0);
	const float down = dot(up, ray);
	if (down > -0.01)
		return up;
	const float2 far = clamp(0.2 / max(z * abs(pos_decompression_params.z), 1e-5), 8.0, 64.0);
	// 1 / depth is linear along a plane. Fit how it differs from level ground through this point
	float4 a = 0.0; // sums of x, y, difference, weight
	float3 b = 0.0; // of xx, xy, yy
	float2 c = 0.0; // of x and y times the difference
	[unroll] for (int k = 0; k < 16; ++k)
	{
		float2 o;
		sincos((k + (k >> 3) * 0.5) * 0.785398, o.y, o.x);
		const int2 step = int2(round(o * far * (k < 8 ? 1.0 : 0.5)));
		o = step / far;
		const float there = s_position.Load(int3(at + step, 0)).z; // 0 outside the picture
		const float diff = z / max(there, 0.01) - dot(up, ReflectViewPos(at + step, 1.0)) / down;
		const float w = there > 0.01 ? saturate(1.0 - diff * diff * 44.0) : 0.0; // nothing from 0.15 on
		a += float4(o, diff, 1.0) * w;
		b += float3(o.x * o.x, o.x * o.y, o.y * o.y) * w;
		c += o * diff * w;
	}
	const float n = max(a.w, 1e-3);
	b += float3(-a.x * a.x, -a.x * a.y, -a.y * a.y) / n + float3(0.1, 0.0, 0.1); // too few points: level ground
	c -= a.xy * a.z / n;
	const float2 g = float2(b.z * c.x - b.y * c.y, b.x * c.y - b.y * c.x) / (b.x * b.z - b.y * b.y);
	const float2 slope = g / (far * pos_decompression_params.zw);
	const float3 fit = normalize(-up / down - float3(slope, (a.z - dot(g, a.xy)) / n - dot(slope, ray.xy)));
	return dot(fit, up) > 0.6 ? fit : up;
}

float4 main(p_screen I) : SV_Target0
{
	const int3 at = int3(I.hpos.xy * reflect_input.x, 0);
	const float4 G = s_position.Load(at);
	if (G.z <= 0.01)
		discard;
	[branch] if (reflect_input.y > 0.5 && s_gun_held.Load(at).x > 0.5)
	{
		// all of it, whatever its gloss. Its fine bumps would sparkle at this size, worst while it moves: take the mean of the
		// 8 pixels around, only what faces roughly the same way, so that edges stay
		float3 n = 0.0;
		[unroll] for (int i = 0; i < 4; ++i)
		{
			const int3 p = at + int3(i & 1, i >> 1, 0);
			n += gbuf_unpack_normal(s_position.Load(p).xy) * s_gun_held.Load(p).x;
		}
		n = normalize(dot(n, n) > 1e-4 ? n : gbuf_unpack_normal(G.xy));
		float3 sum = n * 0.5;
		[unroll] for (int k = 0; k < 16; ++k)
		{
			float2 o;
			sincos(k * 2.399963, o.y, o.x);
			const int3 p = at + int3(round(o * sqrt((k + 0.5) / 16.0) * 8.0), 0);
			const float4 g = s_position.Load(p);
			const float3 m = gbuf_unpack_normal(g.xy);
			sum += m * (s_gun_held.Load(p).x * (abs(g.z - G.z) < G.z * 0.04) * saturate(dot(m, n) * 4.0 - 2.4));
		}
		n = sum;
		return float4(ProbeOctEncode(normalize(mul((float3x3)m_inv_V, n))), G.z, 4.0);
	}
	const float4 gloss = s_gloss_data.Load(at);
	const float mtl = gbuf_unpack_mtl(G.w);
	float3 N = normalize(gbuf_unpack_normal(G.xy));
	float kind = 2.0;
	bool ground = false;
	if (abs(mtl - MAT_TERRAIN_SENTINEL) <= MAT_TERRAIN_SENTINEL_E)
	{
		if (gloss.a * gloss.a < 0.004)
			discard;
		ground = gloss.r > 0.99 && gloss.g < 0.01; // WET_FILM in patches.py
	}
	else
	{
		float3 weight;
		float rough, unused;
		ssr_unpack(gloss, weight, rough, unused);
		// the same limits as in the lookup (patches.py)
		ground = rough > 0.01 && rough < 0.02;
		if (rough >= 0.4 || max(weight.r, max(weight.g, weight.b)) <= 0.008 || abs(mtl - MAT_FLORA_SENTINEL) <= MAT_FLORA_SENTINEL_E ||
		    abs(abs(s_motion_vectors.Load(at).z) - 1.0) <= 0.05) // the hands
			discard;
		kind = 3.0;
	}
	if (kind < 2.5)
		N = normalize(lerp(m_inv_V[1].xyz, N, reflect_input.z)); // as RIPPLES in patches.py
	[branch] if (ground)
	{
		// the water lies level over the pebbles
		N = ReflectGroundNormal(at.xy, G.z);
		kind = 5.0;
	}
	[branch] if (kind > 2.5 && !ground)
	{
		// a bump can turn the ray into the surface: keep it just above
		const float3 P = ReflectViewPos(at.xy, G.z), flat_n = ReflectFlatNormal(at.xy, P, 1, 0.04);
		const float3 V = normalize(P), R = reflect(V, N);
		const float up = dot(R, flat_n);
		if (up < 0.05 && any(flat_n != 0.0))
			N = normalize(normalize(R + flat_n * (0.05 - up)) - V);
	}
	return float4(ProbeOctEncode(normalize(mul((float3x3)m_inv_V, N))), G.z, kind);
}
