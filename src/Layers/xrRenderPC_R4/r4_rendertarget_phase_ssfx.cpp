#include "stdafx.h"

void CRenderTarget::phase_ssfx_special_pos()
{
	if (!s_ssfx_special_pos || !rt_ssfx_pos_special)
		return;

	PIX_EVENT(phase_ssfx_special_pos);
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	u_setrt(rt_ssfx_pos_special, 0, 0, 0);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	// Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, h, EPS_S, 1.0f, C, 0.0f, 1.0f); pv++;
	pv->set(0, 0, EPS_S, 1.0f, C, 0.0f, 0.0f); pv++;
	pv->set(w, h, EPS_S, 1.0f, C, 1.0f, 1.0f); pv++;
	pv->set(w, 0, EPS_S, 1.0f, C, 1.0f, 0.0f); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw
	RCache.set_Element(s_ssfx_special_pos->E[0]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_ssfx_build_terrain()
{
	if (!s_ssfx_terrain || !rt_ssfx_terrain_height)
		return;

	PIX_EVENT(phase_ssfx_build_terrain);
	u32 Offset = 0;
	u32 C = color_rgba(255, 255, 255, 255);
	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	set_viewport_size(HW.pContext, 2048, 2048);

	u_setrt(rt_ssfx_terrain_height, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, h, EPS_S, 1.0f, C, 0.0f, 1.0f); pv++;
	pv->set(0, 0, EPS_S, 1.0f, C, 0.0f, 0.0f); pv++;
	pv->set(w, h, EPS_S, 1.0f, C, 1.0f, 1.0f); pv++;
	pv->set(w, 0, EPS_S, 1.0f, C, 1.0f, 0.0f); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_ssfx_terrain->E[0]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	// Generate mip-maps
	HW.pContext->GenerateMips(rt_ssfx_terrain_height->pTexture->get_SRView());

	set_viewport_size(HW.pContext, w, h);
}

void CRenderTarget::phase_ssfx_rain_ripples()
{
	if (!rt_ssfx_rain_ripples || !rt_ssfx_rain_ripples_prev || !s_ssfx_rain)
		return;

	if (g_pGamePersistent->Environment().CurrentEnv->rain_density < EPS_L)
		return;

	PIX_EVENT(phase_ssfx_rain_ripples);

	// Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	Fvector2 p0, p1;
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	set_viewport_size(HW.pContext, 512, 512);

	FVF::TL* pv;
	ref_rt* rt_Ripples[2] = { &rt_ssfx_rain_ripples, &rt_ssfx_rain_ripples_prev };

	// Render 2 times to speed up simulation
	for (int b = 0; b < 2; b++)
	{
		u_setrt(*rt_Ripples[b], 0, 0, NULL);
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);

		// Fill vertex buffer
		pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
		pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
		pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
		pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
		pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
		RCache.Vertex.Unlock(4, g_combine->vb_stride);

		// Draw COLOR
		RCache.set_Element(s_ssfx_rain->E[2 + b]);
		RCache.set_Geometry(g_combine);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	}

	// Build normal
	u_setrt(rt_ssfx_rain_ripples, 0, 0, NULL);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	// Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_ssfx_rain->E[4]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	HW.pContext->GenerateMips(rt_ssfx_rain_ripples->pTexture->get_SRView());

	set_viewport_size(HW.pContext, w, h);
}
