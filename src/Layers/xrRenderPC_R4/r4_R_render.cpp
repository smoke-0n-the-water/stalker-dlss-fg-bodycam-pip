#include "stdafx.h"
#include "../../xrEngine/peak_volumetric_debug.h"
#include "../../xrEngine/igame_persistent.h"
#include "../xrRender/FBasicVisual.h"
#include "../../xrEngine/customhud.h"
#include "rt/probe_light.h"
#include "../../xrEngine/xr_object.h"
#include "../xrRender/SkeletonCustom.h"
#include "../../xrParticles/ParticlesAsyncManager.h"

#include "../xrRender/QueryHelper.h"
#include "../../Include/xrAPI/xrAPI.h"          // pip DRender, the debug-line backend for the scope_debug world overlay
#include "../../Include/xrRender/DebugRender.h" // pip IDebugRender::add_lines
#include "../xrRender/SkeletonX.h"              // pip CSkeletonX for the skinned lens bone transform
#include "svp_optics.h"
#include "svp_camera.h"                         // pip svpCamera + the hud geometry snapshot
#include "svp_lens_lighting.h"
#include "scope_vslr_renderer.h"
#include "svp_stats.h"                          // pip per-viewport render-stats overlay


#include	"../xrRender/dxRenderDeviceRender.h"
#include "../xrRenderDX10/dx10GpuTimeline.h"

// Frame spike log (r__spike_log 1): main-thread render time of each frame split into the main scene
// search, sun shadows and lights, logged when a frame takes well over the recent average.
FrameSpikeTimes g_spike;
namespace
{
FrameSpikeTimes s_spike_prev;
float s_spike_avg = 0.f;
u32 s_spike_next_ms = 0;
u32 s_spike_lines = 0;
u32 s_spike_minute_ms = 0;

void spike_frame_begin()
{
	if (g_spike.frame == Device.dwFrame)
		return;
	const FrameSpikeTimes& f = g_spike;
	if (ps_r__spike_log && f.frame)
	{
		const u32 now = Device.dwTimeGlobal;
		if (now >= s_spike_minute_ms)
		{
			s_spike_lines = 0;
			s_spike_minute_ms = now + 60000;
		}
		if (s_spike_avg > 0.f && f.render_ms > 8.f && f.render_ms > s_spike_avg * 1.6f && now >= s_spike_next_ms && s_spike_lines < 30)
		{
			Msg("* [FrameSpike] frame %u: render %.1f ms (avg %.1f), frame %.1f ms | scene search %.1f, sun %.1f, lights %.1f (shadow maps %u, %u redrawn into the cache, %u drawn without it), turn %.0f deg",
				f.frame, f.render_ms, s_spike_avg, Device.fTimeDelta * 1000.f, f.traverse_ms, f.sun_ms, f.lights_ms, f.smaps, f.cache_builds, f.cache_misses, f.turn_deg);
			s_spike_next_ms = now + 200;
			++s_spike_lines;
		}
		s_spike_avg = s_spike_avg > 0.f ? s_spike_avg * 0.95f + f.render_ms * 0.05f : f.render_ms;
	}
	static Fvector s_last_dir = { 0.f, 0.f, 1.f };
	const float c = _max(-1.f, _min(1.f, s_last_dir.dotproduct(Device.vCameraDirection)));
	s_last_dir = Device.vCameraDirection;
	g_spike = FrameSpikeTimes();
	g_spike.frame = Device.dwFrame;
	g_spike.turn_deg = rad2deg(acosf(c));
}
}

namespace
{
bool ui_3d_icon_atlas_active = false;
Fmatrix ui_3d_icon_project_saved;
Fmatrix ui_3d_icon_full_transform_saved;
}

#if XRCORE_PROFILER == PROFILER_OPTICK
extern CRender::_stats g_prof_stats_tagged;
#endif

void CRender::render_menu()
{
	PIX_EVENT(render_menu);
	//	Globals
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();

	// Main Render
	{
		Target->u_setrt(dlss::Configured() ? Target->rt_dlss_post_source : Target->rt_Generic_0, 0, 0, HW.pBaseZB); // LDR RT
		rmNormal();
		g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
	}

	// Distort
	{
		FLOAT ColorRGBA[4] = {127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 127.0f / 255.0f};
		const ref_rt& distort = dlss::Configured() ? Target->rt_dlss_post_color : Target->rt_Generic_1;
		Target->u_setrt(distort, 0, 0, HW.pBaseZB); // Now RT is a distortion mask
		HW.pContext->ClearRenderTargetView(distort->pRT, ColorRGBA);
		g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
	}

	// Actual Display
	Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, dlss::SceneDepth());
	RCache.set_Shader(Target->s_menu);
	RCache.set_Geometry(Target->g_menu);

	Fvector2 p0, p1;
	u32 Offset;
	auto C = color_rgba(255, 255, 255, 255);
	float _w = float(RenderScreenWidth());
	float _h = float(RenderScreenHeight());
	float d_Z = EPS_S;
	float d_W = 1.f;
	p0.set(.5f / _w, .5f / _h);
	p1.set((_w + .5f) / _w, (_h + .5f) / _h);

	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, Target->g_menu->vb_stride, Offset);
	pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
	pv++;
	pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
	pv++;
	pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
	pv++;
	pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
	pv++;
	RCache.Vertex.Unlock(4, Target->g_menu->vb_stride);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

