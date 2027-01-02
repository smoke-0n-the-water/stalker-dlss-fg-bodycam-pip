// RT Reflections: one ray for every water and puddle pixel of the input picture, half the render resolution or less.
// Input (drawn by reflect_input.hlsl and reflect_water.hlsl): xy octahedral world normal, z view depth, w 1 water, 2 puddle,
// 3 shiny surface, 4 the held gun, 5 wet ground, 0 nothing.
// Output: rgb = linear colour of what the ray hit, a = distance to it; a = SKY where it left the level, 0 = not traced.
// Compiled ahead of time by compile.py into reflect_trace_cs.h.
// Shadows in the mirror: leaves and fences by their texture, lamps without chance. A new pick every frame is grain.
#define STEADY_LAMPS
bool StopsRay(uint mesh, uint primitive, float2 bary, float width, uint2 tri, uint ray);
#define TRACE_CUTOUTS(q, ray) \
	while (q.Proceed()) \
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && \
		    StopsRay(q.CandidateInstanceID() + q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), 0.03, \
		             LoadTriangle(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex()), ray)) \
			q.CommitNonOpaqueTriangleHit();
#include "probe_scene.hlsli"

#define REFLECT_RS \
	"RootFlags(0), CBV(b0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t6), SRV(t8), SRV(t9), SRV(t3), SRV(t10), UAV(u1), " \
	"DescriptorTable(SRV(t4, numDescriptors=2)), DescriptorTable(SRV(t7), UAV(u0)), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=4096, flags=DESCRIPTORS_VOLATILE), " \
	"SRV(t0, space=2, numDescriptors=128, flags=DESCRIPTORS_VOLATILE), SRV(t0, space=3, numDescriptors=128, flags=DESCRIPTORS_VOLATILE)), " \
	"StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer ReflectView : register(b1)
{
	row_major float4x4 InvView; // view to world, row vectors
	float2 Tangent;  // half the view's width and height at depth 1
	uint2 Size;
	uint Seed;       // changes with every trace
	uint MovingCount; // people, mutants and objects in Moving
	uint DoorMesh;    // the box that stands for a door in Scene
	uint Resting;     // too little of the world reflects: only count it. The held gun is traced all the same
	uint TreeMask;    // which trees the rays meet: with every leaf, or LIGHT_RAYS
	uint StreakCount; // tracer rounds in flight
	uint2 Unused;
	float4 StreakTail[8]; // in the world
	float4 StreakHead[8];
	float4 StreakPower[8]; // linear colour for each metre of the line
};

Texture2D<float4> Surface : register(t7);
ByteAddressBuffer Posed[128] : register(t0, space3);   // float3 per vertex, in world space
RWByteAddressBuffer Reflecting : register(u1); // number of pixels that reflect: water and puddles, then shiny surfaces, then the held gun, then wet ground
RWTexture2D<float4> Output : register(u0);

#include "probe_textures.hlsli"
#include "probe_moving.hlsli"

#define SKY 2000.0
#define SKIPS 5

struct MovingHit
{
	float t; // of the ray; the ray's end = nothing hit
	uint body, model, mesh, primitive;
	float2 bary;
};

// Colour and normal where a ray meets a moving thing. false = its texture is not there (yet).
bool SampleMoving(MovingHit h, float width, out float4 color, out float3 n)
{
	const uint4 mesh = Models[NonUniformResourceIndex(h.model)].Load4(h.mesh * 16u);
	const uint3 i = MovingIndices(h.model, mesh.x + h.primitive * 6u);
	const float3 a = asfloat(Posed[NonUniformResourceIndex(h.body)].Load3(mesh.z + i.x * 12u));
	const float3 b = asfloat(Posed[NonUniformResourceIndex(h.body)].Load3(mesh.z + i.y * 12u)) - a;
	const float3 c = asfloat(Posed[NonUniformResourceIndex(h.body)].Load3(mesh.z + i.z * 12u)) - a;
	n = cross(b, c);
	const float area = length(n);
	n /= max(area, 1e-12);
	const float2 ta = UnpackUv(Models[NonUniformResourceIndex(h.model)].Load(mesh.y + i.x * VERTEX_BYTES + 24u));
	const float2 tb = UnpackUv(Models[NonUniformResourceIndex(h.model)].Load(mesh.y + i.y * VERTEX_BYTES + 24u)) - ta;
	const float2 tc = UnpackUv(Models[NonUniformResourceIndex(h.model)].Load(mesh.y + i.z * VERTEX_BYTES + 24u)) - ta;
	const float perMetre = sqrt(abs(tb.x * tc.y - tb.y * tc.x) / max(area, 1e-9));
	return SamplePicture(mesh.w, ta + tb * h.bary.x + tc * h.bary.y, perMetre, width, color);
}

