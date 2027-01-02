#include "stdafx.h"
#pragma hdrstop

#include "svp_console.h"

#include "../../xrEngine/xr_ioconsole.h"
#include "../../xrEngine/xr_ioc_cmd.h"
#include "../../xrEngine/device.h"
#include "../../xrEngine/svp_console_policy.h"

int svp_mode_held_off = 0; // see svp_console.h
int scope_svp_enabled = 0; // true PiP scope mode with zero off and positive inputs objective
float ps_r__svp_render_scale = 1.0f; // SVP render scale, 1.0 keeps the dwHeight/2 per side
float ps_r__svp_supersample = 1.2f; // SVP supersample: render the SVP square larger so the eyepiece downsamples it (SSAA), 1.0 = off, 2.0 = 4x SVP pixels
int ps_r__svp_diag = 0; // SVP perf diagnostics: throttled log of [SVP-RES] over-render ratio + [SVP-ALLOC] target size while scoped, 0 = off
int ps_r__svp_cop_diag = 0; // svp optics diagnostics, 1 = throttled [SVPCOP]/[SVP-HUD]/[SVP-BARREL], 2 = adds the per-frame [SVP-AIM] reticle-vs-screen-center delta
int ps_r__svp_flip_fix = 3; // local fix: frames a new lens must be seen in a row before the eyepiece fit seeds from it, 0 = stock behaviour
float ps_r__svp_reference_ghosts = 1.f;
float ps_r__scope_fisheye = 0.18f;
float ps_r__scope_edge_warp = -0.2f;
float ps_r__scope_distortion = 1.0f; // Blend all scene distortion from flat (0) to authored (1).
float ps_r__scope_edge_radius = 0.f;
float ps_r__scope_edge_falloff = 1.f;
int ps_r__svp_reference_coating = 1;
int ps_r__svp_reference_native_compare = 0;
int ps_r__svp_report = 0; // svp one-shot report, 1 re-dumps [SVP-CFG] + [SVP-FILES] on the next scoped frame then clears itself
extern int ps_scope_vslr;
extern int ps_scope_vslr_debug;
extern int ps_scope_vslr_smooth;
extern int ps_scope_vslr_move_interval;
extern int ps_scope_vslr_cost;
extern float ps_scope_vslr_indirect;
int ps_r__scope_glass = 1; // route configured materials when resources are created; reload required after changing
int ps_r__scope_glass_debug = 0; // log each configured scope-glass material route during resource creation
int ps_r__svp_glass_style = 1; // 0 = Modern Physical AR Stack, 1 = Classic 0.7.6 Mirror (single-surface real-time VSLR mirror)
int ps_r__svp_ads_glass = 1; // 0 = clean ADS ocular (0.8.2 default), 1 = keep physical glass & VSLR face/environment reflection in ADS (0.7.6 behavior)
float ps_r__svp_lens_environment = 1.f;
float ps_r__svp_lens_environment_ads = 1.f;
float ps_r__svp_lens_edge_width = 1.32f; // scales the inked lens edge band and bevel (scope_glass_edge.h), 0 = none
float ps_r__svp_tube_illumination = 0.05f;
float ps_r__svp_lens_direct = 1.f;
float ps_r__svp_lens_ghosts = 1.f;
float ps_r__svp_lens_opacity = 1.f;
int ps_r__svp_lens_debug = 0;
int ps_r__svp_lens_diagnostics = 0;
int ps_r__svp_frame_burst = 0;
int ps_r__svp_frame_burst_scale = 4;
int ps_r__svp_lens_env_convention = 0; // lens environment cube convention: 0 auto, 1 sky-only, 2 full sphere
// PiP lens look adjustments (pip_imgui Lens tab)
float ps_r__svp_lens_hue = 0.f; // coating hue shift in turns
float ps_r__svp_lens_saturation = .64f; // coating saturation scale
float ps_r__svp_lens_blur = .1f; // extra reflection blur, -1 sharper .. 1 fully rough
float ps_r__svp_lens_dirt = 1.f; // glass dirt scale
float ps_r__svp_lens_head = .09f; // radius in metres of the player figure's head in the lens reflection, 0 off
int ps_r__svp_lens_shooter = 1; // the player's own body in the lens reflection, 0 off
int ps_r__svp_lens_shooter_hip = 1; // also while not aiming
float ps_r__svp_lens_shooter_ads = 0.f; // how far the player's silhouette dims the scope image, 0 physical
// metres the player's reflected body is moved from the eye: x right, y up, z forward
float ps_r__svp_lens_shooter_x = -.042f;
float ps_r__svp_lens_shooter_y = .004f;
float ps_r__svp_lens_shooter_z = -.012f;
float ps_r__svp_lens_head_albedo = .2f; // brightness of that head's lit face
// session-lifetime ever-fired ledger latches, one per instrumented gated path, never per-frame
// reset, the [SVP-LEDGER] sweep flags any still zero while its gate cvar is on
u32 svp_ledger_cull_reject = 0;
u32 svp_ledger_ssa_culled = 0;
u32 svp_ledger_cull_reject_ident = 0;
u32 svp_ledger_lights_mirrored = 0;
u32 svp_ledger_lights_skipped = 0;
u32 svp_ledger_lod_scale = 0;
u32 svp_ledger_distort_guard = 0;
u32 svp_ledger_disc_latch = 0;
u32 svp_ledger_fwd_keep = 0;
u32 svp_ledger_grass_cull = 0;
int ps_r__3db_debug = 0; // 3db ballistics overlay, 1 = bone markers + fire axis + crosshair ray + sight line + mrad log, 2 = adds the zeroed ray, 3 = adds fading shot tracers
float ps_r__svp_adaptive_res = 0.f; // adaptive SVP resolution: size the SVP render to the on-screen eyepiece disc * this margin. 0 = off (full svp_height, default: a resize recreates the SVP target = a hitch on lens changes), 1.0 = render exactly at the disc (sharpest, mild pan shimmer), 1.2 = keep ~1.2x SSAA. big oculars clamp to no-op
float ps_r__svp_lod = 0.0f; // SVP LOD reduction strength [0..1]: scale the scope's LOD selection to its true pixel coverage (coarser at low mag, capped at the main view so zoomed detail is never worse). 0 = off
float ps_r__svp_cull_ssa = 0.0f; // SVP small-object cull strength: skip scope geometry below this * the LOD-out ssa, scaled by magnification (tiny distant clutter at low mag). 0 = off, higher = more aggressive
int ps_r__svp_dlss = 0; // SVP DLSS-SR master gate, 0 = stock (render_scale inert), nonzero = scaffolding active
// svpscope 2 geometric objective (single-lens scopes have no distinct front lens to capture, derive it
// along the optical axis from the eyepiece), lengths are in eyepiece radii (the only mesh-scale-robust
// unit), refined per scope from real objective_mm later
float ps_r__svp_near = 0.0f; // objective near plane, 0 = auto from the nearest drawn weapon, positive meters = manual override
int ps_r__svp_steady_near = 1; // the world in the lens keeps the main view's near plane, only the gun starts nearer (svp_depth_split.h); 0 = one for both, far surfaces flicker
// 1 sizes the SVP up to the disc past the half-height base, costs up to 4x the pixels on large oculars (0 = shrink-only, stock cost)
int ps_r__svp_adaptive_grow = 0;
int ps_r__svp_roll_stabilize = 1; // svp scope tilt stabilization (0 = weapon-relative image, 1 = view-level image)
// svp stamp the taa mask over the composited lens so the main resolve keeps the svp viewport taa there (0 = let the main taa re-resolve
// the lens)
int ps_r__svp_taa_mask = 1;
int ps_r__svp_bloom = 1; // svp bloom on the scope pass so magnified bright sources flare (0 = off)
// svp scope-local eye adaptation, the image grades by the scope's own measured exposure (0 = main exposure)
int ps_r__svp_local_exposure = 1;
int ps_r__svp_light_capture = 1; // svp capture lights for the scope cone past the main frustum/fog cull (0 = main-view lights only)
// svp keep dynamic parts the main view discards as subpixel (distant NPC heads), the scope resolves them (0 = stock discard)
int ps_r__svp_npc_detail = 1;
int ps_r__svp_thermal_sim = 1; // svp digital-sensor sim on thermal displays: sensor cell grid + per-cell noise (0 = clean optical image)
// svp exit-pupil twilight dimming: zooming shrinks the exit pupil below the dark-adapted eye and the image dims, day scenes unaffected (0
// = off)
float ps_r__svp_twilight = 1.0f;
float ps_r__svp_parallax = 0.0f; // svp reticle parallax, 0 = pinned center (default), 1 = the real eye deflection response
int ps_r__svp_near_blur_enable = 1; // svp near-field barrel defocus master toggle (0 = off, 1 = on)
float ps_r__svp_near_blur = 0.11f; // svp near-field defocus strength on the scope image (svpscope 2, 0 = off)
float ps_r__svp_near_blur_translucency = 1.0f; // svp physical aperture see-through translucency for near foreground (0 = opaque blur, 1 = full aperture translucency)
float ps_r__svp_near_blur_range = 0.51f; // svp near-field defocus reach multiplier around the muzzle (0.5..3.0)
int ps_r__svp_laser_blur_enable = 1; // exclusive PiP edge-to-center optical blur for weapon laser beams (0 = off, 1 = on)
float ps_r__svp_laser_blur_strength = 60.0f; // max laser beam blur radius in SVP pixels at the scope rim (0..60)
float ps_r__svp_laser_blur_inner = 0.0f; // sharp center radius fraction around the crosshair before laser blur ramps up (0..0.95)
float ps_r__svp_laser_blur_falloff = 0.5f; // edge-to-center blur ramp exponent for PiP laser beams (0.5..4.0)
float ps_r__svp_laser_blur_boost = 0.5f; // energy visibility compensation as the laser beam widens toward the rim (0.5..4.0)
int ps_r__svp_laser_dot_fix = 1; // exclusive PiP pinpoint laser impact dot: magnification size compensation + anti-flare composite (0 = off, 1 = on)
float ps_r__svp_laser_dot_size = 0.55f; // relative size of the laser impact dot inside PiP scopes (0.15..2.5)
float ps_r__svp_laser_dot_brightness = 2.06f; // controlled brightness of the laser impact dot inside PiP scopes (0.1..3.0)
int ps_r__svp_laser_dust_enable = 1; // subtle airborne dust/particle interference on PiP weapon laser beams (0 = off, 1 = on)
float ps_r__svp_laser_dust_strength = 2.0f; // airborne dust interference intensity on PiP laser beams (0..2.0)
int ps_r__svp_laser_flicker_enable = 1; // unstable electrical laser flicker near poltergeists, electrical anomalies, and emissions (0 = off, 1 = on)
float ps_r__svp_laser_flicker_strength = 1.05f; // intensity multiplier for anomaly/poltergeist laser flicker (0..2.0)
float ps_r__svp_laser_flicker_live = 1.0f; // runtime live flicker transmittance driven by script (volatile, 0..1)
int ps_r__svp_nearblur_scatter = 0; // svp near-blur composite, 0 = gather default look, 1 = scatter accumulator
// svp use the authored per-scope scope_objective_lens_offset for the front plane + defocus aperture (0 = measured geometry only)
int ps_r__svp_authored_optics = 1;
int ps_r__svp_measured_optics = 1; // svp fill the objective offset + mm from mesh detection when authored ltx is absent
int ps_r__svp_reflex_capture = 1; // svp hybrid reflex through the objective camera, 0 keeps the 1x fallback
// svp keep the authored per-scope chromatic aberration on glass under true PiP, scaled by zoom (0 = stripped with clean optics)
int ps_r__svp_chroma = 1;
float ps_r__svp_field_curve = 1.0f; // svp field curvature edge softness, outer field blurs like a real non-flat-field scope (0 = flat)
float ps_svp_vignette_strength = 0.8f;
float ps_svp_vignette_low = 0.06f;
float ps_svp_vignette_high = 0.23f;
int ps_r__svp_field_stop = 1; // svp ocular field stop rim vignette from the capped pupil penumbra (0 = off)
float ps_r__svp_rain_optic = 1.0f; // svp rain droplets on the objective glass, scaled by rain density (0 = off)
// svp forces the scope rain regardless of weather, the value stands in for rain density (0 = live weather)
float ps_r__svp_rain_debug = 0.0f;
int ps_r__svp_uv_debug = 0; // svp sample coordinate display 0 off 1 V 2 U
int ps_r__svp_autoflip = 1; // svp auto-correct a mesh-inverted lens (world upside down) by detecting the flipped sample-coord V (1 = on)
int ps_r__svp_autoflip_reticle = 1; // svp auto-correct a mesh-inverted reticle to match the auto-flipped world (1 = on)
float ps_r__svp_coating = 0.0f; // svp lens coating, typical multi-coated glass transmission loss + faint warm tint (0 = off, 1 = physical)
float ps_r__svp_mirage = 0.0f; // svp heat mirage on distant ground, grows with sun heat and magnification (0 = off)
int ps_r__svp_flat_window = 1; // svp flat-screen optics render the panel's see-through window subtense so magnification tracks the stock look (1 = on)
float ps_r__svp_sharpen = 0.5f; // svp contrast-adaptive sharpen on the scope image (0 = off, 1 = max); menu "Scope sharpening"
float ps_r__svp_sharpen_falloff = 0.0f; // svp sharpen radial falloff toward the disc rim, crisp center soft edge (0 = uniform)
float ps_r__svp_sharpen_inner = 0.0f; // svp sharpen inner crisp-zone radius before the falloff starts (0 = from center)
// Scope Resolution: the scope image size as a share of the lens's on-screen (display) size, chosen
// apart from the main upscaler. same = the older sizing (render-size base, r__svp_adaptive_res,
// r__svp_supersample); any other value replaces the first two and is multiplied by r__svp_supersample.
u32 ps_r__svp_scope_res = 5;
xr_token svp_scope_res_token[] = {
	{"same", 0}, {"ultra_performance", 5}, {"performance", 1}, {"balanced", 2}, {"quality", 3}, {"native", 4}, {nullptr, 0}};
