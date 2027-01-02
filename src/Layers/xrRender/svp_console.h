#ifndef svp_consoleH
#define svp_consoleH
#pragma once
#include "render_counters.h" // the stats overlay counters, the per-frame ones in svp_counters (V0.4)

// true PiP second viewport (SVP) console vars, the complete extern set
// definitions and registration live in svp_console.cpp

extern ECORE_API int scope_svp_enabled; // true PiP scope mode with zero off and positive inputs objective
extern int svp_mode_held_off; // the PiP mode the player set while svp_require_framework keeps it off, else 0
extern ECORE_API int scope_debug; // scope debug overlay level
extern ECORE_API int ps_r__3db_debug; // ballistics overlay level

// render / perf
extern ECORE_API float ps_r__svp_render_scale;
extern ECORE_API float ps_r__svp_supersample;
extern ECORE_API int ps_r__svp_diag;
extern ECORE_API int ps_r__svp_cop_diag;
extern ECORE_API int ps_r__svp_flip_fix;
extern ECORE_API float ps_r__svp_reference_ghosts; // scale of the Reference ghost images, 1 keeps the profile value
extern ECORE_API int ps_r__svp_reference_coating; // 0 turns the Reference glass material off
extern ECORE_API int ps_r__svp_reference_native_compare; // 1 shows the stock scope image and glass
extern ECORE_API int ps_r__svp_report;
extern ECORE_API int ps_r__scope_glass;
extern ECORE_API int ps_r__scope_glass_debug;
extern ECORE_API int ps_r__svp_glass_style;
extern ECORE_API int ps_r__svp_ads_glass;
// session-lifetime ever-fired ledger latches, set at the gated call sites, swept once per session
extern ECORE_API u32 svp_ledger_cull_reject;
extern ECORE_API u32 svp_ledger_ssa_culled;
extern ECORE_API u32 svp_ledger_cull_reject_ident;
extern ECORE_API u32 svp_ledger_lights_mirrored;
extern ECORE_API u32 svp_ledger_lights_skipped;
extern ECORE_API u32 svp_ledger_lod_scale;
extern ECORE_API u32 svp_ledger_distort_guard;
extern ECORE_API u32 svp_ledger_disc_latch;
extern ECORE_API u32 svp_ledger_fwd_keep;
extern ECORE_API u32 svp_ledger_grass_cull;
extern ECORE_API float ps_r__svp_adaptive_res;
extern ECORE_API float ps_r__svp_lod;
extern ECORE_API float ps_r__svp_cull_ssa;
extern ECORE_API int ps_r__svp_dlss;
extern ECORE_API int ps_r__svp_adaptive_grow;
extern ECORE_API int ps_r__svp_cull;
extern ECORE_API int ps_r__svp_light_cull;
extern ECORE_API int ps_r__svp_corner_mask;
extern ECORE_API int ps_r__svp_skip_motionblur;
extern ECORE_API int ps_r__svp_skip_hud_distort;
extern ECORE_API int ps_r__svp_skip_dof;
extern ECORE_API int ps_r__svp_wpn_dof;
extern ECORE_API int ps_r__svp_skip_lut;
extern ECORE_API int ps_r__svp_emissive;
extern ECORE_API int ps_r__svp_skip_ssr;
extern ECORE_API int ps_r__svp_skip_volumetric;
extern ECORE_API int ps_r__svp_skip_grass;
extern ECORE_API int ps_r__svp_grass_cull;
extern ECORE_API int ps_r__svp_sss_sun;
extern ECORE_API int ps_r__svp_smap_alloc;

// main-view post gate, lossless skips for post passes with nothing to do
extern ECORE_API int ps_r__pp_lean;
extern ECORE_API int ps_r__cp_scale_region;
extern ECORE_API int ps_r__ssfx_ssr_enable;
extern ECORE_API int ps_r__ssfx_bloom_hud;

// pipeline-waste tallies for the third overlay box, all reset per frame like the counters above
// tracked copy categories, hist is the closed temporal publishes, tail the back-copies, scene the alias
// publishes, pass the volumetric sss and scope position publishes the other three never counted
// brackets one tracked full-frame copy, self-gated so it costs an int compare when the overlay is off
// gpu timer hook, the r4 stats module installs it, null on the renderers without a query pool

// engine-wide render cost tallies for the fps audit overlay, reset per frame like the counters above
// sun sub timer ids, order matches SEC_SUN_SMAP through SEC_SUN_SVP
// grass slot spheres measured against the sun cascade frustums, summed over the cascades of one frame
// the same measurements taken on the scope gbuffer pass against the scope cone
// session-lifetime running totals, never reset, read by the level-load audit summary

