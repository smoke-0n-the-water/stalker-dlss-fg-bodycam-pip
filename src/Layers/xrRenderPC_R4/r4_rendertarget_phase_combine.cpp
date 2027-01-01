#include "stdafx.h"
#include "svp_eye_adaptation.h"
#include "rt/probe_light.h"
#include "../../xrEngine/customhud.h"
#include "../../xrCore/perf_slow_event.h"
#include "scope_vslr_renderer.h"
#ifdef XR_DX12_BRIDGE
#include "Dlss/FrameGeneration.h"
#include "../xrRenderDX10/D3D12PresentBridge.h"
#endif
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"

#include "../xrRender/dxEnvironmentRender.h"
#include "svp_lens_lighting.h"
#include "svp_combine_timers.h" // pip combine sub timers for the breakdown panel
#include "../xrRender/SkeletonX.h"
void bus_readback_capture(u32 source, ID3D11Resource* res);

#define STENCIL_CULL 0

namespace
{
	// stock r3\lut.ps with comments and whitespace stripped, its body is a passthrough
	const char* const LUT_IDENTITY_SRC =
		"#include\"common.h\"uniformfloatlut_control;"
		"uniformTexture2Ds_lut_1;uniformTexture2Ds_lut_2;uniformTexture2Ds_lut_3;"
		"uniformTexture2Ds_lut_4;uniformTexture2Ds_lut_5;"
		"structv2p{float2tc0:TEXCOORD0;};"
		"float4main(v2pI):SV_Target{float4final=s_image.Sample(smp_rtlinear,I.tc0);returnfinal;}";

	// drops a leading bom, line and block comments, and every whitespace byte
	void lean_strip_hlsl(const char* src, int len, xr_string& out)
	{
		int i = 0;
		if (len >= 3 && u8(src[0]) == 0xEF && u8(src[1]) == 0xBB && u8(src[2]) == 0xBF)
			i = 3;
		bool line_cmt = false, blk_cmt = false;
		for (; i < len; ++i)
		{
			const char c = src[i];
			if (line_cmt) { if (c == '\n') line_cmt = false; continue; }
			if (blk_cmt) { if (c == '*' && i + 1 < len && src[i + 1] == '/') { blk_cmt = false; ++i; } continue; }
			if (c == '/' && i + 1 < len && src[i + 1] == '/') { line_cmt = true; ++i; continue; }
			if (c == '/' && i + 1 < len && src[i + 1] == '*') { blk_cmt = true; ++i; continue; }
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') continue;
			out += c;
		}
	}

	// verdict on the resolved lut shader, a read failure or any difference means run the pass
	bool lean_lut_identity()
	{
		static int verdict = -1;
		if (verdict >= 0)
			return verdict != 0;
		verdict = 0;
		string_path pname;
		strconcat(sizeof(pname), pname, ::Render->getShaderPath(), "lut.ps");
		IReader* R = FS.r_open("$game_shaders$", pname);
		if (R)
		{
			xr_string norm;
			lean_strip_hlsl((const char*)R->pointer(), R->length(), norm);
			FS.r_close(R);
			verdict = (0 == xr_strcmp(norm.c_str(), LUT_IDENTITY_SRC)) ? 1 : 0;
		}
		Msg("[SVP-LEAN] lut %s", verdict ? "identity" : "real");
		return verdict != 0;
	}
}

void CRenderTarget::DoAsyncScreenshot()
{
	//	Igor: screenshot will not have postprocess applied.
	//	TODO: fox that later
	if (RImplementation.m_bMakeAsyncSS)
	{
		PIX_EVENT(async_screenshot);
		HRESULT hr;

		//	HACK: unbind RT. CopyResourcess needs src and targetr to be unbound.
		//u_setrt				( Device.dwWidth,Device.dwHeight,HW.pBaseRT,NULL,NULL,HW.pBaseZB);

		//ID3DTexture2D *pTex = 0;
		//if (RImplementation.o.dx10_msaa)
		//	pTex = rt_Generic->pSurface;
		//else
		//	pTex = rt_Color->pSurface;


		//HW.pDevice->CopyResource( t_ss_async, pTex );
		ID3DTexture2D* pBuffer;
#ifdef XR_DX12_BRIDGE
        R_CHK(HW.GetPresentationSurface(&pBuffer));
#else
		hr = HW.m_pSwapChain->GetBuffer(0, __uuidof( ID3D10Texture2D), (LPVOID*)&pBuffer);
#endif
		// TODO: this won't work in DX11 with HDR due to texture format incompat
		HW.pContext->CopyResource(t_ss_async, pBuffer);
		_RELEASE(pBuffer);


		RImplementation.m_bMakeAsyncSS = false;
	}
}

float hclip(float v, float dim) { return 2.f * v / dim - 1.f; }

#ifdef XR_DX12_BRIDGE
extern int ps_r_fg_hudless_test;
extern int ps_r_fg_laser_fill;
extern int ps_r_fg_laser_fill_view;

// r_fg_laser_fill: laser beams and reflex sight reticles go into the HUD-less
// image filled from the pixels around them. Frame generation interpolates that
// image; where it differs from the presented frame it takes the frame, so the
// beams and dots are shown where they are rather than moved along the scene.
bool CRenderTarget::FgMaskWanted()
{
	if (!ps_r_fg_laser_fill || ps_r_fg_hudless_test || fg_laser_fill_state < 0) return false;
	auto* bridge = HW.PresentationBridge();
	return bridge && (ps_r_fg_laser_fill_view || bridge->NeedsFGInputs());
}

bool CRenderTarget::fg_mask_begin()
{
	if (!FgMaskWanted() || !fg_laser_fill_create()) return false;
	u_setrt(rt_fg_mask, nullptr, nullptr, HW.pBaseZB);
	if (fg_mask_frame != Device.dwFrame)
	{
		const float black[4] = {0, 0, 0, 0};
		HW.pContext->ClearRenderTargetView(rt_fg_mask->pRT, black);
		fg_mask_frame = Device.dwFrame;
	}
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	return true;
}

