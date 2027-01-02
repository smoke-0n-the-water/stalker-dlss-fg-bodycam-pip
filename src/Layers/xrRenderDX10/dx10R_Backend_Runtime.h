#ifndef	dx10R_Backend_Runtime_included
#define	dx10R_Backend_Runtime_included
#pragma once

#include "../xrRender/render_counters.h"
#include "StateManager/dx10StateManager.h"
#include "StateManager/dx10ShaderResourceStateCache.h"

#include "../../xrCore/profiler.h"

IC void CBackend::set_xform(u32 ID, const Fmatrix& M)
{
	stat.xforms ++;
	//	TODO: DX10: Implement CBackend::set_xform
	//VERIFY(!"Implement CBackend::set_xform");
}

IC void CBackend::set_RT(ID3DRenderTargetView* RT, u32 ID)
{
	if (RT != pRT[ID])
	{
		PGO(Msg("PGO:setRT"));
		stat.target_rt ++;
		pRT[ID] = RT;
		//	Mark RT array dirty
		//HW.pDevice->OMSetRenderTargets(sizeof(pRT)/sizeof(pRT[0]), pRT, 0);
		//HW.pDevice->OMSetRenderTargets(sizeof(pRT)/sizeof(pRT[0]), pRT, pZB);
		//	Reset all RT's here to allow RT to be bounded as input
		if (!m_bChangedRTorZB)
			HW.pContext->OMSetRenderTargets(0, 0, 0);

		m_bChangedRTorZB = true;
	}
}

IC void CBackend::set_ZB(ID3DDepthStencilView* ZB)
{
	if (ZB != pZB)
	{
		PGO(Msg("PGO:setZB"));
		stat.target_zb ++;
		pZB = ZB;
		//HW.pDevice->OMSetRenderTargets(0, 0, pZB);
		//HW.pDevice->OMSetRenderTargets(sizeof(pRT)/sizeof(pRT[0]), pRT, pZB);
		//	Reset all RT's here to allow RT to be bounded as input
		if (!m_bChangedRTorZB)
			HW.pContext->OMSetRenderTargets(0, 0, 0);
		m_bChangedRTorZB = true;
	}
}

ICF void CBackend::set_Format(SDeclaration* _decl)
{
	if (decl != _decl)
	{
		PGO(Msg("PGO:v_format:%x",_decl));
#ifdef DEBUG
		stat.decl		++;
#endif
		decl = _decl;
	}
}

ICF void CBackend::set_PS(ID3DPixelShader* _ps, LPCSTR _n)
{
	if (ps != _ps)
	{
		PGO(Msg("PGO:Pshader:%x",_ps));
		stat.ps ++;
		ps = _ps;
#ifdef USE_DX11
		HW.pContext->PSSetShader(ps, 0, 0);
#else
		HW.pContext->PSSetShader(ps);
#endif

#ifdef DEBUG
		ps_name			= _n;
#endif
	}
}

ICF void CBackend::set_GS(ID3DGeometryShader* _gs, LPCSTR _n)
{
	if (gs != _gs)
	{
		PGO(Msg("PGO:Gshader:%x",_ps));
		//	TODO: DX10: Get statistics for G Shader change
		//stat.gs			++;
		gs = _gs;
#ifdef USE_DX11
		HW.pContext->GSSetShader(gs, 0, 0);
#else
		HW.pContext->GSSetShader(gs);
#endif

#ifdef DEBUG
		gs_name			= _n;
#endif
	}
}

#	ifdef USE_DX11
ICF void CBackend::set_HS(ID3D11HullShader* _hs, LPCSTR _n)
{
	if (hs!=_hs)
	{
		PGO				(Msg("PGO:Hshader:%x",_ps));
		//	TODO: DX10: Get statistics for H Shader change
		//stat.hs			++;
		hs				= _hs;
		HW.pContext->HSSetShader(hs, 0, 0);

#ifdef DEBUG
		hs_name			= _n;
#endif
	}
}

