// Probe Light: the scene, its lights and the shading of a hit, shared by probe_trace.hlsl and reflect_trace.hlsl.
#include "probe_common.hlsli"

cbuffer Constants : register(b0)
{
	float4 Grid[2];      // xyz first cell, w spacing in metres
	float4 PrevGrid[2];  // the same for the previous result
	float4 SunDir;       // towards the sun; w = 1 when the sun shines
	float4 SunColor;     // linear
	float4 SkyColor;     // linear, what a surface under open sky receives
	float4 Rotation[3];  // this trace's random rotation of the ray set
	uint HasPrevious;    // 0 = the previous result holds nothing yet
	uint LampCount;
	float MaxKeep;       // most of the old value a trace keeps; lower right after a lamp or a door changed
	float Bounce;        // r_rt_bounce, see BounceAlbedo; 0 = true to the surfaces
};

struct Lamp
{
	float4 Position; // w = 1 / range squared
	float4 Color;    // linear; w = its brightness
	float4 Direction; // of a spot; w = cosine of half its cone, below -1 for a lamp that shines everywhere
};

RaytracingAccelerationStructure Scene : register(t0);
StructuredBuffer<uint2> Triangles : register(t1); // x ProbeTracer::TriangleColour, y octahedral normal in model space
StructuredBuffer<uint> FirstTriangle : register(t2); // of each mesh; an instance's ID is its model's first mesh
Texture2D<float4> PrevLight : register(t4);
Texture2D<float2> PrevDist : register(t5);
StructuredBuffer<Lamp> Lamps : register(t6);
SamplerState Linear : register(s0);

uint2 LoadTriangle(uint instance, uint geometry, uint primitive)
{
	return Triangles[FirstTriangle[instance + geometry] + primitive];
}

float3 UnpackNormal(uint packed)
{
	const float2 e = float2(packed & 0xFFFFu, packed >> 16) / 65535.0 * 2.0 - 1.0;
	return ProbeOctDecode(e);
}

// Leaves, fences and glass: a ray stops at a triangle with a chance equal to the solid share of it.
bool Blocks(uint2 tri, uint ray, uint primitive)
{
	uint h = ray ^ (primitive * 2654435769u) ^ tri.y;
	h = (h ^ (h >> 16)) * 0x45D9F3Bu;
	h = (h ^ (h >> 16)) * 0x45D9F3Bu;
	h ^= h >> 16;
	return (h & 0xFFFFu) * (1.0 / 65536.0) < ((tri.x >> 24) & 127u) * (1.0 / 127.0);
}

#ifndef TRACE_CUTOUTS
#define TRACE_CUTOUTS(q, ray) \
	while (q.Proceed()) \
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && \
		    Blocks(LoadTriangle(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex()), ray, q.CandidatePrimitiveIndex())) \
			q.CommitNonOpaqueTriangleHit();
#endif