// The HUD-less image for frame generation, or null for the presentation surface
// itself. r_fg_hudless_test: a centred square, of that percentage of the screen
// height from centre to edge, filled from its border; a developer test.
// r_fg_laser_fill: the pixels in this frame's mask.
ID3DTexture2D* CRenderTarget::fg_hudless_image()
{
	auto* bridge = HW.PresentationBridge();
	if (!bridge) return nullptr;
	const bool test = ps_r_fg_hudless_test != 0;
	const bool fill = !test && ps_r_fg_laser_fill && fg_mask_frame == Device.dwFrame;
	const bool view = fill && ps_r_fg_laser_fill_view;
	if (!test && !fill) return nullptr;
	if (!view && !bridge->NeedsFGInputs()) return nullptr;
	if (test ? !fg_hudless_test_create() : !fg_laser_fill_create()) return nullptr;

	ID3DTexture2D* frame = nullptr;
	if (FAILED(HW.GetPresentationSurface(&frame)) || !frame) return nullptr;
	D3D11_TEXTURE2D_DESC desc{};
	frame->GetDesc(&desc);
	const D3DFORMAT format = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ? D3DFMT_A8R8G8B8 :
		desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM ? D3DFMT_A2R10G10B10 : D3DFMT_UNKNOWN;
	if (format == D3DFMT_UNKNOWN || desc.Width != Device.dwWidth || desc.Height != Device.dwHeight ||
		!fg_hudless_create(format))
	{
		if (reported_fg_hudless_test != -1)
			Msg("! [FG] HUD-less image not filled, presentation surface not supported: format %u, %ux%u",
				unsigned(desc.Format), desc.Width, desc.Height);
		reported_fg_hudless_test = -1;
		frame->Release();
		return nullptr;
	}
	HW.pContext->CopyResource(rt_fg_hudless[0]->pSurface, frame);

	const int w = int(Device.dwWidth), h = int(Device.dwHeight);
	u32 offset;
	FVF::TL* quad = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	quad[0].set(0, float(h), EPS_S, 1, 0xffffffff, 0, 1);
	quad[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	quad[2].set(float(w), float(h), EPS_S, 1, 0xffffffff, 1, 1);
	quad[3].set(float(w), 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	u_setrt(rt_fg_hudless[1], nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RCache.set_Geometry(g_combine);
	const int half = std::max(1, h * ps_r_fg_hudless_test / 100);
	if (test)
	{
		RCache.set_Element(s_fg_hudless_test->E[0]);
		RCache.set_c("dlss_fg_hudless_rect", float(w / 2 - half), float(h / 2 - half),
			float(w / 2 + half - 1), float(h / 2 + half - 1));
	}
	else
		RCache.set_Element(s_fg_laser_fill->E[0]);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	// r_fg_laser_fill_view: present what frame generation is given.
	if (view)
		HW.pContext->CopyResource(frame, rt_fg_hudless[1]->pSurface);
	frame->Release();
	// Back to the presentation surface for the 2D HUD, as phase_pp left it.
	u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT, NULL, NULL, HW.pBaseZB);

	if (test && reported_fg_hudless_test != ps_r_fg_hudless_test)
	{
		Msg("[FG test] HUD-less square filled: %dx%d px at the centre of %dx%d; %s",
			2 * half, 2 * half, w, h, fg::RuntimeVersions());
		reported_fg_hudless_test = ps_r_fg_hudless_test;
	}
	const int mode = view ? 2 : 1;
	if (fill && reported_fg_laser_fill != mode)
	{
		Msg("[FG] Laser beams and reflex reticles filled in the HUD-less image%s: %dx%d; %s",
			view ? ", presented (r_fg_laser_fill_view)" : "", w, h, fg::RuntimeVersions());
		reported_fg_laser_fill = mode;
	}
	return rt_fg_hudless[1]->pSurface;
}
#endif

void CRenderTarget::phase_combine()
{
    PERF_SCOPE(Device.m_SecondViewport.m_render_pass_is_svp ? "pip_combine" : "main_combine", "phase_combine");
    // With deferred glass the glass shading samples the optical image, so the image is drawn first.
    if (this == RImplementation.TargetMain && scope_glass_deferred_current())
    {
        svp_stats::section_begin(svp_stats::SEC_D_OCULAR);
        phase_scope_reference_ocular();
        svp_stats::section_end(svp_stats::SEC_D_OCULAR);
    }
	PIX_EVENT_C(phase_combine, dx10_marker_combine);
    PROF_EVENT("phase_combine");

	svp_stats::combine_timers timers;

	bool ssfx_PrevPos_Requiered = false;

	//	TODO: DX10: Remove half poxel offset
	bool _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;
	bus_readback_capture(ShaderBus::readback_light, rt_Accumulator->pSurface);
	phase_bus(ShaderBus::stage_lighting);

	u32 Offset = 0;
	Fvector2 p0, p1;

	//*** exposure-pipeline
	if (t_LUM_src != rt_LUM_pool[0]->pTexture)
		t_LUM_src->surface_set(rt_LUM_pool[0]->pSurface);
	if (t_LUM_dest != rt_LUM_pool[1]->pTexture)
		t_LUM_dest->surface_set(rt_LUM_pool[1]->pSurface);

	if (RImplementation.o.ssao_hdao && RImplementation.o.ssao_ultra)
	{
		if (ps_r_ssao > 0)
		{
			PROF_EVENT("PHASE_AMBIENT_OCCLUSION", PROF_CAT(Rendering));
			PIX_EVENT(phase_hdao);
			phase_hdao();
		}
	}
	else
	{
		if (RImplementation.o.ssao_opt_data)
		{
			PIX_EVENT(phase_downsamp);
			phase_downsamp();
			//phase_ssao();
		}
		else if (RImplementation.o.ssao_blur_on)
		{
			PIX_EVENT(phase_ssao);
			phase_ssao();
		}
	}

	// Save previus and current matrices
	Fvector2 m_blur_scale;
	{
		static Fmatrix m_saved_viewproj;

		if (!Device.m_SecondViewport.IsSVPFrame())
		{
			static Fvector3 saved_position;
			Position_previous.set(saved_position);
			saved_position.set(Device.vCameraPosition);

			Matrix_previous.mul(m_saved_viewproj, Device.mInvView);
			Matrix_current.set(Device.mProject);
			m_saved_viewproj.set(Device.mFullTransform);
		}
		float scale = ps_r2_mblur / 2.f;
		m_blur_scale.set(scale, -scale).div(12.f);
	}

	// Probe Light replaces the installed shaders' ambient light, so SSS indirect light is not drawn on top of it.
	const bool probe_lit = probe_light::Active(this);
	probe_light::Resolve(this);

	{
		// pip AO + IL must run for the true-PiP SVP or its shadows go near-black (no ambient/indirect
		// fill), the legacy fake-SVP frame still skips them (stock !IsSVPFrame) so off is unchanged
		if (Device.true_pip_on || !Device.m_SecondViewport.IsSVPFrame())
		{
			// Clear RT
			{
				PIX_EVENT(combine_clear_ssfx);
				FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				HW.pContext->ClearRenderTargetView(rt_ssfx_temp->pRT, ColorRGBA);
				HW.pContext->ClearRenderTargetView(rt_ssfx_temp2->pRT, ColorRGBA);
			}

			if (RImplementation.o.ssfx_ao && ps_ssfx_ao.y > 0)
			{
				ssfx_PrevPos_Requiered = true;
				timers.begin(svp_stats::SEC_C_AO);
				phase_ssfx_ao(); // [SSFX] - New AO Phase
				timers.end(svp_stats::SEC_C_AO);
			}

			if (RImplementation.o.ssfx_il && ps_ssfx_il.y > 0)
			{
				ssfx_PrevPos_Requiered = true; // others read the previous positions too
				if (!probe_lit)
				{
					PIX_EVENT(phase_ssfx_il);
					timers.begin(svp_stats::SEC_C_IL);
					phase_ssfx_il(); // [SSFX] - New IL Phase
					timers.end(svp_stats::SEC_C_IL);
				}
			}
		}
	}

	// With HDR upscaler input, the scene is combined into floating-point storage
	if (DlssPostAfterUpscale())
		dlss_hdr_begin();

	FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	// low/hi RTs
	if (!RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(combine_clear_generic);
		HW.pContext->ClearRenderTargetView(rt_Generic_0->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_Generic_1->pRT, ColorRGBA);
		u_setrt(rt_Generic_0, rt_Generic_1, rt_Heat, u_SceneDepth());	//--DSR-- HeatVision
	}
	else
	{
		PIX_EVENT(combine_clear_generic_msaa);
		HW.pContext->ClearRenderTargetView(rt_Generic_0_r->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_Generic_1_r->pRT, ColorRGBA);
		u_setrt(rt_Generic_0_r, rt_Generic_1_r, rt_Heat, RImplementation.Target->rt_MSAADepth->pZRT);	//--DSR-- HeatVision
	}
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	BOOL split_the_scene_to_minimize_wait = FALSE;
	if (ps_r2_ls_flags.test(R2FLAG_EXP_SPLIT_SCENE)) split_the_scene_to_minimize_wait = TRUE;

	// draw skybox
	if (1)
	{
		PIX_EVENT(combine_sky);
		//	Moved to shader!
		//RCache.set_ColorWriteEnable					();
		//	Moved to shader!
		//RCache.set_Z(FALSE);

		// nvg clouds prescale by s_tonemap in the vs and the svp meter mismeasures packed channels,
		// pin the svp sky pass to the main view adaptation so the scope clouds match the eye view
		extern Fvector4 ps_dev_param_8;
		const bool svp_nvg_sky = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp
			&& ps_dev_param_8.x >= 1.f && RImplementation.TargetMain && this != RImplementation.TargetMain;
		if (svp_nvg_sky && ps_r__svp_stats)
			++svp_counters.nvg_sky;
		if (svp_nvg_sky)
			t_LUM_dest->surface_set(RImplementation.TargetMain->rt_LUM_pool[0]->pSurface);

		timers.begin(svp_stats::SEC_C_SKY);
		g_pGamePersistent->Environment().RenderSky();

		//	Igor: Render clouds before compine without Z-test
		//	to avoid siluets. HOwever, it's a bit slower process.
		g_pGamePersistent->Environment().RenderClouds();
		timers.end(svp_stats::SEC_C_SKY);

		if (svp_nvg_sky)
			t_LUM_dest->surface_set(rt_LUM_pool[1]->pSurface);

		//	Moved to shader!
		//RCache.set_Z(TRUE);
	}

	// 
	//if (RImplementation.o.bug)	{
	RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00); // stencil should be >= 1
	if (RImplementation.o.nvstencil)
	{
		u_stencil_optimize(CRenderTarget::SO_Combine);
		RCache.set_ColorWriteEnable();
	}
	//}

	// calc m-blur matrices
	/*Fmatrix m_previous, m_current;
	Fvector2 m_blur_scale;
	{
		static Fmatrix m_saved_viewproj;

		// (new-camera) -> (world) -> (old_viewproj)
		m_previous.mul(m_saved_viewproj, Device.mInvView);
		m_current.set(Device.mProject);
		m_saved_viewproj.set(Device.mFullTransform);
		float scale = ps_r2_mblur / 2.f;
		m_blur_scale.set(scale, -scale).div(12.f);
	}*/

	// Draw full-screen quad textured with our scene image
	timers.begin(svp_stats::SEC_C_COMBINE1);
	if (!_menu_pp)
	{
		PIX_EVENT_C(combine_1, dx10_marker_combine);
		CEnvDescriptorMixer& envdesc = *g_pGamePersistent->Environment().CurrentEnv;

		/*
		// Fill VB
		//float	_w					= float(Device.dwWidth);
		//float	_h					= float(Device.dwHeight);
		//p0.set						(.5f/_w, .5f/_h);
		//p1.set						((_w+.5f)/_w, (_h+.5f)/_h );
		//p0.set						(.5f/_w, .5f/_h);
		//p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

		// Fill vertex buffer
		Fvector4* pv				= (Fvector4*)	RCache.Vertex.Lock	(4,g_combine_VP->vb_stride,Offset);
		//pv->set						(hclip(EPS,		_w),	hclip(_h+EPS,	_h),	p0.x, p1.y);	pv++;
		//pv->set						(hclip(EPS,		_w),	hclip(EPS,		_h),	p0.x, p0.y);	pv++;
		//pv->set						(hclip(_w+EPS,	_w),	hclip(_h+EPS,	_h),	p1.x, p1.y);	pv++;
		//pv->set						(hclip(_w+EPS,	_w),	hclip(EPS,		_h),	p1.x, p0.y);	pv++;
		pv->set						(-1,	1,	0, 1);	pv++;
		pv->set						(-1,	-1,	0, 0);	pv++;
		pv->set						(1,		1,	1, 1);	pv++;
		pv->set						(1,		-1,	1, 0);	pv++;
		RCache.Vertex.Unlock		(4,g_combine_VP->vb_stride);
		*/

		Offset = combine_quad();

		dxEnvDescriptorMixerRender& envdescren = *(dxEnvDescriptorMixerRender*)(&*envdesc.m_pDescriptorMixer);

		// Setup textures
		ID3DBaseTexture* e0 = _menu_pp ? 0 : envdescren.sky_r_textures_env[0].second->surface_get();
		ID3DBaseTexture* e1 = _menu_pp ? 0 : envdescren.sky_r_textures_env[1].second->surface_get();
		t_envmap_0->surface_set(e0);
		_RELEASE(e0);
		t_envmap_1->surface_set(e1);
		_RELEASE(e1);

		// Draw
		auto bind_combine = [this](const ref_shader& shader) { combine_bind(shader); };


		// The Reference capture runs the combine once more, into its FP16 target,
		// to take the colour before tone mapping.
		const bool reference_capture = scope_reference_capture_begin();
		if (reference_capture)
		{
			bind_combine(probe_lit ? probe_light::CaptureShader() : s_scope_reference_capture);
			if (probe_lit)
				probe_light::SetCombineConstants(this);
			// The raw capture is the scope image, never the night vision encoding of it.
			extern Fvector4 ps_dev_param_8;
			RCache.set_c("shader_param_8", 0.f, ps_dev_param_8.y, ps_dev_param_8.z, ps_dev_param_8.w);
			RCache.set_c("scope_reference_transfer",
				RImplementation.TargetMain->scope_reference_packet.toneMapInputGamma, 0.f, 0.f, 0.f);
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			u_setrt(rt_Generic_0, rt_Generic_1, rt_Heat, baseZB);
		}
		// Lens glass under night vision: its own light, before the combine encodes the lens.
		phase_scope_glass_shade(true);
		bind_combine(probe_lit ? probe_light::CombineShader() : s_combine);
		if (probe_lit)
			probe_light::SetCombineConstants(this);

		if (!RImplementation.o.dx10_msaa)
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
		else
		{
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x01, 0x81, 0);
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			if (RImplementation.o.dx10_msaa_opt)
			{
				RCache.set_Element(s_combine_msaa[0]->E[0]);
				RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x81, 0x81, 0);
				RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			}
			else
			{
				for (u32 i = 0; i < RImplementation.o.dx10_msaa_samples; ++i)
				{
					RCache.set_Element(s_combine_msaa[i]->E[0]);
					StateManager.SetSampleMask(u32(1) << i);
					RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x81, 0x81, 0);
					RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
				}
				StateManager.SetSampleMask(0xffffffff);
			}
			RCache.set_Stencil(FALSE, D3DCMP_EQUAL, 0x01, 0xff, 0);
		}
		// Lens glass: its own radiance at glass pixels, through the combine's display transfer.
		timers.begin(svp_stats::SEC_D_GLASSC);
		phase_scope_glass_shade(false);
		timers.end(svp_stats::SEC_D_GLASSC);
	}
	timers.end(svp_stats::SEC_C_COMBINE1);

	// Without deferred glass the optical image is drawn here, before the forward
	// glass and the scene post-process.
	if (this == RImplementation.TargetMain && !scope_glass_deferred_current())
	{
		svp_stats::section_begin(svp_stats::SEC_D_OCULAR);
		phase_scope_reference_ocular();
		svp_stats::section_end(svp_stats::SEC_D_OCULAR);
	}

	//Copy previous rt
	svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_Generic_temp));
	if (!RImplementation.o.dx10_msaa)
		HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0->pSurface);
	else
		HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0_r->pSurface);
	svp_copy_end(SVP_CP_SCENE);

	// rt_Generic_temp now mirrors rt_Generic_0, every writer below flags it so the refresh copy can drop
	bool gen0_dirty = false;

	// pip the SVP runs SSR + water like the main view, off and legacy fake SVP keep the stock skip
	const bool svp_pass = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp;
	// pip the deferred SSR runs on the scope at levels 0/1 (reflective surfaces), skipped at 2 (matte)
	// r__ssfx_ssr_enable is the only off switch, the o.ssfx_ssr flag is shader presence and never clears
	if (RImplementation.o.ssfx_ssr && ps_r__ssfx_ssr_enable
		&& ((svp_pass && ps_r__svp_skip_ssr < 2) || !Device.m_SecondViewport.IsSVPFrame()))
	{
		PIX_EVENT(phase_ssfx_ssr);
		ssfx_PrevPos_Requiered = true;
		timers.begin(svp_stats::SEC_C_SSR);
		phase_ssfx_ssr(); // [SSFX] - New SSR Phase
		timers.end(svp_stats::SEC_C_SSR);
		gen0_dirty = true; // the ssr combine pass composites straight into rt_Generic_0
	}
	probe_light::TraceReflections(this, RImplementation.o.ssfx_ssr && ps_r__ssfx_ssr_enable);

	// Procedural rain ripples (shared global RT; run once per frame on main viewport even when no water is visible)
	if (RImplementation.o.ssfx_core && !svp_pass)
	{
		phase_ssfx_rain_ripples();
	}

	// pip water SSR only at level 0 (the reflective water below needs it, the SSS shader discards it
	// otherwise), always on the main
	const bool water_chain = RImplementation.o.ssfx_water && !RImplementation.o.ssfx_ice
		&& ((svp_pass && ps_r__svp_skip_ssr == 0) || !Device.m_SecondViewport.IsSVPFrame());
	// lean drops the whole chain with no water in the graph, one clear on the way in kills the stale reflection
	const bool lean_water = (ps_r__pp_lean != 0) && RImplementation.GMBase.RGraph.mapWater.empty();
	if (water_chain && lean_water)
	{
		if (!m_lean_water_cleared)
		{
			FLOAT ClearWater[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			HW.pContext->ClearRenderTargetView(rt_ssfx_water->pRT, ClearWater);
			m_lean_water_cleared = true;
		}
		svp_counters.lean_flags |= svp_stats::LEAN_WATER;
	}
	timers.begin(svp_stats::SEC_C_WATER);
	if (water_chain && !lean_water)
	{
		m_lean_water_cleared = false;
		FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		HW.pContext->ClearRenderTargetView(rt_ssfx_temp->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_ssfx_temp2->pRT, ColorRGBA);

		if (!RImplementation.o.dx10_msaa)
			u_setrt(rt_ssfx_temp, 0, 0, 0);
		else
			u_setrt(rt_ssfx_temp, 0, 0, 0);

		float w = float(RenderScreenWidth());
		float h = float(RenderScreenHeight());

		// Render Scale
		set_viewport_size(HW.pContext, w / ps_ssfx_water.x, h / ps_ssfx_water.x);

		// Render Water SSR
		RCache.set_xform_world(Fidentity);
		RImplementation.GMBase.r_dsgraph_render_water_ssr();

		// Restore Viewport
		set_viewport_size(HW.pContext, w, h);

		// Save Frame
		svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_ssfx_water));
		HW.pContext->CopyResource(rt_ssfx_water->pSurface, rt_ssfx_temp->pSurface);
		svp_copy_end(SVP_CP_SCENE);

		// Water SSR Blur
		{
			PIX_EVENT(phase_ssfx_water_blur);
			phase_ssfx_water_blur();
		}

		// Water waves
		{
			PIX_EVENT(phase_ssfx_water_waves);
			phase_ssfx_water_waves();
		}
	}

	if (!RImplementation.o.dx10_msaa)
		u_setrt(rt_Generic_0, 0, rt_ssfx_motion_vectors, u_SceneDepth());
	else
		u_setrt(rt_Generic_0_r, 0, rt_ssfx_motion_vectors, rt_MSAADepth->pZRT);

	// Final water rendering ( All the code above can be omitted if the Water module isn't installed )
	// pip the SSS water shader flattens the scope water (ssfx_issvp), force_water_reflect turns the
	// reflection back on for the SVP draw at level 0, do not clear the shared mapWater (main pass needs it)
	// SSS 24: with ice the water is drawn in the G-buffer (renderGBuffer)
	if (!RImplementation.o.ssfx_ice)
	{
		Device.m_SecondViewport.force_water_reflect = svp_pass && (ps_r__svp_skip_ssr == 0);
		RCache.set_xform_world(Fidentity);
		const u32 water_calls0 = RCache.stat.calls;
		RImplementation.GMBase.r_dsgraph_render_water(!svp_pass);
		if (RCache.stat.calls != water_calls0)
			gen0_dirty = true;
		Device.m_SecondViewport.force_water_reflect = false;
	}
	timers.end(svp_stats::SEC_C_WATER);

	timers.begin(svp_stats::SEC_C_RAIN);
	{
		if (RImplementation.o.ssfx_rain)
		{
			{
				PIX_EVENT(phase_ssfx_rain);
				phase_ssfx_rain(); // Render a small color buffer to do the refraction and more
			}

			if (!RImplementation.o.dx10_msaa)
				u_setrt(rt_Generic_0, 0, rt_ssfx_motion_vectors, u_SceneDepth());
			else
				u_setrt(rt_Generic_0_r, 0, rt_ssfx_motion_vectors, rt_MSAADepth->pZRT);
		}

		// covers rain particles and dry-weather thunderbolts alike, both draw into rt_Generic_0
		const u32 last_calls0 = RCache.stat.calls;
		g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts
		if (RCache.stat.calls != last_calls0)
			gen0_dirty = true;
	}
	timers.end(svp_stats::SEC_C_RAIN);

	/*if (ssfx_PrevPos_Requiered)
		HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);*/

	// Update rt_Generic_temp ( rain and water )

	// lean drops the refresh only when no writer touched rt_Generic_0 since the copy above
	const bool lean_glass = (ps_r__pp_lean != 0) && !gen0_dirty;
	if (RImplementation.o.ssfx_glass && lean_glass)
		svp_counters.lean_flags |= svp_stats::LEAN_GLASS;
	if (RImplementation.o.ssfx_glass && !lean_glass)
	{
		svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_Generic_temp));
		if (!RImplementation.o.dx10_msaa)
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0->pSurface);
		else
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0_r->pSurface);
		svp_copy_end(SVP_CP_SCENE);
	}

	// Forward rendering
	bool svp_ref_bus_captured = false; // the scope effects image already took the scene stage bus passes
	timers.begin(svp_stats::SEC_C_FWD);
	{
		PIX_EVENT(Forward_rendering);

		//--DSR-- HeatVision_start
		if (!RImplementation.o.dx10_msaa)
			u_setrt(rt_Generic_0, rt_Heat, rt_ssfx_motion_vectors, u_SceneDepth()); // LDR RT
		else
			u_setrt(rt_Generic_0_r, rt_Heat, rt_ssfx_motion_vectors, RImplementation.Target->rt_MSAADepth->pZRT); // LDR RT
		//--DSR-- HeatVision_end

		RCache.set_CullMode(CULL_CCW);
		RCache.set_Stencil(FALSE);
		RCache.set_ColorWriteEnable();
		//	TODO: DX10: CHeck this!
		//g_pGamePersistent->Environment().RenderClouds	();
		if (this == RImplementation.TargetMain) scope_reference_refresh();
		reticle_glow_begin(); // 3DSS reticle glow targets, cleared before the HUD and lens passes
		RImplementation.render_forward();
        svp_ref_bus_captured = scope_reference_capture_particles();

		// The physical PiP lens belongs to the forward object stage. Its world-space
		// mesh, lighting and optical layers are resolved before later scene effects.
		if (this == RImplementation.TargetMain && Device.true_pip_on
			&& (Device.m_SecondViewport.IsSVPActive()
				|| !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()))
		{
			svp_stats::section_begin(svp_stats::SEC_D_RET3D);
			phase_scope_object_lens();
			svp_stats::section_end(svp_stats::SEC_D_RET3D);
		}

		if (g_pGamePersistent) g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
	}
	timers.end(svp_stats::SEC_C_FWD);

	//	Igor: for volumetric lights
	//	combine light volume here
	// pip r__svp_skip_volumetric drops god rays on the scope pass (subtle at magnification)
	const bool volumetric = !(svp_pass && ps_r__svp_skip_volumetric) && (RImplementation.o.ssfx_volumetric ?
		m_bHasActiveVolumetric || m_bHasActiveVolumetric_spot : m_bHasActiveVolumetric);
	// Our lens pipeline (PiP/3DSS composite, Reference capture, physical glass,
	// reticle glow) draws between the reconstruction point and phase_pp with the
	// render-size scene depth, so scope frames keep the 0.63 order (DlssPostAfterUpscale).
	const bool postAfterUpscale = DlssPostAfterUpscale();
	// r__svp_lens_after_upscale 2: reconstruct later, between DOF and the LUT, for the lens alone
	const bool lensOnlyAfter = DlssLensOnlyAfterUpscale();
	const bool chainAfterUpscale = postAfterUpscale && !lensOnlyAfter;
	// With the post chain after reconstruction, the volumetric lights are added after it too,
	// unless sunshafts are set to go through the upscaler.
	const bool sunshaftsBeforeUpscale = chainAfterUpscale && ps_r_upscaler_sunshafts == UPSCALER_SUNSHAFTS_UPSCALED;
	const bool screenSpaceSunshafts = !_menu_pp && !probe_light::Fog(this) &&
		(ps_sunshafts_mode == R2SS_SCREEN_SPACE || ps_sunshafts_mode == R2SS_COMBINE_SUNSHAFTS);
	if (!_menu_pp)
		probe_light::DrawFog(this);
	if (volumetric && (!chainAfterUpscale || sunshaftsBeforeUpscale))
	{
		timers.begin(svp_stats::SEC_D_VOLCOMB);
		phase_combine_volumetric();
		timers.end(svp_stats::SEC_D_VOLCOMB);
	}

	// Perform blooming filter and distortion if needed
	RCache.set_Stencil(FALSE);

	if (RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(resolve_msaa);
		// we need to resolve rt_Generic_1 into rt_Generic_1_r
		HW.pContext->ResolveSubresource(rt_Generic_1->pSurface, 0,
		                                rt_Generic_1_r->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
		HW.pContext->ResolveSubresource(rt_Generic_0->pSurface, 0,
		                                rt_Generic_0_r->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
	}

	phase_bus(ShaderBus::stage_scene, nullptr, svp_ref_bus_captured);

	bus_readback_capture(ShaderBus::readback_scene, rt_Generic_0->pSurface);
	// for msaa we need a resolved color buffer - Holger
	timers.begin(svp_stats::SEC_C_BLOOM);
	phase_bloom(); // HDR RT invalidated here
	timers.end(svp_stats::SEC_C_BLOOM);

	//RImplementation.rmNormal();
	//u_setrt(rt_Generic_1,0,0,HW.pBaseZB);

	// Distortion filter
	BOOL bDistort = RImplementation.o.distortion_enabled; // This can be modified
	{
		if ((
			0 == RImplementation.GMBase.RGraph.mapStaticSorted.Distort.size() &&
			0 == RImplementation.GMBase.RGraph.mapDynamicSorted.Distort.size() &&
			0 == RImplementation.GMBase.RGraph.mapHUDSorted.Distort.size()
			) && !_menu_pp
		)		
			bDistort = FALSE;
		if (bDistort)
		{
			PIX_EVENT(render_distort_objects);
			FLOAT ColorRGBA[4] = {127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 127.0f / 255.0f};
			if (!RImplementation.o.dx10_msaa)
			{
				u_setrt(rt_Generic_1, 0, 0, u_SceneDepth()); // Now RT is a distortion mask
				HW.pContext->ClearRenderTargetView(rt_Generic_1->pRT, ColorRGBA);
			}
			else
			{
				u_setrt(rt_Generic_1_r, 0, 0, RImplementation.Target->rt_MSAADepth->pZRT);
				// Now RT is a distortion mask
				HW.pContext->ClearRenderTargetView(rt_Generic_1_r->pRT, ColorRGBA);
			}
			RCache.set_CullMode(CULL_CCW);
			RCache.set_Stencil(FALSE);
			RCache.set_ColorWriteEnable();
			//CHK_DX(HW.pDevice->Clear	( 0L, NULL, D3DCLEAR_TARGET, color_rgba(127,127,0,127), 1.0f, 0L));
			RImplementation.GMBase.r_dsgraph_render_distort();
			if (g_pGamePersistent) g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
			// pip the composited lens must not warp, stamp the mask neutral over its footprint
			if (Device.true_pip_on && this == RImplementation.TargetMain
				&& Device.m_SecondViewport.IsSVPActive()
				&& !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
			{
				if (ps_r__svp_stats) ++svp_counters.distort_guard; // overlay proof the distort guard stamped
				svp_ledger_distort_guard = 1;
				EnsureScopeShaders();
				draw_scope(s_svp_distort_stamp, []() { RCache.set_c("scope_phase", 0); });
			}
		}
	}

	/*
	   if( RImplementation.o.dx10_msaa )
	   {
	      // we need to resolve rt_Generic_1 into rt_Generic_1_r
	      if( bDistort )
	         HW.pDevice->ResolveSubresource( rt_Generic_1_r->pTexture->surface_get(), 0, rt_Generic_1->pTexture->surface_get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM );
	   }
	   */
	RCache.set_Stencil(FALSE);

	// With an upscaler, reconstruct here: the rest of the post chain runs at display resolution.
	if (chainAfterUpscale)
	{
		// Only scene passes read the previous positions: keep them render-sized.
		if (ssfx_PrevPos_Requiered)
			HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
		// First in the post chain, so they can stay in the scene while the rest moves.
		if (sunshaftsBeforeUpscale && screenSpaceSunshafts)
		{
			PIX_EVENT(phase_sunshafts);
			phase_sunshafts();
		}
		// Post-Upscale Lens: the lens slot runs after reconstruction, but frame generation takes the
		// scene's motion vectors at the reconstruction (dlss_post_upscale), so the scope image's
		// motion over the lens goes in first, as the late lens pass wrote it in the old order.
		if (this == RImplementation.TargetMain && ps_r__svp_lens_after_upscale)
			phase_svp_lens_motion();
		dlss_post_upscale();
		dlss_post_effects(dlss_post_jitter.x, dlss_post_jitter.y);
		// Beams and the volumetric sun change on their own but carry the motion
		// of the scene behind them; in the upscaler's history they became grids.
		// A distortion mask now fills rt_Generic_1; it used to overwrite their
		// bloom overflow there, so skip that output.
		if (volumetric && !sunshaftsBeforeUpscale)
			phase_combine_volumetric(!bDistort);
	}

	if (screenSpaceSunshafts && !sunshaftsBeforeUpscale)
	{
		PIX_EVENT(phase_sunshafts);
		timers.begin(svp_stats::SEC_C_SUNSHAFT);
		phase_sunshafts();
		timers.end(svp_stats::SEC_C_SUNSHAFT);
	}

	if (RImplementation.o.ssfx_fog && ps_ssfx_fog_scattering > 0)
	{
		PIX_EVENT(phase_ssfx_fog_scattering);
		timers.begin(svp_stats::SEC_C_FOG);
		phase_ssfx_fog_scattering();
		timers.end(svp_stats::SEC_C_FOG);
	}

    svp_stats::section_begin(svp_stats::SEC_D_REFCAP);
    if (bDistort) scope_reference_capture_distortion();
    if (scope_reference_capture_begin())
        scope_reference_capture_end();
    svp_stats::section_end(svp_stats::SEC_D_REFCAP);

	// pip with DLSS on, skip the SVP engine AA/post so rt_Generic_0$svp stays aliased + jittered for the
	// eval (DLSS does its own reconstruction), main + off + gate-0 keep the stock AA path unchanged
	const bool svp_dlss_skip_aa = (ps_r__svp_dlss != 0 && Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp);

	// pip the SVP runs TAA before motion blur + the lens paint so it reprojects with the SVP's own
	// motion vectors, the main view keeps its TAA at the end (below)
	// r__svp_taa: with an upscaler, ssfx_taa is normally off (DLSS replaces the main TAA), which
	// left the scope view with no anti-aliasing at all. DLSS reconstructs the lens but cannot
	// stabilise aliasing inside the scope image, so wide fields (low effective magnification)
	// smeared while moving (2026-11-15). The scope view keeps its own TAA then.
	timers.begin(svp_stats::SEC_D_AAMB);
	const bool svp_taa = ps_ssfx_taa.x > 0 || (ps_r__svp_taa && dlss::Configured());
	if (RImplementation.o.ssfx_taa && svp_taa &&
		Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp && !svp_dlss_skip_aa)
	{
		phase_ssfx_taa();
		scope_reference_capture_taa(); // the Reference capture was taken before this TAA
	}

	// pip r__svp_skip_motionblur drops motion blur on the scope pass, magnified blur is an artifact
	if (RImplementation.o.ssfx_motionblur && ps_ssfx_motionblur.y > 0 && !svp_dlss_skip_aa
		&& !(svp_pass && ps_r__svp_skip_motionblur))
	{
		PIX_EVENT(phase_ssfx_motion_blur);
		phase_ssfx_motion_blur();
	}
	timers.end(svp_stats::SEC_D_AAMB);

	// pip composite the lens once on the MAIN view only, whenever a 3DSS scope is aimed under true_pip
	// (magnified or a 1x reflex/eyepiece was captured), true_pip off keeps the stock scope_3D_fake_enabled gate
	// (without the Post-Upscale Lens, skipped on the one frame a lens appears while the post chain
	// already runs after reconstruction)
	const bool lensSlot = this == RImplementation.TargetMain
		&& (scope_3D_fake_enabled
			|| (Device.true_pip_on
				&& (Device.m_SecondViewport.IsSVPActive()
					|| !RImplementation.GMBase.RGraph.mapReflexHUDSorted.empty()
					|| !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()
					|| !RImplementation.GMBase.RGraph.mapScopeHUDOverlay.empty())));
	if (lensSlot && !postAfterUpscale)
	{
		svp_stats::cpu_begin(svp_stats::CPU_LENS);
		svp_stats::section_begin(svp_stats::SEC_D_RETICLE);
		phase_3DSSReticle(); // PiP reticle/depth overlays and legacy 3DSS
		svp_stats::section_end(svp_stats::SEC_D_RETICLE);
		svp_stats::cpu_end(svp_stats::CPU_LENS);
	}
	// Post-Upscale Lens: the same slot at display size, after reconstruction and before the
	// post-processing below, which then grades the lens with the rest of the frame.
	else if (lensSlot && chainAfterUpscale && ps_r__svp_lens_after_upscale)
	{
		svp_stats::cpu_begin(svp_stats::CPU_LENS);
		svp_stats::section_begin(svp_stats::SEC_D_RETICLE);
		phase_lens_after_upscale();
		svp_stats::section_end(svp_stats::SEC_D_RETICLE);
		svp_stats::cpu_end(svp_stats::CPU_LENS);
	}

    // Real HUD glass follows opaque optical composition, before bloom/NVG/scene effects
    // (not under night vision with deferred glass, scope_glass_forward_layer_allowed).
    if (this == RImplementation.TargetMain && !postAfterUpscale && scope_glass_forward_layer_allowed() && prepare_scope_physical_glass()) {
        u_setrt(rt_Generic_0, nullptr, rt_Position, baseZB);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        svp_stats::section_begin(svp_stats::SEC_D_PHYSGLASS);
        RImplementation.GMBase.r_dsgraph_render_physical_glass(ScopeGlassPass::forward);
        svp_stats::section_end(svp_stats::SEC_D_PHYSGLASS);
    }

	// Compute blur textures for the SVP post effects without changing the DLSS input
	// Off keeps the stock IsSVPFrame skip
	if ((Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp) || !Device.m_SecondViewport.IsSVPFrame())
	{
		PIX_EVENT(phase_blur);
		timers.begin(svp_stats::SEC_C_BLUR);
		phase_blur();
		timers.end(svp_stats::SEC_C_BLUR);
	}

	//Compute bloom (new)
	if (RImplementation.o.ssfx_bloom)
	{
		// pip run bloom on the SVP pass too so magnified bright sources flare (per-target buffers)
		if ((Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp && ps_r__svp_bloom)
			|| !Device.m_SecondViewport.IsSVPFrame())
		{
			timers.begin(svp_stats::SEC_C_BLOOM);
			phase_ssfx_bloom();
			timers.end(svp_stats::SEC_C_BLOOM);
		}
		else
			HW.pContext->ClearRenderTargetView(rt_ssfx_bloom1->pRT, ColorRGBA);
	}
	else
	{
		PIX_EVENT(phase_pp_bloom);
		phase_pp_bloom();
	}
	
	// pip dof/lut run in the SVP combine AND again over the composited lens in the main pass, the
	// skip cvars land each exactly once on scope pixels (default 0 keeps the current doubled look)
	const bool svp_pass_now = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp;
	// v0.7.9: the PiP scene's own pass takes no DOF. DOF there is the weapon / eye effect of SSS and
	// the stock focus blur, and no weapon stands in front of that view; it softened the whole scope
	// image (peripheral blur) and copied it through rt_dof and rt_Color for nothing. The main view's
	// DOF keeps the lens out (phase_dof, scope_dof_keep_lens). With r__svp_wpn_dof 0 (default) the
	// main view takes no DOF either while a PiP scope is aimed: the scope stayed soft otherwise.
	const bool scoped_no_dof = !ps_r__svp_wpn_dof && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive();
	if (ps_r2_ls_flags.test(R2FLAG_DOF) && !svp_pass_now && !scoped_no_dof)
	{
		PIX_EVENT(phase_dof);
		timers.begin(svp_stats::SEC_C_DOF);
		phase_dof();
		timers.end(svp_stats::SEC_C_DOF);
	}

	// r__svp_lens_after_upscale 2: sunshafts, fog, blur, bloom and DOF are done at render size. Reconstruct,
	// draw the lens at display size, then the LUT and the combine grade it with the rest of the frame.
	// Every frame takes this order, aimed or not, so the upscaler's input never changes as a scope comes up.
	if (lensOnlyAfter)
	{
		if (ssfx_PrevPos_Requiered)
			HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
		phase_svp_lens_motion();
		dlss_post_upscale();
		dlss_post_effects(dlss_post_jitter.x, dlss_post_jitter.y); // laser beams, under the lens
		if (lensSlot)
		{
			svp_stats::cpu_begin(svp_stats::CPU_LENS);
			svp_stats::section_begin(svp_stats::SEC_D_RETICLE);
			phase_lens_after_upscale();
			svp_stats::section_end(svp_stats::SEC_D_RETICLE);
			svp_stats::cpu_end(svp_stats::CPU_LENS);
		}
	}

	// lean drops the lut grade and its copy back, only once the resolved shader verifies as a passthrough
	const bool lean_lut = (ps_r__pp_lean != 0) && lean_lut_identity();
	if (lean_lut)
		svp_counters.lean_flags |= svp_stats::LEAN_LUT;
	else
	{
		PIX_EVENT(phase_lut);
		timers.begin(svp_stats::SEC_C_LUT);
		phase_lut();
		timers.end(svp_stats::SEC_C_LUT);
	}

	// pip the eye side overlays apply once on the main pass, with DLSS they render in the
	// display-resolution postprocess instead (phase_dlss_postprocess)
	if(ps_r2_mask_control.x > 0 && !dlss::Configured() && !svp_pass_now)
	{
		{
			PIX_EVENT(phase_gasmask_dudv);
			phase_gasmask_dudv();
		}
		if (ps_r2_drops_control.x > 0)
		{
			PIX_EVENT(phase_gasmask_drops);
			phase_gasmask_drops();
		}
	}

	if (ps_r2_nightvision > 0 && !dlss::Configured() && !svp_pass_now)
	{
		reticle_glow_compose_before_nightvision(); // 3DSS reticle light through the night vision tube
		if (!svp_nvg_pass())
			phase_nightvision();
	}

	//--DSR-- HeatVision_start
	if (ps_r2_heatvision > 0 && !dlss::Configured() && !svp_pass_now)
	{
		PIX_EVENT(phase_heatvision);
		phase_heatvision();
	}
	//--DSR-- HeatVision_end

	// pip the physical scope renders the sight when the true-PiP SVP is live, the 2D shader-scope
	// overlay (crookr fakescope) would paint its own floating reticle over the rigid image
	if (scope_fake_enabled && !dlss::Configured() && !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()))
	{
		PIX_EVENT(phase_fakescope);
		phase_fakescope(); //crookr
	}

    //SMAA
	if (ps_smaa_quality && !postAfterUpscale && !dlss::Active() && !svp_dlss_skip_aa) // pip skip on the DLSS SVP pass (eval reconstructs)
	{
        PIX_EVENT(SMAA);
        phase_smaa();
        RCache.set_Stencil(FALSE);
    }
	
	// main + off path TAA at the stock position (the true-PiP SVP ran its TAA early, above),
	// with DLSS the reconstruction replaces the engine AA entirely
	if (RImplementation.o.ssfx_taa && ps_ssfx_taa.x > 0 && !dlss::Configured() &&
		!(Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp))
	{
		timers.begin(svp_stats::SEC_C_TAA);
		phase_ssfx_taa();
		timers.end(svp_stats::SEC_C_TAA);
	}

	// pip clear the scope capture maps at the main-pass tail after every consumer (lens composite,
	// nvg split, taa mask stamp), unconditional of the taa path, frame-start clear covers staleness
	if (this == RImplementation.TargetMain)
	{
		const auto& lensGraph = RImplementation.GMBase.RGraph;
		dlss_post_scope_seen = !lensGraph.mapScopeHUDSorted.empty() || !lensGraph.mapScopeHUDObjective.empty()
			|| !lensGraph.mapPhysicalScopeGlass.empty() || !lensGraph.mapReflexHUDSorted.empty()
			|| !lensGraph.mapScopeHUDOverlay.empty();
		// Keep a copy of PiP eyepiece lens meshes for dlss_post_effects so the 1x main-view laser
		// depth-occludes cleanly behind the already-composited PiP lens instead of bleeding over it.
		if (!postAfterUpscale && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()
			&& DlssEffectsAfterUpscale() && !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
			RImplementation.GMBase.RGraph.mapDlssPipLensMask = RImplementation.GMBase.RGraph.mapScopeHUDSorted;
		else
			RImplementation.GMBase.RGraph.mapDlssPipLensMask.clear();
		// lenses left for phase_dlss_scope survive until it draws them
		if (dlss_scope_frame != Device.dwFrame)
			RImplementation.GMBase.RGraph.mapScopeHUDSorted.clear();
		RImplementation.GMBase.RGraph.mapScopeHUDObjective.clear();
		RImplementation.GMBase.RGraph.mapPhysicalScopeGlass.clear();
		RImplementation.GMBase.RGraph.mapReflexHUDSorted.clear();
		RImplementation.GMBase.RGraph.mapScopeHUDOverlay.clear();
	}

	if (ssfx_PrevPos_Requiered && !postAfterUpscale)
	{
		svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_prevPos));
		HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
		svp_copy_end(SVP_CP_HIST);
	}

	// PP enabled ?
	//	Render to RT texture to be able to copy RT even in windowed mode.
	BOOL PP_Complex = u_need_PP() | (BOOL)RImplementation.m_bMakeAsyncSS;
	if (_menu_pp) PP_Complex = FALSE;

	// HOLGER - HACK
	PP_Complex = TRUE;

	// Combine everything + perform AA
	if (RImplementation.o.dx10_msaa)
	{
		if (PP_Complex) u_setrt(rt_Generic, 0, 0, u_SceneDepth()); // LDR RT
		else u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, u_SceneDepth());
	}
	else
	{
		if (PP_Complex) u_setrt(rt_Color, 0, 0, u_SceneDepth()); // LDR RT
		else u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, u_SceneDepth());
	}
	//. u_setrt				( Device.dwWidth,Device.dwHeight,HW.pBaseRT,NULL,NULL,HW.pBaseZB);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);


	timers.begin(svp_stats::SEC_C_COMBINE2);
	if (1)
	{
		PIX_EVENT_C(combine_2, dx10_marker_combine);
		//
		struct v_aa
		{
			Fvector4 p;
			Fvector2 uv0;
			Fvector2 uv1;
			Fvector2 uv2;
			Fvector2 uv3;
			Fvector2 uv4;
			Fvector4 uv5;
			Fvector4 uv6;
		};

		float _w = float(RenderScreenWidth());
		float _h = float(RenderScreenHeight());
		float ddw = 1.f / _w;
		float ddh = 1.f / _h;
		p0.set(.5f / _w, .5f / _h);
		p1.set((_w + .5f) / _w, (_h + .5f) / _h);

		// Fill vertex buffer
		v_aa* pv = (v_aa*)RCache.Vertex.Lock(4, g_aa_AA->vb_stride, Offset);
		pv->p.set(EPS, float(_h + EPS), EPS, 1.f);
		pv->uv0.set(p0.x, p1.y);
		pv->uv1.set(p0.x - ddw, p1.y - ddh);
		pv->uv2.set(p0.x + ddw, p1.y + ddh);
		pv->uv3.set(p0.x + ddw, p1.y - ddh);
		pv->uv4.set(p0.x - ddw, p1.y + ddh);
		pv->uv5.set(p0.x - ddw, p1.y, p1.y, p0.x + ddw);
		pv->uv6.set(p0.x, p1.y - ddh, p1.y + ddh, p0.x);
		pv++;
		pv->p.set(EPS, EPS, EPS, 1.f);
		pv->uv0.set(p0.x, p0.y);
		pv->uv1.set(p0.x - ddw, p0.y - ddh);
		pv->uv2.set(p0.x + ddw, p0.y + ddh);
		pv->uv3.set(p0.x + ddw, p0.y - ddh);
		pv->uv4.set(p0.x - ddw, p0.y + ddh);
		pv->uv5.set(p0.x - ddw, p0.y, p0.y, p0.x + ddw);
		pv->uv6.set(p0.x, p0.y - ddh, p0.y + ddh, p0.x);
		pv++;
		pv->p.set(float(_w + EPS), float(_h + EPS), EPS, 1.f);
		pv->uv0.set(p1.x, p1.y);
		pv->uv1.set(p1.x - ddw, p1.y - ddh);
		pv->uv2.set(p1.x + ddw, p1.y + ddh);
		pv->uv3.set(p1.x + ddw, p1.y - ddh);
		pv->uv4.set(p1.x - ddw, p1.y + ddh);
		pv->uv5.set(p1.x - ddw, p1.y, p1.y, p1.x + ddw);
		pv->uv6.set(p1.x, p1.y - ddh, p1.y + ddh, p1.x);
		pv++;
		pv->p.set(float(_w + EPS), EPS, EPS, 1.f);
		pv->uv0.set(p1.x, p0.y);
		pv->uv1.set(p1.x - ddw, p0.y - ddh);
		pv->uv2.set(p1.x + ddw, p0.y + ddh);
		pv->uv3.set(p1.x + ddw, p0.y - ddh);
		pv->uv4.set(p1.x - ddw, p0.y + ddh);
		pv->uv5.set(p1.x - ddw, p0.y, p0.y, p1.x + ddw);
		pv->uv6.set(p1.x, p0.y - ddh, p0.y + ddh, p1.x);
		pv++;
		RCache.Vertex.Unlock(4, g_aa_AA->vb_stride);

		//	Set up variable


		// Draw COLOR
		if (!RImplementation.o.dx10_msaa)
		{
			if (ps_r2_ls_flags.test(R2FLAG_AA)) RCache.set_Element(s_combine->E[bDistort ? 3 : 1]);
				// look at blender_combine.cpp
			else RCache.set_Element(s_combine->E[bDistort ? 4 : 2]); // look at blender_combine.cpp
		}
		else
		{
			if (ps_r2_ls_flags.test(R2FLAG_AA)) RCache.set_Element(s_combine_msaa[0]->E[bDistort ? 3 : 1]);
				// look at blender_combine.cpp
			else RCache.set_Element(s_combine_msaa[0]->E[bDistort ? 4 : 2]); // look at blender_combine.cpp
		}
		RCache.set_c("e_barrier", ps_r2_aa_barier.x, ps_r2_aa_barier.y, ps_r2_aa_barier.z, 0);
		RCache.set_c("e_weights", ps_r2_aa_weight.x, ps_r2_aa_weight.y, ps_r2_aa_weight.z, 0);
		RCache.set_c("e_kernel", ps_r2_aa_kernel, ps_r2_aa_kernel, ps_r2_aa_kernel, 0);
		RCache.set_c("m_current", Matrix_current);
		RCache.set_c("m_previous", Matrix_previous);
		RCache.set_c("m_blur", m_blur_scale.x, m_blur_scale.y, 0, 0);
		/////lvutner		
		RCache.set_c("mask_control", ps_r2_mask_control.x, ps_r2_mask_control.y, ps_r2_mask_control.z, ps_r2_mask_control.w);

		RCache.set_c("tnmp_a", ps_r2_tnmp_a);
		RCache.set_c("tnmp_b", ps_r2_tnmp_b);
		RCache.set_c("tnmp_c", ps_r2_tnmp_c);
		RCache.set_c("tnmp_d", ps_r2_tnmp_d);
		RCache.set_c("tnmp_e", ps_r2_tnmp_e);
		RCache.set_c("tnmp_f", ps_r2_tnmp_f);
		RCache.set_c("tnmp_w", ps_r2_tnmp_w);

		RCache.set_c("tnmp_exposure", ps_r2_tnmp_exposure);
		RCache.set_c("tnmp_gamma", ps_r2_tnmp_gamma);
		RCache.set_c("tnmp_onoff", ps_r2_tnmp_onoff);

		//////////

		RCache.set_Geometry(g_aa_AA);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	}
	timers.end(svp_stats::SEC_C_COMBINE2);
	RCache.set_Stencil(FALSE);

	if (RImplementation.o.dx11_hdr10) {
		// TODO: we should be able to avoid a copy if both are enabled
		if (ps_r4_hdr10_bloom_on) {
			PIX_EVENT(phase_hdr10_bloom);
			HW.pContext->CopyResource(rt_Generic_0->pSurface, rt_Color->pSurface);
			phase_hdr10_bloom(); // samples from rt_Generic_0, writes to rt_Color
		}
		if (ps_r4_hdr10_flare_on) {
			PIX_EVENT(phase_hdr10_lens_flare);
			HW.pContext->CopyResource(rt_Generic_0->pSurface, rt_Color->pSurface);
			phase_hdr10_lens_flare(); // samples from rt_Generic_0, writes to rt_Color
		}
	}
	timers.begin(svp_stats::SEC_D_VSLR);
	scope_vslr_render(*this);
	timers.end(svp_stats::SEC_D_VSLR);
	timers.begin(svp_stats::SEC_D_GLOW);
	reticle_glow_compose(); // 3DSS reticle glow, after bloom, the tone curve and the HDR10 bloom
	timers.end(svp_stats::SEC_D_GLOW);

	//	if FP16-BLEND !not! supported - draw flares here, overwise they are already in the bloom target
	/* if (!RImplementation.o.fp16_blend)*/
	// With an upscaler, flares are drawn after reconstruction (phase_dlss_postprocess)
	if (ps_r2_anomaly_flags.test(R2_AN_FLAG_FLARES) && ps_r2_heatvision == 0 && !dlss::Configured()) //--DSR-- HeatVision
		g_pGamePersistent->Environment().RenderFlares(); // lens-flares

	phase_bus(ShaderBus::stage_post);

	//	PP-if required
	// pip the svp pass skips phase_pp, it writes the real backbuffer
	if (PP_Complex && !(Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp))
	{
		PIX_EVENT_C(phase_pp, dx10_marker_post);
		timers.begin(svp_stats::SEC_C_PHASE_PP);
		phase_pp();
		timers.end(svp_stats::SEC_C_PHASE_PP);
	}