ICF void CBackend::set_DS(ID3D11DomainShader* _ds, LPCSTR _n)
{
	if (ds!=_ds)
	{
		PGO				(Msg("PGO:Dshader:%x",_ps));
		//	TODO: DX10: Get statistics for D Shader change
		//stat.ds			++;
		ds				= _ds;
		HW.pContext->DSSetShader(ds, 0, 0);

#ifdef DEBUG
		ds_name			= _n;
#endif
	}
}

ICF void CBackend::set_CS(ID3D11ComputeShader* _cs, LPCSTR _n)
{
	if (cs!=_cs)
	{
		PGO				(Msg("PGO:Cshader:%x",_ps));
		//	TODO: DX10: Get statistics for D Shader change
		//stat.cs			++;
		cs				= _cs;
		HW.pContext->CSSetShader(cs, 0, 0);

#ifdef DEBUG
		cs_name			= _n;
#endif
	}
}

ICF	bool CBackend::is_TessEnabled()
{
	return HW.FeatureLevel>=D3D_FEATURE_LEVEL_11_0 && (ds!=0 || hs!=0);
}

#	endif


ICF void CBackend::set_VS(ID3DVertexShader* _vs, LPCSTR _n)
{
	if (vs != _vs)
	{
		PGO(Msg("PGO:Vshader:%x",_vs));
		stat.vs ++;
		vs = _vs;
#ifdef USE_DX11
		HW.pContext->VSSetShader(vs, 0, 0);
#else
		HW.pContext->VSSetShader(vs);
#endif

#ifdef DEBUG
		vs_name			= _n;
#endif
	}
}

ICF void CBackend::set_Vertices(ID3DVertexBuffer* _vb, u32 _vb_stride)
{
	if ((vb != _vb) || (vb_stride != _vb_stride))
	{
		PGO(Msg("PGO:VB:%x,%d",_vb,_vb_stride));
#ifdef DEBUG
		stat.vb			++;
#endif
		vb = _vb;
		vb_stride = _vb_stride;
		//CHK_DX			(HW.pDevice->SetStreamSource(0,vb,0,vb_stride));
		//UINT StreamNumber,
		//IDirect3DVertexBuffer9 * pStreamData,
		//UINT OffsetInBytes,
		//UINT Stride

		//UINT StartSlot,
		//UINT NumBuffers,
		//ID3DxxBuffer *const *ppVertexBuffers,
		//const UINT *pStrides,
		//const UINT *pOffsets
		u32 iOffset = 0;
		HW.pContext->IASetVertexBuffers(0, 1, &vb, &_vb_stride, &iOffset);
	}
}

ICF void CBackend::set_Indices(ID3DIndexBuffer* _ib)
{
	if (ib != _ib)
	{
		PGO(Msg("PGO:IB:%x",_ib));
#ifdef DEBUG
		stat.ib			++;
#endif
		ib = _ib;
		HW.pContext->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
	}
}

IC D3D_PRIMITIVE_TOPOLOGY TranslateTopology(D3DPRIMITIVETYPE T)
{
	static D3D_PRIMITIVE_TOPOLOGY translateTable[] =
	{
		D3D_PRIMITIVE_TOPOLOGY_UNDEFINED, //	None
		D3D_PRIMITIVE_TOPOLOGY_POINTLIST, //	D3DPT_POINTLIST = 1,
		D3D_PRIMITIVE_TOPOLOGY_LINELIST, //	D3DPT_LINELIST = 2,
		D3D_PRIMITIVE_TOPOLOGY_LINESTRIP, //	D3DPT_LINESTRIP = 3,
		D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, //	D3DPT_TRIANGLELIST = 4,
		D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, //	D3DPT_TRIANGLESTRIP = 5,
		D3D_PRIMITIVE_TOPOLOGY_UNDEFINED, //	D3DPT_TRIANGLEFAN = 6,
	};

	VERIFY(T<sizeof(translateTable)/sizeof(translateTable[0]));
	VERIFY(T>=0);

	D3D_PRIMITIVE_TOPOLOGY result = translateTable[T];

	VERIFY(result != D3D_PRIMITIVE_TOPOLOGY_UNDEFINED);

	return result;
}