extern u32 g_r;

void CRender::Render()
{
	spike_frame_begin();
	CTimer spike_render_timer;
	spike_render_timer.Start();
	struct SpikeRenderScope
	{
		CTimer& t;
		~SpikeRenderScope() { g_spike.render_ms += t.GetElapsed_ms_f(); }
	} spike_render_scope{ spike_render_timer };
	// r__shader_reload swaps shaders here, on the thread that draws with them.
	dxRenderDeviceRender::Instance().Resources->ServiceShaderReload();
	if (ps_pfx_volumetric_debug)
	{
		g_peak_volumetric_debug.Begin(Device.dwFrame);
		g_peak_volumetric_debug.dx11Seen = true;
	}
	PIX_EVENT_C(CRender_Render, dx10_marker_frame);
	dx10_annotate_frame();
	dlss::EndScene();
	GMBase.RGraph.mapHUDNativeUi.clear(); // Never retain packets across views/menu/reset.
	GMBase.RGraph.mapDlssEffects.clear();
	GMBase.RGraph.mapDlssHudEffects.clear();
	GMBase.RGraph.hasNativeHudAttachments = false;
	CDSGraphManager::bus_live_bits = ShaderBus::mask_live_bits(&CDSGraphManager::bus_layer_bits, &CDSGraphManager::bus_hidden_bits, &CDSGraphManager::bus_forward_bits);
	// tagged world items keep their queue 0 packets for the mask pass after the scene
	GMBase.bus_mask_on = CDSGraphManager::bus_live_bits && Target->rt_bus_mask && !Device.m_SecondViewport.IsSVPFrame();
	if (!GMBase.bus_mask_on || !Target->rt_bus_mask_layer)
		CDSGraphManager::bus_layer_bits = 0;
	if (!GMBase.bus_mask_on || !Target->rt_bus_cover_mask)
	{
		CDSGraphManager::bus_hidden_bits = 0;
		CDSGraphManager::bus_forward_bits = 0;
	}

	rmNormal();

	bool _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;
	if (_menu_pp)
	{
		dlss::EndScene(true);
		render_menu();
		return;
	};

	IMainMenu* pMainMenu = g_pGamePersistent ? g_pGamePersistent->m_pMainMenu : 0;
	bool bMenu = pMainMenu ? pMainMenu->CanSkipSceneRendering() : false;

	if (!(g_pGameLevel && g_hud)
		|| bMenu)
	{
		dlss::EndScene(true);
		Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, dlss::SceneDepth());
		return;
	}

	// pip the scope lens shaders build with the level's first frame, not on the first aim; here, where shader
	// creation is serialized with rendering (the level loader's thread would race the loading screen)
	if (scope_svp_enabled && TargetMain)
		TargetMain->EnsureScopeShaders();
	probe_light::OnFrame();

	if (m_bFirstFrameAfterReset)
	{
		UpdateSSFXTerrain_Textures = true;
		m_sun_frame[0] = m_sun_frame[1] = m_sun_frame[2] = 0;

		for (light* L : v_all_lights)//critical!!!
			L->m_moving_frames = 0;

		m_bFirstFrameAfterReset = false;
		return;
	}

	// lock one optic route for every scope consumer this frame
	Device.m_SecondViewport.LatchOpticConfig(
		Device.dwFrame, Device.m_SecondViewport.GetSVPSession());

	// pip svp render-stats frame boundary, self-gates to nothing when r__svp_stats is 0
	svp_stats::frame_begin();
	svp_stats::section_begin(svp_stats::SEC_FRAME);

	if ((Device.dwFrame % (u32)ps_r__tex_evict_interval) == 0)
		dxRenderDeviceRender::Instance().Resources->EvictStalledTextures();
	dxRenderDeviceRender::Instance().Resources->ResidencyFrame();

	//.	VERIFY					(g_pGameLevel && g_pGameLevel->pHUD);

	dlss::BeginScene();
	Target->phase_bus(ShaderBus::stage_frame);

	// Configure
	RImplementation.o.distortion = FALSE; // disable distorion
	Fcolor sun_color = ((light*)Lights.sun_adapted._get())->color;
	BOOL bSUN = ps_r2_ls_flags.test(R2FLAG_SUN) && (u_diffuse2s(sun_color.r, sun_color.g, sun_color.b)>EPS) && !Core.ParamsData.test(ECoreParams::r4_dev);
	if (o.sunstatic) bSUN = FALSE;
	// Msg						("sstatic: %s, sun: %s",o.sunstatic?;"true":"false", bSUN?"true":"false");

	// HOM
	ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
    HOM.MT_RENDER();

	//******* Main calc - DEFERRER RENDERER
	phase = PHASE_NORMAL;
	
	/*if (RImplementation.o.ssfx_core) // SSS23: DEPRECATED
	{
		// HUD Masking rendering
		FLOAT ColorRGBA[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
		HW.pContext->ClearRenderTargetView(Target->rt_ssfx_hud->pRT, ColorRGBA);

		Target->u_setrt(Target->rt_ssfx_hud, NULL, NULL, HW.pBaseZB);
		r_dsgraph_render_hud(true);

		// Reset Depth
		HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_DEPTH, 1.0f, 0);
	}*/

    // pip cpu cost of the main graph traverse plus capture, read by the fps audit overlay
    {
        const bool timed = ps_r__svp_stats != 0;
        CTimer capture_timer;
        if (timed) capture_timer.Start();
        CTimer spike_timer;
        spike_timer.Start();
        GMBase.traverse(RImplementation.pLastSector, ViewBase, Device.vCameraPosition, Device.mFullTransform);
        GMBase.r_dsgraph_capture_static();
        GMBase.r_dsgraph_capture_dynamic();
        g_spike.traverse_ms += spike_timer.GetElapsed_ms_f();
        if (timed) svp_counters.capture_base_ms = capture_timer.GetElapsed_ms_f();
    }

	resetScopeLens();

	// PiP owns viewport replay and shared-light scheduling.
	renderViewports(bSUN);
}