#ifdef XR_DX12_BRIDGE
    // Display-sized postprocessed scene, before the ordinary 2D HUD is drawn.
    fg::CaptureHudless(fg_hudless_image());
#endif
	//	Re-adapt luminance
	RCache.set_Stencil(FALSE);

	//*** exposure-pipeline-clear
	{
		std::swap(rt_LUM_pool[0], rt_LUM_pool[1]);
		if (this == RImplementation.TargetMain) // svp: the eye adaptation for the pupil model (svp_eye_adaptation.h)
			SvpEyeAdaptation::Capture(rt_LUM_pool[0]->pSurface);
		t_LUM_src->surface_set(NULL);
		t_LUM_dest->surface_set(NULL);
	}

#ifdef DEBUG
	RCache.set_CullMode	( CULL_CCW );
	static	xr_vector<Fplane>		saved_dbg_planes;
	if (bDebug)		saved_dbg_planes= dbg_planes;
	else			dbg_planes		= saved_dbg_planes;
	if (1) for (u32 it=0; it<dbg_planes.size(); it++)
	{
		Fplane&		P	=	dbg_planes[it];
		Fvector		zero	;
		zero.mul	(P.n,P.d);
		
		Fvector             L_dir,L_up=P.n,L_right;
		L_dir.set           (0,0,1);                if (_abs(L_up.dotproduct(L_dir))>.99f)  L_dir.set(1,0,0);
		L_right.crossproduct(L_up,L_dir);           L_right.normalize       ();
		L_dir.crossproduct  (L_right,L_up);         L_dir.normalize         ();

		Fvector				p0,p1,p2,p3;
		float				sz	= 100.f;
		p0.mad				(zero,L_right,sz).mad	(L_dir,sz);
		p1.mad				(zero,L_right,sz).mad	(L_dir,-sz);
		p2.mad				(zero,L_right,-sz).mad	(L_dir,-sz);
		p3.mad				(zero,L_right,-sz).mad	(L_dir,+sz);
		RCache.dbg_DrawTRI	(Fidentity,p0,p1,p2,0xffffffff);
		RCache.dbg_DrawTRI	(Fidentity,p2,p3,p0,0xffffffff);
	}

	static	xr_vector<dbg_line_t>	saved_dbg_lines;
	if (bDebug)		saved_dbg_lines	= dbg_lines;
	else			dbg_lines		= saved_dbg_lines;
	if (1) for (u32 it=0; it<dbg_lines.size(); it++)
	{
		RCache.dbg_DrawLINE		(Fidentity,dbg_lines[it].P0,dbg_lines[it].P1,dbg_lines[it].color);
	}
