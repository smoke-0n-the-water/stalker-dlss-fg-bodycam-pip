// Probe Light: grid layout and probe lookup shared by the trace (D3D12, cs_6_5) and the resolve (D3D11, ps_5_0).
//
// Two grids, 24 x 12 x 24 probes near and 36 x 12 x 36 far, move with the camera in whole cells. A probe sits at cell * spacing and always
// lives in tile (cell mod grid size), so moving the grid only rewrites the probes that enter it. Each probe is an
// octahedral 6x6 texel tile with a 1 texel border.
// Light atlas: rgb = average incoming bounced light (cosine weighted), a = share of the hemisphere that sees sky,
//   a = -1 marks a probe that is not usable (not traced yet, or inside a wall).
// Distance atlas: r = mean distance to the walls, g = mean squared distance.

#define LIGHT_RAYS 0x01 // meet trees as few whole triangles, ProbeTracer::kLightRays

static const float2 kProbeAtlas = float2(3456.0, 480.0); // near grid in the first 24 rows of tiles, far grid below

int3 ProbeCount(uint grid)
{
	return grid == 0u ? int3(24, 12, 24) : int3(36, 12, 36);
}

float2 ProbeSign(float2 v)
{
	return float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

float2 ProbeOctEncode(float3 d)
{
	d /= abs(d.x) + abs(d.y) + abs(d.z);
	return d.y >= 0.0 ? d.xz : (1.0 - abs(d.zx)) * ProbeSign(d.xz);
}

float3 ProbeOctDecode(float2 e)
{
	float3 d = float3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
	if (d.y < 0.0)
		d.xz = (1.0 - abs(d.zx)) * ProbeSign(d.xz);
	return normalize(d);
}

int3 ProbeWrap(int3 cell, uint grid)
{
	const int3 n = ProbeCount(grid);
	return (cell % n + n) % n;
}

uint2 ProbeTile(int3 cell, uint grid)
{
	const int3 w = ProbeWrap(cell, grid);
	return uint2((w.x + w.y * ProbeCount(grid).x) * 8, (w.z + int(grid) * 24) * 8);
}

float2 ProbeUv(uint2 tile, float3 dir)
{
	return (float2(tile) + 1.0 + (ProbeOctEncode(dir) * 0.5 + 0.5) * 6.0) / kProbeAtlas;
}

// Light at P with normal N from one grid; V points from P to the viewer. weight: how far to trust it, 0 = no usable probe.
float4 ProbeSampleGrid(Texture2D<float4> light, Texture2D<float2> dist, SamplerState smp, uint grid, float4 gridInfo,
                       float3 P, float3 N, float3 V, out float weight)
{
	const float spacing = gridInfo.w;
	const int3 first = int3(gridInfo.xyz);
	const float3 biased = P + (N * 0.18 + V * 0.12) * spacing;
	const float3 g = biased / spacing;
	const int3 base = int3(floor(g));
	const float3 f = g - float3(base);

	float4 sum = 0.0;
	float open = 0.0; // share of the probes around P that see it
	float usable = 0.0; // share of them that are not inside a wall or underground
	weight = 0.0;
	[loop] for (uint i = 0; i < 8; ++i)
	{
		const int3 o = int3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u);
		const int3 cell = base + o;
		if (any(cell < first) || any(cell >= first + ProbeCount(grid)))
			continue;
		const uint2 tile = ProbeTile(cell, grid);
		float4 value = light.SampleLevel(smp, ProbeUv(tile, N), 0.0);
		if (value.a < 0.0)
			continue;
#ifdef PROBE_TORCH
		[branch] if (grid == 0u && PROBE_TORCH_ON) // the player's flashlight, a texture of its own that holds the near grid only
			value.rgb += PROBE_TORCH.SampleLevel(smp, ProbeUv(tile, N) * (kProbeAtlas / float2(2304.0, 192.0)), 0.0).rgb;
#endif
		const float3 probe = float3(cell) * spacing;

		const float3 toProbe = normalize(probe - P + 1e-5);
		const float wrap = dot(toProbe, N) * 0.5 + 0.5;
		float w = wrap * wrap + 0.2;
		float vis = 1.0;

		// how likely the probe sees this point (Chebyshev on its distance moments)
		const float3 fromProbe = biased - probe;
		const float d = length(fromProbe);
		const float2 m = dist.SampleLevel(smp, ProbeUv(tile, fromProbe / max(d, 1e-4)), 0.0);
		if (d > m.x)
		{
			float variance = max(abs(m.y - m.x * m.x), 1e-4 * spacing * spacing);
			if (grid != 0u) // at 5 m one texel mixes a wall with what is beside it, and the spread then hides the wall
				variance = min(variance, 0.01 * spacing * spacing);
			const float x = d - m.x;
			const float seen = variance / (variance + x * x);
			vis = seen * seen * seen;
			w *= max(vis, 0.02);
		}
		if (w < 0.2)
			w *= w * w * 25.0; // crush what is left of hidden probes

		const float3 t = lerp(1.0 - f, f, float3(o));
		w *= t.x * t.y * t.z + 1e-4;
		open += t.x * t.y * t.z * vis;
		usable += t.x * t.y * t.z;
		sum += value * w;
		weight += w;
	}
	const float4 value = weight > 1e-9 ? sum / weight : float4(0.0, 0.0, 0.0, 0.0);
	weight = saturate(weight * 50.0); // next to nothing left = only probes hidden from P: do not trust them
	if (grid != 0u)
		weight *= smoothstep(0.05, 0.2, open) * smoothstep(0.2, 0.5, open / max(usable, 1e-4)); // far probes stand 5 m apart, often on the other side of a wall or floor
	return value;
}