void CRender::renderGBuffer(bool clearGraph)
{
	// label the pass so the SVP (scope) gbuffer is distinguishable from the main one in a capture
	PIX_EVENT_F("RENDER_GBUFFER[%s]", Target == TargetMain ? "MAIN" : "SVP");
	Device.dwViewport++; // pip per-viewport cache counter

	// pip cull the SVP geometry to the scope cone, the captured graph is main frustum so the SVP would
	// otherwise resubmit the whole world through a cone that sees a fraction
	const bool svp_pass = (Target == TargetSVP) && Device.true_pip_on;
	const bool svp_cull = svp_pass && ps_r__svp_cull;
	// the grass bracket below arms off the same matrix so it is built for the whole scope pass
	Fmatrix svp_full;
	if (svp_pass)
		svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
	beginScopeCulls(svp_pass, svp_cull, svp_full);

	phase = PHASE_NORMAL;
	if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_PREP);
	Target->phase_scene_prepare(); // clears + binds this viewport's gbuffer and depth

    if (RImplementation.o.ssfx_motionvectors)
    {
        PIX_EVENT(DEFER_SKY_MVECTORS);
        Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), 0, 0, Target->rt_ssfx_motion_vectors->pRT, 0); // active viewport dims (brodrigz parity)

        FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        HW.pContext->ClearRenderTargetView(Target->rt_ssfx_motion_vectors->pRT, ColorRGBA);

        RCache.set_Stencil(FALSE);
        g_pGamePersistent->Environment().RenderSky(true);

        RCache.Index.Flush();
        RCache.Vertex.Flush();

        RCache.set_xform_world(Fidentity);
    }

	if (ps_r2_ls_flags.test(R2FLAG_TERRAIN_PREPASS))
	{
		Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), NULL, NULL, NULL, !RImplementation.o.dx10_msaa ? Target->u_SceneDepth() : Target->rt_MSAADepth->pZRT);
	}

	if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_PREP);
	//******* Main render :: PART-0	-- first
	{
		PIX_EVENT_C(DEFER_PART0_SPLIT, dx10_marker_gbuffer);
		// level, SPLIT
		Target->phase_scene_begin();
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_STATIC);
		GMBase.r_dsgraph_render_static(0, clearGraph);
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_STATIC);
		const bool bus_mask = (Target == TargetMain) && GMBase.bus_mask_runs();
		if (bus_mask)
			GMBase.r_dsgraph_bus_keep_xforms();
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_DYNAMIC);
		GMBase.r_dsgraph_render_dynamic(0, clearGraph && !bus_mask);
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_DYNAMIC);

		if (RImplementation.o.ssfx_ice)
		{
			HW.pContext->CopyResource(Target->rt_ssfx_temp->pSurface, Target->rt_Color->pSurface);
			HW.pContext->CopyResource(Target->rt_ssfx_accum->pSurface, Target->rt_Position->pSurface);
			GMBase.r_dsgraph_render_water(!svp_pass);
		}

		Target->disable_aniso();
	}

	//  Redotix99: for 3D Shader Based Scopes
	// legacy fallback, main view only, skip under true PiP where the fakescope consumer is excluded
	if (scope_3D_fake_enabled && Target == TargetMain
		&& !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()))
	{
		PIX_EVENT(DEFER_SCOPE_ZB_COPY);
		ID3D11Resource* zbuffer_res;
		dlss::SceneDepth()->GetResource(&zbuffer_res);
		// The copy needs the scene depth's own size: under DLSS that is the render size, not the display
		// size, and a CopyResource between sizes does nothing, leaving depth 0 for 3DSS's zwrite lens mesh
		// (the scope glass then failed its depth test at the hip and the lens looked hollow).
		{
			D3D11_TEXTURE2D_DESC depth_desc{};
			static_cast<ID3D11Texture2D*>(zbuffer_res)->GetDesc(&depth_desc);
			if (!Target->rt_tempzb || Target->rt_tempzb->dwWidth != depth_desc.Width ||
				Target->rt_tempzb->dwHeight != depth_desc.Height) // only this legacy path uses it
			{
				Target->rt_tempzb.destroy(); // create() returns the registered target by name whatever its size
				Target->rt_tempzb.create("$user$temp_zb", depth_desc.Width, depth_desc.Height, D3DFMT_D24S8);
			}
		}
		svp_stats::section_begin(svp_stats::SEC_G_FAKEZ);
		HW.pContext->CopyResource(RImplementation.Target->rt_tempzb->pSurface, zbuffer_res);
		svp_stats::section_end(svp_stats::SEC_G_FAKEZ);
		_RELEASE(zbuffer_res);
	}

	if (RImplementation.o.dx10_msaa)
		RCache.set_ZB(RImplementation.Target->rt_MSAADepth->pZRT);

	if (Target == TargetMain) // pip lights captured once on main, the SVP reuses them
	{
		PIX_EVENT(DEFER_TEST_LIGHT_VIS);
		//******* Occlusion testing of volume-limited light-sources
		svp_stats::section_begin(svp_stats::SEC_G_OCCQ);
		Target->phase_occq();
		svp_stats::section_end(svp_stats::SEC_G_OCCQ);
		LP_normal.clear();
		LP_pending.clear();
		GMBase.r_dsgraph_capture_lights();
		SvpLensLighting::CaptureSceneLights(LP_normal, LP_pending);
		scope_vslr_scene_lights(LP_normal, LP_pending); // the lamps the scope reflection capture lights with
		if (ps_r__svp_stats)
		{
			const u32 lp_total = (u32)(LP_normal.v_point.size() + LP_normal.v_spot.size() + LP_normal.v_shadowed.size()
				+ LP_pending.v_point.size() + LP_pending.v_spot.size() + LP_pending.v_shadowed.size());
			const u32 lp_shadowed = (u32)(LP_normal.v_shadowed.size() + LP_pending.v_shadowed.size());
			u32 omni_parts = 0;
			for (light* L : LP_normal.v_shadowed)
				omni_parts += L->get_type() == IRender_Light::OMNIPART;
			for (light* L : LP_pending.v_shadowed)
				omni_parts += L->get_type() == IRender_Light::OMNIPART;
			svp_stats::note_main_lights(lp_total, lp_shadowed, omni_parts);
		}
	}

	//******* Main render :: PART-1 (second)
	{
		PIX_EVENT_C(DEFER_PART1_SPLIT, dx10_marker_gbuffer);
		// level
		Target->phase_scene_begin();
		// SSS 24: grass first, then the position copy SSS reads, then the weapon HUD and LODs
		// pip r__svp_skip_grass drops the near-grass field on the scope pass (mostly off a zoomed cone)
		if (Details && !(svp_pass && ps_r__svp_skip_grass))
		{
			// keep the grass visible set on the main drain when the SVP pass draws it second
			extern bool g_svp_defer_detail_clear;
			g_svp_defer_detail_clear = (!svp_pass && !clearGraph && !ps_r__svp_skip_grass);
			// the scope grass draws only the slot spans the scope view keeps
			if (svp_pass)
				Details->svp_Begin(svp_full);
			if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_GRASS);
			Details->Render();
			if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_GRASS);
			if (svp_pass)
				Details->svp_End();
			g_svp_defer_detail_clear = false;
		}
		if (RImplementation.o.ssfx_core)
			HW.pContext->CopyResource(Target->rt_Accumulator->pSurface, Target->rt_Position->pSurface);
		if (Target == TargetMain) // pip weapon HUD only in the main view, not the scope image
		{
			renderMainHud(clearGraph);
		}
		else if (svp_pass) // pip the weapon renders through the scope at low mag, one unit inside and out
		{
			renderScopeHud();
		}
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_LODS);
		GMBase.r_dsgraph_render_lods(true, clearGraph);
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_LODS);
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_END);
		if (!svp_pass) Target->phase_scope_glass_deferred();
		probe_light::DrawGunMark(Target);
		if (!svp_pass) probe_light::TraceView(Target);
		Target->phase_scene_end();
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_END);
		if (GMBase.bus_mask_runs()) GMBase.r_dsgraph_render_bus_mask(); // ours: no stats slot, no per-pass clear flag
	}

	if (svp_cull)
		CDSGraphManager::svp_cull_end(); // pip end SVP cull, the shared shadow/light passes below are unaffected
	if (svp_pass)
	{
		CDSGraphManager::svp_set_lod_scale(1.f); // pip restore full LOD + no cull before the shared light passes
		CDSGraphManager::svp_set_ssa_cull(0.f, 1.f);
	}

	// Wall marks
	if (Wallmarks)
	{
		PIX_EVENT(DEFER_WALLMARKS);
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_WALLMARKS);
		Target->phase_wallmarks();

		Wallmarks->Render(); // wallmarks has priority as normal geometry
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_WALLMARKS);
	}

	// full screen pass to mark msaa-edge pixels in highest stencil bit
	if (RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(MARK_MSAA_EDGES);
		Target->mark_msaa_edges();
	}

	if (RImplementation.o.ssfx_core)
	{
		Target->phase_ssfx_special_pos();

		if (RImplementation.o.ssfx_terrain && UpdateSSFXTerrain_Textures && Target == TargetMain)
		{
			UpdateSSFXTerrain_Textures = false;
			Target->phase_ssfx_build_terrain();
		}
	}

	//	TODO: DX10: Implement DX10 rain.
	if (ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF))
	{
		PIX_EVENT(DEFER_RAIN);
		render_rain();
	}

	Target->phase_bus(ShaderBus::stage_gbuffer);

	{
		// Save previus and current matrices
		{
			static Fmatrix mm_saved_viewproj;
			static Fmatrix mm_prev_to_cur;
			static bool mm_prev_to_cur_init = false;

			if (!Device.m_SecondViewport.IsSVPFrame())
			{
				Fmatrix unjittered_full;
				unjittered_full.mul(Device.matrices[0].mProject, Device.matrices[0].mView);
				Target->Matrix_previous.mul(mm_saved_viewproj, Device.mInvView);
				Target->Matrix_current.set(Device.matrices[0].mProject);
				mm_saved_viewproj.set(unjittered_full);

				// Matrix Prev -> Curr (SSS24)
				if (!mm_prev_to_cur_init)
				{
					mm_prev_to_cur.set(Device.mView);
					mm_prev_to_cur_init = true;
				}
				Fmatrix inv_prev, p2c;
				inv_prev.invert(mm_prev_to_cur);
				p2c.mul_43(Device.mView, inv_prev);
				Target->Matrix_Prev_to_Cur.set(p2c);
				mm_prev_to_cur.set(Device.mView);
			}
			else if (svp_pass)
			{
				// pip the scope water SSR and SSDO reproject against these, the setter blocks are main only so
				// the SVP would accumulate against stale matrices, build them from the per viewport matrices
				Fmatrix svp_prev_full, svp_inv_view, svp_prev_inv_view;
				svp_prev_full.mul(Device.matrices_previous[1].mProject, Device.matrices_previous[1].mView);
				svp_inv_view.invert(Device.matrices[1].mView);
				Target->Matrix_previous.mul(svp_prev_full, svp_inv_view);
				Target->Matrix_current.set(Device.matrices[1].mProject);
				svp_prev_inv_view.invert(Device.matrices_previous[1].mView);
				Target->Position_previous.set(svp_prev_inv_view.c);
				Target->Matrix_Prev_to_Cur.mul_43(Device.matrices[1].mView, svp_prev_inv_view);
			}
		}

		// pip the SVP skips its own SSS pass, r__svp_sss_sun computes it so the scope sun keeps the contact term
		if (RImplementation.o.ssfx_sss && (!Device.m_SecondViewport.IsSVPFrame() || (svp_pass && ps_r__svp_sss_sun)))
		{
			// the main and SVP targets own separate SSS buffers, so each keeps its own clear-once flags
			static bool sss_rendered_of[2], sss_extended_rendered_of[2];
			bool& sss_rendered = sss_rendered_of[svp_pass];
			bool& sss_extended_rendered = sss_extended_rendered_of[svp_pass];

			// SSS Shadows
			if (ps_ssfx_sss_quality.z > 0)
			{
				PIX_EVENT(phase_ssfx_sss);
				Target->phase_ssfx_sss();
				sss_rendered = true;
			}
			else
			{
				if (sss_rendered) // Clear buffer
				{
					sss_rendered = false;
					FLOAT ColorRGBA[4] = { 1,1,1,1 };
					HW.pContext->ClearRenderTargetView(Target->rt_ssfx_sss->pRT, ColorRGBA);
				}
			}

			if (ps_ssfx_sss_quality.w > 0)
			{
				// Extra lights
				PIX_EVENT(phase_ssfx_sss_ext);
				Target->phase_ssfx_sss_ext(RImplementation.LP_normal);
				sss_extended_rendered = true;
			}
			else
			{
				if (sss_extended_rendered) // Clear buffer
				{
					sss_extended_rendered = false;
					FLOAT ColorRGBA[4] = { 1,1,1,1 };
					HW.pContext->ClearRenderTargetView(Target->rt_ssfx_sss_tmp->pRT, ColorRGBA);
				}
			}
		}
	}
}

