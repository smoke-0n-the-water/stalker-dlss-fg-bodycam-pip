#ifndef GPU_BLOOD_WOUNDS_H_INCLUDED
#define GPU_BLOOD_WOUNDS_H_INCLUDED

// ============================================================================
// xTrohm Blood Decals - Realistic GPU Bullet Wounds (2K PBR Atlas + Parallax Cavity + Drips)
// Bound per skinned draw call by CSkeletonX::_Render (zero cost when gpu_wound_meta.x == 0).
// - gpu_wound_meta  : x = count (0..64), y = engine time (s), z = intensity, w = red vividness (0.35..2.5)
// - gpu_wound_style : x = preset (0 = Realistic/Tactical, 1 = Visceral/Heavy Gore),
//                     y = drip strength (0..2), z = parallax depth (0..2), w = soak strength (0..2)
// - gpu_wound_extra : x = independent bullet hole core scale (0.25..3.5), yzw = reserved
// - gpu_wound_pos   : xyz = model bind-pose position, w = outer wound radius (meters)
// - gpu_wound_dir   : xyz = model bind-pose outward impact direction, w = +created_time (blood) / -created_time (armor)
// ============================================================================
uniform float4 gpu_wound_meta;
uniform float4 gpu_wound_style;
uniform float4 gpu_wound_extra;
uniform float4 gpu_wound_pos[64];
uniform float4 gpu_wound_dir[64];

// 2048x1024 (4x2 square 512x512 tiles) wound atlas textures bound on non-HUD model shaders
Texture2D s_gpu_wound_atlas; // RGB = sRGB albedo, A = opacity mask
Texture2D s_gpu_wound_pbr;   // RG = tangent normal XY, B = cavity heightmap, A = wetness/sheen mask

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

float2 gpu_wound_tile_uv(float2 lp, int tile_idx)
{
	// Inset UV slightly inside each 512x512 tile to prevent bilinear bleeding across tile borders
	float2 local_uv = clamp(lp * 0.5f + 0.5f, 0.004f, 0.996f);
	int col = tile_idx & 3;
	int row = tile_idx >> 2;
	return float2((float(col) + local_uv.x) * 0.25f, (float(row) + local_uv.y) * 0.5f);
}

