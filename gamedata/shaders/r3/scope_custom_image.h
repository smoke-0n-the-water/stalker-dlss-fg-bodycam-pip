// PIP_COMPAT_PATCH scope_custom_image 20261203 3dss503
/*
	=====================================================================
	Addon      : Shader 3D Scopes
	Link       : https://www.moddb.com/mods/stalker-anomaly/addons/shader-3d-scopes
	Authors    : LVutner, party_50

	All credit to original authors.
	=====================================================================
*/

#include "scope_3dss_common.h"


#define LCD_RES float2(640,640)
#include "svp_hooks_image.h"
#include "scope_scene_warp.h"
#include "svp_hooks_shadow.h"

uniform float4 svp_thermal_nearblur; // x: near-blur strength (0 = off), y: near-blur range (m)

float2 SCOPECOORD_TO_TEXCOORD_SCREEN(float2 sc) {
	if (!isSVPActive() && scope_phase & SCOPE_PHASE_IMAGE) {
		// This is fake pip mode, so we have to correct the coordinates
		// FIXME: These coordinates need to be rotated to align with eye up
		float screen_delta  = length(ddy(scope.hpos.xy * output_res.zw));
		float texture_delta = length(ddy(scope.tc0.xy));
		float tc_multiplier = texture_delta / screen_delta;

		sc -= 0.5;

		float angle = hack_tex_angle;

		sc = float2( sc.x * cos(angle) - sc.y * sin(angle)
		           , sc.x * sin(angle) + sc.y * cos(angle));

		float f = (digitalZoom() * tc_multiplier);
		return ASPECT_UNCORRECT_TC(sc / f + 0.5);

	} else {
		return sc;
	}
}