void CRender::renderSceneLighting(BOOL bSUN, bool svp)
{
	// Directional light - fucking sun, cascades build their shadow map once on the main atlas and the
	// accumulate is replayed into the SVP by the dual_accum hook (inside render_sun_cascade + below)
	if (bSUN) //bSUN && Device.dwFrame & 1 --Delayed sun update. Worth to check it in future
	{
		PIX_EVENT_C(DEFER_SUN, dx10_marker_lights);
		svp_stats::note_sun();
		svp_stats::section_begin(svp_stats::SEC_MAIN_LIGHTS);
		RImplementation.stats.l_visible ++;
		{
			CTimer spike_timer;
			spike_timer.Start();
			render_sun_cascades();
			g_spike.sun_ms += spike_timer.GetElapsed_ms_f();
		}
		auto sun_blend = [this]
		{
			Target->increment_light_marker();
			Target->accum_direct_blend();
		};
		sun_blend();
		if (Device.m_SecondViewport.dual_accum)
			Device.m_SecondViewport.dual_accum(sun_blend);
		svp_stats::section_end(svp_stats::SEC_MAIN_LIGHTS);
	}

	phase = PHASE_NORMAL;

	// pip gated self-illum replay into the SVP before the main drain touches the shared list
	if (svp && ps_r__svp_emissive)
	{
		PIX_EVENT(SVP_SELF_ILLUM);
		svp_stats::section_begin(svp_stats::SEC_SVP_EMISSIVE);
		TargetSVP->SetActive();
		TargetSVP->phase_accumulator();
		RCache.set_xform_project(Device.mProject);
		RCache.set_xform_view(Device.mView);
		if (!RImplementation.o.dx10_msaa)
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		else
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_ColorWriteEnable();
		// the shared list is main frustum wide, reject static items outside the scope cone
		if (ps_r__svp_cull)
		{
			Fmatrix svp_full;
			svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
			CDSGraphManager::svp_cull_begin(svp_full, true);
		}
		GMBase.r_dsgraph_render_emissive(false);
		// the cone must not leak into the main emissive drain below
		CDSGraphManager::svp_cull_end();
		TargetMain->SetActive();
		svp_stats::section_end(svp_stats::SEC_SVP_EMISSIVE);
	}

	// emissive runs on the main viewport only (active here), the SVP skips self-illum (minor) so it does
	// not re-render + clear the shared GMBase emissive list that the main pass still needs
	{
		PIX_EVENT_C(DEFER_SELF_ILLUM, dx10_marker_lights);
		svp_stats::section_begin(svp_stats::SEC_MAIN_EMISSIVE);
		Target->phase_accumulator();
		// Render emissive geometry, stencil - write 0x0 at pixel pos
		RCache.set_xform_project(Device.mProject);
		RCache.set_xform_view(Device.mView);
		// Stencil - write 0x1 at pixel pos -
		if (!RImplementation.o.dx10_msaa)
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		else
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		//RCache.set_Stencil				(TRUE,D3DCMP_ALWAYS,0x00,0xff,0xff,D3DSTENCILOP_KEEP,D3DSTENCILOP_REPLACE,D3DSTENCILOP_KEEP);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_ColorWriteEnable();
		GMBase.r_dsgraph_render_emissive(RImplementation.o.ssfx_bloom ? false : true);
		svp_stats::section_end(svp_stats::SEC_MAIN_EMISSIVE);
	}

	if (RImplementation.o.ssfx_bloom)
	{
		PIX_EVENT(DEFER_EMISSIVE_BLOOM);
		// Render Emissive on `rt_ssfx_bloom_emissive`
		FLOAT ColorRGBA[4] = { 0,0,0,0 };
		HW.pContext->ClearRenderTargetView(Target->rt_ssfx_bloom_emissive->pRT, ColorRGBA);
		Target->u_setrt(Target->rt_ssfx_bloom_emissive, NULL, NULL, !RImplementation.o.dx10_msaa ? dlss::SceneDepth() : Target->rt_MSAADepth->pZRT);
		// hud sorted glass (collimator dots, pda screen) stays out of the bloom emissive buffer,
		// the bloom build's hud mask owns the hud response and feeding it here double counts unmasked
		GMBase.r_dsgraph_render_emissive(true, ps_r__ssfx_bloom_hud != 0);
	}

	// Lighting, shadow maps build once on the main atlas, render_lights accumulates per viewport
	// (it replays the accumulate into the SVP via dual_accum, sharing the maps), non dependant on OCCQ
	svp_stats::section_begin(svp_stats::SEC_MAIN_LIGHTS); // svp mirror nests here through the hook
	{
		PIX_EVENT_C(DEFER_LIGHT_NO_OCCQ, dx10_marker_lights);
		Target->phase_accumulator();
		CTimer spike_timer;
		spike_timer.Start();
		render_lights(LP_normal);
		g_spike.lights_ms += spike_timer.GetElapsed_ms_f();
	}

	// Lighting, dependant on OCCQ
	{
		PIX_EVENT_C(DEFER_LIGHT_OCCQ, dx10_marker_lights);
		CTimer spike_timer;
		spike_timer.Start();
		render_lights(LP_pending);
		g_spike.lights_ms += spike_timer.GetElapsed_ms_f();
	}
	svp_stats::section_end(svp_stats::SEC_MAIN_LIGHTS);

	// pip volumetric blur + combine per viewport, the SVP is combined and captured first so the main
	// combine can composite the ready SVP image into the lens
	if (svp)
	{
		svp_stats::section_begin(svp_stats::SEC_SVP_COMBINE);
		TargetSVP->SetActive();
		svp_stats::section_begin(svp_stats::SEC_D_VOLBLUR);
		// r__svp_skip_volumetric: nothing was accumulated and the scope combine does not composite them
		if (RImplementation.o.ssfx_volumetric && RImplementation.o.advancedpp && !ps_r__svp_skip_volumetric)
			Target->phase_ssfx_volumetric_blur();
		svp_stats::section_end(svp_stats::SEC_D_VOLBLUR);
		phase = PHASE_NORMAL;
		{
			PIX_EVENT(COMBINE_SVP);
			Target->phase_combine();
		}

		svp_stats::cpu_begin(svp_stats::CPU_MISC);
		svp_stats::section_begin(svp_stats::SEC_D_CAPTURE);
		// In Reference Scope mode, the ocular reads rt_scope_reference_raw/filter directly and never samples
		// rt_secondVP unless r__scope_debug is enabled; skip the 6-pass classic nearblur + copy on those frames.
		extern ECORE_API int scope_debug;
		const bool skip_classic_capture = !scope_debug && TargetMain && TargetMain->scope_reference_current()
			&& TargetSVP->scope_reference_raw_frame == Device.dwFrame
			&& TargetSVP->scope_reference_raw_stamp == TargetMain->scope_reference_packet.Stamp()
			&& Device.m_SecondViewport.eyepiece.radius > EPS
			&& Device.m_SecondViewport.svp_camera_frame == Device.dwFrame
			&& Device.m_SecondViewport.svp_lens_frame == Device.dwFrame;
		if (!skip_classic_capture)
			TargetSVP->phase_svp_capture(); // SVP combined color -> rt_secondVP, ready for the main lens

		// The real reflex mesh draws through the objective after SVP post processing
		Device.m_SecondViewport.svp_reflex_capture_ok = false;
		Device.m_SecondViewport.svp_reflex_capture_session = 0;
		if (ps_r__svp_reflex_capture)
		{
			svp_stats::section_begin(svp_stats::SEC_D_REFLEX);
			Device.m_SecondViewport.svp_reflex_capture_ok = TargetSVP->draw_hybrid_reflex();
			svp_stats::section_end(svp_stats::SEC_D_REFLEX);
			if (Device.m_SecondViewport.svp_reflex_capture_ok)
				Device.m_SecondViewport.svp_reflex_capture_session =
					Device.m_SecondViewport.GetSVPSession();
		}
		svp_stats::section_end(svp_stats::SEC_D_CAPTURE);
		svp_stats::cpu_end(svp_stats::CPU_MISC);

		TargetMain->SetActive();
		svp_stats::section_end(svp_stats::SEC_SVP_COMBINE);
	}

	{
		if (RImplementation.o.ssfx_volumetric && RImplementation.o.advancedpp)
		{
			PIX_EVENT(phase_ssfx_volumetric_blur);
			Target->phase_ssfx_volumetric_blur();
		}
	}

	phase = PHASE_NORMAL;

	// Postprocess
	{
		PIX_EVENT_C(DEFER_LIGHT_COMBINE, dx10_marker_lights);
		svp_stats::section_begin(svp_stats::SEC_MAIN_COMBINE);
		Target->phase_combine();
		svp_stats::section_end(svp_stats::SEC_MAIN_COMBINE);
	}

	// pip r__scope_debug on-screen inspector overlay (gated + main-only inside the call)
	Target->phase_scope_debug();

	// detail-clear + HUD UI on the main viewport, the scope image has no separate HUD UI
	if (Details)
		Details->details_clear();

#if XRCORE_PROFILER == PROFILER_OPTICK
	// Counts since the last tag, the stats screen zeroes these counters
	PROF_TAG("lights visible", stats.l_visible - g_prof_stats_tagged.l_visible);
	PROF_TAG("lights shadowed", stats.ls_shadowed_rendered - g_prof_stats_tagged.ls_shadowed_rendered);
	PROF_TAG("occlusion queries", stats.o_queries - g_prof_stats_tagged.o_queries);
	PROF_TAG("occlusion culled", stats.o_culled - g_prof_stats_tagged.o_culled);
	g_prof_stats_tagged = stats;
#endif
}
#include "../xrRender/CHudInitializer.h"