int ps_r__svp_fg_reticle_mask = 1; // frame generation takes the 3DSS reticle from the presented frame (needs r_fg_laser_fill; 0 = interpolate it)
int ps_r__svp_taa = 1; // the scope view keeps its own TAA under an upscaler, where ssfx_taa is off (0 = only when ssfx_taa is on)
int ps_r__svp_lens_after_upscale = 0; // Post-Upscale Lens: the PiP lens drawn again at display size after DLSS/FSR (0 = the upscaler reconstructs it). Off by default: the post chain then runs at display size every frame (Trohm, v0.7.8)
float ps_r__svp_lens_body_motion = 1.0f; // share of the scope body's motion the lens IMAGE keeps on top of its own (reticle always keeps it); diagnostic A/B
float ps_r__svp_fg_lens_motion = 1.0f; // DLSS and frame generation: scale of the scope image's own motion written into the lens (0 = off, lens keeps the scope model's motion only)
float ps_r__svp_nvg_bleach = 0.0f; // svp NVG highlight bleach roll-off, replaces the hard clamp so bright sources compress not clip (0 = off, stock)
float ps_r__svp_nvg_sensitivity = 1.0f; // svp NVG bleach onset sensitivity, higher rolls off dimmer sources
int ps_r__svp_nvg_objective = 1; // svp lens draws the centered tube class so wearer mask furniture stays off the glass
int ps_r__svp_prewarm = 1; // build the SVP target on the first level frame (under the loading screen), not on the first aim; 0 = on first aim (purpl.ball)
int ps_r__svp_target_grow = 1; // keep a big enough square SVP target when the lens asks for a smaller one (no rebuild hitch per scope); 0 = exact size per lens
int ps_r__svp_weapon_continuity = 1; // svp same frame weapon pose and entrance pupil camera
int ps_r__svp_clipon = 1; // svp a clip-on ahead of the objective owns the entrance (0 = lens pair front)
// svp cull the scope geometry to the scope frustum, the SVP re-submits the whole main-frustum world otherwise (1 = on)
int ps_r__svp_cull = 1;
int ps_r__svp_skip_motionblur = 1; // svp skip motion blur on the scope pass, magnified blur is an artifact and a small cost (0 = keep)
// svp skip hud-layer distortion on the scope pass, the muzzle heat billboard sits on the entrance pupil and warps the image (1 = skip)
int ps_r__svp_skip_hud_distort = 1;
// note the distort guard always keeps the lens footprint unwarped in the main view, this only covers the scope pass
int ps_r__svp_wpn_dof = 1; // DOF while a PiP scope is aimed: 0 = none at all, 1 = SSS weapon DOF on the main view with the lens held out
int ps_r__svp_emissive = 1; // svp replay self-illum geometry into the scope image so lamps glow through the scope (0 = main-only emissive)
int ps_r__svp_skip_ssr = 2; // svp scope reflections, 0 reflective water + sky reflection + SSR (parity with the main view), 1 flat water + SSR, 2 flat water + no SSR
int ps_r__svp_skip_volumetric = 1; // svp skip volumetric lights on the scope pass, subtle at magnification (0 = keep)
int ps_r__svp_skip_grass = 0; // svp skip grass/details on the scope pass, near grass is mostly off a zoomed cone (0 = keep)
int ps_r__svp_grass_cull = 1; // svp draw only the grass slot spans the scope view keeps (0 = draw every main-view span)
int ps_r__svp_sss_sun = 1; // svp compute the scope SSS pass and keep the sun contact shadow term on the scope, expensive (0 = off)
// svp cone-cull the mirrored light blends, skip a light whose sphere never meets the scope cone (1 = on, 0 = mirror everything)
int ps_r__svp_light_cull = 1;

