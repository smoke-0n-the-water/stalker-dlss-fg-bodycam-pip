// Detailed room light: one short ray for each pixel of the half picture, into a chance direction around the surface's normal,
// mixed with what the frames before found at the same place.
// Light: rgb = light from things closer than REACH, a = share of the rays that met none: that much of the probes' light stays.
// Ao: how open the place is, for what shines. Geo: xy normal in the world, z depth, w frames mixed so far; 0 = nothing here.
// Compiled ahead of time by compile.py into detail_trace_cs.h.
#include "probe_scene.hlsli"
#include "detail_common.hlsli"

#define DETAIL_TRACE_RS \
	"RootFlags(0), CBV(b0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t3), SRV(t6), " \
	"DescriptorTable(SRV(t4, numDescriptors=2)), DescriptorTable(SRV(t7)), DescriptorTable(SRV(t8, numDescriptors=3)), " \
	"DescriptorTable(UAV(u0, numDescriptors=3)), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

RaytracingAccelerationStructure Moving : register(t3);
Texture2D<float4> OldLight : register(t8);
Texture2D<float> OldAo : register(t9);
Texture2D<float4> OldGeo : register(t10);
RWTexture2D<float4> Light : register(u0);
RWTexture2D<float> Ao : register(u1);
RWTexture2D<float4> Geo : register(u2);

#define REACH 2.0  // metres
#define SHADE 0.8  // what is farther away does not darken what shines
#define FAR 100.0  // no rays from there on
#define FRAMES 32.0