IC u32 GetIndexCount(D3DPRIMITIVETYPE T, u32 iPrimitiveCount)
{
	switch (T)
	{
	case D3DPT_POINTLIST:
		return iPrimitiveCount;
	case D3DPT_LINELIST:
		return iPrimitiveCount * 2;
	case D3DPT_LINESTRIP:
		return iPrimitiveCount + 1;
	case D3DPT_TRIANGLELIST:
		return iPrimitiveCount * 3;
	case D3DPT_TRIANGLESTRIP:
		return iPrimitiveCount + 2;
	default: NODEFAULT;
#ifdef DEBUG
		return 0;
#endif // #ifdef DEBUG
	}
}

IC void CBackend::ApplyPrimitieTopology(D3D_PRIMITIVE_TOPOLOGY Topology)
{
	if (m_PrimitiveTopology != Topology)
	{
		m_PrimitiveTopology = Topology;
		HW.pContext->IASetPrimitiveTopology(m_PrimitiveTopology);
	}
}

#ifdef USE_DX11
IC void CBackend::Compute(UINT ThreadGroupCountX, UINT ThreadGroupCountY, UINT ThreadGroupCountZ)
{
	stat.calls++;

	SRVSManager.Apply();
	StateManager.Apply();
	//	State manager may alter constants
	constants.flush();
	HW.pContext->Dispatch(ThreadGroupCountX,ThreadGroupCountY,ThreadGroupCountZ);
}

IC void CBackend::ComputeIndirect(ID3D11Buffer* args, UINT offset)
{
	stat.calls++;

	SRVSManager.Apply();
	StateManager.Apply();
	//	State manager may alter constants
	constants.flush();
	HW.pContext->DispatchIndirect(args, offset);
}
#endif