#endif

	// ********************* Debug
	/*
	if (0)		{
		u32		C					= color_rgba	(255,255,255,255);
		float	_w					= float(RenderScreenWidth())/3;
		float	_h					= float(RenderScreenHeight())/3;

		// draw light-spheres
#ifdef DEBUG
		if (0) for (u32 it=0; it<dbg_spheres.size(); it++)
		{
			Fsphere				S	= dbg_spheres[it].first;
			Fmatrix				M;	
			u32				ccc		= dbg_spheres[it].second.get();
			M.scale					(S.R,S.R,S.R);
			M.translate_over		(S.P);
			RCache.dbg_DrawEllipse	(M,ccc);
			RCache.dbg_DrawAABB		(S.P,.05f,.05f,.05f,ccc);
		}
#endif
		// Draw quater-screen quad textured with our direct-shadow-map-image
		if (1) 
		{
			u32							IX=0,IY=1;
			p0.set						(.5f/_w, .5f/_h);
			p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

			// Fill vertex buffer
			FVF::TL* pv					= (FVF::TL*) RCache.Vertex.Lock	(4,g_combine->vb_stride,Offset);
			pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
			pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
			RCache.Vertex.Unlock		(4,g_combine->vb_stride);

			// Draw COLOR
			RCache.set_Shader			(s_combine_dbg_0);
			RCache.set_Geometry			(g_combine);
			RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
		}

		// Draw quater-screen quad textured with our accumulator
		if (0)
		{
			u32							IX=1,IY=1;
			p0.set						(.5f/_w, .5f/_h);
			p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

			// Fill vertex buffer
			FVF::TL* pv					= (FVF::TL*) RCache.Vertex.Lock	(4,g_combine->vb_stride,Offset);
			pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
			pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
			RCache.Vertex.Unlock		(4,g_combine->vb_stride);

			// Draw COLOR
			RCache.set_Shader			(s_combine_dbg_1);
			RCache.set_Geometry			(g_combine);
			RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
		}
	}
	*/