float apply_gpu_blood_wounds_core(float4 bind_data, float3 eye_pos, bool has_eye_pos, inout float3 albedo, inout float gloss, inout float3 normal_ts, bool modify_normal)
{
	// Uniform early-out: zero cost for all static level geometry and unwounded skeletons
	if (gpu_wound_meta.x < 0.5f)
		return 0.0f;

	float3 bind_pos = bind_data.xyz;

	// Screen-space derivatives computed after uniform check (before any per-pixel branch)
	float3 dBdx = ddx(bind_pos);
	float3 dBdy = ddy(bind_pos);
	float3 dEdx = has_eye_pos ? ddx(eye_pos) : float3(0.0f, 0.0f, 0.0f);
	float3 dEdy = has_eye_pos ? ddy(eye_pos) : float3(0.0f, 0.0f, 0.0f);

	if (bind_data.w < 0.5f)
		return 0.0f;

	int wound_count = min((int)(gpu_wound_meta.x + 0.5f), 64);
	float now_time = gpu_wound_meta.y;
	float intensity = clamp(gpu_wound_meta.z, 0.0f, 2.5f);
	if (intensity <= 0.001f)
		return 0.0f;

	float visceral_f   = saturate(gpu_wound_style.x);
	float drip_scale   = max(gpu_wound_style.y, 0.0f);
	float depth_scale  = max(gpu_wound_style.z, 0.0f);
	float soak_scale   = max(gpu_wound_style.w, 0.0f);
	float hole_scale   = (gpu_wound_extra.x > 0.001f) ? clamp(gpu_wound_extra.x, 0.25f, 3.5f) : 1.0f;
	float redness      = (gpu_wound_meta.w > 0.001f) ? clamp(gpu_wound_meta.w, 0.35f, 2.5f) : 1.0f;

	// Strong, unmistakable sRGB crimson curve:
	// - 0.35..0.80 : deep dark dried venous maroon
	// - 1.00       : rich vibrant realistic arterial crimson
	// - 1.25..2.50 : bright, saturated vivid scarlet-red (suppressing G/B so it stays pure blood-red, never pink)
	float dark_t       = saturate((1.0f - redness) / 0.65f);
	float vivid_t      = saturate((redness - 1.0f) / 1.50f);
	float red_r_gain   = lerp(1.0f, 0.30f, dark_t) * lerp(1.0f, 2.05f, vivid_t);
	float red_gb_gain  = lerp(1.0f, 0.38f, dark_t) * lerp(1.0f, 0.42f, vivid_t);
	float3 red_tint    = float3(red_r_gain, red_gb_gain, red_gb_gain * 0.85f);

	float dp_screen = max(length(dBdx), length(dBdy));
	float3 geo_cross = cross(dBdx, dBdy);
	float geo_len = length(geo_cross);
	float3 geo_n = (geo_len > 1e-7f) ? (geo_cross / geo_len) : float3(0.0f, 1.0f, 0.0f);

	// Approximate screen-space eye view projection into bind-pose space for Parallax Occlusion Cavity
	float3 view_bind = float3(0.0f, 0.0f, 0.0f);
	if (has_eye_pos && depth_scale > 0.01f)
	{
		float3 v_eye = normalize(-eye_pos);
		float vx = dot(v_eye, dEdx) / max(dot(dEdx, dEdx), 1e-6f);
		float vy = dot(v_eye, dEdy) / max(dot(dEdy, dEdy), 1e-6f);
		float3 vb = dBdx * vx + dBdy * vy;
		float vb_len = length(vb);
		if (vb_len > 1e-5f)
			view_bind = vb / max(vb_len, 1.0f);
	}

	float3 accum_rgb = float3(0.0f, 0.0f, 0.0f);
	float  accum_alpha = 0.0f;
	float  accum_blood_wet = 0.0f;
	float  accum_armor_sheen = 0.0f;
	float  accum_cavity = 0.0f;
	float  accum_soak = 0.0f;
	float  accum_drip = 0.0f;
	float  accum_drip_wet = 0.0f;
	float2 accum_norm_xy = float2(0.0f, 0.0f);

	float eval_limit = max(1.02f, hole_scale * 0.56f);
	bool custom_hole = abs(hole_scale - 1.0f) > 0.015f;

	[loop]
	for (int i = 0; i < wound_count; ++i)
	{
		float4 pos_r = gpu_wound_pos[i];
		float radius = max(pos_r.w, 0.005f);
		float3 delta = bind_pos - pos_r.xyz;

		// Expand bounding sphere for gravity drips and/or oversized bullet hole craters
		float drip_pad = (drip_scale > 0.01f) ? (1.15f + visceral_f * 0.75f) : 0.0f;
		float max_r = radius * max(1.25f + drip_pad, eval_limit + 0.15f);
		if (dot(delta, delta) > max_r * max_r)
			continue;

		float4 dir_m = gpu_wound_dir[i];
		float3 wdir = dir_m.xyz;
		float axial = dot(delta, wdir);
		float axial_limit = max(0.085f, radius * 0.72f);
		if (abs(axial) > axial_limit)
			continue;

		float axial_fade = 1.0f - smoothstep(axial_limit * 0.50f, axial_limit, abs(axial));
		bool is_blood = (dir_m.w > 0.0f);
		float created_t = abs(dir_m.w);
		float age = max(0.0f, now_time - created_t);

		// Build deterministic orthonormal tangent basis around bullet impact direction
		float3 ref_up = (abs(wdir.y) < 0.92f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
		float3 u_base = normalize(cross(ref_up, wdir));
		float3 v_base = cross(wdir, u_base);

		float seed = gpu_wound_hash31(pos_r.xyz * 41.7f + float(i) * 19.3f);
		float seed2 = frac(seed * 17.31f + 0.137f);

		float3 perp = delta - wdir * axial;

		// Choose atlas tile (0..5 flesh, 6..7 armor) + rotation
		// Oblique grazing shots automatically prefer the elongated graze tear tile (Tile 4)
		float facing = abs(dot(geo_n, wdir));
		bool is_graze = is_blood && (facing < 0.58f);

		int tile_idx = 0;
		if (is_blood)
		{
			if (is_graze)
			{
				tile_idx = 4;
			}
			else if (visceral_f > 0.5f)
			{
				int pick = (int)(seed2 * 4.0f);
				tile_idx = (pick == 0) ? 1 : ((pick == 1) ? 2 : ((pick == 2) ? 3 : 5));
			}
			else
			{
				tile_idx = min((int)(seed2 * 4.0f), 3);
			}
		}
		else
		{
			tile_idx = (seed2 < 0.55f) ? 6 : 7;
		}

		float angle = seed * 6.2831853f;
		float ca = cos(angle);
		float sa = sin(angle);
		float3 u_axis = u_base * ca + v_base * sa;
		float3 v_axis = -u_base * sa + v_base * ca;

		// Local wound coordinates in [-1, 1]
		float2 lp = float2(dot(perp, u_axis), dot(perp, v_axis)) / radius;
		float dist_n = length(lp);

		// 1. Evaluate 2K PBR Wound Atlas (with optional independent Bullet Hole Core resizing!)
		if (dist_n < eval_limit)
		{
			float mip_lod = clamp(log2(max(dp_screen / radius * 256.0f, 1.0f)), 0.0f, 7.0f);
			float2 view_lp = (has_eye_pos && depth_scale > 0.01f)
				? float2(dot(view_bind, u_axis), dot(view_bind, v_axis))
				: float2(0.0f, 0.0f);

			float4 tex_alb = float4(0.0f, 0.0f, 0.0f, 0.0f);
			float4 pbr0    = float4(0.5f, 0.5f, 0.5f, 0.0f);
			float cavity_depth = 0.0f;

			if (!custom_hole)
			{
				// Fast single-path 1:1 sampling (hole_scale == 1.0)
				float2 uv0 = gpu_wound_tile_uv(lp, tile_idx);
				pbr0 = s_gpu_wound_pbr.SampleLevel(smp_linear, uv0, mip_lod);

				float2 uv_final = uv0;
				cavity_depth = max(0.0f, 0.46f - pbr0.b) * 2.15f;
				if (has_eye_pos && depth_scale > 0.01f && cavity_depth > 0.02f)
				{
					float2 shift = clamp(view_lp * (cavity_depth * 0.085f * depth_scale), -0.14f, 0.14f);
					float2 uv1 = gpu_wound_tile_uv(lp - shift, tile_idx);
					float4 pbr1 = s_gpu_wound_pbr.SampleLevel(smp_linear, uv1, mip_lod);
					float depth1 = max(0.0f, 0.46f - pbr1.b) * 2.15f;
					float2 shift2 = clamp(view_lp * ((cavity_depth + depth1) * 0.5f * 0.085f * depth_scale), -0.16f, 0.16f);
					uv_final = gpu_wound_tile_uv(lp - shift2, tile_idx);
					pbr0 = s_gpu_wound_pbr.SampleLevel(smp_linear, uv_final, mip_lod);
					cavity_depth = max(0.0f, 0.46f - pbr0.b) * 2.15f;
				}
				tex_alb = s_gpu_wound_atlas.SampleLevel(smp_linear, uv_final, mip_lod);
			}
			else
			{
				// Dual-layer sampling: outer blood splatter stays at unscaled lp,
				// while the bullet puncture cavity & torn rim scale independently by hole_scale (0.25x..3.50x)!
				if (dist_n < 1.02f)
				{
					float2 uv_b = gpu_wound_tile_uv(lp, tile_idx);
					pbr0 = s_gpu_wound_pbr.SampleLevel(smp_linear, uv_b, mip_lod);
					tex_alb = s_gpu_wound_atlas.SampleLevel(smp_linear, uv_b, mip_lod);

					// When shrinking the hole (< 1.0), seal the unscaled original cavity with rich blood/scorch
					if (hole_scale < 0.99f)
					{
						float old_cav = saturate((0.46f - pbr0.b) * 2.5f);
						float old_rim = saturate((pbr0.b - 0.55f) * 4.0f) * (1.0f - smoothstep(0.18f, 0.44f, dist_n));
						float seal_m = saturate(max(old_cav, old_rim * 0.85f));
						if (seal_m > 0.01f)
						{
							float3 fill_col = is_blood ? float3(0.42f, 0.018f, 0.014f) : float3(0.11f, 0.105f, 0.10f);
							tex_alb.rgb = lerp(tex_alb.rgb, fill_col, seal_m);
							pbr0.rg = lerp(pbr0.rg, float2(0.5f, 0.5f), seal_m);
							pbr0.b = max(pbr0.b, 0.50f);
							if (is_blood)
								pbr0.a = max(pbr0.a, seal_m * 0.88f);
							else
								pbr0.a *= (1.0f - seal_m);
						}
					}
				}

				// Sample scaled bullet hole core + torn rim + 3D parallax cavity at lp_hole = lp / hole_scale
				float2 lp_h = lp / hole_scale;
				float dist_h = length(lp_h);
				if (dist_h < 0.56f)
				{
					float hole_mip = clamp(log2(max(dp_screen / (radius * hole_scale) * 256.0f, 1.0f)), 0.0f, 7.0f);
					float2 uv_h0 = gpu_wound_tile_uv(lp_h, tile_idx);
					float4 pbr_h = s_gpu_wound_pbr.SampleLevel(smp_linear, uv_h0, hole_mip);
					float h_cav = max(0.0f, 0.46f - pbr_h.b) * 2.15f;

					float2 uv_hf = uv_h0;
					if (has_eye_pos && depth_scale > 0.01f && h_cav > 0.02f)
					{
						float2 shift = clamp((view_lp / hole_scale) * (h_cav * 0.085f * depth_scale), -0.14f, 0.14f);
						float2 uv_h1 = gpu_wound_tile_uv(lp_h - shift, tile_idx);
						float4 pbr_h1 = s_gpu_wound_pbr.SampleLevel(smp_linear, uv_h1, hole_mip);
						float h_cav1 = max(0.0f, 0.46f - pbr_h1.b) * 2.15f;
						float2 shift2 = clamp((view_lp / hole_scale) * ((h_cav + h_cav1) * 0.5f * 0.085f * depth_scale), -0.16f, 0.16f);
						uv_hf = gpu_wound_tile_uv(lp_h - shift2, tile_idx);
						pbr_h = s_gpu_wound_pbr.SampleLevel(smp_linear, uv_hf, hole_mip);
						h_cav = max(0.0f, 0.46f - pbr_h.b) * 2.15f;
					}

					float4 alb_h = s_gpu_wound_atlas.SampleLevel(smp_linear, uv_hf, hole_mip);
					float cav_mask = saturate(h_cav * 1.35f);
					float rim_mask = saturate((pbr_h.b - 0.535f) * 4.8f) * (1.0f - smoothstep(0.20f, 0.50f, dist_h));
					float hole_zone = saturate(max(cav_mask, rim_mask * 0.92f));

					if (hole_zone > 0.005f)
					{
						tex_alb.rgb = lerp(tex_alb.rgb, alb_h.rgb, hole_zone);
						tex_alb.a   = max(tex_alb.a, alb_h.a * hole_zone);
						pbr0.rg     = lerp(pbr0.rg, pbr_h.rg, hole_zone);
						pbr0.b      = lerp(pbr0.b, pbr_h.b, hole_zone);
						pbr0.a      = lerp(pbr0.a, pbr_h.a, hole_zone);
						cavity_depth = h_cav;
					}
				}
			}

			float w_alpha = saturate(tex_alb.a * axial_fade * (1.0f + visceral_f * 0.22f));

			if (w_alpha > 0.005f)
			{
				float3 w_col = tex_alb.rgb;

				if (is_blood)
				{
					// Fresh blood gleams wetly and darkens gently as it coagulates over ~120 seconds (staying visibly red!)
					float wetness = lerp(1.0f, 0.35f, saturate(age / 120.0f));
					float dry_darken = lerp(1.0f, 0.76f, 1.0f - wetness);
					w_col *= float3(dry_darken, dry_darken * 0.85f, dry_darken * 0.85f);

					// Visceral preset boosts arterial vividness slightly on top
					w_col *= lerp(1.0f, 1.15f, visceral_f * (1.0f - cavity_depth));

					// Apply MCM Blood Red Intensity (dramatic dark dried burgundy <-> bright vivid arterial crimson)
					w_col = w_col * red_tint;
					// On high vividness (>1.0), also lift dark blood regions toward vivid scarlet without brightening the dark hole core
					float lift_mask = (1.0f - saturate(cavity_depth * 1.4f)) * saturate(w_alpha);
					w_col.r = lerp(w_col.r, max(w_col.r, 0.86f * lift_mask), vivid_t * 0.65f * lift_mask);
					w_col = saturate(w_col);

					// Progressive cloth blood soak halo around entry
					float soak_r = lerp(0.85f, 1.12f, visceral_f);
					float local_soak = (1.0f - smoothstep(0.28f, soak_r, dist_n)) * axial_fade * soak_scale;
					accum_soak = max(accum_soak, local_soak * (0.65f + visceral_f * 0.35f));

					accum_blood_wet = max(accum_blood_wet, pbr0.a * w_alpha * wetness);
				}
				else
				{
					accum_armor_sheen = max(accum_armor_sheen, pbr0.a * w_alpha);
				}

				// Cavity self-occlusion darkens interior walls proportionally to parallax depth
				w_col *= (1.0f - saturate(cavity_depth * 0.65f * max(depth_scale, 0.5f)));

				// Layer wounds cleanly (darker cavities & fresher hits take visual precedence)
				float weight = w_alpha * (1.0f + cavity_depth * 0.8f);
				if (weight >= accum_alpha * 0.5f || accum_alpha < 0.05f)
				{
					float blend = saturate(w_alpha / max(accum_alpha + w_alpha, 0.001f));
					accum_rgb = lerp(accum_rgb, w_col, max(blend, cavity_depth * 0.75f));
				}
				accum_alpha = max(accum_alpha, w_alpha);
				accum_cavity = max(accum_cavity, cavity_depth * w_alpha);

				if (modify_normal)
				{
					float2 n_xy = (pbr0.rg * 2.0f - 1.0f) * w_alpha * (0.85f + 0.35f * depth_scale);
					accum_norm_xy += n_xy;
				}
			}
		}

		// 2. Dynamic Gravity Blood Drips (flesh wounds only, grow slowly downward over first ~20s)
		if (is_blood && drip_scale > 0.01f)
		{
			// Project bind-pose downward gravity (0, -1, 0) onto the wound plane
			float3 g_down = float3(0.0f, -1.0f, 0.0f) - wdir * (-wdir.y);
			float g_len = length(g_down);
			if (g_len > 0.25f)
			{
				g_down /= g_len;
				float3 g_right = cross(wdir, g_down);

				float along = dot(perp, g_down);
				float across = dot(perp, g_right);

				float grow = smoothstep(0.4f, 20.0f, age);
				float max_drip_len = radius * (0.95f + seed * 0.85f + visceral_f * 0.85f) * drip_scale * grow;

				if (along > radius * 0.10f && along < max_drip_len && abs(across) < radius * 0.45f)
				{
					float t = saturate((along - radius * 0.10f) / max(max_drip_len - radius * 0.10f, 0.001f));
					float wobble = (gpu_wound_noise(float2(along * 26.0f + seed * 40.0f, seed2 * 19.0f)) - 0.5f) * radius * 0.14f;
					float stream_off = (seed2 - 0.5f) * radius * 0.20f;
					float stream_w = radius * (0.042f + visceral_f * 0.024f) * lerp(1.0f, 0.52f, t);
					stream_w += radius * 0.025f * smoothstep(0.84f, 0.96f, t) * (1.0f - smoothstep(0.96f, 1.0f, t));

					float d_stream = abs(across - stream_off - wobble);
					float drip_m = (1.0f - smoothstep(stream_w * 0.45f, stream_w, d_stream))
						* (1.0f - smoothstep(0.92f, 1.0f, t))
						* axial_fade;

					if (visceral_f > 0.5f)
					{
						float wobble2 = (gpu_wound_noise(float2(along * 32.0f + seed2 * 55.0f, seed * 23.0f)) - 0.5f) * radius * 0.12f;
						float stream_off2 = -stream_off * 1.15f + radius * 0.12f;
						float t2 = saturate((along - radius * 0.12f) / max(max_drip_len * 0.72f - radius * 0.12f, 0.001f));
						float sw2 = radius * 0.036f * lerp(1.0f, 0.48f, t2);
						float dm2 = (1.0f - smoothstep(sw2 * 0.45f, sw2, abs(across - stream_off2 - wobble2)))
							* (1.0f - smoothstep(0.90f, 1.0f, t2))
							* axial_fade;
						drip_m = max(drip_m, dm2);
					}

					if (drip_m > 0.01f)
					{
						float drip_wet = lerp(1.0f, 0.35f, saturate(age / 110.0f));
						accum_drip = max(accum_drip, drip_m);
						accum_drip_wet = max(accum_drip_wet, drip_m * drip_wet);
					}
				}
			}
		}
	}

	float alpha_out = saturate(accum_alpha * intensity);
	float soak_out  = saturate(accum_soak * intensity);
	float drip_out  = saturate(accum_drip * intensity);

	if (alpha_out <= 0.002f && soak_out <= 0.002f && drip_out <= 0.002f)
		return 0.0f;

	// 1. Darken and tint blood-soaked fabric/skin around the entry wound (sRGB crimson stain, not muddy black)
	if (soak_out > 0.002f)
	{
		float3 soak_mul = float3(lerp(0.68f, 1.05f, vivid_t) * lerp(1.0f, 0.55f, dark_t), 0.24f, 0.22f);
		float3 soak_add = float3(0.14f * red_r_gain, 0.006f, 0.005f);
		albedo = lerp(albedo, saturate(albedo * soak_mul + soak_add), soak_out * 0.68f);
		gloss = lerp(gloss, max(gloss, 0.42f), soak_out * 0.35f);
	}

	// 2. Blend gravity blood drips (true sRGB vibrant crimson)
	if (drip_out > 0.002f)
	{
		float dw = saturate(accum_drip_wet / max(accum_drip, 0.001f));
		float3 drip_col = lerp(float3(0.30f, 0.014f, 0.012f), float3(0.68f, 0.030f, 0.022f), dw);
		drip_col = drip_col * red_tint;
		drip_col.r = lerp(drip_col.r, max(drip_col.r, 0.88f), vivid_t * 0.60f);
		drip_col = saturate(drip_col);
		albedo = lerp(albedo, drip_col, drip_out * 0.92f);
		gloss = lerp(gloss, max(gloss, lerp(0.50f, 0.86f, dw)), drip_out * 0.85f);
	}

	// 3. Blend 2K PBR wound atlas albedo, cavity occlusion, glossy blood & metallic armor sheen
	if (alpha_out > 0.002f)
	{
		albedo = lerp(albedo, accum_rgb, alpha_out * 0.96f);

		float wet_blood = saturate(accum_blood_wet * intensity);
		float armor_sh  = saturate(accum_armor_sheen * intensity);
		float cav_m     = saturate(accum_cavity * intensity);

		if (wet_blood > 0.005f)
		{
			// Keep wet blood gloss <= 0.88 so Atmospherics glass flattening (>= 0.95) never triggers
			float target_gloss = lerp(0.50f, 0.88f, wet_blood);
			gloss = lerp(gloss, max(gloss, target_gloss), saturate(wet_blood * 1.1f));
		}
		if (armor_sh > 0.005f)
		{
			gloss = lerp(gloss, max(gloss, 0.78f), armor_sh * 0.85f);
		}
		if (cav_m > 0.01f)
		{
			// Deep interior of bullet hole stays matte and dark
			gloss = lerp(gloss, 0.08f, saturate(cav_m * 1.15f));
		}
	}

	// 4. Perturb tangent-space normal map with 2K wound normal
	if (modify_normal && dot(accum_norm_xy, accum_norm_xy) > 1e-5f)
	{
		normal_ts.xy = clamp(normal_ts.xy + clamp(accum_norm_xy, -0.85f, 0.85f), -0.96f, 0.96f);
		normal_ts = normalize(normal_ts);
	}

	return max(alpha_out, drip_out);
}

// View-aware entrypoint for full 3D Parallax Cavity depth
float apply_gpu_blood_wounds_view(float4 bind_data, float3 eye_pos, inout float3 albedo, inout float gloss, inout float3 normal_ts)
{
	return apply_gpu_blood_wounds_core(bind_data, eye_pos, true, albedo, gloss, normal_ts, true);
}

// Backwards-compatible 4-arg entrypoint
float apply_gpu_blood_wounds(float4 bind_data, inout float3 albedo, inout float gloss, inout float3 normal_ts)
{
	return apply_gpu_blood_wounds_core(bind_data, float3(0.0f, 0.0f, 0.0f), false, albedo, gloss, normal_ts, true);
}

float apply_gpu_blood_wounds_flat(float4 bind_data, inout float3 albedo, inout float gloss)
{
	float3 dummy_n = float3(0.0f, 0.0f, 1.0f);
	return apply_gpu_blood_wounds_core(bind_data, float3(0.0f, 0.0f, 0.0f), false, albedo, gloss, dummy_n, false);
}

#endif // GPU_BLOOD_WOUNDS_H_INCLUDED
