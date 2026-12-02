#include "stdafx.h"
#include "r4.h"
#include "svp_target.h"
#include "svp_target_size.h"
#include "svp_stats.h"
#include "../../xrEngine/igame_persistent.h"

extern int ps_r__svp_flat_window;
extern Fvector4 ps_s3ds_param_3;
extern float ps_r__svp_adaptive_res;
extern int ps_r__svp_adaptive_grow;

namespace
{
svp::TargetSettings target_settings()
{
	return {ps_r__svp_dlss != 0, ps_r__svp_flat_window && (int)ps_s3ds_param_3.y == 8,
		ps_r__svp_adaptive_grow != 0, ps_r__svp_adaptive_res,
		ps_r__svp_supersample, ps_r__svp_render_scale, svp_scope_res_scale()};
}

// pip the lens composite lands in the MAIN target's rt_Color, and with an upscaler that target
// is created at dlss::RenderHeight() (r4_rendertarget.cpp), not at the display height. Size the
// SVP against the extent that actually carries it, or the scope renders pixels the composite
// throws away (2x linear / ~4x area at DLSS Performance).
u32 svp_composite_height()
{
	return dlss::RenderHeight(); // == Device.dwHeight with no upscaler, so this stays a no-op there
}

// pip svp_disc_px is measured against TargetMain->Width/Height, i.e. DISPLAY px (svp_optics.cpp),
// so it must be brought into composite space before r__svp_adaptive_res multiplies it - otherwise
// the margin asks for a disc the composite cannot show and the shrink never fires.
float svp_composite_scale()
{
	const u32 display_h = Device.dwHeight;
	if (!display_h)
		return 1.f;
	return float(svp_composite_height()) / float(display_h);
}

svp::TargetFrame target_frame()
{
	const u32 composite_h = svp_composite_height();
	return {composite_h >> 1, composite_h,
		Device.m_SecondViewport.svp_disc_applied * svp_composite_scale(),
		Device.m_SecondViewport.svp_panel_aspect,
		Device.m_SecondViewport.svp_disc_applied,
		RImplementation.TargetMain ? RImplementation.TargetMain->Height : Device.dwHeight};
}
}

// pip ~CRenderTarget sets the SHARED $user$material texture's surface to null (it is created by name,
// so every target points the same texture at its own surface). Deleting the SVP target alone left the
// main view without its material lookup; point it back at the main target's surface (purpl.ball)
static void drop_svp_target(CRenderTarget*& target)
{
	xr_delete(target);
	CRenderTarget* main = RImplementation.TargetMain;
	if (main && main->t_material && main->t_material_surf)
		main->t_material->surface_set(main->t_material_surf);
}

u32 svp_render_extent()
{
	return svp::RenderExtent(target_settings(), target_frame());
}

void svp_target_wh(u32& svp_w, u32& svp_h)
{
	const auto size = svp::Size(target_settings(), target_frame());
	svp_w = size.width;
	svp_h = size.height;
}

// pip the size a full PiP lens asks for, for the per-load prewarm: a big scope's lens disc is about 0.6 of
// the display height (Walter's log, 4K DLSS Balanced, Scope Resolution Performance: biggest aimed targets
// 736 px at Super Sampling 1.0 and 1152 px at 1.53, i.e. a 1270-1300 px disc). Built on the loading screen
// at this size, the grow-only target (r__svp_target_grow) is big enough for the first aim, so a canted
// sight -> PiP switch no longer rebuilds the whole target set mid-aim (a 2-3 s pause right after a load or
// map change while VRAM is near its budget). Not bigger: a reused grow-only target renders every scope at
// the target's size, so a larger prewarm would make every scope cost more than the biggest one needs.
static const float svp_prewarm_lens_share = 0.60f;
static svp::TargetSize svp_prewarm_size()
{
	svp::TargetFrame frame = target_frame();
	const float lens = svp_prewarm_lens_share * float(frame.displayCap);
	if (frame.displayDisc < lens)
	{
		frame.displayDisc = lens;
		frame.disc = lens * svp_composite_scale();
	}
	return svp::Size(target_settings(), frame);
}

