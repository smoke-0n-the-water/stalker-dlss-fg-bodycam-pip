// Ray traced sun shadows (docs/rt_sun): one ray to the middle of the sun for every pixel, against the level, its trees
// with every leaf, and people, mutants and objects as they stand in this frame. No chance in it, so no grain. sun_blur.hlsl then
// makes the edges as soft as the distance asks for.
// Two passes, each for the pixels of one colour of a chessboard: the second asks the four neighbours first, and only where they
// disagree or lie on another surface it sends a ray as well.
// Output: Distance = metres to what is in the way, 0 = the sun is seen, -1 = not traced, with the depth (Pack). Tiles = for each 8 x 8 pixels the sum
// of those distances, how many pixels are in shadow, how many were traced.
// With LAMP it is a lamp, a fire or the player's flashlight in place of the sun: only what it reaches, at half the width and height, and Distance holds how
// much wider than the lamp the soft edge is, which sun_blur.hlsl multiplies with the lamp's width as it does with the sun's.
// Compiled ahead of time by compile.py into sun_trace_cs.h and lamp_trace_cs.h.
#include "probe_scene.hlsli"
#include "probe_textures.hlsli"
#include "probe_moving.hlsli"
#include "sun_common.hlsli"

#define SUN_TRACE_RS \
	"RootFlags(0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t8), SRV(t9), SRV(t10), DescriptorTable(SRV(t7)), " \
	"DescriptorTable(UAV(u0, numDescriptors=2)), DescriptorTable(SRV(t0, space=1, numDescriptors=4096, flags=DESCRIPTORS_VOLATILE), " \
	"SRV(t0, space=2, numDescriptors=128, flags=DESCRIPTORS_VOLATILE)), SRV(t3), RootConstants(num32BitConstants=1, b2), " \
	"StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR)"

cbuffer Pass : register(b2)
{
	uint Second;
};

RWTexture2D<uint> Distance : register(u0);
RWTexture2D<float4> Tiles : register(u1);

groupshared uint g_distance[2], g_dark[2], g_traced[2];

#ifdef LAMP
#define PARTS 65536.0 // of a metre; 64 x 200 of them still fit
#else
#define PARTS 256.0
#endif
#define PLAYER 2u // kPlayerRays in probe_tracer.cpp

float Blocker(RayDesc ray, float width, uint key, uint cull)
{
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	q.TraceRayInline(Scene, cull, SunMask, ray);
	while (q.Proceed())
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
		{
			const uint mesh = q.CandidateInstanceID() + q.CandidateGeometryIndex();
			// glass and other see-through things cast none; the shadow maps do without them as well
			if ((MeshTextures[mesh] & BLENDED) == 0u &&
			    StopsRay(mesh, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), width,
			             LoadTriangle(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex()), key))
				q.CommitNonOpaqueTriangleHit();
		}
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? max(q.CommittedRayT(), 0.01) : 0.0;
}

// The first metres of a ray, see Trace. A back counts from this far in front of the surface's own triangles on.
#define RELIEF 0.05 // def_virtualh of the installed shaders: a wall is drawn up to so far off its triangles
float NearBlocker(RayDesc ray, float width, uint key)
{
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_NON_OPAQUE> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, SunMask, ray);
	while (q.Proceed())
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
		{
			const uint mesh = q.CandidateInstanceID() + q.CandidateGeometryIndex();
			const uint2 tri = LoadTriangle(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex());
			if (!q.CandidateTriangleFrontFace() && q.CandidateTriangleRayT() * abs(dot(q.CandidateObjectRayDirection(), UnpackNormal(tri.y))) < RELIEF)
				continue;
			if ((MeshTextures[mesh] & BLENDED) == 0u &&
			    (((tri.x >> 24) & 127u) == 127u || StopsRay(mesh, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), width, tri, key)))
				q.CommitNonOpaqueTriangleHit();
		}
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? max(q.CommittedRayT(), 0.01) : 0.0;
}