// Lamps: each one's share is worked out without its shadow, then one of them, picked by that share, gets a shadow ray
// and stands for all. So the cost does not grow with the number of lamps around.
#ifdef STEADY_LAMPS
// What a mirror shows must not change from frame to frame: no chance here. The two lamps that count most get a shadow
// ray each, the others are taken to be as visible as those two together.
float LampSeen(uint i, float3 from, uint key)
{
	const float3 to = Lamps[i].Position.xyz - from;
	const float len = length(to);
	RayDesc ray;
	ray.Origin = from;
	ray.Direction = to / max(len, 1e-4);
	ray.TMin = 0.01;
	ray.TMax = max(len - 0.15, 0.02); // the bulb may sit inside its own fitting
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
	TRACE_CUTOUTS(q, key + 2u)
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
#endif

float3 LampLight(float3 hit, float3 n, uint key)
{
#ifdef STEADY_LAMPS
	float2 most = 0.0;
	uint2 which = 0;
	float3 sum = 0.0;
#endif
	float total = 0.0;
	uint chosen = 0;
	uint h = (key ^ (key >> 15)) * 0x2C1B3C6Du;
	h = (h ^ (h >> 12)) * 0x297A2D39u;
	float rnd = ((h ^ (h >> 15)) & 0xFFFFFFu) * (1.0 / 16777216.0);
	for (uint i = 0; i < LampCount; ++i)
	{
		const float4 pos = Lamps[i].Position;
		const float3 d = pos.xyz - hit;
		const float rsqr = max(dot(d, d), 0.0025);
		const float r2 = rsqr * pos.w;
		const float ndl = dot(n, d);
		if (r2 >= 1.0 || ndl <= 0.0)
			continue;
		// the falloff of plight_local_att_d in lmodel.h
		const float window = 1.0 - r2 * r2;
		const float inv = rsqrt(rsqr);
		float w = Lamps[i].Color.w * window * window / (1.0 + 4.0 * r2) * ndl * inv;
		const float4 dir = Lamps[i].Direction;
		if (dir.w > -1.0)
			w *= smoothstep(dir.w, lerp(dir.w, 1.0, 0.25), -dot(dir.xyz, d) * inv);
		if (w <= 0.0)
			continue;
		total += w;
#ifdef STEADY_LAMPS
		sum += Lamps[i].Color.rgb * (w / Lamps[i].Color.w);
		if (w > most.x)
		{
			most = float2(w, most.x);
			which = uint2(i, which.x);
		}
		else if (w > most.y)
		{
			most.y = w;
			which.y = i;
		}
#else
		const float p = w / total;
		if (rnd < p)
		{
			chosen = i;
			rnd /= p;
		}
		else
			rnd = (rnd - p) / max(1.0 - p, 1e-6);
#endif
	}
	if (total <= 1e-5)
		return 0.0;
	const float3 from = hit + n * 0.03;
#ifdef STEADY_LAMPS
	const float3 a = Lamps[which.x].Color.rgb * (most.x / Lamps[which.x].Color.w);
	const float3 b = Lamps[which.y].Color.rgb * (most.y / Lamps[which.y].Color.w);
	const float seenA = LampSeen(which.x, from, key), seenB = most.y > total * 0.02 ? LampSeen(which.y, from, key) : seenA;
	return a * seenA + b * seenB + max(sum - a - b, 0.0) * ((most.x * seenA + most.y * seenB) / (most.x + most.y));
#else
	const float3 to = Lamps[chosen].Position.xyz - from;
	const float len = length(to);
	RayDesc ray;
	ray.Origin = from;
	ray.Direction = to / max(len, 1e-4);
	ray.TMin = 0.01;
	ray.TMax = max(len - 0.15, 0.02); // the bulb may sit inside its own fitting
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
	TRACE_CUTOUTS(q, key + 2u)
	if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
		return 0.0;
	return Lamps[chosen].Color.rgb * (total / Lamps[chosen].Color.w);
#endif
}

// The one colour a triangle has here, linear.
float3 FlatAlbedo(uint2 tri)
{
	return min(pow(float3(tri.x & 255u, (tri.x >> 8) & 255u, (tri.x >> 16) & 255u) / 255.0, 2.2), 0.9);
}

// The same for light that goes on into the room: a colour the surface has gets purer at the same brightness, grey stays grey.
// a: how much more of the sun it gives back, coloured surfaces most. Textures are so dull that true bounces hardly show.
float4 BounceAlbedo(uint2 tri)
{
	const float3 albedo = FlatAlbedo(tri);
	const float luma = dot(albedo, float3(0.2126, 0.7152, 0.0722));
	const float low = min(albedo.x, min(albedo.y, albedo.z)), high = max(albedo.x, max(albedo.y, albedo.z));
	const float coloured = smoothstep(0.1, 0.5, (high - low) / max(high, 1e-4));
	const float most = clamp(0.9 * luma / max(luma - low, 1e-5), 1.0, 3.0); // where its weakest part is nearly gone
	return float4(min(lerp(luma, albedo, 1.0 + Bounce * 0.5 * (most - 1.0) * coloured), 0.9), 1.0 + Bounce * (0.25 + 0.5 * coloured));
}

float3 HitNormal(uint2 tri, float3x3 worldToObject)
{
	return normalize(mul(UnpackNormal(tri.y), worldToObject) + 1e-12); // inverse transpose
}

// Light a hit surface sends back along the ray: sun and one lamp with shadow rays, the rest from the probes.
// skyFar: how much of the open sky lights surfaces beyond the reach of the probes.
// lift: how far above the surface its sun ray starts.
// through: how much of the sun a leaf lets through to its other side.
// sunGain: BounceAlbedo(tri).a for light that is not looked at itself.
float3 ShadeHit(float3 hit, float3 dir, float3 n, float3 albedo, uint key, float skyFar, float lift, float through = 0.0, float sunGain = 1.0)
{
	if (dot(n, dir) > 0.0)
		n = -n;

	float3 incoming = 0.0;
	const float ndl = dot(n, SunDir.xyz) * SunDir.w;
	const float sun = ndl > 0.0 ? ndl : -ndl * through;
	if (sun > 0.0)
	{
		RayDesc sray;
		sray.Origin = hit + n * (ndl > 0.0 ? lift : -lift);
		sray.Direction = SunDir.xyz;
		sray.TMin = 0.01;
		sray.TMax = 400.0;
		RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> s;
		s.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, sray);
		TRACE_CUTOUTS(s, key + 1u)
		if (s.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
			incoming = SunColor.rgb * (sun * sunGain);
	}
	incoming += LampLight(hit, n, key);
	if (HasPrevious)
	{
		float coverage, range;
		const float4 p = ProbeSample(PrevLight, PrevDist, Linear, PrevGrid[0], PrevGrid[1], hit, n, -dir,
		                             (PrevGrid[0].xyz + float3(ProbeCount(0u)) * 0.5 - 0.5) * PrevGrid[0].w, 1.0, coverage, range);
		incoming += (p.rgb + SkyColor.rgb * p.a) * coverage;
		incoming += SkyColor.rgb * (skyFar * (1.0 - range) * (0.5 + 0.5 * n.y));
	}
	return albedo * incoming;
}