// pip allocate the square SVP target the first time an SVP pass runs, with PiP off this is never
// called so the SVP RTs cost nothing, the scene render uses svp_render_extent (half the composite
// height at gate 0, i.e. the upscaler's render extent, or the display height with no upscaler)
void CRender::EnsureTargetSVP(bool prewarm)
{
	if (TargetMain)
		TargetMain->EnsureScopeShaders(); // pip load the lens glue shaders on first aim (idempotent)
	u32 svp_w, svp_h;
	if (prewarm)
	{
		const auto size = svp_prewarm_size();
		svp_w = size.width;
		svp_h = size.height;
	}
	else
		svp_target_wh(svp_w, svp_h);
	// the menu settings the size comes from: a change rebuilds at the exact new size, so lowering
	// Scope Resolution or supersample applies live even with r__svp_target_grow
	static float s_built_ss = -1.f, s_built_res = -1.f;
	const bool settings_same = s_built_ss == ps_r__svp_supersample && s_built_res == svp_scope_res_scale();
	if (TargetSVP)
	{
		// pip recreate if the DLSS gate flipped (gbuffer + rt_secondVP UAV change at gate != 0) or the
		// supersample / panel-aspect changed the size, so r__svp_supersample applies live (no vid_restart).
		// r__svp_target_grow keeps a big enough square target across lens sizes (Scope Resolution sizes
		// per lens: a rebuild was a hitch on most aims, 6 in one session).
		const bool gate_ok = ((ps_r__svp_dlss != 0) == TargetSVP->m_svp_dlss_built);
		const bool size_ok = svp::Reusable({TargetSVP->Width, TargetSVP->Height}, {svp_w, svp_h},
			ps_r__svp_target_grow != 0 && settings_same);
		if (gate_ok && size_ok)
			return;
		drop_svp_target(TargetSVP);
	}
	s_built_ss = ps_r__svp_supersample;
	s_built_res = svp_scope_res_scale();
	TargetSVP = xr_new<CRenderTarget>("svp", svp_w, svp_h);
	// CHK_DX is a no-op so a VRAM-exhausted creation fails silently, never keep a half-built target
	const bool svp_rt_ok = TargetSVP->rt_secondVP && TargetSVP->rt_secondVP->pSurface
		&& TargetSVP->rt_baseRT && TargetSVP->rt_baseRT->pRT
		&& TargetSVP->rt_baseZB && TargetSVP->rt_baseZB->pZRT
		&& TargetSVP->rt_Color && TargetSVP->rt_Color->pRT
		&& TargetSVP->rt_Position && TargetSVP->rt_Position->pRT;
	if (!svp_rt_ok)
	{
		Msg("! [SVP-ALLOC] SVP target creation FAILED (out of VRAM?), scope pass disabled");
		drop_svp_target(TargetSVP);
		return;
	}
	Device.m_SecondViewport.dlss_reset_next = true; // pip DLSS history reset, SVP surface (re)created incl. res change
	// one line per build in pip.log with r__svp_diag (a build is a hitch: match it to a stutter)
	if (ps_r__svp_diag)
		PipMsg("[SVP-ALLOC] svp=%ux%u frame=%u %s (base=%u composite_h=%u display_h=%u aspect=%.2f supersample=%.2f dlss=%d)",
			svp_w, svp_h, Device.dwFrame, Device.m_SecondViewport.IsSVPActive() ? "aimed" : "not-aimed",
			svp_composite_height() >> 1, svp_composite_height(), Device.dwHeight,
			Device.m_SecondViewport.svp_panel_aspect, ps_r__svp_supersample, ps_r__svp_dlss);
}

// optic epoch of the last settled disc learn, svp_disc_px belongs to this optic
static u32 s_disc_px_epoch = 0;
u32 svp_disc_epoch() { return s_disc_px_epoch; }

