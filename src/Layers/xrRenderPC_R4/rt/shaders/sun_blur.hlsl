// Ray traced sun shadows: softens the edges of sun_trace.hlsl along one axis, then along the other. How far depends on how far away
// the thing is that casts the shadow, as with the real sun. Only pixels of the same surface mix.
// With WIDE it is what comes before: for each tile, the sum over the tiles around it.
// Compiled ahead of time by compile.py into sun_blur_cs.h, lamp_blur_cs.h and sun_wide_cs.h.
#include "sun_common.hlsli"

#define SUN_BLUR_RS \
	"RootFlags(0), CBV(b1), RootConstants(num32BitConstants=1, b2), DescriptorTable(SRV(t0, numDescriptors=3)), DescriptorTable(SRV(t7)), " \
	"DescriptorTable(UAV(u0)), StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer Pass : register(b2)
{
	uint Vertical;
};

Texture2D<uint> Distance : register(t0);
Texture2D<float4> Tiles : register(t1); // with WIDE of sun_trace.hlsl, else what WIDE made of it
Texture2D<float> Before : register(t2); // the first pass, for the second
SamplerState Linear : register(s0);
#ifdef WIDE
RWTexture2D<float4> Output : register(u0);

[RootSignature(SUN_BLUR_RS)]
[numthreads(8, 8, 1)]
void main(int2 id : SV_DispatchThreadID)
{
	int2 tiles;
	Tiles.GetDimensions(tiles.x, tiles.y);
	if (any(id >= tiles))
		return;
	float4 around = 0.0;
	for (int y = -3; y <= 3; y += 2)
		for (int x = -3; x <= 3; x += 2)
			around += Tiles.Load(int3(clamp(id + int2(x, y), 0, tiles - 1), 0));
	Output[id] = around;
}
#else
RWTexture2D<unorm float> Output : register(u0);

#define REACH 32.0 // of its pixels, 4 tiles
#ifdef LAMP
#define SIDE 8
#define LEAST 0.05 // at half the size many edges are narrower than a pixel; left hard on one side only, they would move
#else
#define SIDE 16    // most samples to each side
#define LEAST 0.5
#endif

float Seen(int2 at, float d)
{
	return Vertical ? Before.Load(int3(at, 0)) : (d > 0.0 ? 0.0 : 1.0);
}

[RootSignature(SUN_BLUR_RS)]
[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
	if (any(id >= Size))
		return;
	const float own = Unpack(Distance.Load(int3(id, 0))).x;
	const uint2 to = id + (Vertical ? Place : 0u);
	if (own < 0.0)
	{
		const float z = PositionAt(id).z;
#ifdef LAMP
		// Hands and gun that this light does not shade take none, as before
		const bool none = abs(z) <= 0.01 || (HeldToo == 0u && z < 0.0);
#else
		const bool none = abs(z) <= 0.01;
#endif
		if (none) // the sky
		{
			Output[to] = 1.0;
			return;
		}
		// Skin can be lit from behind. Where there was no ray, use the traced neighbours.
	}
	float2 tiles;
	Tiles.GetDimensions(tiles.x, tiles.y);
	const float3 around = Tiles.SampleLevel(Linear, (float2(id) + 0.5) / 8.0 / tiles, 0.0).xyz;
	if (around.y <= 1e-6 || around.y >= around.z - 1e-6) // no edge near
	{
		Output[to] = around.y <= 1e-6 ? 1.0 : 0.0;
		return;
	}

	float4 p = PositionAt(id);
	p.z = abs(p.z);
	const float3 n = SunNormal(p.xy), here = SunRay(id), P = here * p.z;
	const int2 axis = Vertical ? int2(0, 1) : int2(1, 0);
	// metres from this pixel to the next one along the surface
	const float3 next = SunRay(float2(id) + axis);
	const float along = dot(n, next), plane = dot(n, P);
	const float straight = length(next * p.z - P);
	const float metres = along < -0.05 ? clamp(length(next * (plane / along) - P), straight, straight * 20.0) : straight;
	const float radius = min((own > 0.0 ? own : around.x / around.y) * Spread / metres, REACH);
	if (own >= 0.0 && radius < LEAST)
	{
		Output[to] = Seen(id, own);
		return;
	}
	// a pixel further along is at here * z + turn * (off * z): how far off the surface it lies and how far away
	const float3 turn = next - here;
	const float offHere = dot(n, here), offTurn = dot(n, turn), hh = dot(here, here), ht = 2.0 * dot(here, turn), tt = dot(turn, turn);
	const int side = clamp(int(ceil(radius)), 1, SIDE);
	const float step = (own < 0.0 ? max(radius, 1.0) : radius) / side;
	float weight = own < 0.0 && !Vertical ? 0.0 : 1.0;
	float sum = Seen(id, own) * weight;
	for (int i = -side; i <= side; ++i)
	{
#ifdef LAMP
		const int off = sign(i) * max(int(round(abs(i) * step)), 1); // the next pixel at least, counting the less the narrower the edge
#else
		const int off = int(round(i * step));
#endif
		const int2 q = int2(id) + axis * off;
		if (i == 0 || any(q < 0) || any(q >= int2(Size)))
			continue;
		const float2 found = Unpack(Distance.Load(int3(q, 0)));
		const float d = found.x;
		if (d < 0.0)
			continue;
		const float deeper = found.y - p.z, aside = found.y * off;
		if (abs(deeper * offHere + aside * offTurn) > 0.02 + p.z * 0.003 + 0.35 * sqrt(max(deeper * deeper * hh + deeper * aside * ht + aside * aside * tt, 0.0)))
			continue;
#ifdef LAMP
		const float reach = own < 0.0 ? max(radius, 1.0) : radius;
		const float away = off / (reach + 1.0), share = (1.0 - away * away) * min(reach, 1.0);
#else
		const float away = i / (side + 1.0), share = 1.0 - away * away;
#endif
		sum += Seen(q, d) * share;
		weight += share;
	}
	Output[to] = weight > 0.0 ? sum / weight : 1.0 - saturate(around.y / around.z);
}
#endif