MovingHit TraceMoving(RayDesc ray, float before, float spread)
{
	MovingHit h = (MovingHit)0;
	h.t = ray.TMax;
	if (MovingCount == 0u)
		return h;
	RayQuery<RAY_FLAG_NONE> q;
	q.TraceRayInline(Moving, RAY_FLAG_NONE, 0xFF, ray);
	while (q.Proceed())
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
		{
			MovingHit c;
			c.t = q.CandidateTriangleRayT();
			c.body = q.CandidateInstanceID();
			c.model = q.CandidateInstanceContributionToHitGroupIndex();
			c.mesh = q.CandidateGeometryIndex();
			c.primitive = q.CandidatePrimitiveIndex();
			c.bary = q.CandidateTriangleBarycentrics();
			float4 color;
			float3 n;
			if (!SampleMoving(c, (before + c.t) * spread, color, n) || color.a >= 0.5)
				q.CommitNonOpaqueTriangleHit();
		}
	if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
	{
		h.t = q.CommittedRayT();
		h.body = q.CommittedInstanceID();
		h.model = q.CommittedInstanceContributionToHitGroupIndex();
		h.mesh = q.CommittedGeometryIndex();
		h.primitive = q.CommittedPrimitiveIndex();
		h.bary = q.CommittedTriangleBarycentrics();
	}
	return h;
}

float4 ShadeMoving(RayDesc ray, MovingHit h, float before, float spread, uint key)
{
	float4 color;
	float3 n;
	if (!SampleMoving(h, (before + h.t) * spread, color, n))
		color = 0.4;
	// a door stands inside the box that casts its shadow: start outside it
	const float3 light = ShadeHit(ray.Origin + ray.Direction * h.t, ray.Direction, n, min(pow(saturate(color.rgb), 2.2), 0.9), key, 0.6, 0.08);
	return float4(min(max(light, 0.0), 1000.0), max(h.t, 0.01));
}

// A glowing round in front of what the ray found is what the mirror shows.
float4 Streaked(RayDesc ray, float width, float spread, float4 seen)
{
	for (uint i = 0; i < StreakCount; ++i)
	{
		const float3 a = StreakTail[i].xyz - ray.Origin, along = StreakHead[i].xyz - StreakTail[i].xyz;
		const float len = max(length(along), 1e-3);
		const float3 t = along / len;
		const float dt = dot(ray.Direction, t), da = dot(ray.Direction, a), ta = dot(t, a);
		const float s = clamp((dt * da - ta) / max(1.0 - dt * dt, 1e-4), 0.0, len);
		const float z = dot(a + t * s, ray.Direction);
		if (z > 0.05 && z < seen.a && length(a + t * s - ray.Direction * z) < 0.03 + (width + z) * spread)
			seen = float4(min(StreakPower[i].rgb * 10.0, 1000.0), z);
	}
	return seen;
}

