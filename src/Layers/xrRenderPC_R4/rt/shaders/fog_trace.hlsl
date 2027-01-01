// Light beams and haze: one thread per column of the grid, from the eye outwards.
// Every frame every other cell gets new light: shadow rays to the sun and to the two lamps that count most there, and every
// second time the Probe Light around it, which changes slowly. The others keep what
// the last grid had at the same place in the world; air that has just come into view gets light in every cell. The same walk adds up what the eye sees.
#define FOG_RS \
	"RootFlags(0), CBV(b0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t6), " \
	"DescriptorTable(SRV(t4, numDescriptors=2)), DescriptorTable(SRV(t7, numDescriptors=3)), DescriptorTable(UAV(u0, numDescriptors=6)), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

#define STEADY_LAMPS // LampSeen
#define LEAF_RAYS 0x02 // meet trees with every leaf, kMirrorRays in probe_tracer.cpp
#include "probe_scene.hlsli"
#include "fog_common.hlsli"

cbuffer Fog : register(b1) // FogConstants in probe_tracer.cpp
{
	float4 FogEye;     // w: density
	float4 FogRight;   // times the half width of the grid at depth 1
	float4 FogUp;      // times the half height
	float4 FogForward;
	float4 OldEye;     // of the last grid; w: 0 = there is none
	float4 OldRight;   // divided by the half width
	float4 OldUp;
	float4 OldForward;
	uint FogFrame;
	float LampBeams;   // strength of the lamps' beams, 0 = off
	uint LightSmoke;   // 1 = OutSmoke is there
	uint FogPad;
	Lamp Torch;        // the player's flashlight; its colour is 0 when off
};

Texture2D<float4> OldLight : register(t7); // rgb light from all around, a: share of the sun
Texture2D<float> OldClosed : register(t8); // 1 = no sky above, 0 = open country
Texture2D<float3> OldLamps : register(t9); // light from the lamps
RWTexture2D<float4> OutSeen : register(u0); // rgb haze in front of the cell's end, a: how much of what is behind comes through
RWTexture2D<float4> NewLight : register(u1);
RWTexture2D<float> NewClosed : register(u2);
RWTexture2D<float3> NewLamps : register(u3);
// For the weather's fog, averages from the eye to the cell's end: how much of the way has no sky above, and the light around
// there times that. a is negative, -1 - a, behind the wall the column met: other columns know better.
RWTexture2D<float4> OutRoom : register(u4);
RWTexture2D<float3> OutSmoke : register(u5); // r_rt_particles: all the light a puff of smoke in the cell gets, as a white wall there would

static const float kKeep = 0.85, kKeepAir = 0.7; // the second is asked for half as often
static const float kDustInside = 0.035, kDustOpen = 0.0003; // light scattered per metre: a room is dusty, open air is clear. At 0.0012 a blue sky went grey
static const float kSunGain = 2.0;
static const float kSmokeSun = 0.6, kSmokeLamps = 3.0; // a puff is lit from one side; LampAir falls to a third of a wall's light two metres from the lamp
static const float kLampDust = 0.008, kTorchDust = 0.004; // the same everywhere: a fire in the open has its glow too

struct Air
{
	float4 light;
	float3 lamps;
	float closed;
};

uint Hash(uint v)
{
	v = (v ^ (v >> 16)) * 0x45D9F3Bu;
	v = (v ^ (v >> 16)) * 0x45D9F3Bu;
	return v ^ (v >> 16);
}