IC void CBackend::Render(D3DPRIMITIVETYPE T, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC)
{
	PROF_EVENT("RCache.Render_ibvb");
	//VERIFY(vs);
	//HW.pDevice->VSSetShader(vs);
	//HW.pDevice->GSSetShader(0);

	D3D_PRIMITIVE_TOPOLOGY Topology = TranslateTopology(T);
	u32 iIndexCount = GetIndexCount(T, PC);

	//!!! HACK !!!
#ifdef USE_DX11
	if (hs != 0 || ds != 0)
	{
		R_ASSERT(Topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		Topology = D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
	}
#endif

	stat.calls++;
	stat.verts += countV;
	stat.polys += PC;

	ApplyPrimitieTopology(Topology);

	//CHK_DX(HW.pDevice->DrawIndexedPrimitive(T,baseV, startV, countV,startI,PC));
	//D3DPRIMITIVETYPE Type,
	//INT BaseVertexIndex,
	//UINT MinIndex,
	//UINT NumVertices,
	//UINT StartIndex,
	//UINT PriResmitiveCount

	//UINT IndexCount,
	//UINT StartIndexLocation,
	//INT BaseVertexLocation
	SRVSManager.Apply();
	ApplyRTandZB();
	ApplyVertexLayout();
	StateManager.Apply();
	//	State manager may alter constants
	constants.flush();
	//	Msg("DrawIndexed: Start");
	//	Msg("iIndexCount=%d, startI=%d, baseV=%d", iIndexCount, startI, baseV);
	HW.pContext->DrawIndexed(iIndexCount, startI, baseV);
	//	Msg("DrawIndexed: End\n");

	PGO(Msg("PGO:DIP:%dv/%df",countV,PC));
}

#ifdef USE_DX11
IC void CBackend::RenderInstanced(D3DPRIMITIVETYPE T, u32 baseV, u32 countV, u32 startI, u32 PC, u32 instances)
{
	PROF_EVENT("RCache.Render_instanced");
	D3D_PRIMITIVE_TOPOLOGY Topology = TranslateTopology(T);
	u32 iIndexCount = GetIndexCount(T, PC);
	if (hs != 0 || ds != 0)
	{
		R_ASSERT(Topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		Topology = D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
	}

	stat.calls++;
	stat.verts += countV * instances;
	stat.polys += PC * instances;

	ApplyPrimitieTopology(Topology);
	SRVSManager.Apply();
	ApplyRTandZB();
	ApplyVertexLayout();
	StateManager.Apply();
	constants.flush();
	HW.pContext->DrawIndexedInstanced(iIndexCount, instances, startI, baseV, 0);
}

IC void CBackend::RenderInstancedIndirect(D3DPRIMITIVETYPE T, ID3D11Buffer* args, u32 offset)
{
	PROF_EVENT("RCache.Render_instanced_indirect");
	D3D_PRIMITIVE_TOPOLOGY Topology = TranslateTopology(T);
	if (hs != 0 || ds != 0)
	{
		R_ASSERT(Topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		Topology = D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
	}

	stat.calls++;

	ApplyPrimitieTopology(Topology);
	SRVSManager.Apply();
	ApplyRTandZB();
	ApplyVertexLayout();
	StateManager.Apply();
	constants.flush();
	HW.pContext->DrawIndexedInstancedIndirect(args, offset);
}

IC void CBackend::RenderInstancedUAV(D3DPRIMITIVETYPE T, u32 baseV, u32 countV, u32 startI, u32 PC, u32 instances, u32 slot, ID3D11UnorderedAccessView* uav)
{
	PROF_EVENT("RCache.Render_instanced_uav");
	D3D_PRIMITIVE_TOPOLOGY Topology = TranslateTopology(T);
	u32 iIndexCount = GetIndexCount(T, PC);
	if (hs != 0 || ds != 0)
	{
		R_ASSERT(Topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		Topology = D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
	}

	stat.calls++;
	stat.verts += countV * instances;
	stat.polys += PC * instances;

	ApplyPrimitieTopology(Topology);
	SRVSManager.Apply();
	ApplyRTandZB();
	ApplyVertexLayout();
	StateManager.Apply();
	constants.flush();
	HW.pContext->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, slot, 1, &uav, nullptr);
	HW.pContext->DrawIndexedInstanced(iIndexCount, instances, startI, baseV, 0);
	ID3D11UnorderedAccessView* none = nullptr;
	HW.pContext->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, slot, 1, &none, nullptr);
}
#endif

IC void CBackend::Render(D3DPRIMITIVETYPE T, u32 startV, u32 PC)
{
	PROF_EVENT("RCache.Render_vb");
	//	TODO: DX10: Remove triangle fan usage from the engine
	if (T == D3DPT_TRIANGLEFAN)
		return;

	//VERIFY(vs);
	//HW.pDevice->VSSetShader(vs);

	D3D_PRIMITIVE_TOPOLOGY Topology = TranslateTopology(T);
	u32 iVertexCount = GetIndexCount(T, PC);

	stat.calls++;
	stat.verts += 3 * PC;
	stat.polys += PC;

	ApplyPrimitieTopology(Topology);
	SRVSManager.Apply();
	ApplyRTandZB();
	ApplyVertexLayout();
	StateManager.Apply();
	//	State manager may alter constants
	constants.flush();
	//	Msg("Draw: Start");
	//	Msg("iVertexCount=%d, startV=%d", iVertexCount, startV);
	//CHK_DX				(HW.pDevice->DrawPrimitive(T, startV, PC));
	HW.pContext->Draw(iVertexCount, startV);
	//	Msg("Draw: End\n");
	PGO(Msg("PGO:DIP:%dv/%df",3*PC,PC));
}

IC void CBackend::set_Geometry(SGeometry* _geom)
{
	set_Format(&*_geom->dcl);

	set_Vertices(_geom->vb, _geom->vb_stride);
	set_Indices(_geom->ib);
}

IC void CBackend::set_Scissor(Irect* R)
{
	if (R)
	{
		//CHK_DX		(HW.pDevice->SetRenderState(D3DRS_SCISSORTESTENABLE,TRUE));		
		StateManager.EnableScissoring();
		RECT* clip = (RECT *)R;
		HW.pContext->RSSetScissorRects(1, clip);
	}
	else
	{
		//CHK_DX		(HW.pDevice->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE));
		StateManager.EnableScissoring(FALSE);
		HW.pContext->RSSetScissorRects(0, 0);
	}
}

IC void CBackend::set_Stencil(u32 _enable, u32 _func, u32 _ref, u32 _mask, u32 _writemask, u32 _fail, u32 _pass,
                              u32 _zfail)
{
	StateManager.SetStencil(_enable, _func, _ref, _mask, _writemask, _fail, _pass, _zfail);
	// Simple filter
	//if (stencil_enable		!= _enable)		{ stencil_enable=_enable;		CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILENABLE,		_enable				)); }
	//if (!stencil_enable)					return;
	//if (stencil_func		!= _func)		{ stencil_func=_func;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILFUNC,		_func				)); }
	//if (stencil_ref			!= _ref)		{ stencil_ref=_ref;				CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILREF,			_ref				)); }
	//if (stencil_mask		!= _mask)		{ stencil_mask=_mask;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILMASK,		_mask				)); }
	//if (stencil_writemask	!= _writemask)	{ stencil_writemask=_writemask;	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILWRITEMASK,	_writemask			)); }
	//if (stencil_fail		!= _fail)		{ stencil_fail=_fail;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILFAIL,		_fail				)); }
	//if (stencil_pass		!= _pass)		{ stencil_pass=_pass;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILPASS,		_pass				)); }
	//if (stencil_zfail		!= _zfail)		{ stencil_zfail=_zfail;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILZFAIL,		_zfail				)); }
}

IC void CBackend::set_Z(u32 _enable)
{
	StateManager.SetDepthEnable(_enable);
	//if (z_enable != _enable)
	//{ 
	//	z_enable=_enable;
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_ZENABLE, _enable )); 
	//}
}

