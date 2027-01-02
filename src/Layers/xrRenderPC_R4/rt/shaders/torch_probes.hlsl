// Probe Light: light of the flashlight's points at every near probe, one thread group per probe. Half of the
// last result is kept: calmer while the beam turns, and 90% there after 4 traces. Neighbouring points share a shadow ray, always
// the same ones, so a still beam gives still light.
// Compiled ahead of time by compile.py into torch_probes_cs.h.
#include "torch_common.hlsli"

#ifndef SHADOWS
#define SHADOWS 8
#endif
#define SHARE (POINTS / SHADOWS)

Texture2D<float3> PrevTorch : register(t7);
RWTexture2D<float3> OutTorch : register(u1);

groupshared float4 gsPoint[POINTS]; // xyz direction from the probe, w how much of the point's light arrives
groupshared float4 gsLight[POINTS]; // rgb cached point light, w luminance weight (64x fewer global reads)
groupshared bool gsAny[SHADOWS];

[RootSignature(TORCH_RS)]
[numthreads(POINTS, 1, 1)]
void main(uint group : SV_GroupID, uint thread : SV_GroupIndex)
{
	const int3 count = ProbeCount(0u);
	const int3 first = int3(Grid[0].xyz);
	const int3 cell = first + int3(group % count.x, group / count.x % count.y, group / (count.x * count.y));
	const uint2 tile = ProbeTile(cell, 0u);
	const uint2 texel = uint2(thread & 7u, thread >> 3);
	const float3 origin = float3(cell) * Grid[0].w;
	const bool usable = !HasPrevious || PrevLight.Load(int3(tile + 4u, 0)).a >= 0.0; // not inside a wall

	const TorchPoint p = Points[thread];
	const float3 d = p.Position.xyz - origin;
	const float rsqr = max(dot(d, d), 1e-6);
	const float3 to = d * rsqrt(rsqr);
	gsPoint[thread] = float4(to, usable && p.Light.w > 0.0 ? max(-dot(to, p.Normal.xyz), 0.0) / max(rsqr, p.Position.w) : 0.0);
	gsLight[thread] = p.Light;
	GroupMemoryBarrierWithGroupSync();

	if (thread < SHADOWS)
	{
		bool seen = false;
		if (usable)
		{
			float total = 0.0;
			uint chosen = 0u;
			const int3 wrapped = ProbeWrap(cell, 0u);
			uint h = (uint(wrapped.x) + uint(wrapped.y) * 57u + uint(wrapped.z) * 997u + thread * 7919u) * 0x9E3779B1u;
			h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
			float rnd = ((h ^ (h >> 12)) & 0xFFFFFFu) * (1.0 / 16777216.0);
			for (uint k = thread * SHARE; k < (thread + 1u) * SHARE; ++k)
			{
				const float w = gsPoint[k].w * gsLight[k].w;
				if (w <= 0.0)
					continue;
				total += w;
				const float share = w / total;
				if (rnd < share)
				{
					chosen = k;
					rnd /= share;
				}
				else
					rnd = (rnd - share) / max(1.0 - share, 1e-6);
			}
			if (total > 2e-5) // else too little to see
			{
				const float3 dist = Points[chosen].Position.xyz - origin;
				RayDesc ray;
				ray.Origin = origin;
				ray.Direction = gsPoint[chosen].xyz;
				ray.TMin = 0.0;
				ray.TMax = max(length(dist) - 0.02, 0.01);
				RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
				q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
				TRACE_CUTOUTS(q, h)
				seen = q.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
			}
		}
		gsAny[thread] = seen;
	}
	GroupMemoryBarrierWithGroupSync();

	float3 light = 0.0;
	if (usable)
	{
		// texel centre in octahedral space; border texels fold back to the inner texel they repeat, as in probe_trace.hlsl
		float2 e = (float2(texel) - 0.5) / 6.0 * 2.0 - 1.0;
		if (abs(e.x) > 1.0) e = float2(sign(e.x) * 2.0 - e.x, -e.y);
		if (abs(e.y) > 1.0) e = float2(-e.x, sign(e.y) * 2.0 - e.y);
		const float3 dir = ProbeOctDecode(e);
		for (uint s = 0; s < SHADOWS; ++s)
			if (gsAny[s])
				for (uint k = s * SHARE; k < (s + 1u) * SHARE; ++k)
					light += gsLight[k].rgb * (gsPoint[k].w * max(dot(dir, gsPoint[k].xyz), 0.0));
		light = min(light, 1000.0);
	}
	const int3 before = cell - int3(PrevGrid[0].xyz);
	if (TorchUp.w > 0.0 && all(before >= 0) && all(before < count)) // else the texel belonged to another place
		light = lerp(light, PrevTorch.Load(int3(tile + texel, 0)), TorchUp.w);
	OutTorch[tile + texel] = light;
}
