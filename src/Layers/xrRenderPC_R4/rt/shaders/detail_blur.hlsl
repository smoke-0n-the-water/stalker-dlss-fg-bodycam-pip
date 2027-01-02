// Detailed room light: takes the rest of the grain out of detail_trace.hlsl, in two passes: neighbours, then pixels three apart. Only pixels of the
// same surface mix, and where many frames are known only those that are about as open: corners stay sharp.
// Compiled ahead of time by compile.py into detail_blur_cs.h.
#include "detail_common.hlsli"
#include "probe_common.hlsli"

#define DETAIL_BLUR_RS \
	"RootFlags(0), CBV(b1), RootConstants(num32BitConstants=1, b2), DescriptorTable(SRV(t0, numDescriptors=3)), DescriptorTable(UAV(u0, numDescriptors=2))"

cbuffer Pass : register(b2)
{
	uint Step;
};

Texture2D<float4> InLight : register(t0);
Texture2D<float> InAo : register(t1);
Texture2D<float4> Geo : register(t2);
RWTexture2D<float4> Light : register(u0);
RWTexture2D<float> Ao : register(u1);

[RootSignature(DETAIL_BLUR_RS)]
[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
	if (any(id >= HalfSize))
		return;
	float4 light = InLight.Load(int3(id, 0));
	float ao = InAo.Load(int3(id, 0));
	const float4 g = Geo.Load(int3(id, 0));
	if (g.w > 0.5)
	{
		const float3 n = ProbeOctDecode(g.xy), nView = mul((float3x3)InvView, n);
		// DetailRay(q) is affine in q, so dot(nView, DetailRay(q)) reduces to one scalar mad per tap.
		const float3 rayCenter = DetailRay(id, Tangent, Jitter);
		const float nDotP = dot(nView, rayCenter) * g.z;
		const float2 rayStep = (float2(2.0, -2.0) / float2(Size)) * Tangent;
		const float2 nDotStep = float2(nView.x * rayStep.x, nView.y * rayStep.y);
		const float nDotOrigin = dot(nView, DetailRay(float2(0.0, 0.0), Tangent, Jitter));
		const float invPlane = 1.0 / (0.02 + g.z * 0.004);
		const float open = light.a, same = 1.0 / (0.06 + 0.8 / g.w); // few frames: let more in
		float weight = 1.0;
		for (int y = -2; y <= 2; ++y)
			for (int x = -2; x <= 2; ++x)
			{
				const int2 q = int2(id) + int2(x, y) * int(Step);
				if ((x == 0 && y == 0) || any(q < 0) || any(q >= int2(HalfSize)))
					continue;
				const float4 h = Geo.Load(int3(q, 0));
				if (h.w < 0.5)
					continue;
				// Reject perpendicular/backfacing neighbours before loading InLight/InAo or computing exp2.
				const float turn = saturate(dot(n, ProbeOctDecode(h.xy)));
				if (turn <= 0.0)
					continue;
				const float4 l = InLight.Load(int3(q, 0));
				const float off = abs((nDotOrigin + dot(float2(q), nDotStep)) * h.z - nDotP) * invPlane;
				const float turn2 = turn * turn;
				const float w = exp2(-0.4 * float(x * x + y * y) - off * off - abs(l.a - open) * same) * (turn2 * turn2) * min(h.w / g.w, 1.0);
				light += l * w;
				ao += InAo.Load(int3(q, 0)) * w;
				weight += w;
			}
		light /= weight;
		ao /= weight;
	}
	Light[id] = light;
	Ao[id] = ao;
}