IC void CBackend::set_ZFunc(u32 _func)
{
	StateManager.SetDepthFunc(_func);
	//if (z_func!=_func)
	//{
	//	z_func = _func;
	//	CHK_DX(HW.pDevice->SetRenderState( D3DRS_ZFUNC, _func));
	//}
}

IC void CBackend::set_AlphaRef(u32 _value)
{
	//	TODO: DX10: Implement rasterizer state update to support alpha ref
	VERIFY(!"Not implemented.");
	//if (alpha_ref != _value)
	//{ 
	//	alpha_ref = _value;
	//	CHK_DX(HW.pDevice->SetRenderState(D3DRS_ALPHAREF,_value));
	//}
}

IC void CBackend::set_ColorWriteEnable(u32 _mask)
{
	StateManager.SetColorWriteEnable(_mask);
	//if (colorwrite_mask		!= _mask)		{ 
	//	colorwrite_mask=_mask;		
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE1,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE2,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE3,	_mask	));	
	//}
}

ICF void CBackend::set_FillMode(u32 _mode)
{
	StateManager.SetFillMode(_mode);
}

ICF void CBackend::set_CullMode(u32 _mode)
{
	StateManager.SetCullMode(_mode);
	//if (cull_mode		!= _mode)		{ cull_mode = _mode;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_CULLMODE,			_mode				)); }
}

IC void CBackend::ApplyVertexLayout()
{
	PROF_EVENT("CBackend::ApplyVertexLayout");
	VERIFY(vs);
	VERIFY(decl);
	VERIFY(m_pInputSignature);

	extern int ps_r__dx11_layout_memo;
	extern int ps_r__svp_stats;

	// the pair only moves at a packet boundary, so an unchanged one already has its layout bound
	const bool memo_hit = m_layout_cached && m_layout_decl == decl && m_layout_sig == m_pInputSignature;
	if (ps_r__svp_stats)
	{
		if (memo_hit) ++svp_counters.layout_hit;
		else ++svp_counters.layout_miss;
	}
	if (memo_hit && ps_r__dx11_layout_memo)
		return;

	xr_map<ID3DBlob*, ID3DInputLayout*>::iterator it;

	it = decl->vs_to_layout.find(m_pInputSignature);

	if (it == decl->vs_to_layout.end())
	{
		ID3DInputLayout* pLayout;

		CHK_DX(HW.pDevice->CreateInputLayout(
			&decl->dx10_dcl_code[0],
			decl->dx10_dcl_code.size()-1,
			m_pInputSignature->GetBufferPointer(),
			m_pInputSignature->GetBufferSize(),
			&pLayout
		));

		it = decl->vs_to_layout.insert(
			std::pair<ID3DBlob*, ID3DInputLayout*>(m_pInputSignature, pLayout)).first;
	}

	if (m_pInputLayout != it->second)
	{
		m_pInputLayout = it->second;
		HW.pContext->IASetInputLayout(m_pInputLayout);
	}

	m_layout_decl = decl;
	m_layout_sig = m_pInputSignature;
	m_layout_cached = true;
}

