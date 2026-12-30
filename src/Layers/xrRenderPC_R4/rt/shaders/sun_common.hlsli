// Ray traced sun shadows: the view, shared by sun_trace.hlsl and sun_blur.hlsl.
cbuffer Sun : register(b1)
{
	row_major float4x4 InvView; // view to world, row vectors
	float2 Tangent; // half the view's width and height at depth 1
	uint2 Size;  // of the shadow picture: the view's, with LAMP half of it
	float3 ToSun;   // world
	float Spread;   // half the sun's width at distance 1
	float3 ToSunView; // the same direction seen from the eye
	uint SunMask;   // which things a ray meets, ProbeTracer::kSunRays
	float2 Jitter;  // of this frame's picture, in pixels
	uint MovingCount; // people, mutants and objects in Moving
	uint MovingMask;  // which of them
	float3 Lamp;      // for sun_trace.hlsl with LAMP: where it is and shines, seen from the eye; Spread is half its width in metres
	float LampRange;
	float3 LampDirection;
	float LampCone;   // cosine of half its angle
	uint2 Full;       // the view's size in pixels
	uint2 Place;      // of this light in the finished picture, which holds four with LAMP
	uint HeldToo;     // with LAMP: it shades hands and gun as well
	float LampNear;   // with LAMP: what is closer to it than this many metres shades only with its front, as in the shadow maps: a lampshade lets the light out
};

// position and normal the game keeps for each pixel (gbuffer_stage.h of the installed shaders): xy normal, z depth, w material
Texture2D<float4> Position : register(t7); // the G-buffer's; z is below zero for hands and gun (held_mark.hlsl)

#ifdef LAMP
#define STEP 2 // one of four pixels, the upper left; patches.LAMP brings it back to full size
#else
#define STEP 1
#endif

float4 PositionAt(int2 pixel) { return Position.Load(int3(pixel * STEP, 0)); }

// What sun_trace.hlsl leaves for each pixel, in one read for sun_blur.hlsl: the distance (low half) and how deep the pixel lies.
uint Pack(float d, float z) { return f32tof16(d) | (f32tof16(z) << 16); }
float2 Unpack(uint v) { return float2(f16tof32(v), f16tof32(v >> 16)); }

float3 SunRay(float2 pixel) // to the surface seen there, per metre of depth
{
	return float3(((pixel * STEP + 0.5 - Jitter) / float2(Full) * float2(2.0, -2.0) + float2(-1.0, 1.0)) * Tangent, 1.0);
}

float3 SunNormal(float2 packed) // seen from the eye
{
	const float k = dot(packed, packed);
	return float3(2.0 * packed, k - 1.0) / (1.0 + k);
}
