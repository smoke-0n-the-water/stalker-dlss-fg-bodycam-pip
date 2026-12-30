// Tracer rounds (docs/rt_tracers/PLAN.md): the light of glowing rounds on what the picture shows, for every second pixel each way.
// A round is so fast that during a frame it is a line of light. Its light on a surface is worked out in full, and one ray to a spot
// on that line says whether something is in the way. Four pixels side by side ask for four spots: probe_resolve.hlsl puts them together.
// Compiled ahead of time by compile.py into streak_trace_cs.h.
#include "probe_scene.hlsli"

#define STREAK_TRACE_RS \
	"RootFlags(0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t3), DescriptorTable(SRV(t7)), DescriptorTable(UAV(u0))"

cbuffer Streaks : register(b1)
{
	row_major float4x4 InvView; // view to world, row vectors
	float2 Tangent; // half the view's width and height at depth 1
	float2 Jitter;  // in pixels of the whole picture
	uint2 Size;     // of the whole picture
	uint2 HalfSize;
	uint Count;
	uint MovingCount;
	uint2 Unused;
	float4 Tail[8];  // in the world
	float4 Head[8];
	float4 Power[8]; // linear colour for each metre of the line
};

RaytracingAccelerationStructure Moving : register(t3);
Texture2D<float4> Position : register(t7); // xy normal, z depth (below zero for hands and gun), w material
RWTexture2D<float4> Light : register(u0);

#define PLAYER 2u // kPlayerRays in probe_tracer.cpp
#define LEAST 0.002 // light that is not worth a ray

bool Open(float3 from, float3 to, float close, uint key)
{
	const float len = length(to - from);
	RayDesc ray;
	ray.Origin = from;
	ray.Direction = (to - from) / max(len, 1e-4);
	const float end = max(len - 0.1, 0.02); // the last one ends at a wall
	// As for the sun: close by, only what faces the ray counts, because the ground is drawn below its triangles.
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	[loop] for (uint part = 0; part < 2u; ++part)
	{
		ray.TMin = part ? close : 0.01;
		ray.TMax = part ? end : min(close, end);
		if (ray.TMax <= ray.TMin)
			continue;
		q.TraceRayInline(Scene, part ? RAY_FLAG_NONE : RAY_FLAG_CULL_BACK_FACING_TRIANGLES, LIGHT_RAYS, ray);
		TRACE_CUTOUTS(q, key)
		if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			return false;
	}
	if (MovingCount == 0u)
		return true;
	ray.TMin = 0.01;
	ray.TMax = end;
	RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> m;
	m.TraceRayInline(Moving, RAY_FLAG_NONE, 0xFFu & ~PLAYER, ray);
	m.Proceed();
	return m.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

[RootSignature(STREAK_TRACE_RS)]
[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
	if (any(id >= HalfSize))
		return;
	const float4 p = Position.Load(int3(id * 2u, 0));
	if (p.z <= 0.01) // sky, hands and gun
	{
		Light[id] = 0.0;
		return;
	}
	const uint material = ((asuint(p.w) >> 21) & 15u) + (asuint(p.w) >> 31) * 16u; // gbuf_unpack_mtl
	const bool plant = material == 27u || material == 28u; // MAT_FLORA_SENTINEL
	const float close = plant ? 0.35 : material >= 30u ? 1.0 : 0.25; // as in detail_trace.hlsl
	const float k = dot(p.xy, p.xy);
	const float3 n = normalize(mul(float3(2.0 * p.xy, k - 1.0) / (1.0 + k), (float3x3)InvView));
	const float3 toView = float3(((float2(id) * 2.0 + 0.5 - Jitter) / float2(Size) * float2(2.0, -2.0) + float2(-1.0, 1.0)) * Tangent, 1.0) * p.z;
	const float3 P = InvView[3].xyz + mul(toView, (float3x3)InvView);
	const float3 from = P + n * (0.02 + p.z * 0.0012);
	const float pick = (float((id.x & 1u) + ((id.x ^ id.y) & 1u) * 2u) + 0.5) * 0.25; // all four in every two by two

	float3 sum = 0.0;
	[loop] for (uint i = 0; i < Count; ++i)
	{
		const float3 a = Tail[i].xyz - P, along = Head[i].xyz - Tail[i].xyz;
		const float len = max(length(along), 1e-3);
		const float3 t = along / len;
		// the part of the line in front of the surface; a leaf takes light from both sides
		float s0 = 0.0, s1 = len;
		const float na = dot(n, a), nt = dot(n, t);
		if (!plant)
		{
			if (na <= 0.0 && na + nt * len <= 0.0)
				continue;
			const float cross_ = abs(nt) > 1e-5 ? clamp(-na / nt, 0.0, len) : 0.0;
			if (na < 0.0)
				s0 = cross_;
			else if (na + nt * len < 0.0)
				s1 = cross_;
		}
		// from the spot of the line that is closest to P
		const float at = -dot(a, t);
		const float3 o = a + t * at;
		const float d2 = max(dot(o, o), 0.01), d = sqrt(d2);
		const float u0 = s0 - at, u1 = s1 - at;
		const float r0 = sqrt(d2 + u0 * u0), r1 = sqrt(d2 + u1 * u1);
		float light = dot(n, o) * (u1 / r1 - u0 / r0) / d2 + nt * (1.0 / r0 - 1.0 / r1);
		if (plant)
			light = 0.4 * (atan(u1 / d) - atan(u0 / d)) / d;
		const float bright = max(Power[i].r, max(Power[i].g, Power[i].b));
		light -= LEAST / max(bright, 1e-4);
		if (!(light > 0.0))
			continue;
		const float spot = clamp(at + d * tan(lerp(atan(u0 / d), atan(u1 / d), pick)), s0, s1);
		if (Open(from, Tail[i].xyz + t * spot, close, id.x * 0x9E3779B1u ^ id.y * 0x85EBCA77u))
			sum += Power[i].rgb * light;
	}
	Light[id] = float4(min(sum, 100.0), 0.0);
}