float Noise(float2 p) // interleaved gradient noise: neighbours get directions far apart
{
	return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float3 ShadeMoving(float3 hit, float3 dir) // people and things: dark cloth, in the light of the probes
{
	if (!HasPrevious)
		return 0.0;
	float coverage, range;
	const float4 p = ProbeSample(PrevLight, PrevDist, Linear, PrevGrid[0], PrevGrid[1], hit, -dir, -dir,
	                             (PrevGrid[0].xyz + float3(ProbeCount(0u)) * 0.5 - 0.5) * PrevGrid[0].w, 1.0, coverage, range);
	return 0.12 * (p.rgb + SkyColor.rgb * p.a) * coverage;
}

[RootSignature(DETAIL_TRACE_RS)]
[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
	if (any(id >= HalfSize))
		return;
	const float4 p = Position.Load(int3(id * 2u, 0));
	if (p.z <= 0.01) // sky, hands and gun
	{
		Light[id] = float4(0.0, 0.0, 0.0, 1.0);
		Ao[id] = 1.0;
		Geo[id] = 0.0;
		return;
	}
	const uint material = ((asuint(p.w) >> 21) & 15u) + (asuint(p.w) >> 31) * 16u; // gbuf_unpack_mtl
	const bool plant = material == 27u || material == 28u; // MAT_FLORA_SENTINEL
	const float close = plant ? 0.35 : material >= 30u ? 1.0 : 0.25; // from 30 on it is the ground, MAT_TERRAIN_SENTINEL
	const float3 n = normalize(mul(DetailNormal(p.xy), (float3x3)InvView));
	const float3 seen = mul(DetailRay(id, Tangent, Jitter) * p.z, (float3x3)InvView);
	const float3 surface = InvView[3].xyz + seen;

	float4 light = float4(0.0, 0.0, 0.0, 1.0);
	float ao = 1.0;
	if (p.z < FAR)
	{
		const float2 u = frac(float2(Noise(id), Noise(float2(id.yx) + 47.0)) + float(Frame) * float2(0.7548776662, 0.5698402910));
		float s, c;
		sincos(u.y * 6.2831853, s, c);
		const float up = 1.0 - 2.0 * u.x;
		RayDesc ray;
		ray.Origin = surface + (plant ? 0.0 : n * (0.02 + p.z * 0.0012));
		ray.Direction = normalize(n * 1.001 + float3(sqrt(saturate(1.0 - up * up)) * float2(c, s), up).xzy); // more of them upright
		const uint key = (id.x * 0x9E3779B1u) ^ (id.y * 0x85EBCA77u) ^ (Frame * 0xC2B2AE3Du);

		// As for the sun: close by, only what faces the ray counts, because the ground is drawn below its triangles, up to 16 cm.
		// Leaves sway and may be what is close to a leaf.
		float t = REACH;
		bool hit = false;
		uint2 tri = 0;
		float3x3 toObject = 0;
		RayQuery<RAY_FLAG_NONE> q;
		[loop] for (uint part = plant ? 1u : 0u; part < 2u && !hit; ++part)
		{
			ray.TMin = part ? close : 0.01;
			ray.TMax = part ? REACH : close;
			q.TraceRayInline(Scene, part ? RAY_FLAG_NONE : RAY_FLAG_CULL_BACK_FACING_TRIANGLES, LIGHT_RAYS, ray);
			TRACE_CUTOUTS(q, key)
			if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			{
				hit = true;
				t = q.CommittedRayT();
				tri = LoadTriangle(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex());
				toObject = (float3x3)q.CommittedWorldToObject3x4();
			}
		}
		bool moving = false;
		if (MovingCount != 0u)
		{
			ray.TMin = plant ? 0.1 : 0.01;
			ray.TMax = t;
			RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> m; // a person is traced with fewer triangles than drawn
			m.TraceRayInline(Moving, RAY_FLAG_NONE, 0xFF, ray);
			m.Proceed();
			if (m.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			{
				moving = true;
				t = m.CommittedRayT();
			}
		}
		if (hit || moving)
		{
			const float3 at = ray.Origin + ray.Direction * t;
			const float4 albedo = moving ? 0.0 : BounceAlbedo(tri);
			const float3 back = moving ? ShadeMoving(at, ray.Direction)
			                           : ShadeHit(at, ray.Direction, HitNormal(tri, toObject), albedo.rgb, key, 0.0, 0.03, 0.0, albedo.a);
			const float fade = smoothstep(FAR, FAR * 0.7, p.z);
			light = lerp(light, float4(min(max(back, 0.0), 100.0), 0.0), fade);
			ao = lerp(1.0, saturate(t / SHADE), fade);
		}
	}

	// the same place in the picture before
	float count = 1.0;
	if (HasOld != 0u)
	{
		const float3 old = mul((float3x3)OldInvView, surface - OldInvView[3].xyz); // its inverse is its transpose
		if (old.z > 0.01)
		{
			const float2 at = (((old.xy / old.z / OldTangent) * float2(0.5, -0.5) + 0.5) * float2(Size) - 0.5 + OldJitter) * 0.5;
			const float2 low = floor(at), f = at - low;
			const float3 oldN = mul((float3x3)OldInvView, n);
			float4 sum = 0.0;
			float sumAo = 0.0, sumCount = 0.0, weight = 0.0;
			[unroll] for (uint i = 0; i < 4; ++i)
			{
				const float2 o = float2(i & 1u, i >> 1u);
				const int2 tap = int2(low + o);
				if (any(tap < 0) || any(tap >= int2(HalfSize)))
					continue;
				const float4 g = OldGeo.Load(int3(tap, 0));
				if (g.w < 0.5 || dot(ProbeOctDecode(g.xy), n) < 0.5 ||
				    abs(dot(DetailRay(tap, OldTangent, OldJitter) * g.z - old, oldN)) > 0.03 + old.z * 0.006)
					continue;
				const float2 b = lerp(1.0 - f, f, o);
				const float w = b.x * b.y + 1e-4;
				sum += OldLight.Load(int3(tap, 0)) * w;
				sumAo += OldAo.Load(int3(tap, 0)) * w;
				sumCount += g.w * w;
				weight += w;
			}
			if (weight > 0.05)
			{
				count = min(sumCount / weight + 1.0, FRAMES);
				light = lerp(sum / weight, light, 1.0 / count);
				ao = lerp(sumAo / weight, ao, 1.0 / count);
			}
		}
	}
	Light[id] = light;
	Ao[id] = ao;
	Geo[id] = float4(ProbeOctEncode(n), p.z, count);
}