float3 scope_custom_image(Scope s) {

	int FFP = S3DS_OPTICS.w;
	float CHROMA_POWER = S3DS_IMAGE.w;
	CHROMA_POWER = svp_img_chroma_power(CHROMA_POWER, s);
	float2 reticle_tc = FFP ? s.ffp : s.sfp;

	float current_zoom = (curMag()-minMag()) * 0.4 + 1.0;

	float3x3 TBN = cotangent_frame(s.v_N + 0.0039, s.v_P + 0.0039, s.tc0.xy);
	float3 V_tangent = normalize(float3(dot(-s.v_P, TBN[0]), dot(-s.v_P, TBN[1]), dot(-s.v_P, TBN[2])));

	float2 coord = s.sfp;
	if (RETICLE_TYPE == RT_SCREEN || RETICLE_TYPE == RT_FLAT_SCREEN) {
		coord = s.tc0;
	}

	float2 scope_tc = SCOPECOORD_TO_TEXCOORD(isSVPActive() ? coord : s.tc0);

	if (isSVPActive() && RETICLE_TYPE != RT_FLAT_SCREEN)
	{
		// fisheye off under true PiP (w < -1.5), fake modes keep it
		float2 fish = fisheye(s.tc0, (V_tangent.xy * svp_effective_mas(mas_scale()))) / current_zoom * (shader_scope_params.w < -1.5 ? 0.0 : 1.0);
		scope_tc += fish;
		reticle_tc += fish;
	}

	svp_img_flat_window(scope_tc, s);

	svp_img_fix_flipped_lens(scope_tc, s);

	// A passive thermal sight is ordinary glass; preserve sensor treatment only
	// while its thermal display is selected.
	bool thermal_live = (IMAGE_TYPE == IT_THERMAL || IMAGE_TYPE == IT_THERMAL_COLOR)
		&& IMAGE_MARK < 2;
	if (!thermal_live && isSVPActive())
		scope_tc = scope_scene_warp_uv(scope_tc, s.tc0);
	bool pip_glass_strip = shader_scope_params.w < -1.5 && !thermal_live;
	bool blur = SETTING(SETTINGS, ST_NVG_BLUR) && !(pip_glass_strip && svp_control.z > 0.5) && floor(shader_param_8.x) != 0 || zoomRotateFactor() == 0;

	float3 back = back_image_sample(s.tc0, scope_tc, CHROMA_POWER, blur, SETTING(SETTINGS, ST_CHROMATISM) && !(pip_glass_strip && svp_control.y > 0.5));
	if ((IMAGE_TYPE == IT_THERMAL || IMAGE_TYPE == IT_THERMAL_COLOR) && IMAGE_MARK < 2) {
		// fake mode authored pixelation (true PiP re-applies it on the filled tc below)
		if (SETTING(SETTINGS, ST_THERMAL_PIXELATION) && shader_scope_params.w >= -1.5) {
			float pixelate = curMag();

			float2 sfp = (floor(coord * LCD_RES / pixelate) * pixelate + 0.5) / LCD_RES;
			scope_tc = SCOPECOORD_TO_TEXCOORD_SCREEN(sfp);
		}

		if (isSVPActive() && RETICLE_TYPE != RT_SCREEN && RETICLE_TYPE != RT_FLAT_SCREEN)
			scope_tc = scope_scene_warp_uv(scope_tc, s.tc0);
		svp_img_thermal_fill(scope_tc, s);

		float2 rez = screen_res.xy;
		float2 safe_tc = saturate(scope_tc);
		gbuffer_data gbd = gbuffer_load_data(safe_tc, safe_tc * rez.xy, 0);
		float thermal_val = infrared(gbd, safe_tc * rez.xy, safe_tc);

		// Subtle near-field lens occlusion shading for cold weapon geometry (PEQ/barrel/front sight)
		// right in front of the thermal objective so its silhouette remains legible against flat cold walls.
		if (SVP_TRUE_PIP && RETICLE_TYPE != RT_SCREEN && RETICLE_TYPE != RT_FLAT_SCREEN && gbd.P.z > SKY_EPS && gbd.P.z < 0.75 && thermal_val < 0.45)
		{
			thermal_val *= lerp(0.72, 1.0, smoothstep(0.08, 0.75, gbd.P.z));
		}

		// Apply matching optical barrel near-field defocus on close HUD weapon geometry in eye-coupled
		// thermal scopes so the barrel/PEQ/suppressor has the exact same position and softness as optical mode.
		float nb_strength = svp_thermal_nearblur.x;
		float nb_range = max(svp_thermal_nearblur.y, 0.25);
		if (SVP_TRUE_PIP && RETICLE_TYPE != RT_SCREEN && RETICLE_TYPE != RT_FLAT_SCREEN && nb_strength > 0.005)
		{
			float min_z = (gbd.P.z > SKY_EPS) ? gbd.P.z : 1000.0;
			float probe_r = clamp(nb_strength * 0.055, 0.004, 0.028);
			[unroll]
			for (int p = 0; p < 4; ++p)
			{
				float2 po = (p == 0) ? float2(probe_r, 0.0) : (p == 1) ? float2(-probe_r, 0.0) : (p == 2) ? float2(0.0, probe_r) : float2(0.0, -probe_r);
				float2 ptc = saturate(safe_tc + po);
				float pz = gbuffer_load_data(ptc, ptc * rez.xy, 0).P.z;
				if (pz > SKY_EPS)
					min_z = min(min_z, pz);
			}
			if (min_z < nb_range)
			{
				float near_t = 1.0 - smoothstep(0.10, nb_range, min_z);
				float blur_r = clamp(near_t * nb_strength * 0.065, 0.002, 0.032);
				float accum = thermal_val;
				float wsum = 1.0;
				[unroll]
				for (int k = 0; k < 12; ++k)
				{
					float ang = k * 0.52359878;
					float ring = (k & 1) ? 1.0 : 0.55;
					float2 tap_tc = saturate(safe_tc + float2(cos(ang), sin(ang)) * (blur_r * ring));
					gbuffer_data tap_gbd = gbuffer_load_data(tap_tc, tap_tc * rez.xy, 0);
					float tap_val = infrared(tap_gbd, tap_tc * rez.xy, tap_tc);
					if (tap_gbd.P.z > SKY_EPS && tap_gbd.P.z < 0.75 && tap_val < 0.45)
						tap_val *= lerp(0.72, 1.0, smoothstep(0.08, 0.75, tap_gbd.P.z));
					accum += tap_val;
					wsum += 1.0;
				}
				thermal_val = lerp(thermal_val, accum / wsum, saturate(near_t * 1.15));
			}
		}

		back = thermal_val;
		svp_img_sensor_noise(back, scope_tc);
		if (IMAGE_MARK == 1) {
			back = 1 - back;
		}
		if (IMAGE_TYPE == IT_THERMAL_COLOR) {
		    back = s_heat_map.Sample(smp_base, float2(back.x, 0.5));
		}
		svp_img_lcd_mask(back);
	} else {
		// FIXME: Incorrect colorspace
		back *= LENS_COLOR;
		svp_image_glass_fx(back, scope_tc, s);
	}

	if (IMAGE_TYPE == IT_NV && IMAGE_MARK == 0) {
		// FIXME: Incorrect colorspace
		if (shader_scope_params.w < -1.5 && svp_glass4.x > 0.001)
			back = apply_nvg_bleach(scope_tc, back, svp_glass4.x, max(svp_glass4.y, 0.1));
		else
			back = apply_nvg(scope_tc, back);
	}
	back = apply_white_fusion(scope_tc, back);

	// 3DSS 5.02 thermal battery: a flat battery shows the powered-off screen, a low one flickers
	if (scope_battery_powered())
	{
		if (SCOPE_BATTERY_CHARGE <= THERMAL_CRITICAL_CHARGE)
			back = SCOPE_BATTERY_TEXTURE_OFF
				? s_reticle.Sample(smp_base, SCOPECOORD_TO_TEXCOORD(clamp(reticle_tc, 0, 1))).rgb
				: s_powered_off.Sample(smp_base, SCOPECOORD_TO_TEXCOORD(clamp(reticle_tc, 0, 1))).rgb;
		else
			back = lerp(THERMAL_POWERED_OFF_COLOR, back, thermal_power_signal(SCOPE_BATTERY_CHARGE));
	}

	if (svp_physical_optics_active() && RETICLE_TYPE != RT_FLAT_SCREEN)
		back *= svp_exit_pupil_transmission(svp_scope_lens_tc(s.w_P));

	return back;
}
