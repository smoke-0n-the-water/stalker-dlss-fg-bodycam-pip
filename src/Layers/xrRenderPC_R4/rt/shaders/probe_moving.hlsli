// The models of people, mutants and objects, shared by reflect_trace.hlsl and sun_trace.hlsl.
RaytracingAccelerationStructure Moving : register(t3); // an instance's ID is its Posed, its hit group its Models
ByteAddressBuffer Models[128] : register(t0, space2); // a uint4 per mesh (byte offsets of indices, vertices, posed vertices; texture), then those
#define VERTEX_BYTES 28u

uint3 MovingIndices(uint model, uint at)
{
	const uint2 w = Models[NonUniformResourceIndex(model)].Load2(at & ~3u);
	return (at & 2u) != 0u ? uint3(w.x >> 16, w.y & 0xFFFFu, w.y >> 16) : uint3(w.x & 0xFFFFu, w.x >> 16, w.y & 0xFFFFu);
}