[RootSignature(REFLECT_RS)]
[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
	if (any(id >= Size))
		return;
	const float4 surface = Surface.Load(int3(id, 0));
	const uint wet = WaveActiveCountBits(surface.w >= 0.5 && surface.w < 2.5);
	const uint shiny = WaveActiveCountBits(surface.w >= 2.5 && surface.w < 3.5);
	const bool gun = surface.w >= 3.5 && surface.w < 4.5;
	const uint ground = WaveActiveCountBits(surface.w >= 4.5);
	const uint held = WaveActiveCountBits(gun);
	if (WaveIsFirstLane())
	{
		uint old;
		if (wet != 0u)
			Reflecting.InterlockedAdd(0, wet, old);
		if (shiny != 0u)
			Reflecting.InterlockedAdd(4, shiny, old);
		if (held != 0u)
			Reflecting.InterlockedAdd(8, held, old);
		if (ground != 0u)
			Reflecting.InterlockedAdd(12, ground, old);
	}
	if (surface.w < 0.5 || (Resting != 0u && !gun))
	{
		Output[id] = 0.0;
		return;
	}
	const float2 ndc = (float2(id) + 0.5) / float2(Size) * float2(2.0, -2.0) + float2(-1.0, 1.0);
	const float3 toSurface = mul(float3(ndc * Tangent, 1.0) * surface.z, (float3x3)InvView);
	const float3 n = ProbeOctDecode(surface.xy);
	const uint key = (id.x * 0x9E3779B1u) ^ (id.y * 0x85EBCA77u) ^ Seed;

	RayDesc ray;
	// the gun can reach into a wall, the eye can not
	ray.Origin = InvView[3].xyz + (gun ? 0.0 : toSurface + n * (0.03 + surface.z * 0.001));
	ray.Direction = reflect(normalize(toSurface), n);
	ray.TMin = 0.0;
	ray.TMax = 1000.0;

	float spread = 2.0 * Tangent.y / float(Size.y); // width of a pixel at distance 1
	if (gun)
	{
		// round metal squeezes much of the world into a pixel: textures as coarse as the rays next to it are far apart
		const float4 x = Surface.Load(int3(id.x ^ 1u, id.y, 0)), y = Surface.Load(int3(id.x, id.y ^ 1u, 0));
		const float dx = abs(x.w - 4.0) < 0.5 ? length(ProbeOctDecode(x.xy) - n) : 0.0, dy = abs(y.w - 4.0) < 0.5 ? length(ProbeOctDecode(y.xy) - n) : 0.0;
		spread = max(spread, min(max(dx, dy) * 2.0, 0.03));
	}
	const float before = length(toSurface);

	// Trace the static scene first so the dynamic Moving TLAS trace can be clamped to the static hit
	// distance, letting BVH hardware skip every character/object behind the nearest wall.
	// The ground is drawn a little below its triangles (parallax) and decals lie above it, so a ray can start under
	// them. It goes on through whatever it meets from behind, unless that is seen from both sides, like a leaf.
	// Most walls are two triangles in the same place, one for each side, and the ray may find either: before it goes on it
	// looks right there for the one that faces it. Else walls have holes, in triangles and in specks.
	bool twin = false;
	float past = 0.0;
	bool sceneHit = false;
	bool sceneResolved = false;
	float sceneT = 1000.0;
	float firstBackLimit = 1000.0;
	bool hadBack = false;
	uint hitInst = 0u, hitGeom = 0u, hitPrim = 0u, hitContrib = 0u;
	float2 hitBary = 0.0;
	float3x4 hitW2O = (float3x4)0;
	uint2 hitTri = 0u;
	for (uint i = 0; i < SKIPS * 2; ++i)
	{
		RayQuery<RAY_FLAG_NONE> q;
		q.TraceRayInline(Scene, twin ? RAY_FLAG_CULL_BACK_FACING_TRIANGLES : RAY_FLAG_NONE, TreeMask, ray);
		while (q.Proceed())
			if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
			{
				if (StopsRayLazy(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(),
				                 q.CandidateTriangleBarycentrics(), (before + q.CandidateTriangleRayT()) * spread, key))
					q.CommitNonOpaqueTriangleHit();
			}
		const bool hit = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
		const float t = q.CommittedRayT();
		if (twin && !hit)
		{
			twin = false;
			ray.TMin = past;
			ray.TMax = 1000.0;
			continue;
		}
		if (!hit)
		{
			sceneResolved = true;
			break;
		}
		const uint inst = q.CommittedInstanceID();
		const uint geom = q.CommittedGeometryIndex();
		const uint prim = q.CommittedPrimitiveIndex();
		const uint2 tri = LoadTriangle(inst, geom, prim);
		if (q.CommittedTriangleFrontFace() || (tri.x >> 31) != 0u)
		{
			sceneHit = true;
			sceneResolved = true;
			sceneT = t;
			hitInst = inst;
			hitGeom = geom;
			hitPrim = prim;
			hitContrib = q.CommittedInstanceContributionToHitGroupIndex();
			hitBary = q.CommittedTriangleBarycentrics();
			hitW2O = q.CommittedWorldToObject3x4();
			hitTri = tri;
			break;
		}
		if (!hadBack)
		{
			firstBackLimit = t + (inst == DoorMesh ? 0.25 : 0.0);
			hadBack = true;
		}
		const float slack = 0.002 + t * 1e-4;
		twin = true;
		past = t + slack;
		ray.TMin = max(t - slack, ray.TMin);
		ray.TMax = past;
	}

	// Not for the gun: its rays start inside the player's own head, and people alone would have to be made ready for it.
	if (!gun)
	{
		// a real door wins over its box, which can be a little thicker
		const float movingLimit = sceneResolved ? (sceneHit ? sceneT + (hitInst == DoorMesh ? 0.25 : 0.0) : 1000.0) : firstBackLimit;
		RayDesc movingRay;
		movingRay.Origin = ray.Origin;
		movingRay.Direction = ray.Direction;
		movingRay.TMin = 0.0;
		movingRay.TMax = movingLimit;
		const MovingHit moving = TraceMoving(movingRay, before, spread);
		if (moving.t < movingLimit)
		{
			Output[id] = Streaked(movingRay, before, spread, ShadeMoving(movingRay, moving, before, spread, key));
			return;
		}
	}

	if (!sceneResolved)
	{
		Output[id] = 0.0; // only backs: inside something, the installed reflection stays
		return;
	}
	if (!sceneHit)
	{
		Output[id] = Streaked(ray, before, spread, float4(0.0, 0.0, 0.0, SKY));
		return;
	}
	const bool leaf = hitContrib == 1u && ((hitTri.x >> 24) & 127u) < 127u;
	float3 albedo = FlatAlbedo(hitTri);
	float4 color;
	if (SampleTexture(hitInst + hitGeom, hitPrim, hitBary, (before + sceneT) * spread, color))
	{
		// with TreeMask LIGHT_RAYS a tree keeps some of its leaves here as whole triangles: no texture between the leaves
		const float solid = (hitTri.x >> 31) != 0u && !leaf ? smoothstep(0.2, 0.6, color.a) : 1.0;
		albedo = lerp(albedo, min(pow(saturate(color.rgb), 2.2), 0.9), solid);
	}
	const float3 light = ShadeHit(ray.Origin + ray.Direction * sceneT, ray.Direction, HitNormal(hitTri, (float3x3)hitW2O), albedo, key, 0.6, 0.03, leaf ? 0.5 : 0.0);
	Output[id] = Streaked(ray, before, spread, float4(min(max(light, 0.0), 1000.0), max(sceneT, 0.01)));
}