// occlusion engine selection, latched once per frame at the top of CHOM::Render
extern ECORE_API int ps_r__hom_engine;   // 0 legacy raster, 1 masked rasterizer, 2 both with legacy answering
extern ECORE_API int ps_r__hom_moc_res;  // masked buffer preset, 0 256x144, 1 384x216, 2 512x288
extern ECORE_API u32 svp_stats_hom_disagree;       // session total of shadow compare mismatches
extern ECORE_API u32 svp_stats_hom_shadow_queries; // session total of shadow compare queries
extern ECORE_API u32 svp_stats_hom_dis_keep;       // mismatches where legacy culls and the masked engine keeps

// cform ground fed to the masked buffer, read at level load and once per occlusion frame
extern ECORE_API int ps_r__hom_terrain;            // 0 skips the load scan and every per frame cost

// optics derivation
extern ECORE_API float ps_r__svp_obj_dist;
extern ECORE_API float ps_r__svp_obj_size;
extern ECORE_API float ps_r__svp_near;
extern ECORE_API int ps_r__svp_steady_near;
extern ECORE_API int ps_r__svp_focal_derive;
extern ECORE_API int ps_r__svp_glare_model;
extern ECORE_API int ps_r__svp_photo_model;
extern ECORE_API int ps_r__svp_roll_stabilize;
extern ECORE_API int ps_r__svp_clean_optics;
extern ECORE_API int ps_r__svp_distort_guard;
extern ECORE_API int ps_r__svp_jitterfix;
extern ECORE_API int ps_r__svp_taa_mask;
extern ECORE_API int ps_r__svp_bloom;
extern ECORE_API int ps_r__svp_local_exposure;
extern ECORE_API float ps_r__svp_exposure_bias;
extern ECORE_API int ps_r__svp_light_capture;
extern ECORE_API int ps_r__svp_npc_detail;
extern ECORE_API int ps_r__svp_thermal_sim;
extern ECORE_API float ps_r__svp_twilight;
extern ECORE_API float ps_r__svp_parallax;
extern ECORE_API int ps_r__svp_reticle_fit;
extern ECORE_API int ps_r__svp_near_blur_enable;
extern ECORE_API float ps_r__svp_near_blur;
extern ECORE_API float ps_r__svp_near_blur_translucency;
extern ECORE_API float ps_r__svp_near_blur_range;
extern ECORE_API int ps_r__svp_laser_blur_enable;
extern ECORE_API float ps_r__svp_laser_blur_strength;
extern ECORE_API float ps_r__svp_laser_blur_inner;
extern ECORE_API float ps_r__svp_laser_blur_falloff;
extern ECORE_API float ps_r__svp_laser_blur_boost;
extern ECORE_API int ps_r__svp_laser_dot_fix;
extern ECORE_API float ps_r__svp_laser_dot_size;
extern ECORE_API float ps_r__svp_laser_dot_brightness;
extern ECORE_API int ps_r__svp_laser_dust_enable;
extern ECORE_API float ps_r__svp_laser_dust_strength;
extern ECORE_API int ps_r__svp_laser_flicker_enable;
extern ECORE_API float ps_r__svp_laser_flicker_strength;
extern ECORE_API float ps_r__svp_laser_flicker_live;
extern ECORE_API float ps_r__svp_focus_m;
extern ECORE_API int ps_r__svp_authored_optics;
extern ECORE_API float ps_r__svp_eyebox;
extern ECORE_API int ps_r__svp_reflex_capture;
extern ECORE_API int ps_r__svp_measured_optics; // measured lens geometry fills unauthored optics, registered in svp_console.cpp
extern ECORE_API float ps_r__svp_lens_environment;
extern ECORE_API float ps_r__svp_lens_direct;
extern ECORE_API float ps_r__svp_lens_ghosts;
extern ECORE_API float ps_r__svp_lens_opacity;
extern ECORE_API int ps_r__svp_lens_debug;
extern ECORE_API int ps_r__svp_lens_diagnostics;
extern ECORE_API int ps_r__svp_frame_burst;
extern ECORE_API int ps_r__svp_frame_burst_scale;
extern ECORE_API int ps_r__svp_lens_env_convention;
extern ECORE_API float ps_r__svp_lens_hue;
extern ECORE_API float ps_r__svp_lens_saturation;
extern ECORE_API float ps_r__svp_lens_blur;
extern ECORE_API float ps_r__svp_lens_dirt;
extern ECORE_API float ps_r__svp_lens_head;
extern ECORE_API int ps_r__svp_lens_shooter;
extern ECORE_API int ps_r__svp_lens_shooter_hip;
extern ECORE_API float ps_r__svp_lens_shooter_ads;
extern ECORE_API float ps_r__svp_lens_shooter_x, ps_r__svp_lens_shooter_y, ps_r__svp_lens_shooter_z;
extern ECORE_API float ps_r__svp_lens_head_albedo;

// per-scope overrides pushed by zzz_extra_scope_features.script
extern ECORE_API float ps_s3ds_objective_mm;
extern ECORE_API float ps_s3ds_middle_grey;
extern ECORE_API float ps_s3ds_adapt_speed;

