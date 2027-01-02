// Probe Light: traces the probes on this frame's update list, one thread group per probe.
// The atlases this trace starts from are the previous result; the new values go to this trace's own result slot.
// Compiled ahead of time by compile.py into probe_trace_cs.h.
#define PROBE_RS \
	"RootFlags(0), CBV(b0), SRV(t0), SRV(t1), SRV(t2), SRV(t3), SRV(t6), " \
	"DescriptorTable(SRV(t4, numDescriptors=2)), DescriptorTable(UAV(u0, numDescriptors=2)), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

#include "probe_scene.hlsli"

ByteAddressBuffer Updates : register(t3);         // one packed probe per group, see Unpack in main
RWTexture2D<float4> OutLight : register(u0);
RWTexture2D<float2> OutDist : register(u1);

#define RAYS 128
#define THREADS 64
groupshared float4 gsLight[RAYS]; // rgb radiance, a = 1 where the ray reached the sky
groupshared float4 gsRay[RAYS];   // xyz direction, w distance (clamped)
groupshared uint gsBackHits;

float3 RayDirection(uint i, uint seed)
{
	// spherical Fibonacci, turned per probe and by this trace's rotation
	const float golden = 2.39996323;
	const float y = 1.0 - (2.0 * float(i) + 1.0) / float(RAYS);
	const float r = sqrt(saturate(1.0 - y * y));
	float s, c;
	sincos(golden * float(i) + float(seed & 1023u) * (6.2831853 / 1024.0), s, c);
	const float3 d = float3(c * r, y, s * r);
	return normalize(float3(dot(d, Rotation[0].xyz), dot(d, Rotation[1].xyz), dot(d, Rotation[2].xyz)));
}

void TraceProbeRay(uint i, uint seed, float3 origin, float maxDist)
{
	RayDesc ray;
	ray.Origin = origin;
	ray.Direction = RayDirection(i, seed);
	ray.TMin = 0.0;
	ray.TMax = 300.0;
	const uint key = (i * 0x9E3779B1u) ^ (seed * 0x85EBCA77u) ^ asuint(Rotation[0].x);
	RayQuery<RAY_FLAG_NONE> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
	TRACE_CUTOUTS(q, key)

	if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
	{
		if (ray.Direction.y < 0.0)
			InterlockedAdd(gsBackHits, 1u); // nothing below: the probe is under the ground
		gsLight[i] = float4(0.0, 0.0, 0.0, ray.Direction.y > 0.0 ? 1.0 : 0.0);
		gsRay[i] = float4(ray.Direction, maxDist);
		return;
	}
	const float t = q.CommittedRayT();
	const uint2 tri = LoadTriangle(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex());
	bool front = q.CommittedTriangleFrontFace() || (tri.x >> 31) != 0u;
	if (!front)
	{
		// two-sided surfaces are two triangles in the same place, one for each side: look for the one facing us
		const float slack = 0.005 + t * 1e-4;
		ray.TMin = max(t - slack, 0.0);
		ray.TMax = t + slack;
		RayQuery<RAY_FLAG_CULL_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> twin;
		twin.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
		twin.Proceed();
		front = twin.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	}
	if (!front)
	{
		InterlockedAdd(gsBackHits, 1u);
		gsLight[i] = 0.0;
		gsRay[i] = float4(ray.Direction, min(t * 0.2, maxDist)); // seen from behind: keep the probe out of the wall
		return;
	}

	const float4 albedo = BounceAlbedo(tri);
	gsLight[i] = float4(ShadeHit(origin + ray.Direction * t, ray.Direction, HitNormal(tri, (float3x3)q.CommittedWorldToObject3x4()), albedo.rgb, key, 0.0, 0.03, 0.0, albedo.a), 0.0);
	gsRay[i] = float4(ray.Direction, min(t, maxDist));
}

