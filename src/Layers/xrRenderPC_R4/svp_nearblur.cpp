#include "stdafx.h"
#if defined(USE_DX11)
#include "../xrRender/dxRenderDeviceRender.h"
#include "svp_optics.h" // pip svp_optic_eye_coupled, the data driven eyepiece gate
#endif

#if defined(USE_DX11)

// Shared thin-lens near-field defocus kernel: runs on either the LDR/HDR rt_Generic_0 -> rt_secondVP
// capture or the Reference linear HDR rt_scope_reference_raw -> rt_scope_reference_scene_temp buffer.
bool CRenderTarget::svp_nearblur_run(ID3DTexture2D* srcSurface, ID3DRenderTargetView* dstRT, bool hdrReference)
{
	// Near-field defocus applies to eye-coupled optical scopes; uncoupled displays and live thermal
	// sensors keep full depth of field.
	if (!ps_r__svp_near_blur_enable || ps_r__svp_near_blur <= 0.01f || scope_svp_enabled < 2 || !svp_optic_eye_coupled() ||
		svp_thermal_overlay_active() || !rt_Position || !srcSurface || !dstRT)
		return false;

	EnsureScopeShaders();
	// The gather reads the z copy and the per-tile reach; without either, fall back to a plain copy.
	if (!(s_svp_nearblur && s_svp_nb_z && s_svp_nb_tile && s_svp_nb_dilate && s_svp_nb_dilate->E[2] && rt_svp_nb_z && rt_svp_nb_reach[0]))
		return false;

	// Choose a mip-chain staging texture whose format and extent match srcSurface so CopySubresourceRegion
	// and GenerateMips work safely for both regular captures and FP16 Reference HDR captures.
	ID3DTexture2D* mipSurf = nullptr;
	ref_texture* mipTex = nullptr;
	D3D_TEXTURE2D_DESC srcDesc = {};
	srcSurface->GetDesc(&srcDesc);

	if (m_svp_nb_mip_surf && m_svp_nb_mip_tex)
	{
		D3D_TEXTURE2D_DESC mipDesc = {};
		m_svp_nb_mip_surf->GetDesc(&mipDesc);
		if (mipDesc.Format == srcDesc.Format && mipDesc.Width == srcDesc.Width && mipDesc.Height == srcDesc.Height)
		{
			mipSurf = m_svp_nb_mip_surf;
			mipTex = &m_svp_nb_mip_tex;
		}
	}
	if (!mipSurf && hdrReference)
	{
		bool recreate = !m_svp_nb_ref_mip_surf;
		if (m_svp_nb_ref_mip_surf)
		{
			D3D_TEXTURE2D_DESC refDesc = {};
			m_svp_nb_ref_mip_surf->GetDesc(&refDesc);
			if (refDesc.Format != srcDesc.Format || refDesc.Width != srcDesc.Width || refDesc.Height != srcDesc.Height)
				recreate = true;
		}
		if (recreate)
		{
			if (m_svp_nb_ref_mip_tex)
				m_svp_nb_ref_mip_tex->surface_set(nullptr);
			_RELEASE(m_svp_nb_ref_mip_surf);
			D3D_TEXTURE2D_DESC md = srcDesc;
			md.MipLevels = 0;
			md.BindFlags = D3D_BIND_SHADER_RESOURCE | D3D_BIND_RENDER_TARGET;
			md.MiscFlags = D3D_RESOURCE_MISC_GENERATE_MIPS;
			md.CPUAccessFlags = 0;
			if (SUCCEEDED(HW.pDevice->CreateTexture2D(&md, nullptr, &m_svp_nb_ref_mip_surf)) && m_svp_nb_ref_mip_surf)
			{
				if (!m_svp_nb_ref_mip_tex)
					m_svp_nb_ref_mip_tex = dxRenderDeviceRender::Instance().Resources->_CreateTexture("$user$svp_nb_ref_mip");
				m_svp_nb_ref_mip_tex->surface_set(m_svp_nb_ref_mip_surf);
			}
		}
		if (m_svp_nb_ref_mip_surf && m_svp_nb_ref_mip_tex)
		{
			mipSurf = m_svp_nb_ref_mip_surf;
			mipTex = &m_svp_nb_ref_mip_tex;
		}
	}

	if (mipSurf && mipTex && (*mipTex)->get_SRView())
	{
		HW.pContext->CopySubresourceRegion(mipSurf, 0, 0, 0, 0, srcSurface, 0, nullptr);
		HW.pContext->GenerateMips((*mipTex)->get_SRView());
	}
	{
		ref_texture t;
		t.create("$user$svp_nearblur_src");
		ID3DBaseTexture* src = mipSurf ? mipSurf : srcSurface;
		if (!t->surface_is(src))
			t->surface_set(src);
	}
	{
		ref_texture t;
		t.create("$user$svp_nearblur_pos");
		if (!t->surface_is(rt_Position->pSurface))
			t->surface_set(rt_Position->pSurface);
	}

	const float w = float(Width);
	const float h = float(Height);
	Fvector4 nb;
	// Near-field defocus by the real thin-lens CoC of the objective aperture:
	// y = k in px*m (CoC px = k * (1/z - 1/focus))
	{
		const float omm = Device.m_SecondViewport.svp_opt_obj_mm; // objective diameter mm
		const float A = (omm > 0.01f) ? omm * 0.001f : 0.024f; // typical 24mm when no per-scope data
		const float vfov = (Device.m_SecondViewport.svp_fov > 0.01f) ? Device.m_SecondViewport.svp_fov : 0.35f;
		const float k = A * h / vfov * _min(ps_r__svp_near_blur, 5.f);
		const float focus = 100.f; // parallax focus distance in meters
		// The near field ends around the muzzle, scaled by the user-tunable reach multiplier.
		float md = 1.5f;
		CSecondVPParams::WeaponPoseSnapshot pose;
		if (Device.m_SecondViewport.ReadWeaponPose(pose) &&
			Device.m_SecondViewport.SnapshotExact(pose.frame, pose.session, Device.dwFrame) &&
			pose.muzzle_pos.square_magnitude() > EPS)
			md = clampr(pose.muzzle_pos.distance_to(Device.vCameraPosition), 0.5f, 3.f);
		md = clampr(md * ps_r__svp_near_blur_range, 0.25f, 6.f);
		// Max radius is the physical CoC at the SVP near plane capped at the inscribed disc.
		const float z_near = Device.m_SecondViewport.svp_near;
		const float coc_near = k * _max(1.f / _max(z_near, 0.05f) - 1.f / focus, 0.f);
		const float maxR = _min(coc_near, 0.5f * _min(w, h));
		nb = { focus, k, maxR, md };
		static u32 s_nb_ms = 0;
		if (ps_r__svp_diag && Device.dwTimeGlobal - s_nb_ms > 1000)
		{
			s_nb_ms = Device.dwTimeGlobal;
			const float g_dbg = powf(_max(maxR, 1.f), 1.f / 150.f) - 1.f;
			u32 mips = 0;
			if (mipSurf)
			{
				D3D_TEXTURE2D_DESC d;
				mipSurf->GetDesc(&d);
				mips = d.MipLevels;
			}
			PipMsg("[SVP-NB] hdr=%d maxR=%.0fpx g=%.4f trans=%.2f range=%.2f mips=%u",
				hdrReference ? 1 : 0, maxR, g_dbg, ps_r__svp_near_blur_translucency, ps_r__svp_near_blur_range, mips);
		}
	}

	RCache.set_Scissor(nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_Z(FALSE);
	RCache.set_ColorWriteEnable();

	// Fullscreen triangle over a tw x th target
	auto draw = [this](ref_selement& e, float tw, float th) {
		u32 Offset = 0;
		const u32 C = color_rgba(255, 255, 255, 255);
		FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(3, g_combine->vb_stride, Offset);
		pv->set(0, th * 2, EPS_S, 1.f, C, 0.f, 2.f);
		pv++;
		pv->set(0, 0, EPS_S, 1.f, C, 0.f, 0.f);
		pv++;
		pv->set(tw * 2, 0, EPS_S, 1.f, C, 2.f, 0.f);
		pv++;
		RCache.Vertex.Unlock(3, g_combine->vb_stride);
		RCache.set_Geometry(g_combine);
		RCache.set_Element(e);
		return Offset;
	};

	// The tile and gather passes read depth from the packed z copy.
	u_setrt(Width, Height, rt_svp_nb_z->pRT, nullptr, nullptr, nullptr);
	{
		const u32 Offset = draw(s_svp_nb_z->E[1], w, h);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
	}
	// Per 16 px tile, the largest CoC that can reach it: tile max, then horizontal and vertical dilation.
	{
		const u32 tw = rt_svp_nb_reach[0]->dwWidth, th = rt_svp_nb_reach[0]->dwHeight;
		const float tiles = ceilf(nb.z / 16.f) + 1.f;
		u_setrt(tw, th, rt_svp_nb_reach[0]->pRT, nullptr, nullptr, nullptr);
		u32 Offset = draw(s_svp_nb_tile->E[1], float(tw), float(th));
		RCache.set_c("svp_nearblur_params", nb.x, nb.y, nb.z, nb.w);
		RCache.set_c("svp_nb_dims", w, h, float(tw), float(th));
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
		for (int axis = 0; axis < 2; axis++)
		{
			u_setrt(tw, th, rt_svp_nb_reach[axis ^ 1]->pRT, nullptr, nullptr, nullptr);
			Offset = draw(s_svp_nb_dilate->E[1 + axis], float(tw), float(th));
			RCache.set_c("svp_nb_dilate", axis ? 0.f : 1.f, axis ? 1.f : 0.f, tiles, 0.f);
			RCache.set_c("svp_nb_dims", w, h, float(tw), float(th));
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
		}
	}
	u_setrt(Width, Height, dstRT, nullptr, nullptr, nullptr);
	const u32 Offset = draw(s_svp_nearblur->E[1], w, h);
	// set_c is stateful, screen_res must be the SVP dims for the SV_Position uv.
	RCache.set_c("screen_res", w, h, 1.f / w, 1.f / h);
	RCache.set_c("svp_nearblur_params", nb.x, nb.y, nb.z, nb.w);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
	return true;
}

// pip near-field defocus pass, true when it dispatched else the caller copies
bool CRenderTarget::svp_nearblur_pass()
{
	if (!rt_Generic_0 || !rt_secondVP || !rt_secondVP->pRT)
		return false;
	return svp_nearblur_run((ID3DTexture2D*)rt_Generic_0->pSurface, rt_secondVP->pRT, false);
}

// Apply the same physical near-field optical defocus to the Reference HDR scope capture
// so front weapon barrels, sights and PEQ modules defocus identically with Scope Effects on.
void CRenderTarget::phase_scope_reference_nearblur()
{
	if (this != RImplementation.TargetSVP || !rt_scope_reference_raw || !rt_scope_reference_raw->pSurface)
		return;
	if (!ps_r__svp_near_blur_enable || ps_r__svp_near_blur <= 0.01f || scope_svp_enabled < 2 || !svp_optic_eye_coupled() ||
		svp_thermal_overlay_active())
		return;

	if (rt_scope_reference_scene_temp && (rt_scope_reference_scene_temp->dwWidth != Width || rt_scope_reference_scene_temp->dwHeight != Height))
		rt_scope_reference_scene_temp.destroy();
	if (!rt_scope_reference_scene_temp)
		rt_scope_reference_scene_temp.create("$user$svp_reference_scene_temp", Width, Height, D3DFMT_A16B16G16R16F);
	if (!rt_scope_reference_scene_temp || !rt_scope_reference_scene_temp->pRT)
		return;

	static ID3D11ShaderResourceView* const empty[24] = {};
	HW.pContext->PSSetShaderResources(0, 24, empty);
	HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
	RCache.Invalidate();

	if (svp_nearblur_run((ID3DTexture2D*)rt_scope_reference_raw->pSurface, rt_scope_reference_scene_temp->pRT, true))
	{
		HW.pContext->PSSetShaderResources(0, 24, empty);
		HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
		RCache.Invalidate();
		HW.pContext->CopyResource(rt_scope_reference_raw->pSurface, rt_scope_reference_scene_temp->pSurface);
	}
}

bool CRenderTarget::svp_ensure_laser_beam_rt()
{
	if (!Width || !Height)
		return false;
	EnsureScopeShaders();
	if (!s_svp_laser_blur || (!s_svp_laser_blur->E[1] && !s_svp_laser_blur->E[0]))
		return false;
	if (rt_svp_laser_beam && (rt_svp_laser_beam->dwWidth != Width || rt_svp_laser_beam->dwHeight != Height))
		rt_svp_laser_beam.destroy();
	if (!rt_svp_laser_beam)
		rt_svp_laser_beam.create("$user$svp_laser_beam", Width, Height, D3DFMT_A16B16G16R16F);
	return rt_svp_laser_beam && rt_svp_laser_beam->pRT && rt_svp_laser_beam->pSurface;
}

bool CRenderTarget::svp_ensure_laser_dot_rt()
{
	if (!Width || !Height)
		return false;
	EnsureScopeShaders();
	if (!s_svp_laser_dot_composite || (!s_svp_laser_dot_composite->E[1] && !s_svp_laser_dot_composite->E[0]))
		return false;
	if (rt_svp_laser_dot && (rt_svp_laser_dot->dwWidth != Width || rt_svp_laser_dot->dwHeight != Height))
		rt_svp_laser_dot.destroy();
	if (!rt_svp_laser_dot)
		rt_svp_laser_dot.create("$user$svp_laser_dot", Width, Height, D3DFMT_A16B16G16R16F);
	return rt_svp_laser_dot && rt_svp_laser_dot->pRT && rt_svp_laser_dot->pSurface;
}

void CRenderTarget::svp_laser_beam_blur_composite(ID3DRenderTargetView* dstRT)
{
	if (!dstRT || !rt_svp_laser_beam || !rt_svp_laser_beam->pSurface || !s_svp_laser_blur)
		return;
	ref_selement elem = s_svp_laser_blur->E[1] ? s_svp_laser_blur->E[1] : s_svp_laser_blur->E[0];
	if (!elem)
		return;

	static ID3D11ShaderResourceView* const empty[24] = {};
	HW.pContext->PSSetShaderResources(0, 24, empty);
	HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
	RCache.Invalidate();

	{
		ref_texture t;
		t.create("$user$svp_laser_beam");
		if (!t->surface_is(rt_svp_laser_beam->pSurface))
			t->surface_set(rt_svp_laser_beam->pSurface);
	}

	const float w = float(Width);
	const float h = float(Height);
	u_setrt(Width, Height, dstRT, nullptr, nullptr, nullptr);
	RCache.set_Scissor(nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_Z(FALSE);
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);

	u32 Offset = 0;
	const u32 C = color_rgba(255, 255, 255, 255);
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(3, g_combine->vb_stride, Offset);
	pv->set(0, h * 2, EPS_S, 1.f, C, 0.f, 2.f);
	pv++;
	pv->set(0, 0, EPS_S, 1.f, C, 0.f, 0.f);
	pv++;
	pv->set(w * 2, 0, EPS_S, 1.f, C, 2.f, 0.f);
	pv++;
	RCache.Vertex.Unlock(3, g_combine->vb_stride);

	RCache.set_Geometry(g_combine);
	RCache.set_Element(elem);
	RCache.set_c("screen_res", w, h, 1.f / w, 1.f / h);
	const float blurRadius = ps_r__svp_laser_blur_enable ? ps_r__svp_laser_blur_strength : 0.f;
	RCache.set_c("svp_laser_blur_params", blurRadius, ps_r__svp_laser_blur_inner,
		ps_r__svp_laser_blur_falloff, ps_r__svp_laser_blur_boost);
	const float dustStrength = ps_r__svp_laser_dust_enable ? ps_r__svp_laser_dust_strength : 0.f;
	const float flickerMult = ps_r__svp_laser_flicker_enable ? clampr(ps_r__svp_laser_flicker_live, 0.f, 1.f) : 1.f;
	RCache.set_c("svp_laser_fx_params", dustStrength, flickerMult, Device.fTimeGlobal, 0.f);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);

	HW.pContext->PSSetShaderResources(0, 24, empty);
	RCache.set_ColorWriteEnable();
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Z(TRUE);
}