bool MovingStops(uint model, uint geometry, uint primitive, float2 bary, float width)
{
	const uint4 mesh = Models[NonUniformResourceIndex(model)].Load4(geometry * 16u);
	const uint3 at = mesh.y + MovingIndices(model, mesh.x + primitive * 6u) * VERTEX_BYTES;
	const float3 a = asfloat(Models[NonUniformResourceIndex(model)].Load3(at.x));
	const float3 b = asfloat(Models[NonUniformResourceIndex(model)].Load3(at.y)) - a, c = asfloat(Models[NonUniformResourceIndex(model)].Load3(at.z)) - a;
	const float2 ta = UnpackUv(Models[NonUniformResourceIndex(model)].Load(at.x + 24u));
	const float2 tb = UnpackUv(Models[NonUniformResourceIndex(model)].Load(at.y + 24u)) - ta;
	const float2 tc = UnpackUv(Models[NonUniformResourceIndex(model)].Load(at.z + 24u)) - ta;
	float4 color;
	return !SamplePicture(mesh.w, ta + tb * bary.x + tc * bary.y, sqrt(abs(tb.x * tc.y - tb.y * tc.x) / max(length(cross(b, c)), 1e-9)), width, color) || color.a >= 0.5;
}

float MovingBlocker(RayDesc ray, float width, uint mask, uint cull)
{
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	q.TraceRayInline(Moving, cull, mask, ray);
	while (q.Proceed())
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
		    MovingStops(q.CandidateInstanceContributionToHitGroupIndex(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), width))
			q.CommitNonOpaqueTriangleHit();
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? max(q.CommittedRayT(), 0.01) : 0.0;
}

#ifdef LAMP
bool Reached(float3 at, float3 n, bool plant)
{
	const float3 way = Lamp - at;
	const float dist = length(way);
	return dist < LampRange && dot(way, LampDirection) < -LampCone * dist && (plant || dot(way, n) > -0.2 * dist);
}
#define FAR(most) min(most, reach)
#define LONG(most) (reach - LampNear)
#define FOUND(d) max(d / max(reach - d, 0.1), 0.001)
#else
#define FAR(most) most
#define LONG(most) most
#define FOUND(d) d
#endif

float Trace(uint2 id, float4 p, float3 n, bool held, bool plant, float close)
{
	const float3 seen = SunRay(id) * p.z;
	const float width = length(seen) * 2.0 * Tangent.y / float(Size.y); // of a pixel there
	const uint key = (id.x * 0x9E3779B1u) ^ (id.y * 0x85EBCA77u);
	RayDesc ray;
	const float3 from = seen + (plant ? 0.0 : n * (0.02 + p.z * 0.0012));
	ray.Origin = InvView[3].xyz + mul(from, (float3x3)InvView);
#ifdef LAMP
	const float reach = max(length(Lamp - from) - 0.1, 0.01); // what carries the lamp does not shade it
	ray.Direction = mul(normalize(Lamp - from), (float3x3)InvView);
#else
	ray.Direction = ToSun;
#endif
	// Close by, only what faces the ray counts: the ground is drawn below its triangles (parallax, up to 16 cm), decals lie above it,
	// and a person is traced with fewer triangles than drawn. Plants sway and the scene's do not, so what is close to a leaf may
	// be the leaf itself. Before a wall the backs count too, a little way off: many rails and pipes have no side towards it.
	// The long part first: where it ends in something, the short one has nothing to add.
	ray.TMin = close;
	ray.TMax = LONG(1000.0);
	float d = 0.0;
	[branch] if (ray.TMax > ray.TMin)
		d = Blocker(ray, width, key, RAY_FLAG_NONE);
	if (d > 0.0)
		return FOUND(d);
	if (!plant)
	{
		ray.TMin = 0.01;
		ray.TMax = FAR(close);
		[branch] if (close < 0.5)
			d = NearBlocker(ray, width, key);
		else
			d = Blocker(ray, width, key, RAY_FLAG_CULL_BACK_FACING_TRIANGLES);
		if (d > 0.0)
			return FOUND(d);
	}
#ifdef LAMP
	[branch] if (LampNear > 0.0)
	{
		ray.TMin = max(reach - LampNear, close);
		ray.TMax = reach;
		[branch] if (ray.TMax > ray.TMin)
			d = Blocker(ray, width, key, RAY_FLAG_CULL_FRONT_FACING_TRIANGLES);
		if (d > 0.0)
			return FOUND(d);
	}
#endif
	if (MovingCount == 0u)
		return 0.0;
	// the gun and the hands are where the player's own head and chest are
	const uint mask = held ? MovingMask & ~PLAYER : MovingMask;
	ray.TMin = 0.12;
	ray.TMax = LONG(300.0);
	[branch] if (ray.TMax > ray.TMin)
		d = MovingBlocker(ray, width, mask, RAY_FLAG_NONE);
	if (d > 0.0)
		return FOUND(d);
#ifdef LAMP
	[branch] if (LampNear > 0.0)
	{
		ray.TMin = max(reach - LampNear, 0.12);
		ray.TMax = reach;
		[branch] if (ray.TMax > ray.TMin)
			d = MovingBlocker(ray, width, mask, RAY_FLAG_CULL_FRONT_FACING_TRIANGLES);
		if (d > 0.0)
			return FOUND(d);
	}
#endif
	ray.TMin = 0.005;
	ray.TMax = FAR(0.12);
	d = MovingBlocker(ray, width, mask, RAY_FLAG_CULL_BACK_FACING_TRIANGLES);
	return d > 0.0 ? FOUND(d) : 0.0;
}