// Light from all around at a place in the air, and how much sky is above it.
float4 AirGrid(uint grid, float3 P, out float weight)
{
	const float spacing = PrevGrid[grid].w;
	const int3 first = int3(PrevGrid[grid].xyz);
	const float3 g = P / spacing;
	const int3 base = int3(floor(g));
	const float3 f = g - float3(base);
	float4 value[8];
	float share[8];
	uint i;
	[loop] for (i = 0; i < 8; ++i)
	{
		value[i] = 0.0;
		share[i] = 0.0;
		const int3 o = int3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u);
		const int3 cell = base + o;
		if (any(cell < first) || any(cell >= first + ProbeCount(grid)))
			continue;
		const uint2 tile = ProbeTile(cell, grid);
		const float4 up = PrevLight.SampleLevel(Linear, ProbeUv(tile, float3(0.0, 1.0, 0.0)), 0.0);
		if (up.a < 0.0)
			continue;
		const float4 down = PrevLight.SampleLevel(Linear, ProbeUv(tile, float3(0.0, -1.0, 0.0)), 0.0);
		const float3 t = lerp(1.0 - f, f, float3(o));
		float w = t.x * t.y * t.z + 1e-4;
		// a probe behind a wall does not count, as in ProbeSampleGrid
		const float3 from = P - float3(cell) * spacing;
		const float d = length(from);
		const float2 m = PrevDist.SampleLevel(Linear, ProbeUv(tile, from / max(d, 1e-4)), 0.0);
		if (d > m.x)
		{
			const float variance = max(abs(m.y - m.x * m.x), 1e-4 * spacing * spacing);
			const float x = d - m.x;
			const float seen = variance / (variance + x * x);
			w *= seen * seen * seen;
			if (w < 0.05)
				w *= w * w * 400.0; // crush what is left of hidden probes
		}
		value[i] = float4((up.rgb + down.rgb) * 0.5 + SkyColor.rgb * ((up.a + max(down.a, 0.0)) * 0.5), up.a);
		share[i] = w;
	}

	// The distances are blurry: at the corner of a roof a probe outside seems to see the room. So one that is much brighter
	// than the others has to prove it with a ray.
	float4 sum = 0.0;
	[loop] for (uint tries = 0; tries < 8u; ++tries)
	{
		sum = 0.0;
		weight = 0.0;
		uint bright = 0u;
		float most = 0.0;
		for (i = 0; i < 8; ++i)
		{
			sum += value[i] * share[i];
			weight += share[i];
		}
		for (i = 0; i < 8; ++i)
		{
			const float l = share[i] > 0.002 * weight ? dot(value[i].rgb, 1.0) : 0.0;
			if (l > most)
			{
				most = l;
				bright = i;
			}
		}
		const float others = weight - share[bright];
		if (tries == 7u || most * weight < 1e-3 * weight || others < 1e-3 ||
		    most * others < 2.0 * dot(sum.rgb - value[bright].rgb * share[bright], 1.0))
			break;
		RayDesc ray;
		ray.Origin = P;
		ray.Direction = float3(base + int3(bright & 1u, (bright >> 1u) & 1u, (bright >> 2u) & 1u)) * spacing - P;
		ray.TMin = 0.0;
		ray.TMax = 1.0;
		RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> q;
		q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
		q.Proceed();
		if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
			break;
		share[bright] = 0.0;
	}
	sum = weight > 1e-9 ? sum / weight : 0.0;
	weight = saturate(weight * 20.0);
	return sum;
}

Air AirAt(float3 P)
{
	const float3 eye = (PrevGrid[0].xyz + float3(ProbeCount(0u)) * 0.5 - 0.5) * PrevGrid[0].w;
	const float near = ProbeGridFade(0u, PrevGrid[0].w, P, eye), far = ProbeGridFade(1u, PrevGrid[1].w, P, eye);
	float4 sum = 0.0;
	float covered = 0.0, w;
	[branch] if (near > 0.0)
	{
		const float4 v = AirGrid(0u, P, w);
		covered = near * w;
		sum = v * covered;
	}
	[branch] if (covered < 0.999 && far > 0.0)
	{
		const float4 v = AirGrid(1u, P, w);
		w *= (1.0 - covered) * far;
		sum += v * w;
		covered += w;
	}
	// beyond the probes: open country. Within their reach but seen by none: dark, and clear, as nobody knows
	const float beyond = 1.0 - max(near, far);
	if (covered > 1e-4)
		sum /= covered;
	else
		sum = float4(0.0, 0.0, 0.0, 1.0);
	sum = lerp(sum, float4(SkyColor.rgb * 0.5, 1.0), beyond);
	Air a;
	a.light = float4(max(sum.rgb, 0.0), 0.0);
	a.lamps = 0.0;
	a.closed = 1.0 - smoothstep(0.1, 0.6, sum.a);
	return a;
}

