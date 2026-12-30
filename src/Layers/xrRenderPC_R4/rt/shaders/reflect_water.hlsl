// RT Reflections: the visible water surface, drawn with the installed water_regular vertex shader. It is a flat mirror
// here, as in the installed water reflection; the waves bend the finished picture later.
#include "common.h"
#include "probe_common.hlsli"

uniform float4 reflect_input; // x render pixels per pixel of this picture

struct vf
{
	float2 tbase : TEXCOORD0;
	float4 tnorm0 : TEXCOORD1;
	float3 position_w : TEXCOORD2;
	float3 M1 : TEXCOORD3;
	float3 M2 : TEXCOORD4;
	float3 M3 : TEXCOORD5;
	float3 v2point_w : TEXCOORD6;
	float4 tctexgen : TEXCOORD7;
	float4 c0 : COLOR0;
	float fog : FOG;
	float4 hpos : SV_Position;
};

float4 main(vf I) : SV_Target0
{
	const float scene = s_position.Load(int3(I.hpos.xy * reflect_input.x, 0)).z;
	if (I.tctexgen.z < 0.05 || (scene > 0.01 && scene < I.tctexgen.z - 0.05))
		discard; // behind something
	const float3 N = normalize(float3(I.M1.z, I.M2.z, I.M3.z));
	return float4(ProbeOctEncode(N), I.tctexgen.z, 1.0);
}