[RootSignature(PROBE_RS)]
[numthreads(THREADS, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
	// bits 0-5 x, 6-9 y, 10-15 z of the wrapped tile, 16 grid, 17 write "not usable" only, 18-21 traces so far
	const uint packed = Updates.Load(group.x * 4u);
	const int3 tile3 = int3(packed & 63u, (packed >> 6) & 15u, (packed >> 10) & 63u);
	const uint grid = (packed >> 16) & 1u;
	const bool clearOnly = ((packed >> 17) & 1u) != 0u;
	const uint age = (packed >> 18) & 15u;

	const float spacing = Grid[grid].w;
	const float maxDist = spacing * 1.75;
	const uint2 tile = ProbeTile(tile3, grid);
	const uint2 texel = uint2(thread & 7u, thread >> 3);

	if (!clearOnly)
	{
		const int3 first = int3(Grid[grid].xyz);
		const int3 cell = first + ProbeWrap(tile3 - first, grid);
		const float3 origin = float3(cell) * spacing;
		const uint seed = (packed & 0x1FFFFu) * 2654435761u >> 12;
		if (thread == 0u)
			gsBackHits = 0u;
		GroupMemoryBarrierWithGroupSync();
		for (uint r = thread; r < RAYS; r += THREADS)
			TraceProbeRay(r, seed, origin, maxDist);
	}
	GroupMemoryBarrierWithGroupSync();

	if (clearOnly)
	{
		OutLight[tile + texel] = float4(0.0, 0.0, 0.0, -1.0);
		OutDist[tile + texel] = float2(maxDist, maxDist * maxDist);
		return;
	}

	// texel centre in octahedral space; border texels fold back to the inner texel they repeat
	float2 e = (float2(texel) - 0.5) / 6.0 * 2.0 - 1.0;
	if (abs(e.x) > 1.0) e = float2(sign(e.x) * 2.0 - e.x, -e.y);
	if (abs(e.y) > 1.0) e = float2(-e.x, sign(e.y) * 2.0 - e.y);
	const float3 dir = ProbeOctDecode(e);

	float4 light = 0.0;
	float lightW = 0.0;
	float2 dist = 0.0;
	float distW = 0.0;
	for (uint i = 0; i < RAYS; ++i)
	{
		const float c = dot(dir, gsRay[i].xyz);
		if (c <= 0.0)
			continue;
		light += gsLight[i] * c;
		lightW += c;
		const float d = gsRay[i].w;
		const float c2 = c * c;
		const float c4 = c2 * c2;
		const float c8 = c4 * c4;
		const float c16 = c8 * c8;
		const float p = c16 * c16 * c8;
		dist += float2(d, d * d) * p;
		distW += p;
	}
	light = min(max(light / max(lightW, 1e-4), 0.0), 1000.0); // max also drops a NaN, which would never fade out
	dist = distW > 1e-5 ? dist / distW : float2(maxDist, maxDist * maxDist);

	const float4 oldLight = PrevLight.Load(int3(tile + texel, 0));
	const float2 oldDist = PrevDist.Load(int3(tile + texel, 0));
	const float keep = (age == 0u || !HasPrevious) ? 0.0 : min(float(age) / float(age + 1u), MaxKeep);
	const float4 newLight = (keep <= 0.0 || oldLight.a < 0.0) ? light : lerp(light, oldLight, keep);
	// as the light: the old distances come from a probe inside a wall, a fifth of the way to what it saw from behind
	const float2 newDist = (keep <= 0.0 || oldLight.a < 0.0) ? dist : lerp(dist, oldDist, keep);

	// Inside a wall or under the ground when about a quarter of the rays say so. The limit depends on the last answer, so a
	// probe near it does not switch back and forth with every trace.
	const bool wasInside = age != 0u && HasPrevious && oldLight.a < 0.0;
	const bool inside = gsBackHits * 100u > RAYS * (wasInside ? 20u : 30u);
	OutLight[tile + texel] = inside ? float4(0.0, 0.0, 0.0, -1.0) : newLight;
	OutDist[tile + texel] = newDist;
}
