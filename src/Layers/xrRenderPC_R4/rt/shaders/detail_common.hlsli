// Detailed room light (docs/rt_detail/PLAN.md): the view, shared by detail_trace.hlsl and detail_blur.hlsl.
// Every second pixel of the picture each way gets a ray: pixel p of the half picture stands for pixel 2p of the whole one.
cbuffer Detail : register(b1)
{
	row_major float4x4 InvView;    // view to world, row vectors
	row_major float4x4 OldInvView; // of the picture before
	float2 Tangent; // half the view's width and height at depth 1
	float2 OldTangent;
	float2 Jitter;  // in pixels of the whole picture
	float2 OldJitter;
	uint2 Size;     // of the whole picture
	uint2 HalfSize;
	uint Frame;
	uint HasOld;
	uint MovingCount;
};

// what the game keeps for each pixel: xy normal, z depth (below zero for hands and gun, held_mark.hlsl), w material
Texture2D<float4> Position : register(t7);

float3 DetailRay(float2 half_, float2 tangent, float2 jitter) // to the surface seen there, per metre of depth
{
	return float3(((half_ * 2.0 + 0.5 - jitter) / float2(Size) * float2(2.0, -2.0) + float2(-1.0, 1.0)) * tangent, 1.0);
}

float3 DetailNormal(float2 packed) // seen from the eye
{
	const float k = dot(packed, packed);
	return float3(2.0 * packed, k - 1.0) / (1.0 + k);
}
