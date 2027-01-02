#include "stdafx.h"
#ifdef XR_DX12_BRIDGE
#include "Dlss/FrameGeneration.h"
#endif
#include "r4_rendertarget.h"
#include "svp_optics.h"
#include "svp_stats.h"
#include "../../xrEngine/CustomHUD.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"

void CRenderTarget::u_calc_tc_noise(Fvector2& p0, Fvector2& p1)
{
	CTexture* T = RCache.get_ActiveTexture(2);
	VERIFY2(T, "Texture #3 in noise shader should be setted up");
	u32 tw = iCeil(float(T->get_Width()) * param_noise_scale + EPS_S);
	u32 th = iCeil(float(T->get_Height()) * param_noise_scale + EPS_S);
	VERIFY2(tw && th, "Noise scale can't be zero in any way");

	// calculate shift from FPSes
	im_noise_time -= Device.fTimeDelta;
	if (im_noise_time < 0)
	{
		im_noise_shift_w = ::Random.randI(tw ? tw : 1);
		im_noise_shift_h = ::Random.randI(th ? th : 1);
		float fps_time = 1 / param_noise_fps;
		while (im_noise_time < 0) im_noise_time += fps_time;
	}

	u32 shift_w = im_noise_shift_w;
	u32 shift_h = im_noise_shift_h;
	float start_u = (float(shift_w) + .5f) / (tw);
	float start_v = (float(shift_h) + .5f) / (th);
	u32 _w = Device.dwWidth;
	u32 _h = Device.dwHeight;
	u32 cnt_w = _w / tw;
	u32 cnt_h = _h / th;
	float end_u = start_u + float(cnt_w) + 1;
	float end_v = start_v + float(cnt_h) + 1;

	p0.set(start_u, start_v);
	p1.set(end_u, end_v);
}

void CRenderTarget::u_calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1)
{
	// Calculate ordinaty TCs from blur and SS
	float tw = float(dwWidth);
	float th = float(dwHeight);
	if (dwHeight != Device.dwHeight) param_blur = 1.f;
	Fvector2 shift, p0, p1;
	shift.set(.5f / tw, .5f / th);
	shift.mul(param_blur);
	p0.set(.5f / tw, .5f / th).add(shift);
	p1.set((tw + .5f) / tw, (th + .5f) / th).add(shift);

	// Calculate Duality TC
	float shift_u = param_duality_h * .5f;
	float shift_v = param_duality_v * .5f;

	r0.set(p0.x, p0.y);
	r1.set(p1.x - shift_u, p1.y - shift_v);
	l0.set(p0.x + shift_u, p0.y + shift_v);
	l1.set(p1.x, p1.y);
}

BOOL CRenderTarget::u_need_PP()
{
	bool _blur = (param_blur > 0.001f);
	bool _gray = (param_gray > 0.001f);
	bool _noise = (param_noise > 0.001f);
	bool _dual = (param_duality_h > 0.001f) || (param_duality_v > 0.001f);

	// bool	_menu_pp= g_pGamePersistent?g_pGamePersistent->OnRenderPPUI_query():false;

	bool _cbase = false;
	{
		int _r = color_get_R(param_color_base);
		_r = _abs(_r - int(0x7f));
		int _g = color_get_G(param_color_base);
		_g = _abs(_g - int(0x7f));
		int _b = color_get_B(param_color_base);
		_b = _abs(_b - int(0x7f));
		if (_r > 2 || _g > 2 || _b > 2) _cbase = true;
	}
	bool _cadd = false;
	{
		//int		_r	= color_get_R(param_color_add)	;
		//int		_g	= color_get_G(param_color_add)	;
		//int		_b	= color_get_B(param_color_add)	;
		//if (_r>2 || _g>2 || _b>2)	_cadd	= true	;
		int _r = _abs((int)(param_color_add.x * 255));
		int _g = _abs((int)(param_color_add.y * 255));
		int _b = _abs((int)(param_color_add.z * 255));
		if (_r > 2 || _g > 2 || _b > 2) _cadd = true;
	}
	return _blur || _gray || _noise || _dual || _cbase || _cadd || u_need_CM();
}

bool CRenderTarget::u_need_CM()
{
	return (param_color_map_influence > 0.001f);
}

struct TL_2c3uv
{
	Fvector4 p;
	u32 color0;
	u32 color1;
	Fvector2 uv [3];
	IC void set(float x, float y, u32 c0, u32 c1, float u0, float v0, float u1, float v1, float u2, float v2)
	{
		p.set(x, y, EPS_S, 1.f);
		color0 = c0;
		color1 = c1;
		uv[0].set(u0, v0);
		uv[1].set(u1, v1);
		uv[2].set(u2, v2);
	}
};

ref_rt& CRenderTarget::PostprocessColor()
{
	return dlss::Configured() ? rt_dlss_post_color : (RImplementation.o.dx10_msaa ? rt_Generic : rt_Color);
}

ref_rt& CRenderTarget::PostprocessSource()
{
	return dlss::Configured() ? rt_dlss_post_source : rt_Generic_0;
}