void CRender::RenderUI3DDirect()
{
	HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.0f, 0);

	RCache.set_Z(FALSE);
	RCache.set_RT(HW.pBaseRT, 0);
	GMUI3D.r_dsgraph_render_ui_3d();
}

bool CRender::GetUI3DIconAtlasInfo(u32& width, u32& height, float& resolution)
{
	if (!ps_r4_atlas || !Target || !Target->rt_ui_3d_icons)
		return false;
	width = Target->rt_ui_3d_icons->dwWidth;
	height = Target->rt_ui_3d_icons->dwHeight;
	resolution = clampr(ps_r4_atlas_resolution, 0.1f, 1.f);
	return true;
}

bool CRender::BeginUI3DIconAtlas()
{
	if (ui_3d_icon_atlas_active || !ps_r4_atlas || !Target || !Target->rt_ui_3d_icons)
		return false;

	ui_3d_icon_atlas_active = true;
	ui_3d_icon_project_saved = Device.mProject3DIcons;
	ui_3d_icon_full_transform_saved = Device.mFullTransform3DIcons;

	const u32 width = Target->rt_ui_3d_icons->dwWidth;
	const u32 height = Target->rt_ui_3d_icons->dwHeight;
	// Match the allocated atlas aspect ratio to keep model proportions intact.
	Device.mProject3DIcons.build_projection_ortho(UI_3D_ICON_ORTHO_HEIGHT * float(width) / float(height),
		UI_3D_ICON_ORTHO_HEIGHT, UI_3D_ICON_NEAR_PLANE, UI_3D_ICON_FAR_PLANE);
	Device.mFullTransform3DIcons.mul(Device.mProject3DIcons, Device.mView);

	const ref_rt& raw = Target->rt_ui_3d_icons_raw_msaa ?
		Target->rt_ui_3d_icons_raw_msaa : Target->rt_ui_3d_icons_raw;
	Target->u_setrt(raw, nullptr, nullptr, Target->rt_ui_3d_icons_depth->pZRT);
	Target->set_viewport_size(HW.pContext, width, height);

	const float clear_color[4] = {0.f, 0.f, 0.f, 0.f};
	HW.pContext->ClearRenderTargetView(raw->pRT, clear_color);
	HW.pContext->ClearDepthStencilView(Target->rt_ui_3d_icons_depth->pZRT,
		D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.f, 0);
	return true;
}

