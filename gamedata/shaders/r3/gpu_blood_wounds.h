#ifndef GPU_BLOOD_WOUNDS_H_INCLUDED
#define GPU_BLOOD_WOUNDS_H_INCLUDED

// GPU Bind-Pose Wound Buffer
// Bound per skinned draw call by CSkeletonX::_Render (zero cost when gpu_wound_meta.x == 0).
// - gpu_wound_meta : x = active wound count (0..64), y = engine time (s), z = intensity scale, w = reserved
// - gpu_wound_pos  : xyz = model bind-pose position, w = outer wound radius (meters)
// - gpu_wound_dir  : xyz = model bind-pose outward impact direction, w = +created_time (blood) or -created_time (non-blood)
uniform float4 gpu_wound_meta;
uniform float4 gpu_wound_pos[64];
uniform float4 gpu_wound_dir[64];

float gpu_wound_hash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float gpu_wound_hash31(float3 p)
{
	p = frac(p * 0.1031f);
	p += dot(p, p.yzx + 33.33f);
	return frac((p.x + p.y) * p.z);
}

float gpu_wound_noise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	float2 u = f * f * (3.0f - 2.0f * f);

	float a = gpu_wound_hash21(i + float2(0.0f, 0.0f));
	float b = gpu_wound_hash21(i + float2(1.0f, 0.0f));
	float c = gpu_wound_hash21(i + float2(0.0f, 1.0f));
	float d = gpu_wound_hash21(i + float2(1.0f, 1.0f));

	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float gpu_wound_fbm(float2 p)
{
	float v = 0.0f;
	float a = 0.55f;
	v += a * gpu_wound_noise(p);
	p = p * 2.13f + float2(17.1f, 31.7f);
	a *= 0.5f;
	v += a * gpu_wound_noise(p);
	p = p * 2.07f + float2(9.4f, 53.2f);
	a *= 0.5f;
	v += a * gpu_wound_noise(p);
	return v;
}

