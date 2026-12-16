#include "stdafx.h"
#include "../../xrCore/perf_slow_event.h"
#include "r4.h"
#include "svp_target.h"
#include "svp_target_size.h"
#include "svp_stats.h"
#include "svp_optics.h"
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

// half the main view's display height per side; UPSCALER: Device.dwHeight is the render size during the main scene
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
	PERF_SCOPE("svp_target_prepare", "EnsureTargetSVP", Device.dwFrame);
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
	const bool svp_rt_ok = TargetSVP->rt_secondVP && TargetSVP->rt_secondVP->pSurface && TargetSVP->rt_baseRT &&
		TargetSVP->rt_baseRT->pRT && TargetSVP->rt_baseZB && TargetSVP->rt_baseZB->pZRT && TargetSVP->rt_Color &&
		TargetSVP->rt_Color->pRT && TargetSVP->rt_Position && TargetSVP->rt_Position->pRT;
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

// flat-panel V-crop: (svp W/H) / panel aspect. 1 when the SVP already matches the panel (non-square path,
// no crop needed); 1/aspect when the SVP is square (fallback)
float svp_panel_vcrop()
{
	const CRenderTarget* T = RImplementation.TargetSVP;
	const float aspect = Device.m_SecondViewport.svp_panel_aspect;
	return (T && T->Height > 0 && aspect > 0.01f) ? ((float)T->Width / (float)T->Height) / aspect : 1.f;
}

