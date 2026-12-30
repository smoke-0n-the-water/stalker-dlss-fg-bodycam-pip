// Probe Light: finds what the player's flashlight shines on, one ray for each point.
// Compiled ahead of time by compile.py into torch_points_cs.h.
#include "torch_common.hlsli"

[RootSignature(TORCH_RS)]
[numthreads(POINTS, 1, 1)]
void main(uint i : SV_DispatchThreadID)
{
	TorchPoint o = (TorchPoint)0;
	const float2 aim = (i & 1u) ? TorchAim[i / 2u].zw : TorchAim[i / 2u].xy;
	RayDesc ray;
	ray.Origin = TorchPosition.xyz;
	ray.Direction = normalize(TorchForward.xyz + (TorchRight.xyz * aim.x + TorchUp.xyz * aim.y) * TorchForward.w);
	ray.TMin = 0.0;
	ray.TMax = rsqrt(TorchPosition.w);
	RayQuery<RAY_FLAG_NONE> q;
	q.TraceRayInline(Scene, RAY_FLAG_NONE, LIGHT_RAYS, ray);
	TRACE_CUTOUTS(q, i * 0x9E3779B1u) // the same leaves every frame, so that a still beam gives still light
	if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && !q.CommittedTriangleFrontFace() &&
	    (LoadTriangle(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex()).x >> 31) == 0u)
	{
		// The light hangs behind the player's eyes, so with their back to a wall it is inside it. Its shadow map does not
		// see that wall from behind either.
		ray.TMin = max(q.CommittedRayT() * 0.9999 - 0.005, 0.0);
		q.TraceRayInline(Scene, RAY_FLAG_CULL_BACK_FACING_TRIANGLES, LIGHT_RAYS, ray);
		TRACE_CUTOUTS(q, i * 0x9E3779B1u)
	}
	if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
	{
		const float t = q.CommittedRayT();
		const uint2 tri = LoadTriangle(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex());
		float3 n = HitNormal(tri, (float3x3)q.CommittedWorldToObject3x4());
		if (dot(n, ray.Direction) > 0.0)
			n = -n;
		// the falloff of plight_local_att_d in lmodel.h; what a point sends back grows with the patch it stands for
		const float r2 = t * t * TorchPosition.w;
		const float window = 1.0 - r2 * r2;
		o.Position = float4(ray.Origin + ray.Direction * t + n * 0.02, max(t * t * TorchRight.w, 0.09));
		o.Normal = float4(n, 0.0);
		o.Light.rgb = BounceAlbedo(tri).rgb * TorchColor.rgb * (window * window / (1.0 + 4.0 * r2) * t * t * TorchColor.w);
		o.Light.w = dot(o.Light.rgb, float3(0.2126, 0.7152, 0.0722));
	}
	Points[i] = o;
}
