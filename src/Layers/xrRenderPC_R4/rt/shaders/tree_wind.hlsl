// Ray tracing: moves the trees of the level scene the way the game's vertex shaders draw them (screenspace_wind.h of
// Screen Space Shaders 24, ssfx_wind_tree_trunk and ssfx_wind_tree_branches), so their shadows and mirror images follow.
// Compiled ahead of time by compile.py into tree_wind_cs.h.
//   Pass 0: every tree leans, by a sheared transform. A real trunk bends with the square of the height; the shear stays close.
//   Pass 1: one near tree, vertex by vertex, leaves too. Its structure is built again from that.
//   Pass 2: the near trees' instances get that structure and stand straight, for the bend is in the vertices.
#define TREE_RS "RootFlags(0), RootConstants(num32BitConstants=3, b0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), SRV(t3), SRV(t4), UAV(u0), UAV(u1)"

cbuffer Which : register(b0)
{
	uint Pass;
	uint Count;
	uint Index; // pass 1: of the tree
};
cbuffer Wind : register(b1) // TreeWind in probe_tracer.cpp
{
	float2 Direction;
	float Speed;
	float SqrtSpeed;
	float3 Anim;
	float BranchSpeed;
	float TrunkSpeed;
	float Bend;
};
struct Placed // D3D12_RAYTRACING_INSTANCE_DESC
{
	float4 Row[3];
	uint2 Bits;
	uint2 Structure;
};
struct Lean
{
	uint Instance;
	float A, B; // the shear moves height H as far as the trunk's bend moves A + B H
};
struct Tree // SwayTree in probe_tracer.cpp
{
	float4 Row[3];     // model to world
	float4 Back[3];    // world to model, directions only
	uint First, To;    // its first vertex here and in Posed
	uint Instance;
	uint Branches;     // 1 = leaves, 0 = a trunk
	uint2 Structure;
	float Share;       // 1 = bent as it is drawn, 0 = as pass 0 has it: nothing jumps where the near trees end
	float A, B;
	float3 Pad;
};
StructuredBuffer<Placed> Rest : register(t0);
StructuredBuffer<Lean> Leans : register(t1);
StructuredBuffer<float4> Vertices : register(t2); // w = how loose the leaf is: 1 - v
StructuredBuffer<Tree> Trees : register(t3);
StructuredBuffer<uint> Waves : register(t4); // fx\wind_wave, 256 x 256
RWStructuredBuffer<Placed> Instances : register(u0);
RWByteAddressBuffer Posed : register(u1);

float3 Wave(uint2 p)
{
	const uint c = Waves[(p.y & 255u) * 256u + (p.x & 255u)];
	return float3(c & 255u, (c >> 8) & 255u, (c >> 16) & 255u) / 255.0;
}
float3 SampleWave(float2 uv)
{
	const float2 at = frac(uv) * 256.0 - 0.5;
	const float2 f = frac(at);
	const uint2 p = uint2(int2(floor(at)));
	return lerp(lerp(Wave(p), Wave(p + uint2(1, 0)), f.x), lerp(Wave(p + uint2(0, 1)), Wave(p + 1), f.x), f.y);
}

// x: how far the trunk is off at height 1, y: the gust
float2 Trunk(float base)
{
	const float phase = base + Anim.z * TrunkSpeed;
	const float wave = (cos(phase) * sin(phase * 5.0) + 0.5) * Bend;
	const float speed = saturate(SqrtSpeed * 1.5);
	return float2(speed * speed * 0.006 * wave, saturate((wave + 1.0) * 0.5));
}

[RootSignature(TREE_RS)]
[numthreads(64, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
	if (id >= Count)
		return;
	if (Pass == 0)
	{
		const Lean l = Leans[id];
		Placed p = Rest[l.Instance];
		const float2 off = Direction * Trunk(p.Row[1].w).x;
		// height above the root = row 1 without its w
		const float4 height = float4(p.Row[1].xyz * l.B, l.A);
		p.Row[0] += height * off.x;
		p.Row[2] += height * off.y;
		Instances[l.Instance] = p;
		return;
	}
	if (Pass == 2)
	{
		const Tree t = Trees[id];
		Placed p = Rest[t.Instance];
		p.Structure = t.Structure;
		Instances[t.Instance] = p;
		return;
	}
	const Tree t = Trees[Index];
	const float4 v = Vertices[t.First + id];
	const float4 at = float4(v.xyz, 1.0);
	const float3 pos = float3(dot(t.Row[0], at), dot(t.Row[1], at), dot(t.Row[2], at));
	const float base = t.Row[1].w, height = pos.y - base;
	const float2 trunk = Trunk(base);
	float3 off = 0.0;
	if (t.Branches)
	{
		const float2 move = -Anim.xy * BranchSpeed;
		const float3 flow = SampleWave((pos.xz + move) * 0.02), fine = SampleWave((pos.xz + move * 0.2) * 0.1);
		off = float3(flow.x, fine.y, flow.y) * 2.0 - 1.0;
		off.xz *= trunk.y * clamp(height * 0.1, 1.0, 2.5);
		off.xz += fine.z * Direction;
		off.y *= saturate(height * 0.1);
		off *= v.w * Speed;
	}
	off.xz += Direction * (trunk.x * height * height * saturate(1.0 - height * 0.005));
	const float2 lean = Direction * (trunk.x * (t.A + t.B * height));
	off = lerp(float3(lean.x, 0.0, lean.y), off, t.Share);
	Posed.Store3((t.To + id) * 12, asuint(v.xyz + float3(dot(t.Back[0].xyz, off), dot(t.Back[1].xyz, off), dot(t.Back[2].xyz, off))));
}