// What a lamp sends through the air at P, without its shadow: the falloff of LampLight, brighter close to the lamp.
float LampAir(Lamp lamp, float3 P)
{
	const float3 d = lamp.Position.xyz - P;
	const float rsqr = max(dot(d, d), 0.0025), r2 = rsqr * lamp.Position.w;
	if (r2 >= 1.0)
		return 0.0;
	const float window = 1.0 - r2 * r2;
	float w = window * window / (1.0 + 4.0 * r2) * (0.12 + 1.9 / (1.0 + 1.5 * rsqr));
	if (lamp.Direction.w > -1.0)
		w *= smoothstep(lamp.Direction.w, lerp(lamp.Direction.w, 1.0, 0.25), -dot(lamp.Direction.xyz, d) * rsqrt(rsqr));
	return w;
}

// All lamps at P. As in LampLight for mirrors nothing is left to chance: the two that count most get a shadow ray each,
// the rest are taken to be as visible as those two together.
float3 LampsAt(float3 P, uint key)
{
	float2 most = 0.0;
	uint2 which = 0;
	float3 sum = 0.0;
	for (uint i = 0; i < LampCount; ++i)
	{
		const float w = LampAir(Lamps[i], P), l = w * Lamps[i].Color.w;
		sum += Lamps[i].Color.rgb * w;
		if (l > most.x)
		{
			most = float2(l, most.x);
			which = uint2(i, which.x);
		}
		else if (l > most.y)
		{
			most.y = l;
			which.y = i;
		}
	}
	if (most.x < 0.004)
		return 0.0;
	const float3 a = Lamps[which.x].Color.rgb * (most.x / Lamps[which.x].Color.w);
	const float3 b = most.y > 0.0 ? Lamps[which.y].Color.rgb * (most.y / Lamps[which.y].Color.w) : 0.0;
	const float seenA = LampSeen(which.x, P, key), seenB = most.y > most.x * 0.05 ? LampSeen(which.y, P, key + 1u) : seenA;
	return (a * seenA + b * seenB + max(sum - a - b, 0.0) * ((most.x * seenA + most.y * seenB) / (most.x + most.y))) * smoothstep(0.004, 0.012, most.x);
}