void CRenderTarget::svp_laser_dot_composite(ID3DRenderTargetView* dstRT, bool hdrReference)
{
	if (!dstRT || !ps_r__svp_laser_dot_fix || svp_laser_dot_frame != Device.dwFrame)
		return;
	if (!rt_svp_laser_dot || !rt_svp_laser_dot->pSurface || !s_svp_laser_dot_composite)
		return;
	ref_selement elem = s_svp_laser_dot_composite->E[1] ? s_svp_laser_dot_composite->E[1] : s_svp_laser_dot_composite->E[0];
	if (!elem)
		return;

	static ID3D11ShaderResourceView* const empty[24] = {};
	HW.pContext->PSSetShaderResources(0, 24, empty);
	HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
	RCache.Invalidate();

	{
		ref_texture t;
		t.create("$user$svp_laser_dot");
		if (!t->surface_is(rt_svp_laser_dot->pSurface))
			t->surface_set(rt_svp_laser_dot->pSurface);
	}

	const float w = float(Width);
	const float h = float(Height);
	u_setrt(Width, Height, dstRT, nullptr, nullptr, nullptr);
	RCache.set_Scissor(nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_Z(FALSE);
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);

	u32 Offset = 0;
	const u32 C = color_rgba(255, 255, 255, 255);
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(3, g_combine->vb_stride, Offset);
	pv->set(0, h * 2, EPS_S, 1.f, C, 0.f, 2.f);
	pv++;
	pv->set(0, 0, EPS_S, 1.f, C, 0.f, 0.f);
	pv++;
	pv->set(w * 2, 0, EPS_S, 1.f, C, 2.f, 0.f);
	pv++;
	RCache.Vertex.Unlock(3, g_combine->vb_stride);

	RCache.set_Geometry(g_combine);
	RCache.set_Element(elem);
	RCache.set_c("screen_res", w, h, 1.f / w, 1.f / h);
	const float flickerMult = ps_r__svp_laser_flicker_enable ? clampr(ps_r__svp_laser_flicker_live, 0.f, 1.f) : 1.f;
	RCache.set_c("svp_laser_dot_params", ps_r__svp_laser_dot_brightness, hdrReference ? 1.f : 0.f, flickerMult, Device.fTimeGlobal);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);

	HW.pContext->PSSetShaderResources(0, 24, empty);
	RCache.set_ColorWriteEnable();
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Z(TRUE);
}
#endif