void CRender::BeginUI3DIconAtlasItem()
{
	// The MT graph retains every submission, including repeated visuals in different cells.
}

void CRender::EndUI3DIconAtlas()
{
	if (!ui_3d_icon_atlas_active)
		return;

	RCache.set_Z(FALSE);
	GMUI3D.r_dsgraph_render_ui_3d();

	// The postprocess expects an ordinary Texture2D. Resolve the multisampled
	// model atlas after all cells have been rendered, before sampling it.
	Target->u_setrt(Target->rt_ui_3d_icons->dwWidth, Target->rt_ui_3d_icons->dwHeight,
		nullptr, nullptr, nullptr, nullptr);
	if (Target->rt_ui_3d_icons_raw_msaa)
		HW.pContext->ResolveSubresource(Target->rt_ui_3d_icons_raw->pSurface, 0,
			Target->rt_ui_3d_icons_raw_msaa->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
	Target->phase_ui_3d_icons_postprocess();

	Device.mProject3DIcons = ui_3d_icon_project_saved;
	Device.mFullTransform3DIcons = ui_3d_icon_full_transform_saved;
	Target->u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT, nullptr, nullptr, HW.pBaseZB);
	Target->set_viewport_size(HW.pContext, float(Device.dwWidth), float(Device.dwHeight));
	RCache.set_Z(FALSE);
	ui_3d_icon_atlas_active = false;
}