#ifdef DEBUG
	dbg_spheres.clear	();
	dbg_lines.clear		();
	dbg_planes.clear	();
#endif
	bus_readback_capture(ShaderBus::readback_backbuffer, nullptr);
}

// The combine's fullscreen quad, its texture coordinates tiling the jitter texture, and its constants (V0.4 split).
// Scene stage: under an upscaler the quad tiles the render-size targets (RenderScreenWidth).
u32 CRenderTarget::combine_quad()
{
	u32 offset = 0;
	float scale_X = float(RenderScreenWidth()) / float(TEX_jitter);
	float scale_Y = float(RenderScreenHeight()) / float(TEX_jitter);
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	pv->set(-1, 1, 0, 1, 0, 0, scale_Y);
	pv++;
	pv->set(-1, -1, 0, 0, 0, 0, 0);
	pv++;
	pv->set(1, 1, 1, 1, 0, scale_X, scale_Y);
	pv++;
	pv->set(1, -1, 1, 0, 0, scale_X, 0);
	pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	return offset;
}

void CRenderTarget::combine_bind(const ref_shader& shader)
{
	RCache.set_Element(shader->E[0]);
	RCache.set_Geometry(g_combine);
	combine_constants();
}

// The combine's ambient, sky, sun and fog constants, for the current element.
void CRenderTarget::combine_constants()
{
	const CEnvDescriptorMixer& envdesc = *g_pGamePersistent->Environment().CurrentEnv;
	const float minamb = 0.001f;
	Fvector4 ambclr = {
		_max(envdesc.ambient.x * 2, minamb), _max(envdesc.ambient.y * 2, minamb),
		_max(envdesc.ambient.z * 2, minamb), 0
	};
	ambclr.mul(ps_r2_sun_lumscale_amb + g_pGamePersistent->nv_shader_data.lum_factor);

	Fvector4 envclr = {
		envdesc.hemi_color.x * 2 + EPS, envdesc.hemi_color.y * 2 + EPS, envdesc.hemi_color.z * 2 + EPS,
		envdesc.weight
	};

	Fvector4 fogclr = { envdesc.fog_color.x, envdesc.fog_color.y, envdesc.fog_color.z, 0 };
	envclr.x *= 2 * ps_r2_sun_lumscale_hemi;
	envclr.y *= 2 * ps_r2_sun_lumscale_hemi;
	envclr.z *= 2 * ps_r2_sun_lumscale_hemi;
	Fvector4 sunclr, sundir;

	float fSSAONoise = 2.0f;
	fSSAONoise *= tan(deg2rad(67.5f / 2.0f));
	fSSAONoise /= tan(deg2rad(Device.fFOV / 2.0f));

	float fSSAOKernelSize = 150.0f;
	fSSAOKernelSize *= tan(deg2rad(67.5f / 2.0f));
	fSSAOKernelSize /= tan(deg2rad(Device.fFOV / 2.0f));

	// sun-params
	{
		light* fuckingsun = (light*)RImplementation.Lights.sun_adapted._get();
		Fvector L_dir, L_clr;
		float L_spec;
		L_clr.set(fuckingsun->color.r, fuckingsun->color.g, fuckingsun->color.b);
		L_spec = u_diffuse2s(L_clr);
		Device.mView.transform_dir(L_dir, fuckingsun->direction);
		L_dir.normalize();

		sunclr.set(L_clr.x, L_clr.y, L_clr.z, L_spec);
		sundir.set(L_dir.x, L_dir.y, L_dir.z, 0);
	}

	RCache.set_c("m_v2w", Device.mInvView);
	RCache.set_c("L_ambient", ambclr);

	RCache.set_c("Ldynamic_color", sunclr);
	RCache.set_c("Ldynamic_dir", sundir);

	RCache.set_c("env_color", envclr);
	RCache.set_c("fog_color", fogclr);

	RCache.set_c("ssao_noise_tile_factor", fSSAONoise);
	RCache.set_c("ssao_kernel_size", fSSAOKernelSize);
}