[RootSignature(SUN_TRACE_RS)]
[numthreads(8, 8, 1)]
void main(uint2 at : SV_DispatchThreadID, uint2 group : SV_GroupID, uint2 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	if (index < 2u)
		g_distance[index] = g_dark[index] = g_traced[index] = 0u;
	GroupMemoryBarrierWithGroupSync();

	const uint2 id = uint2(at.x * 2u + ((at.y ^ Second) & 1u), at.y);
	const bool inside = all(id < Size);
	float d = -1.0;
	float4 p = inside ? PositionAt(id) : 0.0;
	const bool held = p.z < 0.0;
	p.z = abs(p.z);
	if (p.z > 0.01)
	{
		const uint packed = asuint(p.w);
		const uint material = ((packed >> 21) & 15u) + (packed >> 31) * 16u; // gbuf_unpack_mtl
		const bool plant = material == 27u || material == 28u; // MAT_FLORA_SENTINEL
		const float close = plant ? 0.35 : material >= 30u ? 1.0 : 0.25; // from 30 on it is the ground, MAT_TERRAIN_SENTINEL
		const float3 n = SunNormal(p.xy);
#ifdef LAMP
		if ((!held || HeldToo != 0u) && Reached(SunRay(id) * p.z, n, plant))
#else
		if (plant || dot(n, ToSunView) > -0.2)
#endif
		{
			bool ask = true;
			if (Second != 0u && all(id > 0u) && all(id + 1u < Size))
			{
				const float2 left = Unpack(Distance[id - uint2(1, 0)]), right = Unpack(Distance[id + uint2(1, 0)]);
				const float2 above = Unpack(Distance[id - uint2(0, 1)]), below = Unpack(Distance[id + uint2(0, 1)]);
				const float4 around = float4(left.x, right.x, above.x, below.x);
				if (all(around == 0.0) || all(around > 0.0))
				{
					if (all(abs(2.0 * p.z - float2(left.y + right.y, above.y + below.y)) < 0.01 + p.z * 0.006))
					{
						d = dot(around, 0.25);
						ask = false;
					}
				}
			}
			if (ask)
				d = Trace(id, p, n, held, plant, close);
		}
	}
	if (inside)
		Distance[id] = Pack(d, p.z);
	if (Second == 0u)
		return;

	// the group covers two tiles; this pixel and the one next to it from the first pass
	const uint tile = local.x >> 2;
	const uint2 other = uint2(id.x ^ 1u, id.y);
	const float both[2] = {d, all(other < Size) ? Unpack(Distance[other]).x : -1.0};
	for (uint i = 0; i < 2; ++i)
		if (both[i] >= 0.0)
		{
			InterlockedAdd(g_traced[tile], 1u);
			if (both[i] > 0.0)
			{
				InterlockedAdd(g_dark[tile], 1u);
				InterlockedAdd(g_distance[tile], uint(min(both[i], 200.0) * PARTS));
			}
		}
	GroupMemoryBarrierWithGroupSync();
	if (index < 2u)
		Tiles[uint2(group.x * 2u + index, group.y)] = float4(g_distance[index] / PARTS, g_dark[index], g_traced[index], 0.0) / 64.0;
}