// Fills the zero motion-vector pixels the shader pack left with camera-only
// vectors rebuilt from the scene depth; the SSS buffer stays untouched.
ref_rt& CRenderTarget::phase_upscaler_camera_mv()
{
	if (this != RImplementation.TargetMain || !s_upscaler_camera_mv || !rt_upscaler_camera_mv
		|| ps_r__upscaler_camera_mv <= 0 || !dlss::Active())
		return rt_ssfx_motion_vectors;

	D3D_VIEWPORT saved[1];
	UINT savedCount = 1;
	HW.pContext->RSGetViewports(&savedCount, saved);

	u_setrt(rt_upscaler_camera_mv, nullptr, nullptr, nullptr);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	set_viewport_size(HW.pContext, float(dlss::RenderWidth()), float(dlss::RenderHeight()));
	u32 offset;
	const float w = float(dlss::RenderWidth()), h = float(dlss::RenderHeight());
	FVF::TL* vertices = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	vertices[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	vertices[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	vertices[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	vertices[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	RCache.set_Element(s_upscaler_camera_mv->E[0]);
	RCache.set_c("upscaler_camera_mv_mode", float(ps_r__upscaler_camera_mv), 0.f, 0.f, 0.f);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);

	HW.pContext->RSSetViewports(savedCount, saved);
	if (!reported_camera_mv)
	{
		reported_camera_mv = true;
		Msg("[Upscaler] camera MV fallback active: mode=%d%s", ps_r__upscaler_camera_mv,
			ps_r__upscaler_camera_mv == 1 ? " (filling zero vectors)" : " (camera-only)");
	}
	return rt_upscaler_camera_mv;
}

// DLSS and frame generation read the main motion vectors. Inside a True PiP lens they hold only the
// scope model's own motion, so while panning aimed the magnified image moves far but is reported as
// still: DLSS smears the lens and frame generation only blends it between real frames. This adds the
// scope view's image motion over the lens mesh, mapped from scope-view UV to screen through the mesh
// UV gradient (svp_lens_motion.ps). Main target, scoped frames only; called from the late lens pass
// in svp_optics.cpp, where the lens meshes are still listed.
void CRenderTarget::phase_svp_lens_motion()
{
	// DX11 too: DLSS reconstructs the lens from these vectors there as well. Without them a DX11 scope
	// showed its raw render-resolution image (blocky, flickering leaves); only the frame generation
	// check is DX12-only.
#if defined(USE_DX11)
#ifdef XR_DX12_BRIDGE
	const bool fg_reads_motion = fg::NeedsSceneInputs();
#else
	const bool fg_reads_motion = false;
#endif
	if (this != RImplementation.TargetMain || !Device.true_pip_on || !Device.m_SecondViewport.IsSVPActive())
		return;
	// The Post-Upscale Lens slot runs after reconstruction, where the vectors are display-size twins
	// that neither DLSS nor frame generation reads; phase_combine wrote them before the upscale.
	if (upscaler_post)
		return;
	// Scoped frames only from here; the first reason the pass is skipped is logged on each change.
	const char* skipped = nullptr;
	if (ps_r__svp_fg_lens_motion <= 0.f) skipped = "r__svp_fg_lens_motion 0";
	else if (RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()) skipped = "no lens mesh this frame";
	else if (!RImplementation.TargetSVP) skipped = "no scope target";
	else if (!dlss::Active() && !fg_reads_motion) skipped = "neither DLSS nor frame generation reads motion";
	else
	{
		EnsureScopeShaders();
		if (!s_svp_lens_motion) skipped = "svp_lens_motion shader missing";
		else if (!rt_upscaler_camera_mv || !rt_ssfx_motion_vectors) skipped = "no scratch motion target";
		else if (rt_upscaler_camera_mv->dwWidth != rt_ssfx_motion_vectors->dwWidth ||
			rt_upscaler_camera_mv->dwHeight != rt_ssfx_motion_vectors->dwHeight)
			skipped = "scratch motion target size differs";
	}
	if (skipped != lens_motion_skipped)
	{
		lens_motion_skipped = skipped;
		if (skipped) Msg("[DLSS FG] True PiP lens motion skipped: %s", skipped);
		else Msg("[DLSS FG] True PiP lens motion active (r__svp_fg_lens_motion %.2f)", ps_r__svp_fg_lens_motion);
	}
	// Once per frame: a second run would copy the already-corrected vectors and add the motion twice.
	if (skipped || lens_motion_frame == Device.dwFrame)
		return;
	lens_motion_frame = Device.dwFrame;

	// Into the scene's motion buffer, so DLSS reconstructs the lens with its real motion as well as
	// frame generation. This runs in the late lens pass, after motion blur; with DLSS on, TAA does not
	// read the buffer. The shader reads a copy (the scratch camera-MV target, rewritten later by
	// phase_upscaler_camera_mv) and writes whole vectors, so the glass tag in w is kept.
	HW.pContext->CopyResource(rt_upscaler_camera_mv->pSurface, rt_ssfx_motion_vectors->pSurface);

	D3D_VIEWPORT saved[1];
	UINT savedCount = 1;
	HW.pContext->RSGetViewports(&savedCount, saved);
	u_setrt(rt_ssfx_motion_vectors, nullptr, nullptr, nullptr);
	set_viewport_size(HW.pContext, float(rt_ssfx_motion_vectors->dwWidth), float(rt_ssfx_motion_vectors->dwHeight));
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	const float scale = ps_r__svp_fg_lens_motion, body = ps_r__svp_lens_body_motion;
	const float iw = 1.f / float(rt_ssfx_motion_vectors->dwWidth), ih = 1.f / float(rt_ssfx_motion_vectors->dwHeight);
	draw_scope(s_svp_lens_motion, [scale, body, iw, ih]()
	{
		RCache.set_c("scope_phase", 0);
		RCache.set_c("svp_lens_motion", iw, ih, scale, body);
		RCache.set_ColorWriteEnable();
	});
	// The caller (svp_optics.cpp lens composite) rebinds its targets.
	HW.pContext->RSSetViewports(savedCount, saved);
#endif
}

bool CRenderTarget::ScopeAfterUpscale() const
{
	// Only the stock 3DSS branch (render_3DSS_reticles) hands its lenses over; the
	// true-PiP/Reference lens pipeline keeps its own composite in phase_combine and is
	// reconstructed by DLSS with the rest of the scene (phase_svp_lens_motion gives it
	// its motion). s_dlss_scope_resolve never runs for it: the lens meshes are cleared
	// at the main-pass tail, before the DLSS phase.
	return ps_r_upscaler_scope_after && m_is_main_target && dlss::Configured() && s_dlss_display_copy._get() != nullptr;
}

void CRenderTarget::phase_dlss_native_depth(float jitterX, float jitterY, bool lens)
{
	// Scene depth is render-sized and jittered. Reproject it into the existing
	// native depth buffer before drawing unjittered HUD screens. Keep their
	// occlusion by hands/casing; never attach a render-sized DSV to a native RT.
	u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	RCache.set_Geometry(g_combine);
	RCache.set_Element(s_dlss_ui_depth->E[0]);
	RCache.set_c("dlss_ui_depth_params", float(dlss::RenderWidth()) / w,
		float(dlss::RenderHeight()) / h, jitterX, jitterY);
	RCache.set_c("dlss_ui_depth_lens", lens ? 1.f : 0.f, 0.f, 0.f, 0.f);
	RCache.set_ZFunc(D3DCMP_ALWAYS);
	RCache.set_ColorWriteEnable(0);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	RCache.set_ColorWriteEnable();
	RCache.set_CullMode(CULL_CCW);
}

// Redotix99's 3D shader scopes at display resolution, after reconstruction.
// The lens shaders are unchanged: their scene inputs are pointed at display-
// resolution copies for the draw, and screen_res is already the display size.
void CRenderTarget::phase_dlss_scope(float jitterX, float jitterY)
{
	const u32 w = Device.dwWidth, h = Device.dwHeight;
	if (!rt_dlss_scope_color)
	{
		rt_dlss_scope_color.create("$user$dlss_scope_color", w, h, D3DFMT_A16B16G16R16F);
		rt_dlss_scope_heat.create("$user$dlss_scope_heat", w, h, D3DFMT_A8R8G8B8);
	}
	if (!reported_native_scope)
	{
		Msg("[Upscaler] 3D scope lenses drawn after reconstruction: native=%ux%u, scene=%ux%u",
			w, h, dlss::RenderWidth(), dlss::RenderHeight());
		reported_native_scope = true;
	}

	// Magnify the reconstructed frame, not the jittered render-sized one.
	HW.pContext->CopyResource(rt_dlss_scope_color->pSurface, rt_dlss_post_source->pSurface);

	// Thermal/night modes Load positions and heat at display pixel coordinates.
	dlss_display_position(jitterX, jitterY);
	const float fw = float(w), fh = float(h);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, fh, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(fw, fh, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(fw, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_dlss_scope_heat, nullptr, nullptr, nullptr);
	RCache.set_Geometry(g_combine);
	RCache.set_Element(s_dlss_display_copy->E[1]);
	RCache.set_c("dlss_display_copy_params", float(dlss::RenderWidth()) / fw,
		float(dlss::RenderHeight()) / fh, jitterX, jitterY);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);

	phase_dlss_native_depth(jitterX, jitterY, true);
	// Reticles mark stencil 254 and cutouts test it.
	HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_STENCIL, 1.f, 0);

	CTexture* inputs[] = {&*rt_Generic_temp->pTexture, &*rt_Generic_2->pTexture, &*rt_Heat->pTexture};
	ID3DBaseTexture* sources[] = {rt_dlss_scope_color->pSurface, rt_dlss_display_position->pSurface,
		rt_dlss_scope_heat->pSurface};
	ID3DBaseTexture* saved[3];
	for (u32 i = 0; i < 3; ++i)
	{
		saved[i] = inputs[i]->surface_get();
		inputs[i]->surface_set(sources[i]);
	}
	RCache.InvalidateTextures();

#ifdef XR_DX12_BRIDGE
	// Reflex sight reticles over black, for frame generation's HUD-less image.
	// Not the lenses: they magnify the frame.
	// r_dsgraph_render_fg_mask() starts the mask lazily, only when a matching item exists.
	if (FgMaskWanted())
		RImplementation.GMBase.r_dsgraph_render_fg_mask(true);
#endif
	u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RImplementation.render_Reticle();

	for (u32 i = 0; i < 3; ++i)
	{
		inputs[i]->surface_set(saved[i]);
		_RELEASE(saved[i]);
	}
	RCache.InvalidateTextures();
}

// Post-Upscale Lens (docs/adr/0002): the late lens slot of phase_combine (the Reference image, deferred
// glass image, phase_3DSSReticle and the forward physical glass), run after reconstruction at display
// size, before the bloom, DOF, LUT and the installed combine, which then grade the lens with the rest
// of the frame. The post chain's scene targets are already their display-size twins here. The lens
// passes also read rt_Generic_2, rt_Generic_temp and rt_Heat and write the Reference image's two
// scene-extent intermediates: those trade storage with display-size stand-ins for the slot, so the
// passes and their shaders stay unchanged. Depth is the scene depth reprojected to display size,
// with the lenses' widened depth.
void CRenderTarget::phase_lens_after_upscale()
{
	const u32 w = Device.dwWidth, h = Device.dwHeight;
	const float fw = float(w), fh = float(h);
	const auto stand_in = [w, h](ref_rt& rt, LPCSTR name, D3DFORMAT fmt)
	{
		if (rt && (rt->dwWidth != w || rt->dwHeight != h || rt->fmt != fmt))
			rt.destroy();
		if (!rt)
			rt.create(name, w, h, fmt);
	};
	// rt_Generic_0 and rt_Position hold their display-size twins here: the copies below match them.
	stand_in(rt_dlss_lens_temp, "$user$dlss_lens_temp", rt_Generic_0->fmt);
	stand_in(rt_dlss_lens_generic2, "$user$dlss_lens_generic2", rt_Position->fmt);
	stand_in(rt_dlss_lens_heat, "$user$dlss_lens_heat", rt_Heat->fmt);
	stand_in(rt_dlss_lens_ocular, "$user$dlss_lens_ocular", D3DFMT_A16B16G16R16F);
	stand_in(rt_dlss_lens_capture_tc, "$user$dlss_lens_capture_tc", D3DFMT_A16B16G16R16F);
	if (!reported_pip_lens)
	{
		Msg("[Upscaler] Scope lenses drawn after reconstruction, before post-processing: native=%ux%u, scene=%ux%u",
			w, h, dlss::RenderWidth(), dlss::RenderHeight());
		reported_pip_lens = true;
	}

	// The scene without the lens (overlays, glass), a position copy, and heat at display pixels.
	HW.pContext->CopyResource(rt_dlss_lens_temp->pSurface, rt_Generic_0->pSurface);
	HW.pContext->CopyResource(rt_dlss_lens_generic2->pSurface, rt_Position->pSurface);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, fh, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(fw, fh, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(fw, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_dlss_lens_heat, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RCache.set_Geometry(g_combine);
	RCache.set_Element(s_dlss_display_copy->E[1]);
	RCache.set_c("dlss_display_copy_params", float(dlss::RenderWidth()) / fw, float(dlss::RenderHeight()) / fh,
		dlss_post_jitter.x, dlss_post_jitter.y);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);

	phase_dlss_native_depth(dlss_post_jitter.x, dlss_post_jitter.y, true);
	// Reticles mark stencil 254 and cutouts test it.
	HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_STENCIL, 1.f, 0);

	// The Reference intermediates exist once a Reference image was drawn; without one there is
	// nothing to trade, and the pass creates them at this size.
	ref_rt* scene[] = {&rt_Generic_2, &rt_Generic_temp, &rt_Heat, &rt_scope_reference_ocular, &rt_scope_reference_capture_tc};
	ref_rt* display[] = {&rt_dlss_lens_generic2, &rt_dlss_lens_temp, &rt_dlss_lens_heat, &rt_dlss_lens_ocular,
		&rt_dlss_lens_capture_tc};
	bool traded[5] = {};
	for (u32 i = 0; i < 5; ++i)
	{
		traded[i] = (*scene[i])._get() != nullptr;
		if (traded[i])
			(*scene[i])->swap_storage(**display[i]);
	}
	RCache.InvalidateTextures();
	RemapTextures();
	upscaler_post = true;
	set_viewport_size(HW.pContext, fw, fh);

	if (scope_reference_current())
	{
		svp_stats::section_begin(svp_stats::SEC_D_OCULAR);
		phase_scope_reference_ocular();
		svp_stats::section_end(svp_stats::SEC_D_OCULAR);
	}
	if (scope_glass_deferred_current())
		phase_scope_glass_image(); // the optical image over the glass, by the exit pupil's share
	phase_3DSSReticle();
	if (scope_glass_forward_layer_allowed() && prepare_scope_physical_glass())
	{
		u_setrt(rt_Generic_0, nullptr, rt_Position, baseZB);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_Stencil(FALSE);
		RCache.set_ColorWriteEnable();
		svp_stats::section_begin(svp_stats::SEC_D_PHYSGLASS);
		RImplementation.GMBase.r_dsgraph_render_physical_glass(ScopeGlassPass::forward);
		svp_stats::section_end(svp_stats::SEC_D_PHYSGLASS);
	}

	upscaler_post = false;
	for (u32 i = 0; i < 5; ++i)
		if (traded[i])
			(*scene[i])->swap_storage(**display[i]);
	RCache.InvalidateTextures();
	RemapTextures();
	set_viewport_size(HW.pContext, fw, fh);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
}

// Scene positions resampled to display pixels, for passes after reconstruction
// that Load them by pixel coordinate.
void CRenderTarget::dlss_display_position(float jitterX, float jitterY)
{
	// Both phase_dlss_scope and dlss_post_effects can request display-sized positions in the
	// same frame with identical jitter; skip the redundant 4K fullscreen resample when already fresh.
	static u32 s_last_frame = u32(-1);
	static float s_last_jx = 0.f, s_last_jy = 0.f;
	static u32 s_last_w = 0, s_last_h = 0;
	if (rt_dlss_display_position && s_last_frame == Device.dwFrame &&
		s_last_jx == jitterX && s_last_jy == jitterY &&
		s_last_w == Device.dwWidth && s_last_h == Device.dwHeight)
		return;
	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	if (!rt_dlss_display_position)
		rt_dlss_display_position.create("$user$dlss_display_position", Device.dwWidth, Device.dwHeight,
			D3DFMT_A16B16G16R16F);
	s_last_frame = Device.dwFrame;
	s_last_jx = jitterX;
	s_last_jy = jitterY;
	s_last_w = Device.dwWidth;
	s_last_h = Device.dwHeight;
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_dlss_display_position, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RCache.set_Geometry(g_combine);
	RCache.set_Element(s_dlss_display_copy->E[0]);
	RCache.set_c("dlss_display_copy_params", float(dlss::RenderWidth()) / w, float(dlss::RenderHeight()) / h,
		jitterX, jitterY);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

void CRenderTarget::dlss_post_twin(ref_rt& scene, float divisor, int resample)
{
	if (!scene) return;
	string64 name;
	xr_sprintf(name, "$user$dlss_display_%u", u32(dlss_post_twins.size()));
	DlssPostTwin twin{&scene, {}, resample};
	twin.display.create(name, u32(float(Device.dwWidth) / divisor), u32(float(Device.dwHeight) / divisor), scene->fmt);
	dlss_post_twins.push_back(twin);
}

bool CRenderTarget::DlssPostAfterUpscale() const
{
	// Frames that are not reconstructed keep the render-size chain.
	if (dlss_post_twins.empty() || !dlss::Active())
		return false;
	if (dlss_post_frame != Device.dwFrame)
	{
		dlss_post_frame = Device.dwFrame;
		// Post-Upscale Lens (r__svp_lens_after_upscale, docs/adr/0002): every frame takes this order and
		// the lens slot runs after reconstruction at display size (phase_lens_after_upscale), so the
		// order never flips when a scope comes up (the old Laser Fix colour flip).
		// Without it, scoped frames keep the render-size chain. Not scope_3D_fake_enabled: 3DSS for
		// GAMMA sets r__3Dfakescope 1 at game start, so only lens geometry actually drawn says a lens
		// is in use.
		dlss_post_frame_after = ps_r__svp_lens_after_upscale ||
			(!dlss_post_scope_seen && !Device.m_SecondViewport.IsSVPActive());
	}
	return dlss_post_frame_after;
}

// Laser beams are held out of the scene whenever the frame is reconstructed:
// with the post chain, or else over the finished frame like the scope lenses.
bool CRenderTarget::DlssEffectsAfterUpscale() const
{
	return DlssPostAfterUpscale() ||
		(dlss::Active() && s_dlss_display_copy._get() != nullptr && !RImplementation.o.dx10_msaa);
}

// Reconstruct the scene before sunshafts, fog scattering, motion blur, bloom,
// DOF and the LUT. They then run at display resolution and stay out of the
// upscaler's history, so they are no longer reprojected or smeared by it.
void CRenderTarget::dlss_post_upscale()
{
#ifdef XR_DX12_BRIDGE
	fg::CaptureScene(); // main target only: the twins exist only there
#endif
	const auto jitter = dlss::RasterJitter();
	dlss_post_jitter.set(jitter.x, jitter.y);
	ID3DTexture2D* color = rt_Generic_0->pSurface;
	if (dlss_hdr_swapped)
		color = dlss_hdr_encode(0);
	dlss_post_output = dlss::Evaluate(color, phase_upscaler_camera_mv()->pSurface);
	dlss::EndScene();
	if (!reported_post_chain)
	{
		Msg("[Upscaler] Post-processing and volumetric lights drawn after reconstruction: native=%ux%u, scene=%ux%u",
			Device.dwWidth, Device.dwHeight, dlss::RenderWidth(), dlss::RenderHeight());
		reported_post_chain = true;
	}

	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// CAS stays fused into the resolve draw, ahead of bloom, DOF and the LUT.
	const bool sharpen = dlss_post_output && ps_r_dlss_sharpness > 0.0f;
	u_setrt(dlss_post_twins[0].display, nullptr, nullptr, nullptr);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	if (dlss_post_output && dlss_hdr_swapped)
	{
		// Undo the curve and return to display values; CAS is applied in HDR first.
		RCache.set_Element(s_dlss_hdr->E[1]);
		RCache.set_c("dlss_sharpening", sharpen ? ps_r_dlss_sharpness : 0.f, 0.f, 0.f, 0.f);
	}
	else
	{
		RCache.set_Element(s_dlss_copy->E[dlss_post_output ? (sharpen ? 2 : 0) : 4]);
		if (sharpen) RCache.set_c("dlss_sharpening", ps_r_dlss_sharpness, 0.f, 0.f, 0.f);
	}
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);

	for (DlssPostTwin& twin : dlss_post_twins)
	{
		if (twin.resample < 0) continue;
		u_setrt(twin.display, nullptr, nullptr, nullptr);
		RCache.set_Element(s_dlss_display_copy->E[twin.resample]);
		RCache.set_c("dlss_display_copy_params", float(dlss::RenderWidth()) / w,
			float(dlss::RenderHeight()) / h, jitter.x, jitter.y);
		RCache.set_Geometry(g_combine);
		RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	}

	dlss_post_swap();
}

void CRenderTarget::dlss_post_swap()
{
	for (DlssPostTwin& twin : dlss_post_twins)
		(*twin.scene)->swap_storage(*twin.display);
	dlss_post_swapped = true;
	RCache.InvalidateTextures();
}

void CRenderTarget::dlss_post_restore()
{
	if (!dlss_post_swapped) return;
	for (DlssPostTwin& twin : dlss_post_twins)
		(*twin.scene)->swap_storage(*twin.display);
	dlss_post_swapped = false;
	RCache.InvalidateTextures();
}

// The finished scene, still in display values, to linear HDR at render size.
ID3DTexture2D* CRenderTarget::dlss_hdr_encode(u32 element)
{
	const float rw = float(rt_dlss_hdr_input->dwWidth), rh = float(rt_dlss_hdr_input->dwHeight);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, rh, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(rw, rh, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(rw, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_dlss_hdr_input, nullptr, nullptr, nullptr);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RCache.set_Element(s_dlss_hdr->E[element]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	return rt_dlss_hdr_input->pSurface;
}

// Before the scene is combined: until reconstruction it is kept in floating point.
// Restored after the post chain's twins, in reverse order.
void CRenderTarget::dlss_hdr_begin()
{
	if (dlss_hdr_twins.empty() || dlss_hdr_swapped) return;
	for (DlssPostTwin& twin : dlss_hdr_twins)
		(*twin.scene)->swap_storage(*twin.display);
	dlss_hdr_swapped = true;
	RCache.InvalidateTextures();
}

void CRenderTarget::dlss_hdr_restore()
{
	if (!dlss_hdr_swapped) return;
	for (DlssPostTwin& twin : dlss_hdr_twins)
		(*twin.scene)->swap_storage(*twin.display);
	dlss_hdr_swapped = false;
	RCache.InvalidateTextures();
}

// Particles and laser beams held out of the scene, over the reconstructed frame.
// Soft particles and laser dots read the display-size position copy; the depth
// test uses the scene depth reprojected to display resolution. With the post
// chain before reconstruction there are no twins: the beams go over its result,
// after the chain as the scope lenses do.
void CRenderTarget::dlss_post_effects(float jitterX, float jitterY)
{
	const auto& graph = RImplementation.GMBase.RGraph;
	if (graph.mapDlssEffects.empty() && graph.mapDlssHudEffects.empty()) return;
	const bool withPostChain = dlss_post_swapped;
	if (!reported_post_effects)
	{
		Msg("[Upscaler] %s drawn after reconstruction%s: native=%ux%u, scene=%ux%u",
			withPostChain && ps_r_upscaler_particles_after ? "Particles, laser beams and reflex reticles" :
				"Laser beams and reflex reticles",
			withPostChain ? "" : ", after post-processing", Device.dwWidth, Device.dwHeight,
			dlss::RenderWidth(), dlss::RenderHeight());
		reported_post_effects = true;
	}

	ID3DBaseTexture* position = nullptr;
	if (!withPostChain)
	{
		dlss_display_position(jitterX, jitterY);
		position = rt_Position->pTexture->surface_get();
		rt_Position->pTexture->surface_set(rt_dlss_display_position->pSurface);
		RCache.InvalidateTextures();
	}

	phase_dlss_native_depth(jitterX, jitterY);
	// When the PiP lens was already composited before reconstruction, SCOPE_PHASE_CUSTOM_DEPTH
	// wrote depth=1.0 over the glass for DOF. Stamp the eyepiece's true rmNear depth into the
	// scratch native depth buffer (color writes off) so 1x main-view HUD lasers and dots depth-reject
	// over the PiP glass while continuing to draw normally everywhere outside the scope disc.
	auto& pipLensMask = RImplementation.GMBase.RGraph.mapDlssPipLensMask;
	if (!withPostChain && this == RImplementation.TargetMain && !pipLensMask.empty()
		&& Device.true_pip_on && Device.m_SecondViewport.IsSVPActive())
	{
		EnsureScopeShaders();
		auto& scopeMap = RImplementation.GMBase.RGraph.mapScopeHUDSorted;
		auto savedScopeMap = std::move(scopeMap);
		scopeMap = std::move(pipLensMask);
		u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_Stencil(FALSE);
		draw_scope(s_scope_depth_write, []()
		{
			RCache.set_c("scope_phase", 0);
			RCache.set_c("scope_depth_value", 0.f);
			RCache.set_Z(TRUE);
			RCache.set_ZFunc(D3DCMP_LESSEQUAL);
			RCache.set_ColorWriteEnable(0);
		});
		scopeMap = std::move(savedScopeMap);
		pipLensMask.clear();
		RCache.set_ColorWriteEnable();
		RCache.set_Z(TRUE);
		RCache.set_ZFunc(D3DCMP_LESSEQUAL);
	}
#ifdef XR_DX12_BRIDGE
	// The beams again over black, for frame generation's HUD-less image.
	if (FgMaskWanted())
		RImplementation.GMBase.r_dsgraph_render_fg_mask(false);
#endif
	u_setrt(withPostChain ? rt_Generic_0 : rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RImplementation.GMBase.r_dsgraph_render_dlss_effects();

	if (position)
	{
		rt_Position->pTexture->surface_set(position);
		_RELEASE(position);
		RCache.InvalidateTextures();
	}
}

bool CRenderTarget::DlssSunshaftMaskOverTime() const
{
	// After reconstruction (display-size history), or before it with the post chain there
	// (render-size history, main target only: only it creates the history, so scope
	// frames and the scope target never take this path).
	return s_dlss_sunshaft_mask._get() != nullptr && ps_r_upscaler_sunshafts == UPSCALER_SUNSHAFTS_SMOOTHED &&
		(dlss_post_swapped || (dlss_sunshaft_history_render && dlss::Active() && !Device.m_SecondViewport.IsSVPFrame()));
}

// This frame's mask is in rt_sunshafts_1; the blurs read the result from rt_sunshafts_0.
// Offset is the phase's full-screen quad.
void CRenderTarget::dlss_sunshaft_mask(u32 Offset)
{
	// A gap in the frames means stale history. Scope views skip every other frame.
	const bool restart = Device.dwFrame - dlss_sunshaft_frame > 2;
	dlss_sunshaft_frame = Device.dwFrame;
	const u32 next = dlss_sunshaft_history ^ 1;

	u_setrt(rt_sunshafts_0, rt_dlss_sunshaft_history[next], nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_Element(s_dlss_sunshaft_mask->E[dlss_sunshaft_history]);
	RCache.set_c("dlss_sunshaft_params", restart ? 1.f : 0.1f, 0.f, 0.f, 0.f);
	RCache.set_c("m_current", Matrix_current);
	RCache.set_c("m_previous", Matrix_previous);
	RCache.set_Geometry(g_KD);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	dlss_sunshaft_history = next;
}

bool CRenderTarget::DlssVolumetricOverTime() const
{
	return dlss_post_swapped && dlss_volumetric_history_available && !RImplementation.o.dx10_msaa &&
		ps_r_upscaler_sunshafts == UPSCALER_SUNSHAFTS_SMOOTHED;
}

// Blends this frame's volumetric lights into the display-size history, unjittered,
// and puts the result in place of rt_Generic_2 for the combine. Returns the
// surface to put back afterwards.
ID3DBaseTexture* CRenderTarget::dlss_volumetric_over_time(float jitterX, float jitterY)
{
	dlss_volumetric_history_create();
	// A gap in the frames means stale history. Scope views skip every other frame.
	const bool restart = !dlss_volumetric_frame || Device.dwFrame - dlss_volumetric_frame > 2;
	dlss_volumetric_frame = Device.dwFrame;
	const u32 next = dlss_volumetric_history ^ 1;

	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_dlss_volumetric_history[next], nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RCache.set_Geometry(g_combine);
	RCache.set_Element(s_dlss_volumetric_history->E[dlss_volumetric_history]);
	RCache.set_c("dlss_volumetric_history_params", restart ? 1.f : 0.1f,
		jitterX / float(dlss::RenderWidth()), jitterY / float(dlss::RenderHeight()), 0.f);
	RCache.set_c("m_current", Matrix_current);
	RCache.set_c("m_previous", Matrix_previous);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	dlss_volumetric_history = next;

	ID3DBaseTexture* raw = rt_Generic_2->pTexture->surface_get();
	rt_Generic_2->pTexture->surface_set(rt_dlss_volumetric_history[next]->pSurface);
	RCache.InvalidateTextures();
	return raw;
}

void CRenderTarget::phase_dlss_postprocess()
{
	// With the post chain after reconstruction, the scene targets hold its display-size result.
	const bool postAfterUpscale = dlss_post_swapped;
	dlss::Offset sceneJitter{dlss_post_jitter.x, dlss_post_jitter.y};
	bool dlssOutput = dlss_post_output;
	// The stock TAA path excludes the already-composited PiP lens. Keep that
	// contract with temporal upscalers too, without overwriting glass tags in
	// the motion buffer (NVG and physical-glass consumers still need those).
	// (shared "Bodycam DLSS Scope Fix"; main-target guard added because this tree's
	// dlss::Configured() does not check the target itself)
	// Never with the post chain after reconstruction: phase_combine keeps scope frames on the old order.
	const bool resolveScope = !postAfterUpscale && dlss::Configured() && this == RImplementation.TargetMain &&
		rt_dlss_scope_mask && s_dlss_scope_resolve && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive() &&
		!RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty();
	if (resolveScope)
	{
		EnsureScopeShaders();
		const float clear[4] = {0, 0, 0, 0};
		HW.pContext->ClearRenderTargetView(rt_dlss_scope_mask->pRT, clear);
		u_setrt(rt_dlss_scope_mask, nullptr, nullptr, nullptr);
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);
		draw_scope(s_svp_taa_stamp, []()
		{
			RCache.set_c("scope_phase", 0);
			RCache.set_ColorWriteEnable();
		});
		// Unbind the mask before sampling it after reconstruction.
		u_setrt(rt_Color, nullptr, nullptr, nullptr);
	}
	// HDR input with the post chain before reconstruction: only its result is converted.
	const bool hdrResolve = !postAfterUpscale && m_is_main_target && dlss::HdrInput() && dlss::Active();
	// Before EndScene, which ends dlss::Active(): the scene held the beams back on this.
	const bool effectsAfterPost = !postAfterUpscale && DlssEffectsAfterUpscale();
	if (!postAfterUpscale)
	{
#ifdef XR_DX12_BRIDGE
		// Main target only. fg::CaptureScene guards with IsSVPFrame(), but upstream
		// reaches this function for the main target alone, while our base also runs
		// it for the SVP/scope target - and that is a different test from the
		// m_render_pass_is_svp one phase_combine uses to gate phase_pp.
		if (m_is_main_target)
			fg::CaptureScene();
#endif
		sceneJitter = dlss::RasterJitter();
		dlssOutput = dlss::Evaluate(hdrResolve ? dlss_hdr_encode(2) : rt_Color->pSurface, phase_upscaler_camera_mv()->pSurface);
		dlss::EndScene();
	}
	if (!dlss::Configured()) return;

	// Separate display-resolution overlay buffers. Never feed screen-locked
	// distortion, NV noise or fake scopes back into the scene's DLSS history.
	u_setrt(rt_dlss_post_source, nullptr, nullptr, nullptr);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	u32 offset;
	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	FVF::TL* vertices = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	vertices[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	vertices[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	vertices[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	vertices[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	// Fuse optional CAS into the existing resolve draw: no extra target or copy.
	// Zero retains the original copy shader; fallback/scope frames are unsharpened.
	// After an earlier reconstruction this only copies the post chain's result.
	const bool sharpen = !postAfterUpscale && dlssOutput && ps_r_dlss_sharpness > 0.0f;
	// r_upscaler_debug: 1 shows the upscaler's input, 2 its motion vectors. DLSS
	// still evaluates, so its history stays valid when the view is switched off.
	const u32 element = ps_r_upscaler_debug == 1 ? (postAfterUpscale ? 4 : 1) : ps_r_upscaler_debug == 2 ? 3 :
		!postAfterUpscale && dlssOutput ? (sharpen ? 2 : 0) : 1;
	// The debug views read the render-size scene targets.
	if (ps_r_upscaler_debug == 1 || ps_r_upscaler_debug == 2) dlss_post_restore();
	if (hdrResolve && (element == 0 || element == 2))
	{
		// Undo the curve and return to display values; CAS is applied in HDR first.
		RCache.set_Element(s_dlss_hdr->E[1]);
		RCache.set_c("dlss_sharpening", sharpen ? ps_r_dlss_sharpness : 0.f, 0.f, 0.f, 0.f);
	}
	else
	{
		RCache.set_Element(s_dlss_copy->E[element]);
		if (element == 2) RCache.set_c("dlss_sharpening", ps_r_dlss_sharpness, 0.f, 0.f, 0.f);
	}
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	dlss_post_restore();
	dlss_hdr_restore();

	if (resolveScope && dlssOutput)
	{
		RCache.set_Element(s_dlss_scope_resolve->E[0]);
		RCache.set_c("dlss_scope_jitter", sceneJitter.x / dlss::RenderWidth(),
			sceneJitter.y / dlss::RenderHeight(), 0.f, 0.f);
		RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	}

	// Without the post chain after reconstruction, laser beams go over its result.
	// Before the scope lenses, which magnify them with the rest of the frame.
	if (effectsAfterPost)
		dlss_post_effects(sceneJitter.x, sceneJitter.y);
	RImplementation.GMBase.RGraph.mapDlssPipLensMask.clear();

	// 3D scope lenses magnify the frame around them. In the scene the zoom also
	// magnified the jitter and was reconstructed with the world's motion vectors.
	// render_3DSS_reticles left them for this frame; render_Reticle consumes the map.
	if (dlss_scope_frame == Device.dwFrame && !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
		phase_dlss_scope(sceneJitter.x, sceneJitter.y);
	dlss_scope_frame = u32(-1);

#ifdef XR_DX12_BRIDGE
	// Reflex sight reticles drawn in the scene: again over black, at display
	// resolution without jitter, for frame generation's HUD-less image.
	if (!RImplementation.GMBase.RGraph.mapFgReticles.empty())
	{
		ID3DRenderTargetView* target = RCache.get_RT();
		ID3DDepthStencilView* depth = RCache.get_ZB();
		phase_dlss_native_depth(sceneJitter.x, sceneJitter.y);
		if (fg_mask_begin())
			RImplementation.GMBase.r_dsgraph_render_fg_reticles();
		RImplementation.GMBase.RGraph.mapFgReticles.clear();
		RCache.set_RT(target);
		RCache.set_RT(nullptr, 1);
		RCache.set_RT(nullptr, 2);
		RCache.set_ZB(depth);
	}
#endif

	// Lens flares are additive, depth-free sprites that cover the HUD. In the scene
	// they would be reprojected with the hands' motion vectors and reconstructed as
	// blocks, so draw them here at display resolution without jitter.
	// Main view only. Upstream reaches this path solely for the main target; our
	// base also runs the DLSS postprocess for the SVP/scope target, and drawing
	// flares there replaces the bound geometry mid-pass and faults in phase_pp.
	if (m_is_main_target && ps_r2_anomaly_flags.test(R2_AN_FLAG_FLARES) && ps_r2_heatvision == 0)
		g_pGamePersistent->Environment().RenderFlares();

	// Only defer direct UI draws when wearable surfaces were found in this view.
	// A normal weapon/device must not trigger an additional native depth pass.
	const bool renderHudUi = RImplementation.GMBase.RGraph.hasNativeHudAttachments &&
		g_hud && g_hud->RenderActiveItemUIQuery();
	if (renderHudUi || !RImplementation.GMBase.RGraph.mapHUDNativeUi.empty())
	{
		if (!reported_native_ui)
		{
			Msg("[Upscaler] HUD UI drawn after reconstruction: native=%ux%u, scene=%ux%u, meshes=%u, item_ui=%u",
				Device.dwWidth, Device.dwHeight, dlss::RenderWidth(), dlss::RenderHeight(),
				unsigned(RImplementation.GMBase.RGraph.mapHUDNativeUi.size()), unsigned(renderHudUi));
			reported_native_ui = true;
		}
		// Reproject the render-sized scene depth into the native depth buffer
		// before drawing the unjittered HUD screens.
		u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
		// The flares above replace the geometry, so re-make the fullscreen quad --
		// but only where the flares actually ran. Upstream reaches this path for the
		// main target alone; our base also runs it for the SVP/scope target, where
		// the quad from the resolve draw above is still bound, as it was before this
		// merge. Taking a second lock there is new behaviour on a path upstream
		// never exercises, and that path is where phase_pp faults.
		u32 uiOffset = offset;
		if (m_is_main_target)
		{
			FVF::TL* uiQuad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, uiOffset);
			uiQuad[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
			uiQuad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
			uiQuad[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
			uiQuad[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
			RCache.Vertex.Unlock(4, g_combine->vb_stride);
			// Upstream added this bind for the fresh quad; pre-merge this block
			// relied on the geometry already bound, which is what the SVP path
			// still needs here.
			RCache.set_Geometry(g_combine);
		}
		RCache.set_Element(s_dlss_ui_depth->E[0]);
		RCache.set_c("dlss_ui_depth_params", float(dlss::RenderWidth()) / w,
			float(dlss::RenderHeight()) / h, sceneJitter.x, sceneJitter.y);
		RCache.set_c("dlss_ui_depth_lens", 0.f, 0.f, 0.f, 0.f); // exact edges, not the lenses' widened depth
		RCache.set_ZFunc(D3DCMP_ALWAYS);
		RCache.set_ColorWriteEnable(0);
		RCache.Render(D3DPT_TRIANGLELIST, uiOffset, 0, 4, 0, 2);
		RCache.set_ColorWriteEnable();
		RCache.set_CullMode(CULL_CCW);
		RImplementation.GMBase.r_dsgraph_render_native_ui(renderHudUi);
	}

	if (ps_r2_mask_control.x > 0)
	{
		phase_gasmask_dudv();
		if (ps_r2_drops_control.x > 0) phase_gasmask_drops();
	}
	// These read the post chain's blur, which only its display-size twins hold.
	const bool overlaysReadPost = postAfterUpscale && (ps_r2_nightvision > 0 || ps_r2_heatvision > 0 || scope_fake_enabled);
	if (overlaysReadPost) dlss_post_swap();
	if (ps_r2_nightvision > 0) phase_nightvision();
	if (ps_r2_heatvision > 0) phase_heatvision();
	if (scope_fake_enabled) phase_fakescope();
	if (overlaysReadPost) dlss_post_restore();
}

void CRenderTarget::phase_pp()
{
	phase_dlss_postprocess();
	// combination/postprocess
#ifdef XR_DX12_BRIDGE
	// Backstop only. The real crash here was NOT a null RTV: HW.secret_pBaseRT
	// held a one-time UpdateViews snapshot of m_slots[...].view11 while the
	// bridge rotates and releases that view every frame, so SetActive restored
	// a FREED pointer into HW.pBaseRT and d3d11.dll faulted reading it (read of
	// 0x16D; the log's teardown line read refCount:pBaseRT 0xF999999A, i.e.
	// dangling, not null - which is why this test never fired). Fixed by having
	// AcquirePresentationFrame track the snapshot, and by nulling it at the
	// release sites. Keep this guard for the window where it is legitimately
	// null; the next AcquirePresentationFrame republishes a valid view.
	if (!HW.pBaseRT)
	{
		static bool reported = false;
		if (!reported) { Msg("! [DX12 bridge] no presentation RTV this frame; skipping phase_pp"); reported = true; }
		return;
	}
#endif
	u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT,NULL,NULL, HW.pBaseZB);
	RImplementation.rmNormal();
	//	Element 0 for for normal post-process
	//	Element 4 for color map post-process
	bool bCMap = u_need_CM();
	//RCache.set_Element	(s_postprocess->E[bCMap ? 4 : 0]);
	if (dlss::Configured())
	{
		RCache.set_Element(s_dlss_postprocess->E[bCMap ? 4 : 0]);
	}
	else if (!RImplementation.o.dx10_msaa)
	{
		//		RCache.set_Shader	(s_postprocess	);
		RCache.set_Element(s_postprocess->E[bCMap ? 4 : 0]);
	}
	else
	{
		//		RCache.set_Shader( s_postprocess_msaa );
		RCache.set_Element(s_postprocess_msaa->E[bCMap ? 4 : 0]);
	}

	int gblend = clampr(iFloor((1 - param_gray) * 255.f), 0, 255);
	int nblend = clampr(iFloor((1 - param_noise) * 255.f), 0, 255);
	u32 p_color = subst_alpha(param_color_base, nblend);
	u32 p_gray = subst_alpha(param_color_gray, gblend);
	Fvector p_brightness = param_color_add;
	// Msg				("param_gray:%f(%d),param_noise:%f(%d)",param_gray,gblend,param_noise,nblend);
	// Msg				("base: %d,%d,%d",	color_get_R(p_color),		color_get_G(p_color),		color_get_B(p_color));
	// Msg				("gray: %d,%d,%d",	color_get_R(p_gray),		color_get_G(p_gray),		color_get_B(p_gray));
	// Msg				("add:  %d,%d,%d",	color_get_R(p_brightness),	color_get_G(p_brightness),	color_get_B(p_brightness));

	// Draw full-screen quad textured with our scene image
	u32 Offset;
	float _w = float(Device.dwWidth);
	float _h = float(Device.dwHeight);

	Fvector2 n0, n1, r0, r1, l0, l1;
	u_calc_tc_duality_ss(r0, r1, l0, l1);
	u_calc_tc_noise(n0, n1);

	// Fill vertex buffer
	float du = ps_r1_pps_u, dv = ps_r1_pps_v;
	TL_2c3uv* pv = (TL_2c3uv*)RCache.Vertex.Lock(4, g_postprocess.stride(), Offset);
	pv->set(du + 0, dv + float(_h), p_color, p_gray, r0.x, r1.y, l0.x, l1.y, n0.x, n1.y);
	pv++;
	pv->set(du + 0, dv + 0, p_color, p_gray, r0.x, r0.y, l0.x, l0.y, n0.x, n0.y);
	pv++;
	pv->set(du + float(_w), dv + float(_h), p_color, p_gray, r1.x, r1.y, l1.x, l1.y, n1.x, n1.y);
	pv++;
	pv->set(du + float(_w), dv + 0, p_color, p_gray, r1.x, r0.y, l1.x, l0.y, n1.x, n0.y);
	pv++;
	RCache.Vertex.Unlock(4, g_postprocess.stride());

	// Actual rendering
	static shared_str s_brightness = "c_brightness";
	static shared_str s_colormap = "c_colormap";
	RCache.set_c(s_brightness, p_brightness.x, p_brightness.y, p_brightness.z, 0);
	RCache.set_c(s_colormap, param_color_map_influence, param_color_map_interpolate, 0, 0);
	RCache.set_Geometry(g_postprocess);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}
