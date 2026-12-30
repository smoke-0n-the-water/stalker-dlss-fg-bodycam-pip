// Probe Light: the player's flashlight, shared by torch_points.hlsl and torch_probes.hlsl.
#include "probe_scene.hlsli"

#define TORCH_RS \
	"RootFlags(0), CBV(b0), CBV(b1), SRV(t0), SRV(t1), SRV(t2), UAV(u0), " \
	"DescriptorTable(SRV(t4)), DescriptorTable(SRV(t7), UAV(u1))"
#define POINTS 64

cbuffer Torch : register(b1) // ProbeTracer::Torch
{
	float4 TorchPosition; // w = 1 / range squared
	float4 TorchColor;    // linear; w = power of one point at 1 m
	float4 TorchForward;  // w = half the cone's width at 1 m
	float4 TorchRight;    // w = size of a point's patch: radius squared at 1 m
	float4 TorchUp;       // w = how much of the previous result to keep
	float4 TorchAim[POINTS / 2]; // two points each, -1 to 1 across the light's texture
};

struct TorchPoint // a lit spot
{
	float4 Position; // w = radius squared of the patch it stands for
	float4 Normal;
	float4 Light;    // w = brightness, 0 = nothing hit
};
RWStructuredBuffer<TorchPoint> Points : register(u0);