int scope_debug = 0;

class CCC_SvpScopeMode final : public CCC_Integer
{
public:
	CCC_SvpScopeMode(LPCSTR name, int* value, int minimum, int maximum) : CCC_Integer(name, value, minimum, maximum) {}

	void Execute(LPCSTR args) override
	{
		const int requested = atoi(args);
		if (requested < min || requested > max)
		{
			InvalidSyntax();
			return;
		}

		const int canonical = requested ? 2 : 0;
		const int previous = *value;
		svp_mode_held_off = 0;
		if (canonical == previous)
		{
			if (requested != canonical)
				Msg("[SVP-CONFIG] requested=%d mode=%d state=unchanged", requested, canonical);
			return;
		}

		*value = canonical;
		Device.m_SecondViewport.SetOpticScopeMode(static_cast<u8>(canonical));
		Msg("[SVP-CONFIG] requested=%d mode=%d state=invalidated", requested, canonical);
	}

	// PiP held off for a missing mod is not the player's choice: save what they set
	void Save(IWriter* F) override
	{
		F->w_printf("%s %d\r\n", cName, *value ? *value : svp_mode_held_off);
	}
};

// main-view post gate and occlusion settings (V0.4 moved these to render_settings.cpp; kept here)
int ps_r__pp_lean = 1; // master gate for the idle post-pass skips in phase_combine (0 = stock, every pass runs)
int ps_r__cp_scale_region = 1; // history copies move only the scaled box the pass wrote plus a filter margin (0 = whole surface)
int ps_r__ssfx_ssr_enable = 1; // ssfx screen space reflections master switch, the shader-presence flag has no off (1 = on)
int ps_r__ssfx_bloom_hud = 0; // hud sorted glass in the bloom emissive buffer (0 = excluded, 1 = counted twice)
int ps_r__hom_engine = 1; // occlusion engine, 0 legacy raster, 1 masked rasterizer, 2 both with legacy answering
int ps_r__hom_moc_res = 3; // masked buffer preset, 0 256x144, 1 384x216, 2 512x288, 3 768x432
u32 svp_stats_hom_disagree = 0;
u32 svp_stats_hom_shadow_queries = 0;
u32 svp_stats_hom_dis_keep = 0;
int ps_r__hom_terrain = 1; // cform ground occluders, 0 skips the load scan and every per frame cost