float SunAt(float3 P, uint key)
{
	if (SunDir.w <= 0.0)
		return 0.0;
	RayDesc ray;
	ray.Origin = P;
	ray.Direction = SunDir.xyz;
	ray.TMin = 0.0;
	ray.TMax = 400.0;
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
	TRACE_CUTOUTS(q, key)
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

// What the last grid had at P. false = P was outside its view.
bool Old(float3 P, out Air a)
{
	a.light = 0.0;
	a.lamps = 0.0;
	a.closed = 0.0;
	if (OldEye.w <= 0.0)
		return false;
	const float3 d = P - OldEye.xyz;
	const float depth = dot(d, OldForward.xyz);
	const float2 ndc = float2(dot(d, OldRight.xyz), -dot(d, OldUp.xyz)) / max(depth, 1e-3);
	const float cell = FogCell(depth) - 0.5;
	if (depth <= 0.0 || any(abs(ndc) > 1.0) || cell > float(kFogCells))
		return false;
	const float c = clamp(cell, 0.0, float(kFogCells) - 1.0);
	const uint c0 = uint(c), c1 = min(c0 + 1u, kFogCells - 1u);
	const float2 texel = (ndc * 0.5 + 0.5) * kFogSize, uv0 = FogUv(c0, texel), uv1 = FogUv(c1, texel);
	a.light = lerp(OldLight.SampleLevel(Linear, uv0, 0.0), OldLight.SampleLevel(Linear, uv1, 0.0), frac(c));
	a.closed = lerp(OldClosed.SampleLevel(Linear, uv0, 0.0), OldClosed.SampleLevel(Linear, uv1, 0.0), frac(c));
	if (LampBeams > 0.0 || LightSmoke)
		a.lamps = lerp(OldLamps.SampleLevel(Linear, uv0, 0.0), OldLamps.SampleLevel(Linear, uv1, 0.0), frac(c));
	return true;
}

[RootSignature(FOG_RS)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(kFogSize)))
		return;
	// a different place inside the cell every time, evenly spread
	const uint column = Hash(id.x + id.y * 160u + 1u), turn = FogFrame >> 1;
	Air old;
	const float2 ndc = (float2(id.xy) + 0.5) / kFogSize * 2.0 - 1.0;
	const float3 centre = FogForward.xyz + FogRight.xyz * ndc.x - FogUp.xyz * ndc.y; // one metre deep, not long
	const bool arrived = !Old(FogEye.xyz + centre * FogDepth(33.5), old); // nothing to smooth it with yet: no chance here
	const float3 jitter = arrived ? 0.5 : frac(float3(column & 1023u, (column >> 10) & 1023u, (column >> 20) & 1023u) / 1024.0 + float(turn & 1023u) * float3(0.8191725, 0.6710436, 0.5497005));
	const float2 moved = (float2(id.xy) + jitter.xy) / kFogSize * 2.0 - 1.0;
	const float3 aim = FogForward.xyz + FogRight.xyz * moved.x - FogUp.xyz * moved.y;
	const uint key = Hash(column ^ turn);

	// Air behind a wall is not seen: it needs no light, and must not lend any to the air in front. Leaves, fences and glass are
	// no wall: LIGHT_RAYS meet a crown as a few solid ones, and a column stopped by one took the air under the tree
	// for all the air as far as the hill behind it, which made blocks in the fog seen through the crown. So these
	// rays take the trees with every leaf, where only trunks and branches are solid.
	float wall = kFogFar;
	{
		RayDesc ray;
		ray.Origin = FogEye.xyz;
		ray.Direction = aim;
		ray.TMin = 0.0;
		ray.TMax = kFogFar;
		RayQuery<RAY_FLAG_CULL_NON_OPAQUE> q;
		q.TraceRayInline(Scene, RAY_FLAG_NONE, LEAF_RAYS, ray);
		q.Proceed();
		if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			wall = q.CommittedRayT();
	}

	const float toSun = dot(normalize(centre), SunDir.xyz);
	const float3 sun = SunColor.rgb * (kSunGain * 0.25 * (0.5 + 0.375 / pow(1.25 - toSun, 1.5))); // half of it goes on forwards
	const uint pick = (id.x + id.y + FogFrame) & 1u;
	// The sun's share of a cell shows in the haze, which needs dust, or in the light of the smoke. Without both a sun ray changes no pixel.
	const bool sunShown = FogEye.w > 0.0 || LightSmoke;

	Air last;
	last.light = 0.0;
	last.lamps = 0.0;
	last.closed = 0.0;
	float3 haze = 0.0;
	float through = 1.0;
	float4 room = 0.0;
	for (uint pair = 0u; pair < kFogCells; pair += 2u)
	{
		Air air[2];
		bool light[2];
		uint k;
		for (k = 0u; k < 2u; ++k)
		{
			const bool known = Old(FogEye.xyz + centre * FogDepth(float(pair + k) + 0.5), air[k]);
			light[k] = !known;
			if (FogDepth(float(pair + k)) >= wall) // what is stored behind it must not shine through once the eye moves
			{
				// The dust and the lamps of the last air must not go on to the horizon: the dusty air under a tree would draw a
				// white edge on the sky beside the leaves.
				const float near = exp((wall - FogDepth(float(pair + k))) * 0.7);
				air[k].light = known ? lerp(last.light, air[k].light, 0.98) : last.light;
				air[k].closed = known ? lerp(last.closed * near, air[k].closed, 0.98) : last.closed * near;
				air[k].lamps = known ? lerp(last.lamps * near, air[k].lamps, 0.98) : last.lamps * near;
				light[k] = false;
			}
			else
				last = air[k]; // the last air that can be seen
		}
		// all columns trace at the same point of the loop: the graphics card runs them side by side
		[branch] if (FogDepth(float(pair + pick)) < wall)
		{
			const float a = pair + pick ? FogDepth(float(pair + pick)) : 0.0;
			const float3 P = FogEye.xyz + aim * min(lerp(a, FogDepth(float(pair + pick) + 1.0), jitter.z), max(wall * 0.98 - 0.03, a));
			const float keep = light[pick] ? 0.0 : kKeep;
			[branch] if (light[pick] || (((pair >> 1) + turn) & 1u) == 0u)
			{
				const Air fresh = AirAt(P);
				const float keepAir = light[pick] ? 0.0 : kKeepAir;
				air[pick].light.rgb = lerp(fresh.light.rgb, air[pick].light.rgb, keepAir);
				air[pick].closed = lerp(fresh.closed, air[pick].closed, keepAir);
			}
			[branch] if (sunShown)
				air[pick].light.a = lerp(SunAt(P, key + pair), air[pick].light.a, keep);
			[branch] if (LampBeams > 0.0 || LightSmoke)
				air[pick].lamps = lerp(LampsAt(P, key + pair), air[pick].lamps, keep);
		}
		const uint other = 1u - pick;
		[branch] if (light[other])
		{
			const float a = pair + other ? FogDepth(float(pair + other)) : 0.0;
			const float3 P = FogEye.xyz + aim * min(lerp(a, FogDepth(float(pair + other) + 1.0), jitter.z), max(wall * 0.98 - 0.03, a));
			air[other] = AirAt(P);
			[branch] if (sunShown)
				air[other].light.a = SunAt(P, key + pair + 1u);
			[branch] if (LampBeams > 0.0 || LightSmoke)
				air[other].lamps = LampsAt(P, key + pair + 1u);
		}
		if (FogDepth(float(pair + pick)) < wall && (pick || FogDepth(float(pair) + 1.0) >= wall))
			last = air[pick];
		for (k = 0u; k < 2u; ++k)
		{
			const uint cell = pair + k;
			const uint2 texel = FogTile(cell) + id.xy;
			air[k].light = min(max(air[k].light, 0.0), 1000.0); // max also drops a NaN
			air[k].closed = saturate(air[k].closed);
			air[k].lamps = min(max(air[k].lamps, 0.0), 1000.0);
			NewLight[texel] = air[k].light;
			NewLamps[texel] = air[k].lamps;
			NewClosed[texel] = air[k].closed;
			[branch] if (LightSmoke)
				OutSmoke[texel] = air[k].light.rgb + SunColor.rgb * (kSmokeSun * air[k].light.a) + air[k].lamps * kSmokeLamps;

			const float deep = FogDepth(float(cell) + 1.0) - (cell ? FogDepth(float(cell)) : 0.0);
			const float pass = exp(-FogEye.w * lerp(kDustOpen, kDustInside, air[k].closed) * deep * length(centre));
			haze += through * (1.0 - pass) * (air[k].light.rgb + sun * air[k].light.a);
			// The flashlight moves with the hand: no memory, or its beam would trail behind. It needs no shadow ray either,
			// what the eye can see it reaches from right beside the eye.
			const float3 middle = FogEye.xyz + centre * (FogDepth(float(cell) + 1.0) - deep * 0.5);
			const float3 lamps = air[k].lamps * (LampBeams * kLampDust) + Torch.Color.rgb * (LampAir(Torch, middle) * kTorchDust * smoothstep(0.0, 2.0, distance(middle, Torch.Position.xyz)));
			haze += through * lamps * (deep * length(centre));
			through *= pass;
			OutSeen[texel] = float4(haze, through);

			const float end = FogDepth(float(cell) + 1.0);
			const bool hidden = end - deep >= wall;
			const float closed = saturate(hidden ? last.closed : air[k].closed);
			room += float4(min(max(hidden ? last.light.rgb : air[k].light.rgb, 0.0), 1000.0) * closed, closed) * deep;
			const float4 mean = room / end;
			OutRoom[texel] = float4(mean.rgb, hidden ? -1.0 - mean.a : mean.a);
		}
	}
}