// 1 near the camera, 0 before the grid ends. It follows the camera itself, not the grid, which moves in whole cells:
// otherwise distant surfaces would switch between probe light and stock light with every cell.
float ProbeGridFade(uint grid, float spacing, float3 P, float3 eye)
{
	const float3 end = grid == 0u ? float3(10.25, 4.25, 10.25) : float3(16.25, 4.25, 16.25); // half the grid, less 1.75 cells
	const float3 begin = grid == 0u ? float3(8.0, 2.5, 8.0) : float3(10.0, 2.5, 10.0);
	const float3 f = saturate((end - abs(P - eye) / spacing) / (end - begin));
	const float edge = min(f.x, min(f.y, f.z));
	return edge * edge * (3.0 - 2.0 * edge);
}

// Near grid where it reaches, the far grid behind it. coverage 0 = no probe light here; range = how far P is inside the
// reach of the grids, whether or not a probe sees it. baked = share of the sky the level's own light data gives P, 1 = not
// known: far probes that claim much more sky than that stand outside a wall P is behind.
float4 ProbeSample(Texture2D<float4> light, Texture2D<float2> dist, SamplerState smp, float4 grid0, float4 grid1,
                   float3 P, float3 N, float3 V, float3 eye, float baked, out float coverage, out float range)
{
	float4 result = 0.0;
	coverage = 0.0;
	float w;
	const float nearFade = ProbeGridFade(0u, grid0.w, P, eye);
	[branch] if (nearFade > 0.0)
	{
		const float4 value = ProbeSampleGrid(light, dist, smp, 0u, grid0, P, N, V, w);
		coverage = nearFade * w;
		result = value * coverage;
	}
	range = nearFade;
	[branch] if (coverage < 0.999)
	{
		const float farFade = ProbeGridFade(1u, grid1.w, P, eye);
		range = max(range, farFade);
		[branch] if (farFade > 0.0)
		{
			const float4 value = ProbeSampleGrid(light, dist, smp, 1u, grid1, P, N, V, w);
			w *= smoothstep(0.1, 0.3, (baked + 0.01) / max(value.a, 0.01));
			const float add = (1.0 - coverage) * farFade * w;
			result += value * add;
			coverage += add;
		}
	}
	return coverage > 1e-4 ? result / coverage : float4(0.0, 0.0, 0.0, 0.0);
}