float apply_gpu_blood_wounds_ex(float4 bind_data, inout float3 albedo, inout float gloss, inout float3 normal_ts, bool modify_normal)
{
	// Uniform early-out: zero cost for all static level geometry and unwounded skeletons
	if (gpu_wound_meta.x < 0.5f || bind_data.w < 0.5f)
		return 0.0f;

	int wound_count = min((int)(gpu_wound_meta.x + 0.5f), 64);
	float now_time = gpu_wound_meta.y;
	float intensity = saturate(gpu_wound_meta.z);
	if (intensity <= 0.001f)
		return 0.0f;

	float3 bind_pos = bind_data.xyz;

	float blood_cov = 0.0f;
	float blood_wet = 0.0f;
	float soak_cov = 0.0f;
	float hole_cov = 0.0f;
	float scorch_cov = 0.0f;
	float2 hole_grad = float2(0.0f, 0.0f);

	[loop]
	for (int i = 0; i < wound_count; ++i)
	{
		float4 pos_r = gpu_wound_pos[i];
		float radius = max(pos_r.w, 0.005f);
		float3 delta = bind_pos - pos_r.xyz;

		// Fast bounding sphere rejection
		float max_r = radius * 1.45f;
		if (dot(delta, delta) > max_r * max_r)
			continue;

		float4 dir_m = gpu_wound_dir[i];
		float3 wdir = dir_m.xyz;
		float axial = dot(delta, wdir);
		float axial_limit = max(0.085f, radius * 0.72f);
		if (abs(axial) > axial_limit)
			continue;

		float axial_fade = 1.0f - smoothstep(axial_limit * 0.52f, axial_limit, abs(axial));

		// Build deterministic tangent basis around the impact axis
		float3 ref_up = (abs(wdir.y) < 0.92f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
		float3 u_base = normalize(cross(ref_up, wdir));
		float3 v_base = cross(wdir, u_base);

		float seed = gpu_wound_hash31(pos_r.xyz * 37.0f + float(i) * 13.7f);
		float angle = seed * 6.2831853f;
		float ca = cos(angle);
		float sa = sin(angle);
		float3 u_axis = u_base * ca + v_base * sa;
		float3 v_axis = -u_base * sa + v_base * ca;

		float3 perp = delta - wdir * axial;
		float2 lp = float2(dot(perp, u_axis), dot(perp, v_axis)) / radius;
		float dist_n = length(lp);

		float2 seed_uv = float2(seed * 41.3f, frac(seed * 17.9f) * 53.7f);
		float n_main = gpu_wound_fbm(lp * 2.8f + seed_uv);
		float n_fine = gpu_wound_noise(lp * 9.5f + seed_uv * 2.1f);
		float ang_n = gpu_wound_noise(float2(atan2(lp.y, lp.x) * 2.2f + seed * 19.0f, dist_n * 2.4f));

		if (dir_m.w > 0.0f)
		{
			// Flesh / blood wound
			float age = max(0.0f, now_time - dir_m.w);
			float wetness = lerp(1.0f, 0.35f, saturate(age / 90.0f));

			// Organic warped radial coordinate for central pool + jagged splash fingers
			float warped = dist_n - (n_main - 0.45f) * 0.46f - (ang_n - 0.5f) * 0.24f;

			// 1. Deep bullet puncture core
			float core = (1.0f - smoothstep(0.11f, 0.24f, dist_n - (n_fine - 0.5f) * 0.09f)) * axial_fade;

			// 2. Coagulated blood pool around the entry hole
			float pool = (1.0f - smoothstep(0.32f, 0.66f, warped)) * axial_fade;

			// 3. Outer spray droplets and organic splatter specks
			float spray_band = (1.0f - smoothstep(0.45f, 1.25f, dist_n)) * axial_fade;
			float droplets = smoothstep(0.60f, 0.74f, n_fine * 0.65f + ang_n * 0.35f) * spray_band;

			// 4. Subtle darkened blood-soaked fabric halo
			float soak = (1.0f - smoothstep(0.48f, 0.92f, warped)) * axial_fade;

			float local_blood = saturate(max(pool, droplets * 0.92f));
			blood_cov = max(blood_cov, local_blood);
			blood_wet = max(blood_wet, local_blood * wetness);
			soak_cov = max(soak_cov, soak);
			hole_cov = max(hole_cov, core);

			if (modify_normal && core > 0.02f)
			{
				float rim = smoothstep(0.05f, 0.16f, dist_n) * (1.0f - smoothstep(0.16f, 0.28f, dist_n)) * axial_fade;
				float2 dir2 = lp / max(dist_n, 0.001f);
				hole_grad += dir2 * rim * 0.55f;
			}
		}
		else
		{
			// Non-blood / armor / prop bullet impact mark
			float warped = dist_n - (n_fine - 0.5f) * 0.18f;
			float core = (1.0f - smoothstep(0.18f, 0.36f, warped)) * axial_fade;
			float scorch = (1.0f - smoothstep(0.34f, 0.78f, warped - (n_main - 0.5f) * 0.22f)) * axial_fade;

			hole_cov = max(hole_cov, core);
			scorch_cov = max(scorch_cov, scorch);

			if (modify_normal && core > 0.02f)
			{
				float rim = smoothstep(0.12f, 0.26f, dist_n) * (1.0f - smoothstep(0.26f, 0.42f, dist_n)) * axial_fade;
				float2 dir2 = lp / max(dist_n, 0.001f);
				hole_grad += dir2 * rim * 0.65f;
			}
		}
	}

	blood_cov = saturate(blood_cov * intensity);
	soak_cov = saturate(soak_cov * intensity);
	hole_cov = saturate(hole_cov * intensity);
	scorch_cov = saturate(scorch_cov * intensity);

	if (blood_cov <= 0.001f && soak_cov <= 0.001f && hole_cov <= 0.001f && scorch_cov <= 0.001f)
		return 0.0f;

	// Darken soaked cloth/skin around blood edges
	albedo *= lerp(1.0f, 0.58f, soak_cov * 0.75f);

	// Blend non-blood scorched rim first
	if (scorch_cov > 0.001f)
	{
		albedo = lerp(albedo, albedo * 0.28f + float3(0.015f, 0.015f, 0.015f), scorch_cov * 0.85f);
		gloss = lerp(gloss, min(gloss, 0.18f), scorch_cov * 0.65f);
	}

	// Blend rich dark crimson blood (fresh wet crimson -> slightly darker coagulated crimson)
	if (blood_cov > 0.001f)
	{
		float wet_factor = saturate(blood_wet / max(blood_cov, 0.001f));
		float3 fresh_blood = float3(0.135f, 0.008f, 0.006f);
		float3 dried_blood = float3(0.048f, 0.004f, 0.004f);
		float3 blood_col = lerp(dried_blood, fresh_blood, wet_factor);

		albedo = lerp(albedo, blood_col, blood_cov * 0.92f);

		// Keep gloss below 0.90 so Atmospherics glass normal flattening (>= 0.95) is never triggered
		float target_gloss = lerp(0.52f, 0.86f, wet_factor);
		gloss = lerp(gloss, max(gloss, target_gloss), blood_cov * 0.88f);
	}

	// Deep puncture core
	if (hole_cov > 0.001f)
	{
		float3 hole_col = (blood_cov > 0.05f) ? float3(0.018f, 0.002f, 0.002f) : float3(0.012f, 0.012f, 0.013f);
		albedo = lerp(albedo, hole_col, hole_cov * 0.96f);
		gloss = lerp(gloss, 0.14f, hole_cov * 0.85f);
	}

	if (modify_normal && dot(hole_grad, hole_grad) > 1e-5f)
	{
		normal_ts.xy = clamp(normal_ts.xy - hole_grad, -0.95f, 0.95f);
		normal_ts = normalize(normal_ts);
	}

	return max(blood_cov, hole_cov);
}

float apply_gpu_blood_wounds(float4 bind_data, inout float3 albedo, inout float gloss, inout float3 normal_ts)
{
	return apply_gpu_blood_wounds_ex(bind_data, albedo, gloss, normal_ts, true);
}

// Same call as the xTrohm Blood Decals header (its parallax holes need eye_pos), so one patched body shader fits both.
float apply_gpu_blood_wounds_view(float4 bind_data, float3 eye_pos, inout float3 albedo, inout float gloss, inout float3 normal_ts)
{
	return apply_gpu_blood_wounds_ex(bind_data, albedo, gloss, normal_ts, true);
}

float apply_gpu_blood_wounds_flat(float4 bind_data, inout float3 albedo, inout float gloss)
{
	float3 dummy_n = float3(0.0f, 0.0f, 1.0f);
	return apply_gpu_blood_wounds_ex(bind_data, albedo, gloss, dummy_n, false);
}

#endif // GPU_BLOOD_WOUNDS_H_INCLUDED