void CRender::render_forward()
{
	RImplementation.o.distortion = RImplementation.o.distortion_enabled; // enable distorion

	//******* Main render - second order geometry (the one, that doesn't support deffering)
	//.todo: should be done inside "combine" with estimation of of luminance, tone-mapping, etc.
	// combine order, main clears the shared priority-1 forward lists last (keeps smoke + blended fx)
	const bool fwd_clear = svp_clear_shared_list(true);
	if (!fwd_clear)
	{
		// overlay + ledger proof a forward-list keep fired
		if (ps_r__svp_stats)
			++svp_counters.fwd_keep;
		svp_ledger_fwd_keep = 1;
	}
	{
		// level
		phase = PHASE_NORMAL;
		//	Igor: we don't want to render old lods on next frame.
		GMBase.r_dsgraph_render_static(1, fwd_clear); // normal level, secondary priority
		CParticlesAsync::Wait();
		if (Target == TargetMain && GMBase.bus_mask_runs()) GMBase.r_dsgraph_bus_keep_forward();
		GMBase.r_dsgraph_render_dynamic(1, fwd_clear);
		// pip the scope view has no pass after an upscaler: it draws the main view's held effects here
		if (Target != TargetMain && Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp)
		{
			GMBase.r_dsgraph_render_dlss_effects_scope();
			GMBase.r_dsgraph_render_svp_lasers(false);
		}
		// Effects held for after the upscaler, if this frame is not reconstructed after all
		if (Target == TargetMain && !Target->DlssEffectsAfterUpscale())
			GMBase.r_dsgraph_render_dlss_effects();
		GMBase.fade_render(); // faded-portals
		GMBase.r_dsgraph_render_sorted(false); // strict-sorted geoms
		if (Target == TargetMain && GMBase.bus_mask_runs()) GMBase.r_dsgraph_render_bus_forward();
		//g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts

		// Item and camera attachment UI draws before the sorted HUD so nearer glass and the post chain cover it
		// pip main view only, the scope image has no attachment UI
		if (g_hud && !(Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp))
		{
			PROF_EVENT("render_hud", PROF_CAT(Rendering));
			if (!GMBase.RGraph.hasNativeHudAttachments && g_hud->RenderActiveItemUIQuery())
				GMBase.r_dsgraph_render_hud_ui();
			if (g_hud->RenderCamAttachedUIQuery())
				GMBase.r_dsgraph_render_cam_ui();
		}

		GMBase.r_dsgraph_render_sorted_hud();
	}

	RImplementation.o.distortion = FALSE; // disable distorion
}