ICF void CBackend::set_VS(ref_vs& _vs)
{
	m_pInputSignature = _vs->signature->signature;
	set_VS(_vs->vs, _vs->cName.c_str());
}

ICF void CBackend::set_VS(SVS* _vs)
{
	m_pInputSignature = _vs->signature->signature;
	set_VS(_vs->vs, _vs->cName.c_str());
}

IC bool CBackend::CBuffersNeedUpdate(ref_cbuffer buf1[MaxCBuffers], ref_cbuffer buf2[MaxCBuffers], u32& uiMin,
                                     u32& uiMax)
{
	bool bRes = false;
	int i = 0;
	while ((i < MaxCBuffers) && (buf1[i] == buf2[i]))
		++i;

	uiMin = i;

	for (; i < MaxCBuffers; ++i)
	{
		if (buf1[i] != buf2[i])
		{
			bRes = true;
			uiMax = i;
		}
	}

	return bRes;
}

IC void CBackend::set_Constants(R_constant_table* C)
{
	PROF_EVENT("CBackend::set_Constants");
	// caching
	if (ctable == C) return;
	ctable = C;
	m_sbase_known = false;
	xforms.unmap();
	hemi.unmap();
	bus_object.unmap();
	tree.unmap();
#ifdef USE_DX11
	LOD.unmap		();
#endif
	StateManager.UnmapConstants();
	if (0 == C) return;

	PGO(Msg("PGO:c-table"));
	C->ensure_fast_cache();

	//	Setup constant tables without 84-slot ref_cbuffer copy/zero churn.
	{
		dx10ConstantBuffer* prevBuf[MaxCBStages][MaxCBuffers];
		u16 oldMask[MaxCBStages] = {};
		u16 newMask[MaxCBStages] = {};
		ref_cbuffer* stageArr[MaxCBStages];
		stageArr[CBStage_Vertex]   = m_aVertexConstants;
		stageArr[CBStage_Pixel]    = m_aPixelConstants;
		stageArr[CBStage_Geometry] = m_aGeometryConstants;
#ifdef USE_DX11
		stageArr[CBStage_Hull]     = m_aHullConstants;
		stageArr[CBStage_Domain]   = m_aDomainConstants;
		stageArr[CBStage_Compute]  = m_aComputeConstants;
#endif

		for (int s = 0; s < MaxCBStages; ++s)
		{
			const u8 cnt = m_cb_slot_count[s];
			if (!cnt)
				continue;
			ZeroMemory(prevBuf[s], sizeof(prevBuf[s]));
			for (u8 k = 0; k < cnt; ++k)
			{
				const u8 slot = m_cb_slots[s][k];
				prevBuf[s][slot] = stageArr[s][slot]._get();
				oldMask[s] |= static_cast<u16>(1u << slot);
			}
			m_cb_slot_count[s] = 0;
		}

		for (const auto& rec : C->m_CBTable)
		{
			const u32 uiBufferIndex = rec.first;
			const u32 slot = uiBufferIndex & CB_BufferIndexMask;
			VERIFY(slot < MaxCBuffers);
			int stage = -1;
			switch (uiBufferIndex & CB_BufferTypeMask)
			{
			case CB_BufferPixelShader:    stage = CBStage_Pixel; break;
			case CB_BufferVertexShader:   stage = CBStage_Vertex; break;
			case CB_BufferGeometryShader: stage = CBStage_Geometry; break;
#ifdef USE_DX11
			case CB_BufferHullShader:     stage = CBStage_Hull; break;
			case CB_BufferDomainShader:   stage = CBStage_Domain; break;
			case CB_BufferComputeShader:  stage = CBStage_Compute; break;
#endif
			default: VERIFY("Invalid enumeration"); break;
			}
			if (stage >= 0)
			{
				if (!oldMask[stage] && !newMask[stage])
					ZeroMemory(prevBuf[stage], sizeof(prevBuf[stage]));
				stageArr[stage][slot] = rec.second;
				const u16 bit = static_cast<u16>(1u << slot);
				if (!(newMask[stage] & bit))
				{
					newMask[stage] |= bit;
					cb_slot_push(stage, slot);
				}
			}
		}

		ID3DBuffer* tempBuffer[MaxCBuffers];
		for (int s = 0; s < MaxCBStages; ++s)
		{
			const u16 combined = static_cast<u16>(oldMask[s] | newMask[s]);
			if (!combined)
				continue;

			// Clear slots that were previously bound in this stage but are not in the new table.
			u16 stale = static_cast<u16>(oldMask[s] & ~newMask[s]);
			while (stale)
			{
				unsigned long bit = 0;
				_BitScanForward(&bit, stale);
				stageArr[s][bit] = 0;
				stale &= static_cast<u16>(stale - 1);
			}

			// Compute tight [uiMin..uiMax] diff range against prevBuf[s].
			u32 uiMin = MaxCBuffers;
			u32 uiMax = 0;
			u16 scan = combined;
			while (scan)
			{
				unsigned long bit = 0;
				_BitScanForward(&bit, scan);
				if (stageArr[s][bit]._get() != prevBuf[s][bit])
				{
					if (uiMin == MaxCBuffers) uiMin = bit;
					uiMax = bit;
				}
				scan &= static_cast<u16>(scan - 1);
			}
			if (uiMin == MaxCBuffers)
				continue;

			++uiMax;
			for (u32 i = uiMin; i < uiMax; ++i)
				tempBuffer[i] = stageArr[s][i] ? stageArr[s][i]->GetBuffer() : 0;

			switch (s)
			{
			case CBStage_Pixel:    HW.pContext->PSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
			case CBStage_Vertex:   HW.pContext->VSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
			case CBStage_Geometry: HW.pContext->GSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
#ifdef USE_DX11
			case CBStage_Hull:     HW.pContext->HSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
			case CBStage_Domain:   HW.pContext->DSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
			case CBStage_Compute:  HW.pContext->CSSetConstantBuffers(uiMin, uiMax - uiMin, &tempBuffer[uiMin]); break;
#endif
			}
		}
	}

	// process constant-loaders (pre-filtered handlers only)
	for (R_constant* Cs : C->m_handlers)
	{
		VERIFY(Cs && Cs->handler);
		Cs->handler->setup(Cs);
	}
}

IC void CBackend::reload_Constants()
{
	if (!ctable)
		return;
	ctable->ensure_fast_cache();
	for (R_constant* Cs : ctable->m_handlers)
	{
		VERIFY(Cs && Cs->handler);
		Cs->handler->setup(Cs);
	}
}

ICF void CBackend::ApplyRTandZB()
{
	if (m_bChangedRTorZB)
	{
		m_bChangedRTorZB = false;
		HW.pContext->OMSetRenderTargets(sizeof(pRT) / sizeof(pRT[0]), pRT, pZB);
	}
}

IC void CBackend::get_ConstantDirect(shared_str& n, u32 DataSize, void** pVData, void** pGData, void** pPData)
{
	PROF_EVENT("CBackend::get_ConstantDirect");
	R_constant* C = get_c(n);

	if (C)
		constants.access_direct(C, DataSize, pVData, pGData, pPData);
	else
	{
		if (pVData) *pVData = 0;
		if (pGData) *pGData = 0;
		if (pPData) *pPData = 0;
	}
}

#endif	//	dx10R_Backend_Runtime_included