// glass / reticle cosmetics
extern ECORE_API int ps_r__svp_chroma;
extern ECORE_API float ps_r__svp_field_curve;
extern ECORE_API int ps_r__svp_field_stop;
extern ECORE_API int ps_r__svp_aperture;
extern ECORE_API float ps_s3ds_tunneling_parallax;
extern ECORE_API float ps_s3ds_tunneling_min;
extern ECORE_API float ps_s3ds_tunneling_max;
extern ECORE_API float ps_s3ds_tunneling_softness;
extern ECORE_API float ps_s3ds_eye_tracking_speed;
extern ECORE_API float ps_s3ds_eye_tracking_accel_mm_s2;
extern ECORE_API float ps_s3ds_eye_tracking_limit_mm;
extern ECORE_API float ps_s3ds_eye_relief_low_mm;
extern ECORE_API float ps_s3ds_eye_relief_high_mm;
extern ECORE_API float ps_s3ds_exit_pupil_low_mm;
extern ECORE_API float ps_s3ds_exit_pupil_high_mm;
extern ECORE_API float ps_s3ds_pupil_parity;
extern ECORE_API float ps_s3ds_pupil_field_low;
extern ECORE_API float ps_s3ds_pupil_field_high;
extern ECORE_API float ps_s3ds_transmission;
extern ECORE_API float ps_s3ds_twilight_strength;
extern ECORE_API Fvector4 ps_svp_exit_curve_low;
extern ECORE_API Fvector4 ps_svp_exit_curve_high;
extern ECORE_API Fvector4 ps_svp_tunnel_curve_low;
extern ECORE_API Fvector4 ps_svp_tunnel_curve_high;
extern ECORE_API Fvector4 ps_svp_dim_curve_low;
extern ECORE_API Fvector4 ps_svp_dim_curve_high;
extern ECORE_API float ps_svp_exit_scale;
extern ECORE_API float ps_svp_exit_offset;
extern ECORE_API float ps_svp_tunnel_scale;
extern ECORE_API float ps_svp_tunnel_offset;
extern ECORE_API float ps_svp_dim_scale;
extern ECORE_API float ps_svp_dim_offset;
extern ECORE_API float ps_r__svp_veiling_glare;
extern ECORE_API float ps_r__svp_rain_optic;
extern ECORE_API float ps_r__svp_rain_debug;
extern ECORE_API int ps_r__svp_uv_debug;
extern ECORE_API int ps_r__svp_autoflip;
extern ECORE_API int ps_r__svp_autoflip_reticle;
extern ECORE_API float ps_r__svp_coating;
extern ECORE_API float ps_r__svp_mirage;
extern ECORE_API int ps_r__svp_flat_window;
extern ECORE_API float ps_r__svp_sharpen;
extern ECORE_API float ps_r__svp_sharpen_falloff;
extern ECORE_API float ps_r__svp_sharpen_inner;
extern ECORE_API float ps_r__svp_fg_lens_motion;
extern ECORE_API u32 ps_r__svp_scope_res;
extern ECORE_API int ps_r__svp_fg_reticle_mask;
extern ECORE_API float ps_r__svp_lens_body_motion;
extern ECORE_API int ps_r__svp_taa;
extern ECORE_API int ps_r__svp_lens_after_upscale;
// Scope Resolution share of the on-screen lens size; 0 for "same" (the older sizing).
inline float svp_scope_res_scale()
{
	static const float scales[] = {0.f, .50f, .58f, .67f, 1.f, 1.f / 3.f};
	return ps_r__svp_scope_res < 6 ? scales[ps_r__svp_scope_res] : 0.f;
}
extern ECORE_API float ps_r__svp_nvg_bleach;
extern ECORE_API float ps_r__svp_nvg_sensitivity;
extern ECORE_API int ps_r__svp_nvg_objective;
extern ECORE_API int ps_r__svp_prewarm;
extern ECORE_API int ps_r__svp_target_grow;
extern ECORE_API int ps_r__svp_weapon_continuity;
extern ECORE_API int ps_r__svp_clipon;
extern ECORE_API int ps_r__svp_optic_body_suppress;
extern ECORE_API int ps_r__svp_nearblur_scatter;

// registers every svp console command, called once from xrRender_initconsole
extern void svp_console_init();

// prints the [SVP-LEDGER] inert-path sweep, called once per session from svpCamera
extern void svp_ledger_sweep();

// V0.4 lens shape and edge cvars
extern ECORE_API float ps_r__scope_fisheye;
extern ECORE_API float ps_r__scope_edge_warp;
extern ECORE_API float ps_r__scope_distortion;
extern ECORE_API float ps_r__scope_edge_radius;
extern ECORE_API float ps_r__scope_edge_falloff;
extern ECORE_API float ps_r__svp_lens_environment_ads;
extern ECORE_API float ps_r__svp_lens_edge_width;
extern ECORE_API float ps_r__svp_tube_illumination;

#endif