void CRenderTarget::phase_wallmarks()
{
	// Targets
	RCache.set_RT(NULL, 2);
	RCache.set_RT(NULL, 1);
	if (!RImplementation.o.dx10_msaa)
		u_setrt(rt_Color,NULL,NULL, u_SceneDepth());
	else
		u_setrt(rt_Color,NULL,NULL, rt_MSAADepth->pZRT);
	// Stencil	- draw only where stencil >= 0x1
	RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
	RCache.set_CullMode(CULL_CCW);
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
}

void CRenderTarget::phase_combine_volumetric(bool high)
{
	PIX_EVENT(phase_combine_volumetric);
	u32 Offset = 0;
	// With smoothed sunshafts after reconstruction, the combine reads the volumetric
	// lights over time: already display-sized and unjittered.
	ID3DBaseTexture* raw = DlssVolumetricOverTime() ?
		dlss_volumetric_over_time(dlss_post_jitter.x, dlss_post_jitter.y) : nullptr;
	//Fvector2	p0,p1;

	//	TODO: DX10: Remove half pixel offset here

	//u_setrt(rt_Generic_0,0,0,HW.pBaseZB );			// LDR RT
	if (!RImplementation.o.dx10_msaa)
		u_setrt(rt_Generic_0, high ? rt_Generic_1 : ref_rt(), 0, u_SceneDepth());
	else
		u_setrt(rt_Generic_0_r, rt_Generic_1_r, 0, RImplementation.Target->rt_MSAADepth->pZRT);
	//	Sets limits to both render targets
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
	{
		// Fill VB
		//float scale_X = float(Device.dwWidth) / float(TEX_jitter);
		//float scale_Y = float(Device.dwHeight) / float(TEX_jitter);

		// Fill vertex buffer
		FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
		pv->set(-1, 1, 0, 1, 0, 0, 1); pv++;
		pv->set(-1, -1, 0, 0, 0, 0, 0); pv++;
		pv->set(1, 1, 1, 1, 0, 1, 1); pv++;
		pv->set(1, -1, 1, 0, 0, 1, 0); pv++;
		RCache.Vertex.Unlock(4, g_combine->vb_stride);

		// Draw
		RCache.set_Element(s_combine_volumetric->E[0]);
		if (raw)
			RCache.set_c("dlss_volumetric_params", 0.f, 0.f, 1.f, 0.f);
		else if (dlss_post_swapped)
			RCache.set_c("dlss_volumetric_params", dlss_post_jitter.x / float(dlss::RenderWidth()),
				dlss_post_jitter.y / float(dlss::RenderHeight()), 1.f, 0.f);
		else
			RCache.set_c("dlss_volumetric_params", 0.f, 0.f, 0.f, 0.f);
		//RCache.set_Geometry			(g_combine_VP		);
		RCache.set_Geometry(g_combine);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
        scope_reference_capture_volumetric(Offset);
	}
	RCache.set_ColorWriteEnable();
	if (raw)
	{
		rt_Generic_2->pTexture->surface_set(raw);
		_RELEASE(raw);
		RCache.InvalidateTextures();
	}
}