// Redotix99: for 3D Shader Based Scopes
void CRender::render_Reticle()
{
	VERIFY(0 == GMBase.RGraph.mapHUDSorted.Distort.size() + GMBase.RGraph.mapStaticSorted.Distort.size() + GMBase.RGraph.mapDynamicSorted.Distort.size());
	RImplementation.o.distortion = RImplementation.o.distortion_enabled;

	GMBase.r_dsgraph_render_ScopeSorted();

	RImplementation.o.distortion = FALSE;
}

void CRender::RenderToTarget(RRT target)
{
	PIX_EVENT(render_to_target);
	ref_rt* RT = nullptr;

	switch (target)
	{
	case rtPDA:
		RT = &Target->rt_ui_pda;
		break;
	case rtSVP:
		RT = &Target->rt_secondVP;
		break;
	default:
		Debug.fatal(DEBUG_INFO, "None or wrong Target specified: %i", target);
		break;
	}

	ID3DTexture2D* pBuffer = nullptr;
#ifdef XR_DX12_BRIDGE
    // PDA and scope copies read the DX11 render image, not the DX12 swapchain.
    R_CHK(HW.GetPresentationSurface(&pBuffer));
#else
	HW.m_pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBuffer);
#endif
	HW.pContext->CopyResource((*RT)->pSurface, pBuffer);
	pBuffer->Release();
}

u32 CRender::ScopeBegin(LPCWSTR name)
{
	return ps_r__gpu_timeline ? gpu_timeline::scope_begin(name) : gpu_timeline::no_scope;
}

void CRender::ScopeEnd(u32 scope)
{
	if (scope != gpu_timeline::no_scope)
		gpu_timeline::scope_end(scope);
}