// optic generation of the last settled disc learn, svp_disc_px belongs to this optic
static u32 s_disc_px_epoch = 0;
u32 svp_disc_epoch()
{
	return s_disc_px_epoch;
}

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
		const float rot =
			(g_pGamePersistent && g_pGamePersistent->m_pGShaderConstants) ? g_pGamePersistent->m_pGShaderConstants->hud_params.x : 0.f;
		// the settled disc of the current optic, the epoch is consumed by the settled learn; the target
		// applies it only at ADS-in or an optic swap, so following every settled frame never resizes mid-ADS
		if (disc > 1.f && disc == disc && rot > 0.999f) // settled, ignore NaN / degenerate
		{
			float& latched = vpd.svp_disc_px;
			const u32 optic = vpd.RenderOpticConfig().generation;
			const bool relearn = latched <= 0.f || optic != s_disc_px_epoch; // first settle or a new optic
			latched = disc;
			if (relearn)
			{
				if (ps_r__svp_stats)
					++svp_counters.disc_latch;
				svp_ledger_disc_latch = 1;
			} // overlay + ledger proof the latch moved
			s_disc_px_epoch = optic;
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

// set all per-viewport camera globals from an explicit view/proj/proj_hud
// called by SetActive, the main path still uses on_idle
void CRender::SetMatrices(Fmatrix view, Fmatrix projection, Fmatrix projection_hud)
{
	Device.mView.set(view);
	Device.mProject.set(projection);
	Device.mProjectHud.set(projection_hud);
	Device.mFullTransform.mul(Device.mProject, Device.mView);
	Device.mFullTransformHud.mul(Device.mProjectHud, Device.mView);

	Device.mInvView.invert(view);
	Device.mInvProject.invert(projection);
	Device.mInvProjectHud.invert(projection_hud);
	D3DXMatrixInverse((D3DXMATRIX*)&Device.mInvFullTransform, 0, (D3DXMATRIX*)&Device.mFullTransform);

	Device.vCameraPosition = Device.mInvView.c;
	Device.vCameraDirection = Device.mInvView.k;
	Device.vCameraTop = Device.mInvView.j;
	Device.vCameraRight = Device.mInvView.i;

	Device.vCameraPosition_saved.set(Device.vCameraPosition);
	Device.mView_saved.set(Device.mView);
	Device.mProject_saved.set(Device.mProject);
	Device.mFullTransform_saved.set(Device.mFullTransform);

	float fFov, fAspect, _;
	projection.decompose_projection(fFov, fAspect, _, _);
	Device.fFOV = rad2deg(fFov);
	Device.fASPECT = fAspect;

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.prepare_matrices();
}

void CRender::ResetSVPHistory()
{
	if (TargetMain)
		TargetMain->m_taa_seed_history = true;
	if (TargetSVP)
		TargetSVP->m_taa_seed_history = true;
	Device.m_SecondViewport.dlss_reset_next = true; // pip SVP DLSS history reset (kept SVP DLSS)

	if (TargetSVP)
	{
		Device.matrices_previous[1] = Device.matrices[1];
		TargetSVP->Matrix_current.set(Device.matrices[1].mProject);
		TargetSVP->Matrix_previous.set(Device.matrices[1].mProject);
		TargetSVP->Position_previous.set(Device.m_SecondViewport.svp_cam_pos);

		// invalid depth rejects every old screen space sample
		if (TargetSVP->rt_ssfx_prevPos)
		{
			FLOAT invalid_depth[4] = { 0.f, 0.f, -0.001f, 0.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_prevPos->pRT, invalid_depth);
		}
		if (TargetSVP->rt_ssfx_ao)
		{
			FLOAT neutral_ao[4] = { 1.f, 1.f, 1.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_ao->pRT, neutral_ao);
		}
		if (TargetSVP->rt_ssfx_il)
		{
			FLOAT neutral_il[4] = { 0.f, 0.f, 0.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_il->pRT, neutral_il);
		}
		if (TargetSVP->rt_ssfx_ssr)
		{
			FLOAT neutral_ssr[4] = { 0.f, 0.f, 0.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_ssr->pRT, neutral_ssr);
		}

		if (TargetSVP->rt_ssfx_water && g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
		{
			const Fvector3& fc = g_pGamePersistent->Environment().CurrentEnv->fog_color;
			FLOAT neutral_water[4] = { fc.x, fc.y, fc.z, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_water->pRT, neutral_water);
		}
	}
}

#if USE_DX11
// surface_set recreates the shader view, so an alias that already holds this surface is skipped:
// it keeps a reference, so an equal pointer is the same live resource.
void CRenderTarget::RemapTextures()
{
	for (auto& r : RenderTargetRemaps)
		if (!r.first->surface_is(r.second->pSurface))
			r.first->surface_set(r.second->pSurface);
}

void CRenderTarget::SetActive(bool force)
{
	const bool isMain = this == RImplementation.TargetMain;
	if (isMain)
	{
		// main restores from the persistent swapchain RTV/DSV, not HW.pBaseRT, which SetActive
		// clobbers per target so re-reading it would capture the SVP RT and freeze the screen
		baseRT = HW.secret_pBaseRT;
		baseZB = HW.secret_pBaseZB;
	}
	HW.pBaseRT = baseRT;
	HW.pBaseZB = baseZB;

	if (!force && RImplementation.Target == this)
	{
		RemapTextures();
		return;
	}

	auto m = Device.matrices[isMain ? 0 : 1];
	if (g_pGamePersistent)
	{
		g_pGamePersistent->m_pGShaderConstants->hud_params.w = !isMain;
		Device.m_SecondViewport.m_render_pass_is_svp = !isMain;
		RImplementation.SetMatrices(m.mView, m.mProject, m.mProjectHud);
		if (isMain) // F8: the main HUD transform pairs with HUD-frame matrices
			Device.mFullTransformHud.mul(Device.mProjectHud, Device.mViewHud);
	}
	RImplementation.Target = this;
	// the scope pass renders at its own size, never upscaled: no main-view upscaler mip bias
	dlss::SelectMipBias(!isMain);

	RImplementation.ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);

	Device.dwWidth = Width;
	Device.dwHeight = Height;
	Device.fASPECT = (float)Height / (float)Width;
	Device.fWidth_2 = Width >> 1;
	Device.fHeight_2 = Height >> 1;

	// the bind cache keys on STextureList/CTexture identity (R_Backend set_Textures), so the
	// surface_set remap below is invisible to it, a full invalidate forces every RT/texture/
	// matrix/constant to re-bind for this viewport (non-MT calls RCache.Invalidate here too)
	RCache.Invalidate();

	// point the stock-named textures at this viewport's RTs (restore for the main)
	RemapTextures();

	// Under an upscaler the main scene targets are render-sized while Width/Height stay at display
	// size. A mid-frame switch back to the main target (after the SVP pass, the bodycam Reference
	// Image, the stock PiP image) must restore the RENDER-size viewport: with the display-size one,
	// every later full-screen pass draws into only the top-left part of the render-size targets and
	// the upscaler shows that part magnified ("Corner Zoom", 2x at DLSS Performance). Outside the
	// DLSS scene RenderScreenWidth() is Device.dwWidth (= Width, set above), so this is a no-op there.
	if (isMain)
		set_viewport_size(HW.pContext, (float)RenderScreenWidth(), (float)RenderScreenHeight());
	else
		set_viewport_size(HW.pContext, (float)Width, (float)Height);
	RCache.set_RT(baseRT, 0);
	RCache.set_RT(nullptr, 1);
	RCache.set_RT(nullptr, 2);
	RCache.set_RT(nullptr, 3);
	RCache.set_ZB(baseZB);
}

#endif