void svp_console_init()
{
#if defined(USE_DX11)
	// Keep the shared default off for other renderers
	// DX11 starts in objective true PiP unless user config disables it
	scope_svp_enabled = 2;
	Device.m_SecondViewport.SetOpticScopeMode(2);
	CMD4(CCC_SvpScopeMode, "r__svpscope", &scope_svp_enabled, 0, 2);
	CMD4(CCC_Float, "r__svp_supersample", &ps_r__svp_supersample, 1.0f,
		2.0f); // SSAA the magnified scope image, 1.0 = off (4x SVP cost at 2.0)
	CMD4(CCC_Integer, "r__svp_diag", &ps_r__svp_diag, 0, 1); // SVP perf diagnostics log (0 = off)
	CMD4(CCC_Integer, "r__svp_reference_native_compare", &ps_r__svp_reference_native_compare, 0, 1);
	CMD4(CCC_Integer, "r__svp_reference_coating", &ps_r__svp_reference_coating, 0, 1);
	CMD4(CCC_Float, "r__svp_reference_ghosts", &ps_r__svp_reference_ghosts, 0.f, 1.f);
	CMD4(CCC_Float, "r__scope_fisheye", &ps_r__scope_fisheye, -0.2f, 0.2f);
	CMD4(CCC_Float, "r__scope_edge_warp", &ps_r__scope_edge_warp, -0.2f, 0.2f);
	CMD4(CCC_Float, "r__scope_distortion", &ps_r__scope_distortion, 0.f, 1.f);
	CMD4(CCC_Float, "r__scope_edge_radius", &ps_r__scope_edge_radius, 0.f, 0.95f);
	CMD4(CCC_Float, "r__scope_edge_falloff", &ps_r__scope_edge_falloff, 1.f, 8.f);
	CMD4(CCC_Integer, "r__svp_cop_diag", &ps_r__svp_cop_diag, 0, 2); // svp optics log (1 = throttled, 2 = + per-frame [SVP-AIM])
	CMD4(CCC_Integer, "r__svp_flip_fix", &ps_r__svp_flip_fix, 0, 30); // local fix: lens frames in a row before the fit seeds, 0 = stock
	CMD4(CCC_Integer, "r__svp_report", &ps_r__svp_report, 0, 1); // svp one-shot [SVP-CFG]+[SVP-FILES] re-dump, self-clearing
	CMD4(CCC_Integer, "r__svp_stats", &ps_r__svp_stats, 0,
		3); // per-viewport render stats overlay (1 = compact, 2 = per-section breakdown, 3 = lean main view)
	CMD4(CCC_Integer, "r__pp_lean", &ps_r__pp_lean, 0, 1); // skip idle post passes (0 = stock)
	CMD4(CCC_Integer, "r__cp_scale_region", &ps_r__cp_scale_region, 0, 1); // history copies move the written box only (0 = whole surface)
	CMD4(CCC_Integer, "r__ssfx_ssr_enable", &ps_r__ssfx_ssr_enable, 0, 1); // ssfx ssr master switch (1 = on)
	CMD4(CCC_Integer, "r__ssfx_bloom_hud", &ps_r__ssfx_bloom_hud, 0, 1); // hud glass in the bloom emissive buffer (0 = fixed)
	CMD4(CCC_Integer, "r__hom_engine", &ps_r__hom_engine, 0, 2); // occlusion engine (0 legacy, 1 masked, 2 shadow compare)
	CMD4(CCC_Integer, "r__hom_moc_res", &ps_r__hom_moc_res, 0, 3); // masked buffer preset (0 256x144, 1 384x216, 2 512x288, 3 768x432)
	CMD4(CCC_Integer, "r__hom_terrain", &ps_r__hom_terrain, 0, 1); // cform ground as masked occluders, scans lazily when flipped on
	CMD4(CCC_Integer, "r__scope_vslr", &ps_scope_vslr, 0, 1); // scope glass reflects the captured scene
	CMD4(CCC_Integer, "r__scope_vslr_debug", &ps_scope_vslr_debug, 0,
		5); // 1 debug sphere, 2 sphere and [VSLR-COST], 3-5 capture lit by sun shadow, ambient or sun alone
	CMD4(CCC_Integer, "r__scope_vslr_smooth", &ps_scope_vslr_smooth, 0, 1); // capture while moving, blend between captures
	CMD4(CCC_Integer, "r__scope_vslr_move_interval", &ps_scope_vslr_move_interval, 0, 250); // least ms between captures while moving
	CMD4(CCC_Integer, "r__scope_vslr_cost", &ps_scope_vslr_cost, 0, 1); // [VSLR-COST] once a second, no debug sphere
	CMD4(CCC_Float, "r__scope_vslr_indirect", &ps_scope_vslr_indirect, 0.f, 16.f); // bounced light in the capture
	CMD4(CCC_Integer, "r__scope_glass", &ps_r__scope_glass, 0, 1);
	CMD4(CCC_Integer, "r__scope_glass_debug", &ps_r__scope_glass_debug, 0, 1);
	CMD4(CCC_Integer, "r__svp_glass_style", &ps_r__svp_glass_style, 0, 1); // 0 = Modern AR Stack, 1 = Classic 0.7.6 Mirror
	CMD4(CCC_Integer, "r__svp_ads_glass", &ps_r__svp_ads_glass, 0, 1); // 0 = clean ADS ocular, 1 = ADS physical glass & VSLR face/environment reflection
	CMD4(CCC_Float, "r__svp_lens_environment", &ps_r__svp_lens_environment, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_tube_illumination", &ps_r__svp_tube_illumination, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_environment_ads", &ps_r__svp_lens_environment_ads, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_edge_width", &ps_r__svp_lens_edge_width, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_direct", &ps_r__svp_lens_direct, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_ghosts", &ps_r__svp_lens_ghosts, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_opacity", &ps_r__svp_lens_opacity, 0.f, 4.f);
	CMD4(CCC_Integer, "r__svp_lens_debug", &ps_r__svp_lens_debug, 0,
		13); // 10: the scope reflection capture seen straight through the glass, 11: the viewer's mirror image in the reflection,
			// 12: the eyepiece's inner-surface reflections alone, 13: the lens edge and the dirt's scattered light alone
	CMD4(CCC_Integer, "r__svp_lens_diagnostics", &ps_r__svp_lens_diagnostics, 0, 1);
	CMD4(CCC_Integer, "r__svp_frame_burst", &ps_r__svp_frame_burst, 0, 600); // saves the next N frames to logs/burst (debug)
	CMD4(CCC_Integer, "r__svp_frame_burst_scale", &ps_r__svp_frame_burst_scale, 1, 8); // burst frames scaled down by this
	CMD4(CCC_Integer, "r__svp_lens_env_convention", &ps_r__svp_lens_env_convention, 0, 2);
	CMD4(CCC_Float, "r__svp_lens_hue", &ps_r__svp_lens_hue, -0.5f, 0.5f);
	CMD4(CCC_Float, "r__svp_lens_saturation", &ps_r__svp_lens_saturation, 0.f, 3.f);
	CMD4(CCC_Float, "r__svp_lens_blur", &ps_r__svp_lens_blur, -1.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_dirt", &ps_r__svp_lens_dirt, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_head", &ps_r__svp_lens_head, 0.f, .2f);
	CMD4(CCC_Integer, "r__svp_lens_shooter", &ps_r__svp_lens_shooter, 0, 1);
	CMD4(CCC_Integer, "r__svp_lens_shooter_hip", &ps_r__svp_lens_shooter_hip, 0, 1);
	CMD4(CCC_Float, "r__svp_lens_shooter_ads", &ps_r__svp_lens_shooter_ads, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_shooter_x", &ps_r__svp_lens_shooter_x, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_shooter_y", &ps_r__svp_lens_shooter_y, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_shooter_z", &ps_r__svp_lens_shooter_z, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_head_albedo", &ps_r__svp_lens_head_albedo, 0.f, 1.f);
	CMD4(CCC_Integer, "r__3db_debug", &ps_r__3db_debug, 0, 3); // 3db overlay (1 = markers + axes, 2 = + zeroed ray, 3 = + tracers)
	CMD4(CCC_Float, "r__svp_adaptive_res", &ps_r__svp_adaptive_res, 0.0f, 2.0f); // size SVP render to the eyepiece disc * margin (0 = off, default; 1.2 = sharper fit, rebuilds the target on lens changes)
	CMD4(CCC_Float, "r__svp_lod", &ps_r__svp_lod, 0.0f, 1.0f); // SVP LOD reduction strength (0 = off)
	CMD4(CCC_Float, "r__svp_cull_ssa", &ps_r__svp_cull_ssa, 0.0f, 8.0f); // SVP small-object cull strength (0 = off)
	CMD4(CCC_SvpVolatileFloat, "r__svp_near", &ps_r__svp_near, 0.0f, 0.5f); // objective near plane (0 = auto), session only
	CMD4(CCC_Integer, "r__svp_steady_near", &ps_r__svp_steady_near, 0, 1); // 1 = no flicker of far surfaces in the lens
	CMD4(CCC_Integer, "r__svp_adaptive_grow", &ps_r__svp_adaptive_grow, 0, 1); // adaptive res grows to the disc (0 = shrink-only)
	CMD4(CCC_Integer, "r__svp_roll_stabilize", &ps_r__svp_roll_stabilize, 0,
		1); // svp keep the scope world level on lean/cant (0 = realistic image-tilts-with-cant)
	CMD4(CCC_Integer, "r__svp_taa_mask", &ps_r__svp_taa_mask, 0, 1);
	CMD4(CCC_Integer, "r__svp_bloom", &ps_r__svp_bloom, 0, 1); // svp bloom on the scope pass
	CMD4(CCC_Integer, "r__svp_local_exposure", &ps_r__svp_local_exposure, 0, 1); // svp scope-local eye adaptation
	CMD4(CCC_Integer, "r__svp_light_capture", &ps_r__svp_light_capture, 0, 1); // svp scope-cone light capture
	CMD4(CCC_Integer, "r__svp_npc_detail", &ps_r__svp_npc_detail, 0, 1);
	CMD4(CCC_Integer, "r__svp_thermal_sim", &ps_r__svp_thermal_sim, 0, 1); // svp thermal digital-sensor sim (0 = clean)
	CMD4(CCC_Float, "r__svp_twilight", &ps_r__svp_twilight, 0.0f, 1.0f); // svp exit-pupil twilight dimming strength (0 = off)
	CMD4(CCC_Float, "r__svp_parallax", &ps_r__svp_parallax, 0.0f, 10.0f);
	CMD4(CCC_Integer, "r__svp_near_blur_enable", &ps_r__svp_near_blur_enable, 0, 1); // svp near-field barrel defocus toggle (0 = off, 1 = on)
	CMD4(CCC_Float, "r__svp_near_blur", &ps_r__svp_near_blur, 0.0f, 5.0f); // svp near-field defocus strength (0 = off)
	CMD4(CCC_Float, "r__svp_near_blur_translucency", &ps_r__svp_near_blur_translucency, 0.0f, 1.0f); // svp physical aperture translucency (0..1)
	CMD4(CCC_Float, "r__svp_near_blur_range", &ps_r__svp_near_blur_range, 0.5f, 3.0f); // svp near-field reach multiplier (0.5..3.0)
	CMD4(CCC_Integer, "r__svp_laser_blur_enable", &ps_r__svp_laser_blur_enable, 0, 1);
	CMD4(CCC_Float, "r__svp_laser_blur_strength", &ps_r__svp_laser_blur_strength, 0.0f, 60.0f);
	CMD4(CCC_Float, "r__svp_laser_blur_inner", &ps_r__svp_laser_blur_inner, 0.0f, 0.95f);
	CMD4(CCC_Float, "r__svp_laser_blur_falloff", &ps_r__svp_laser_blur_falloff, 0.5f, 4.0f);
	CMD4(CCC_Float, "r__svp_laser_blur_boost", &ps_r__svp_laser_blur_boost, 0.5f, 4.0f);
	CMD4(CCC_Integer, "r__svp_laser_dot_fix", &ps_r__svp_laser_dot_fix, 0, 1);
	CMD4(CCC_Float, "r__svp_laser_dot_size", &ps_r__svp_laser_dot_size, 0.15f, 2.5f);
	CMD4(CCC_Float, "r__svp_laser_dot_brightness", &ps_r__svp_laser_dot_brightness, 0.1f, 3.0f);
	CMD4(CCC_Integer, "r__svp_laser_dust_enable", &ps_r__svp_laser_dust_enable, 0, 1);
	CMD4(CCC_Float, "r__svp_laser_dust_strength", &ps_r__svp_laser_dust_strength, 0.0f, 2.0f);
	CMD4(CCC_Integer, "r__svp_laser_flicker_enable", &ps_r__svp_laser_flicker_enable, 0, 1);
	CMD4(CCC_Float, "r__svp_laser_flicker_strength", &ps_r__svp_laser_flicker_strength, 0.0f, 2.0f);
	CMD4(CCC_SvpVolatileFloat, "r__svp_laser_flicker_live", &ps_r__svp_laser_flicker_live, 0.0f, 1.0f);
	CMD4(CCC_Integer, "r__svp_nearblur_scatter", &ps_r__svp_nearblur_scatter, 0, 1);
	CMD4(CCC_Integer, "r__svp_authored_optics", &ps_r__svp_authored_optics, 0, 1);
	CMD4(CCC_Integer, "r__svp_measured_optics", &ps_r__svp_measured_optics, 0, 1);
	CMD4(CCC_Integer, "r__svp_reflex_capture", &ps_r__svp_reflex_capture, 0, 1); // svp hybrid reflex through the objective camera
	CMD4(CCC_Integer, "r__svp_chroma", &ps_r__svp_chroma, 0,
		1); // svp keep authored chromatic aberration on glass, zoom scaled (0 = stripped)
	// user knob, the workbench global lens slider writes it live
	CMD4(CCC_Float, "r__svp_field_curve", &ps_r__svp_field_curve, 0.0f, 3.0f);
	CMD4(CCC_Float, "r__svp_vignette_strength", &ps_svp_vignette_strength, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_vignette_low", &ps_svp_vignette_low, 0.f, 0.9f);
	CMD4(CCC_Float, "r__svp_vignette_high", &ps_svp_vignette_high, 0.f, 0.9f);
	CMD4(CCC_Integer, "r__svp_field_stop", &ps_r__svp_field_stop, 0, 1); // svp ocular field stop rim vignette (0 = off)
	CMD4(CCC_Float, "r__svp_rain_optic", &ps_r__svp_rain_optic, 0.0f, 3.0f); // svp rain droplets on the objective (0 = off)
	CMD4(CCC_Float, "r__svp_rain_debug", &ps_r__svp_rain_debug, 0.0f,
		3.0f); // svp force scope rain, value = density stand-in (0 = live weather)
	CMD4(CCC_Integer, "r__svp_uv_debug", &ps_r__svp_uv_debug, 0, 2); // svp sample coordinate display
	CMD4(CCC_Float, "r__svp_sharpen", &ps_r__svp_sharpen, 0.0f, 2.0f); // svp contrast-adaptive sharpen (0 = off, 1 = the old maximum, up to 2)
	CMD4(CCC_Integer, "r__svp_taa", &ps_r__svp_taa, 0, 1); // scope view TAA under an upscaler
	CMD4(CCC_Integer, "r__svp_lens_after_upscale", &ps_r__svp_lens_after_upscale, 0, 1); // PiP lens at display size after the upscaler; needs vid_restart (its display twins are made when the renderer starts)
	CMD4(CCC_Float, "r__svp_lens_body_motion", &ps_r__svp_lens_body_motion, 0.0f, 1.0f); // lens image: scope body motion share (A/B)
	CMD4(CCC_Integer, "r__svp_fg_reticle_mask", &ps_r__svp_fg_reticle_mask, 0, 1); // FG shows the scope reticle from the real frame
	CMD3(CCC_Token, "r__svp_scope_res", &ps_r__svp_scope_res, svp_scope_res_token); // scope image size vs the lens on screen
	CMD4(CCC_Float, "r__svp_fg_lens_motion", &ps_r__svp_fg_lens_motion, 0.0f, 2.0f); // DLSS + frame generation lens motion (0 = off, 1 = exact)
	CMD4(CCC_SvpInternalFloat, "r__svp_sharpen_falloff", &ps_r__svp_sharpen_falloff, 0.0f, 1.0f);
	CMD4(CCC_SvpInternalFloat, "r__svp_sharpen_inner", &ps_r__svp_sharpen_inner, 0.0f, 1.0f);
	CMD4(CCC_SvpInternalFloat, "r__svp_nvg_bleach", &ps_r__svp_nvg_bleach, 0.0f, 1.0f);
	CMD4(CCC_SvpInternalFloat, "r__svp_nvg_sensitivity", &ps_r__svp_nvg_sensitivity, 0.1f, 4.0f);
	CMD4(CCC_Integer, "r__svp_nvg_objective", &ps_r__svp_nvg_objective, 0, 1);
	CMD4(CCC_Integer, "r__svp_prewarm", &ps_r__svp_prewarm, 0, 1); // build the SVP target at level start, not on the first aim
	CMD4(CCC_Integer, "r__svp_target_grow", &ps_r__svp_target_grow, 0, 1); // reuse a bigger square SVP target instead of rebuilding per lens
	CMD4(CCC_Integer, "r__svp_weapon_continuity", &ps_r__svp_weapon_continuity, 0, 1);
	CMD4(CCC_Integer, "r__svp_clipon", &ps_r__svp_clipon, 0, 1);
	CMD4(CCC_Integer, "r__svp_cull", &ps_r__svp_cull, 0, 1); // svp frustum cull the scope geometry (1 = on)
	CMD4(CCC_Integer, "r__svp_skip_motionblur", &ps_r__svp_skip_motionblur, 0, 1); // svp skip motion blur on the scope
	CMD4(CCC_Integer, "r__svp_skip_hud_distort", &ps_r__svp_skip_hud_distort, 0, 1); // svp skip hud-layer distortion on the scope
	CMD4(CCC_Integer, "r__svp_wpn_dof", &ps_r__svp_wpn_dof, 0, 1); // svp sss weapon dof while scoped
	CMD4(CCC_Integer, "r__svp_emissive", &ps_r__svp_emissive, 0, 1); // svp self-illum in the scope image
	CMD4(CCC_Integer, "r__svp_skip_ssr", &ps_r__svp_skip_ssr, 0, 2); // svp scope reflections level (0 expensive, 1 regular, 2 cheapest)
	CMD4(CCC_Integer, "r__svp_skip_volumetric", &ps_r__svp_skip_volumetric, 0, 1); // svp skip volumetric lights on the scope
	CMD4(CCC_Integer, "r__svp_skip_grass", &ps_r__svp_skip_grass, 0, 1); // svp skip grass/details on the scope
	CMD4(CCC_Integer, "r__svp_grass_cull", &ps_r__svp_grass_cull, 0, 1); // svp cone-cull the scope grass slot ranges
	CMD4(CCC_Integer, "r__svp_sss_sun", &ps_r__svp_sss_sun, 0, 1); // svp SSS sun contact shadows on the scope
	CMD4(CCC_Integer, "r__svp_light_cull", &ps_r__svp_light_cull, 0, 1); // svp cone-cull the mirrored light blends (1 = on)
	CMD4(CCC_Integer, "r__scope_debug", &scope_debug, 0, 4);
#endif
}

// Tracks paths expected during ordinary scoped play
namespace
{
struct svp_ledger_row
{
	const char* name;
	const u32* counter; // session latch
	const int* gate_i; // int cvar gate, nonzero = on (null skips this test)
	const float* gate_f; // float cvar gate, > thr = on (null skips this test)
	float gate_thr;
	const int* skip_i; // int cvar that bypasses the path, nonzero = off (null skips this test)
};
static const svp_ledger_row s_svp_ledger[] = {
	{ "cull_reject", &svp_ledger_cull_reject, &ps_r__svp_cull, nullptr, 0.f, nullptr },
	{ "ssa_culled", &svp_ledger_ssa_culled, nullptr, &ps_r__svp_cull_ssa, 0.f, nullptr },
	{ "cull_reject_ident", &svp_ledger_cull_reject_ident, &ps_r__svp_cull, nullptr, 0.f, nullptr },
	{ "lights_mirrored", &svp_ledger_lights_mirrored, &ps_r__svp_light_cull, nullptr, 0.f, nullptr },
	{ "lights_skipped", &svp_ledger_lights_skipped, &ps_r__svp_light_cull, nullptr, 0.f, nullptr },
	{ "lod_scale", &svp_ledger_lod_scale, nullptr, &ps_r__svp_lod, 0.f, nullptr },
	{ "distort_guard", &svp_ledger_distort_guard, nullptr, nullptr, 0.f, nullptr },
	{ "disc_latch", &svp_ledger_disc_latch, nullptr, &ps_r__svp_adaptive_res, 0.f, nullptr },
	{ "fwd_keep", &svp_ledger_fwd_keep, nullptr, nullptr, 0.f, nullptr },
	{ "grass_cull", &svp_ledger_grass_cull, &ps_r__svp_grass_cull, nullptr, 0.f, &ps_r__svp_skip_grass },
};
}

// prints [SVP-LEDGER] once per session, a gate on with its latch still zero is a maybe-inert path
void svp_ledger_sweep()
{
	u32 checked = 0;
	u32 inert = 0;
	for (const svp_ledger_row& r : s_svp_ledger)
	{
		const bool on =
			(r.gate_i ? (*r.gate_i != 0) : true) && (r.gate_f ? (*r.gate_f > r.gate_thr) : true) && (r.skip_i ? (*r.skip_i == 0) : true);
		if (!on)
			continue;
		++checked;
		if (*r.counter == 0)
		{
			PipMsg("[SVP-LEDGER] INERT? %s gate on counter zero", r.name);
			++inert;
		}
	}
	if (inert == 0)
		PipMsg("[SVP-LEDGER] ledger ok (%u checked)", checked);
	else
		PipMsg("[SVP-LEDGER] %u inert of %u checked", inert, checked);
}
