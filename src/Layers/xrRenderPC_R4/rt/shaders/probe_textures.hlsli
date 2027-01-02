// The small copies of the game's textures and what they say about a hit, shared by reflect_trace.hlsl and sun_trace.hlsl.
StructuredBuffer<uint4> Details : register(t8);   // per triangle, ProbeTracer::Detail: xyz texture coordinates of the corners, w texture lengths per metre
StructuredBuffer<uint> MeshTextures : register(t9); // of each mesh; NO_TEXTURE = flat colours; BLENDED = its alpha is transparency, not holes
Texture2D<float4> Textures[4096] : register(t0, space1); // small copies of the game's textures
StructuredBuffer<uint> PictureOf : register(t10); // where in Textures a texture is now; NOT_LOADED = not there (yet)
SamplerState Repeat : register(s1);
#define NO_TEXTURE 0x7FFFFFFFu
#define BLENDED 0x80000000u
#define NOT_LOADED 0xFFFFFFFFu

float2 UnpackUv(uint p)
{
	return f16tof32(uint2(p & 0xFFFFu, p >> 16));
}

bool SamplePicture(uint texture, float2 uv, float uvPerMetre, float width, out float4 color)
{
	color = 0.0;
	if (texture == NO_TEXTURE)
		return false;
	const uint packed = PictureOf[texture];
	if (packed == NOT_LOADED)
		return false;
	const uint at = packed & 0xFFFFu;
	const float maxDim = float(packed >> 16);
	color = Textures[NonUniformResourceIndex(at)].SampleLevel(Repeat, uv, log2(max(width * uvPerMetre * maxDim, 1.0)));
	return true;
}

// false = the triangle has no texture. width: of the ray's footprint there, in metres.
bool SampleTexture(uint mesh, uint primitive, float2 bary, float width, out float4 color)
{
	const uint texture = MeshTextures[mesh] & NO_TEXTURE;
	const uint4 d = Details[FirstTriangle[mesh] + primitive];
	const float2 uv = UnpackUv(d.x) * (1.0 - bary.x - bary.y) + UnpackUv(d.y) * bary.x + UnpackUv(d.z) * bary.y;
	return SamplePicture(texture, uv, asfloat(d.w), width, color);
}

// Fences, signs and glass: the texture itself says where a ray goes through.
bool StopsRay(uint mesh, uint primitive, float2 bary, float width, uint2 tri, uint ray)
{
	float4 color;
	if ((MeshTextures[mesh] & BLENDED) != 0u || !SampleTexture(mesh, primitive, bary, width, color))
		return Blocks(tri, ray, primitive);
	return color.a >= 0.5;
}

// Same as StopsRay, loading the triangle record only on the fallback path (no texture or blended).
bool StopsRayLazy(uint inst, uint geom, uint primitive, float2 bary, float width, uint ray)
{
	const uint mesh = inst + geom;
	float4 color;
	if ((MeshTextures[mesh] & BLENDED) != 0u || !SampleTexture(mesh, primitive, bary, width, color))
		return Blocks(LoadTriangle(inst, geom, primitive), ray, primitive);
	return color.a >= 0.5;
}

