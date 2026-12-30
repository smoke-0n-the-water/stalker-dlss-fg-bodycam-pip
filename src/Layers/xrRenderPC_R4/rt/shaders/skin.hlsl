// RT Reflections: puts the vertices of one person, mutant or object where they are now, in world space.
// Compiled ahead of time by compile.py into skin_cs.h.
#define SKIN_RS "RootFlags(0), RootConstants(num32BitConstants=2, b0), SRV(t0), SRV(t1), UAV(u0)"

cbuffer C : register(b0)
{
	uint Count;
	uint First; // byte offset of the vertices in the model
};
ByteAddressBuffer Model : register(t0); // vertices as ProbeTracer::BodyVertex
struct Bone { float4 row[3]; };
StructuredBuffer<Bone> Bones : register(t1);
RWByteAddressBuffer Posed : register(u0);

[RootSignature(SKIN_RS)]
[numthreads(64, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
	if (id >= Count)
		return;
	const uint at = First + id * 28;
	const float4 p = float4(asfloat(Model.Load3(at)), 1.0);
	const uint3 v = Model.Load3(at + 12);
	const uint4 bone = uint4(v.x & 0xFFFFu, v.x >> 16, v.y & 0xFFFFu, v.y >> 16);
	const float3 w = float3(v.z & 255u, (v.z >> 8) & 255u, (v.z >> 16) & 255u) / 255.0;
	const float4 weight = float4(w, 1.0 - w.x - w.y - w.z);
	float3 to = 0.0;
	for (uint i = 0; i < 4; ++i)
		if (abs(weight[i]) > 0.001)
		{
			const Bone b = Bones[bone[i]];
			to += float3(dot(b.row[0], p), dot(b.row[1], p), dot(b.row[2], p)) * weight[i];
		}
	Posed.Store3(id * 12, asuint(to));
}