// Shared by stock PiP and the Reference optical image.
void svp_track_disc(u32 width, u32 height)
{
	// latch the on-screen eyepiece disc px for adaptive SVP resolution, learn only the
	// settled aimed disc so a raise transient or quick peek never freezes a partial value
	if (RImplementation.TargetSVP && Device.m_SecondViewport.eyepiece.radius > EPS)
	{
		auto& vpd = Device.m_SecondViewport;
		const Fmatrix& MH = Device.mFullTransformHud;
		auto toPx = [&](const Fvector& wp, float& sx, float& sy)
		{
			const float x = wp.x * MH._11 + wp.y * MH._21 + wp.z * MH._31 + MH._41;
			const float y = wp.x * MH._12 + wp.y * MH._22 + wp.z * MH._32 + MH._42;
			const float w = wp.x * MH._14 + wp.y * MH._24 + wp.z * MH._34 + MH._44;
			const float iw = (fabsf(w) > 1e-6f) ? 1.0f / w : 0.0f;
			sx = (x * iw * 0.5f + 0.5f) * (float)width;
			sy = (1.0f - (y * iw * 0.5f + 0.5f)) * (float)height;
		};
		Fvector ei, li;
		li.set(vpd.eyepiece.radius, 0.f, 0.f);
		vpd.eyepiece.m_W.transform_tiny(ei, li);
		float cx, cy, ix, iy;
		toPx(vpd.eyepiece.m_W.c, cx, cy);
		toPx(ei, ix, iy);
		const float disc = 2.0f * sqrtf((ix - cx) * (ix - cx) + (iy - cy) * (iy - cy)); // on-screen disc diameter px
		// weapon raise factor, 1 only when fully aimed, gates learning to the settled pose
		const float rot = (g_pGamePersistent && g_pGamePersistent->m_pGShaderConstants)
			? g_pGamePersistent->m_pGShaderConstants->hud_params.x
			: 0.f;
		// subscribe to the optic epoch, a swap under the jump threshold still re-learns the
		// new optic's disc, the epoch is consumed only after a settled re-learn
		const bool disc_epoch_swap = (vpd.svp_optic_epoch != s_disc_px_epoch);
		if (disc > 1.f && disc == disc && rot > 0.999f) // settled, ignore NaN / degenerate
		{
			float& latched = vpd.svp_disc_px;
			const float prev_latched = latched;
			if (latched <= 0.f || disc > latched + 24.f || disc_epoch_swap) // first settle, a jump, or an optic swap
				latched = disc;
			else if (disc < latched * 0.85f) // big drop, swapped to a smaller optic
				latched = disc;
			if (latched != prev_latched)
			{
				if (ps_r__svp_stats)
					++svp_stats_disc_latch;
				svp_ledger_disc_latch = 1;
			} // overlay + ledger proof the latch moved
			s_disc_px_epoch = vpd.svp_optic_epoch;
		}
		static u32 s_svpres_t = 0;
		if (ps_r__svp_diag && disc > 1.f && Device.dwTimeGlobal - s_svpres_t > 700)
		{
			s_svpres_t = Device.dwTimeGlobal;
			const u32 sres = RImplementation.TargetSVP->Width;
			extern float g_pip_scope_magnification;
			extern float ps_r__svp_adaptive_res;
			// the disc is measured in display px, but the lens composites at the upscaler's render
			// extent, so overrender has to be judged against the disc the composite can carry
			const float disc_c = disc * svp_composite_scale();
			const float lin = (float)sres / disc_c;
			PipMsg("[SVP-RES] mag=%.1f svp=%ux%u disc=%.0fpx composite_disc=%.0fpx latch=%.0f adapt=%.2f overrender=%.2fx_linear %.2fx_area",
				g_pip_scope_magnification, sres, sres, disc, disc_c, vpd.svp_disc_px, ps_r__svp_adaptive_res, lin, lin * lin);
		}
	}
}
