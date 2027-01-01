#include "stdafx.h"
#include "RenderDimensions.h"
#ifdef USE_DX11
#include "../../xrEngine/peak_volumetric_debug.h"
#include "../xrRenderPC_R4/rt/probe_light.h"
#endif
#include "../../xrEngine/xr_object.h"
#include "FBasicVisual.h"
#include "SkeletonCustom.h"
#include "../../Include/xrAPI/xrAPI.h"          // pip DRender, debug-line backend for r__scope_debug 3+
#include "../../Include/xrRender/DebugRender.h" // pip IDebugRender::add_lines
#include "xrRender_console.h"                   // pip scope_debug
#include "light_smap_layout.h"
#include "dxRenderDeviceRender.h" // DEV: the shader reload epoch

extern int ps_r2_shadow_omnipart_vischeck;

// Lights render_lights drew without a shadow this call (shadow budget); their bShadow is restored at its end.
static xr_vector<light*> s_shadow_capped;

// One light of the shadow atlas being drawn, and what its shadow map needs.
struct SmapLight
{
	light* L;
	bool decorative = false; // drawn from its decor objects, not the level graph
	bool deferred = false;   // has opaque casters
	bool forward = false;    // has translucent casters
	bool cached = false;     // its static casters' depth comes from the static shadow cache
	bool rays = false;       // its shadow is ray traced, the map holds the grass at most (r_rt_lamps)
};

// r__dsgraph_render.cpp: which static casters the next static draws take (smap_static_cacheable)
extern int g_smap_static_filter;
extern u32 g_smap_static_live;
struct SmapStaticFilter
{
	explicit SmapStaticFilter(int mode) { g_smap_static_filter = mode; }
	~SmapStaticFilter() { g_smap_static_filter = 0; }
};

#if RENDER == R_R4
// Static shadow cache (r__light_shadow_cache = most lights kept). Most shadow casting lights never move and
// most of what they shadow is level geometry, yet every frame redrew all of it: thousands of draw calls a
// frame in a busy base, the main thread's biggest cost. Each still light keeps its own depth texture with
// only its level geometry; every frame a small shader copies it into the light's place in the shadow atlas
// and only NPCs, items, grass and moving lights are drawn on top. The copies outlive the light leaving the
// view, so turning around costs no redraw. A light that moves, changes size or range, or a shader reload
// redraws its copy once.
// Video memory: capped by r__light_shadow_cache_mb (-1 = from the card: off at 4 GB and below), and while
// the game is over r__light_shadow_cache_vram_pct of the driver's budget no light is added and the least
// recently used ones are freed, so texture streaming keeps its memory on small cards.
namespace
{
u64 s_smap_bytes = 0;
struct SmapCacheEntry
{
	ID3DTexture2D* tex = nullptr;
	ID3DDepthStencilView* dsv = nullptr;
	ID3DShaderResourceView* srv = nullptr;
	u32 size = 0;
	u32 bytes = 0;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	Fmatrix view, project;
	u32 epoch = 0;
	u32 last_frame = 0;
	bool valid = false;
	void release()
	{
		_RELEASE(srv);
		_RELEASE(dsv);
		_RELEASE(tex);
		s_smap_bytes -= _min(u64(bytes), s_smap_bytes);
		bytes = 0;
		valid = false;
	}
};
xr_unordered_map<light*, SmapCacheEntry> s_smap_cache;
u32 s_smap_hits = 0, s_smap_builds = 0, s_smap_uncached = 0, s_smap_pressure_freed = 0;
bool s_smap_pressure = false;
u32 s_smap_frame = 0;
u32 s_smap_pressure_next_ms = 0;
IDXGIAdapter3* s_smap_adapter3 = nullptr;
bool s_smap_adapter3_tried = false;
int s_smap_auto_mb = -1; // from the card's dedicated memory, once

int smap_cache_auto_mb()
{
	if (s_smap_auto_mb >= 0)
		return s_smap_auto_mb;
	u64 vram_mb = 0;
	DXGI_ADAPTER_DESC desc;
	if (HW.m_pAdapter && SUCCEEDED(HW.m_pAdapter->GetDesc(&desc)))
		vram_mb = u64(desc.DedicatedVideoMemory) >> 20;
	s_smap_auto_mb = vram_mb <= 4608 ? 0 : vram_mb <= 6656 ? 128 : vram_mb <= 8704 ? 256 : vram_mb <= 12800 ? 512 : 1024;
	Msg("* [ShadowCache] %u MB video card: static shadow cache up to %d MB (r__light_shadow_cache_mb -1 = this)", u32(vram_mb), s_smap_auto_mb);
	return s_smap_auto_mb;
}

u64 smap_cache_cap_bytes()
{
	if (ps_r__light_shadow_cache <= 0 || ps_r__light_shadow_cache_mb == 0)
		return 0;
	const int mb = ps_r__light_shadow_cache_mb < 0 ? smap_cache_auto_mb() : ps_r__light_shadow_cache_mb;
	return u64(_max(mb, 0)) << 20;
}

u32 smap_texel_bytes(DXGI_FORMAT dsv)
{
	switch (dsv)
	{
	case DXGI_FORMAT_D16_UNORM: return 2;
	case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return 8;
	default: return 4;
	}
}

// Frees the least recently used light not drawn this frame; false when there is none.
bool smap_cache_evict_one()
{
	auto oldest = s_smap_cache.end();
	for (auto i = s_smap_cache.begin(); i != s_smap_cache.end(); ++i)
	{
		if (i->second.last_frame != Device.dwFrame && (oldest == s_smap_cache.end() || i->second.last_frame < oldest->second.last_frame))
			oldest = i;
	}
	if (oldest == s_smap_cache.end())
		return false;
	oldest->second.release();
	s_smap_cache.erase(oldest);
	return true;
}

// Once a frame: shrink to the cap, and check the driver's video memory budget every 250 ms.
void smap_cache_frame()
{
	if (s_smap_frame == Device.dwFrame)
		return;
	s_smap_frame = Device.dwFrame;
	const u64 cap = smap_cache_cap_bytes();
	const u32 count = u32(_max(ps_r__light_shadow_cache, 0));
	while ((s_smap_bytes > cap || s_smap_cache.size() > count) && smap_cache_evict_one())
		;
	if (!cap)
		return;
	const u32 now = Device.dwTimeGlobal;
	if (now < s_smap_pressure_next_ms)
		return;
	s_smap_pressure_next_ms = now + 250;
	s_smap_pressure = false;
	if (ps_r__light_shadow_cache_vram_pct <= 0)
		return;
	if (!s_smap_adapter3_tried)
	{
		s_smap_adapter3_tried = true;
		if (HW.m_pAdapter)
			HW.m_pAdapter->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&s_smap_adapter3);
	}
	DXGI_QUERY_VIDEO_MEMORY_INFO local;
	if (!s_smap_adapter3 || FAILED(s_smap_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) || !local.Budget)
		return;
	const u64 limit = local.Budget / 100 * u64(_min(ps_r__light_shadow_cache_vram_pct, 100));
	if (local.CurrentUsage <= limit)
		return;
	s_smap_pressure = true;
	// give back what the game is over, up to 64 MB a check, oldest lights first
	u64 over = _min(local.CurrentUsage - limit, u64(64) << 20);
	while (over)
	{
		const u64 before = s_smap_bytes;
		if (!smap_cache_evict_one())
			break;
		const u64 freed = before - s_smap_bytes;
		s_smap_pressure_freed += u32(freed >> 20 ? freed >> 20 : 1);
		over -= _min(over, freed);
	}
}

struct SmapBlit
{
	ID3D11VertexShader* vs = nullptr;
	ID3D11PixelShader* ps = nullptr;
	ID3D11Buffer* cb = nullptr;
	ID3D11DepthStencilState* dss = nullptr;
	ID3D11RasterizerState* rs = nullptr;
	bool failed = false;
	void release()
	{
		_RELEASE(vs);
		_RELEASE(ps);
		_RELEASE(cb);
		_RELEASE(dss);
		_RELEASE(rs);
		failed = false;
	}
	bool ready()
	{
		if (vs || failed)
			return !failed;
		static const char src[] =
			"Texture2D<float> src : register(t0);\n"
			"cbuffer C : register(b0) { int4 off; };\n"
			"float4 vs_main(uint id : SV_VertexID) : SV_Position\n"
			"{ float2 uv = float2((id << 1) & 2, id & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
			"float ps_main(float4 p : SV_Position) : SV_Depth { return src.Load(int3(int2(p.xy) - off.xy, 0)); }\n";
		ID3DBlob* code = nullptr;
		ID3DBlob* err = nullptr;
		failed = true;
		if (SUCCEEDED(D3DCompile(src, sizeof(src) - 1, "smap_cache_blit", nullptr, nullptr, "vs_main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)))
		{
			HW.pDevice->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs);
			_RELEASE(code);
		}
		_RELEASE(err);
		if (SUCCEEDED(D3DCompile(src, sizeof(src) - 1, "smap_cache_blit", nullptr, nullptr, "ps_main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)))
		{
			HW.pDevice->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &ps);
			_RELEASE(code);
		}
		_RELEASE(err);
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 16;
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		HW.pDevice->CreateBuffer(&bd, nullptr, &cb);
		D3D11_DEPTH_STENCIL_DESC dd = {};
		dd.DepthEnable = TRUE;
		dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
		HW.pDevice->CreateDepthStencilState(&dd, &dss);
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthClipEnable = TRUE;
		HW.pDevice->CreateRasterizerState(&rd, &rs);
		failed = !(vs && ps && cb && dss && rs);
		if (failed)
		{
			Msg("! [ShadowCache] the depth copy shader could not be created; the static shadow cache is off");
			release();
			failed = true;
		}
		return !failed;
	}
};
SmapBlit s_smap_blit;

DXGI_FORMAT smap_srv_format(DXGI_FORMAT dsv)
{
	switch (dsv)
	{
	case DXGI_FORMAT_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
	case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
	case DXGI_FORMAT_D16_UNORM: return DXGI_FORMAT_R16_UNORM;
	case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	default: return DXGI_FORMAT_UNKNOWN;
	}
}

// The light's cached depth, valid for its current size and transforms; nullptr = draw it the old way.
// draw_static renders the light's static casters into the bound depth target (built on a miss).
template <typename DrawFn>
SmapCacheEntry* smap_cache_get(light* L, ID3DDepthStencilView* atlas_dsv, ID3DTexture2D* atlas_tex, DrawFn draw_static)
{
	smap_cache_frame();
	const u32 limit = u32(_max(ps_r__light_shadow_cache, 0));
	const u64 cap = smap_cache_cap_bytes();
	if (!limit || !cap || !atlas_dsv || !atlas_tex || !s_smap_blit.ready())
		return nullptr;
	D3D11_DEPTH_STENCIL_VIEW_DESC atlas_view;
	atlas_dsv->GetDesc(&atlas_view);
	const DXGI_FORMAT srv_format = smap_srv_format(atlas_view.Format);
	if (srv_format == DXGI_FORMAT_UNKNOWN)
		return nullptr;
	const u32 frame = Device.dwFrame;
	const u32 epoch = DEV->shader_reload_epoch;
	const u32 size = L->X.S.size;
	SmapCacheEntry* e = nullptr;
	auto it = s_smap_cache.find(L);
	if (it != s_smap_cache.end())
		e = &it->second;
	else
	{
		// a new light: none while video memory is short, else make room (least recently used first)
		const u64 need = u64(size) * size * smap_texel_bytes(atlas_view.Format);
		if (s_smap_pressure)
		{
			++s_smap_uncached;
			return nullptr;
		}
		while ((s_smap_cache.size() >= limit || s_smap_bytes + need > cap) && smap_cache_evict_one())
			;
		if (s_smap_cache.size() >= limit || s_smap_bytes + need > cap)
		{
			++s_smap_uncached;
			return nullptr;
		}
		e = &s_smap_cache[L];
	}
	e->last_frame = frame;
	if (e->valid && e->size == size && e->format == atlas_view.Format && e->epoch == epoch &&
		!std::memcmp(&e->view, &L->X.S.view, sizeof(Fmatrix)) && !std::memcmp(&e->project, &L->X.S.project, sizeof(Fmatrix)))
	{
		++s_smap_hits;
		return e;
	}
	if (!e->tex || e->size != size || e->format != atlas_view.Format)
	{
		e->release();
		const u64 need = u64(size) * size * smap_texel_bytes(atlas_view.Format);
		while (!s_smap_pressure && s_smap_bytes + need > cap && smap_cache_evict_one())
			;
		if (s_smap_pressure || s_smap_bytes + need > cap)
		{
			s_smap_cache.erase(L);
			++s_smap_uncached;
			return nullptr;
		}
		D3D_TEXTURE2D_DESC desc;
		atlas_tex->GetDesc(&desc);
		desc.Width = desc.Height = size;
		desc.MipLevels = desc.ArraySize = 1;
		desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.CPUAccessFlags = 0;
		desc.MiscFlags = 0;
		D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
		dv.Format = atlas_view.Format;
		dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
		D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
		sv.Format = srv_format;
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = 1;
		if (FAILED(HW.pDevice->CreateTexture2D(&desc, nullptr, &e->tex)) ||
			FAILED(HW.pDevice->CreateDepthStencilView(e->tex, &dv, &e->dsv)) ||
			FAILED(HW.pDevice->CreateShaderResourceView(e->tex, &sv, &e->srv)))
		{
			e->release();
			s_smap_cache.erase(L);
			++s_smap_uncached;
			return nullptr;
		}
		e->size = size;
		e->format = atlas_view.Format;
		e->bytes = u32(u64(size) * size * smap_texel_bytes(atlas_view.Format));
		s_smap_bytes += e->bytes;
	}
	HW.pContext->ClearDepthStencilView(e->dsv, D3D_CLEAR_DEPTH, 1.0f, 0);
	draw_static(e->dsv, size);
	e->view = L->X.S.view;
	e->project = L->X.S.project;
	e->epoch = epoch;
	e->valid = true;
	++s_smap_builds;
	++g_spike.cache_builds;
	return e;
}

// Copies each cached light's depth into its place in the atlas (bound as the only target).
void smap_cache_blit(xr_vector<std::pair<light*, SmapCacheEntry*>>& list, ID3DDepthStencilView* atlas_dsv)
{
	if (list.empty())
		return;
	ID3D11DeviceContext* ctx = HW.pContext;
	ctx->OMSetRenderTargets(0, nullptr, atlas_dsv);
	ctx->IASetInputLayout(nullptr);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx->VSSetShader(s_smap_blit.vs, nullptr, 0);
	ctx->HSSetShader(nullptr, nullptr, 0);
	ctx->DSSetShader(nullptr, nullptr, 0);
	ctx->GSSetShader(nullptr, nullptr, 0);
	ctx->PSSetShader(s_smap_blit.ps, nullptr, 0);
	ctx->PSSetConstantBuffers(0, 1, &s_smap_blit.cb);
	ctx->RSSetState(s_smap_blit.rs);
	ctx->OMSetDepthStencilState(s_smap_blit.dss, 0);
	ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	for (auto& p : list)
	{
		light* L = p.first;
		D3D11_VIEWPORT vp = { float(L->X.S.posX), float(L->X.S.posY), float(L->X.S.size), float(L->X.S.size), 0.f, 1.f };
		ctx->RSSetViewports(1, &vp);
		const int off[4] = { int(L->X.S.posX), int(L->X.S.posY), 0, 0 };
		ctx->UpdateSubresource(s_smap_blit.cb, 0, nullptr, off, 0, 0);
		ctx->PSSetShaderResources(0, 1, &p.second->srv);
		ctx->Draw(3, 0);
	}
	ID3D11ShaderResourceView* none = nullptr;
	ctx->PSSetShaderResources(0, 1, &none);
	RCache.Invalidate(); // the engine's state cache no longer matches what is bound
}
}

void light_shadow_cache_release()
{
	for (auto& kv : s_smap_cache)
		kv.second.release();
	s_smap_cache.clear();
	s_smap_bytes = 0;
	s_smap_blit.release();
	_RELEASE(s_smap_adapter3);
	s_smap_adapter3_tried = false;
}

bool light_shadow_cache_active()
{
	return smap_cache_cap_bytes() != 0;
}
#else
bool light_shadow_cache_active()
{
	return false;
}
#endif

bool check_grass_shadow(light* L, CFrustum VB)
{
	// Grass shadows are allowed?
	if (ps_ssfx_grass_shadows.x < 3 || !psDeviceFlags2.test(rsGrassShadow))
		return false;

	// Inside the range?
	if (L->vis.distance > ps_ssfx_grass_shadows.z)
		return false;

	// Is in view? L->vis.visible?
	u32 mask = 0xff;
	if (!VB.testSphere(L->position, L->range * 0.6f, mask))
		return false;

	return true;
}

void CRender::render_lights(light_Package& LP)
{
	stats.ls_shadowed_in += (u32)LP.v_shadowed.size();
#ifdef USE_DX11
	float count_ms = 0.f; // for probe_light::CountLamps
	u32 count_maps = 0, count_unshadowed = 0;
	static xr_vector<const light*> count_lamps;
	count_lamps.clear();
#endif
	stats.ls_unshadowed_point_in += (u32)LP.v_point.size();
	stats.ls_unshadowed_spot_in += (u32)LP.v_spot.size();
	stats.ls_shadowed_peak_in = _max(stats.ls_shadowed_peak_in, (u32)LP.v_shadowed.size());
	//////////////////////////////////////////////////////////////////////////

	// pip build the scope cone once so the mirrored svp blends can drop a light whose sphere never
	// meets it, main accumulation below always runs the full list, only the svp mirror is filtered
	CFrustum svp_cone;
	const bool svp_cull_lights = Device.m_SecondViewport.dual_accum && ps_r__svp_light_cull;
	if (svp_cull_lights)
	{
		Fmatrix svp_full;
		svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
		svp_cone.CreateFromMatrix(svp_full, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	}
	static xr_vector<light*> svp_mirror_subset;
	// returns the batch subset inside the cone (cull off returns the whole batch), empty = skip the mirror
	auto svp_cone_subset = [&](xr_vector<light*>& src, bool volumetricCandidates=false) -> xr_vector<light*>&
	{
		if (!svp_cull_lights)
			return src;
		svp_mirror_subset.clear();
		for (light* L : src)
		{
			Fvector wc = L->position;
			if (svp_cone.testSphere_dirty(wc, L->range))
			{
				svp_mirror_subset.push_back(L);
				if (ps_r__svp_stats) ++svp_counters.lights_mirrored; // overlay cone-cull tally
				if (!svp_ledger_lights_mirrored) svp_ledger_lights_mirrored = 1;
			}
			else
			{
				if (ps_r__svp_stats) ++svp_counters.lights_skipped;
#ifdef USE_DX11
                if(volumetricCandidates && ps_pfx_volumetric_debug){
                    auto& v=g_peak_volumetric_debug.For(Device.dwFrame,true);
                    ++v.candidates;++v.skipped[unsigned(PeakVolumetricDebug::Skip::ScopeCone)];
                }
#endif
				if (!svp_ledger_lights_skipped) svp_ledger_lights_skipped = 1;
			}
		}
		return svp_mirror_subset;
	};

	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(SHADOWED_LIGHTS);
#endif
		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(PHASE_VIS_UPDATE);
#endif
			xr_vector<light*>& source = LP.v_shadowed;
			source.erase(std::remove_if(source.begin(), source.end(), [](light* L)
			{
				if(L->m_parent)
				{
					if (ps_r2_shadow_omnipart_vischeck)
					{
						L->vis_update();
					}
					else if(L->m_parent->omnipart[0] == L)
					{
						L->m_parent->vis_update();
						for (int f = 0; f < 6; f++)
						{
							L->m_parent->omnipart[f]->vis.pending = L->m_parent->vis.pending;
							L->m_parent->omnipart[f]->vis.visible = L->m_parent->vis.visible;
						}
					}
				}
				else
					L->vis_update();
				if (!L->vis.visible)
				{
					RImplementation.stats.ls_shadowed_invisible_skipped++;
					if (scope_debug >= 3)
					{
						// pip grey world direction/range vector for each culled shadowed light (r__scope_debug 3+)
						Fvector v[2] = { L->position, Fvector(L->direction).mul(L->range).add(L->position) };
						u16 idx[2] = { 0, 1 };
						DRender->add_lines(v, 2, idx, 1, 0xff999999, false);
					}
					return true;
				}

				L->optimize_smap_size();

				return false;
			}), source.end());
			stats.ls_shadowed_after_vis += (u32)source.size();
			stats.ls_shadowed_peak_after_vis = _max(stats.ls_shadowed_peak_after_vis, (u32)source.size());
		}

		// Shadow budget. Drawing shadow maps was the main thread's biggest cost in a busy base
		// (2026-12-08 DX11 capture: ~130 shadow maps a frame, two thirds of the frame, GPU waiting).
		// At most r__light_shadow_budget maps are drawn (a point light needs up to 6); the rest still
		// light the scene this frame through the unshadowed path. Which lights keep their shadows:
		// - nearest first, but a light whose centre is outside the r__light_shadow_budget_fov cone around
		//   the view direction counts as r__light_shadow_budget_behind times farther, so the maps go to
		//   what is in front of the player first (a near light behind still beats a far one in front);
		// - a light that had its shadow in the last r__light_shadow_budget_hold ms counts as 30% nearer,
		//   so lights near the cut-off do not swap shadows every frame (the pop-in).
		// Only while the static shadow cache is off (cards with 4 GB or less, or r__light_shadow_cache 0):
		// with the cache a still light's map is a copy, and a dropped light lit the scene through walls as
		// the camera turned (player video 2026-12-11; Walter's Bar test: cache + no budget = 98% hits, no pop).
		if (ps_r__light_shadow_budget > 0 && !light_shadow_cache_active() && LP.v_shadowed.size() > u32(ps_r__light_shadow_budget))
		{
			struct Caster
			{
				light* owner;
				float score;
				u32 maps;
				bool in_view;
				bool keep;
			};
			// light -> Device.dwTimeGlobal when it last kept its shadow (pointer reuse only costs a bonus)
			static xr_unordered_map<light*, u32> s_last_kept;
			const u32 now = Device.dwTimeGlobal;
			const u32 hold = u32(_max(ps_r__light_shadow_budget_hold, 0));
			const bool use_cone = ps_r__light_shadow_budget_fov > 0;
			const float cone_cos = _cos(deg2rad(float(_min(ps_r__light_shadow_budget_fov, 359)) * 0.5f));
			const float behind = _max(ps_r__light_shadow_budget_behind, 1.f);
			static xr_vector<Caster> casters;
			casters.clear();
			for (light* L : LP.v_shadowed)
			{
				light* owner = L->m_parent ? L->m_parent : L;
				auto it = std::find_if(casters.begin(), casters.end(), [owner](const Caster& c) { return c.owner == owner; });
				if (it != casters.end())
				{
					++it->maps;
					continue;
				}
				Fvector to_light;
				to_light.sub(owner->position, Device.vCameraPosition);
				const float dist = to_light.magnitude();
				const bool in_view = !use_cone || dist < EPS_L || to_light.dotproduct(Device.vCameraDirection) >= cone_cos * dist;
				float score = in_view ? dist : dist * behind;
				auto last = s_last_kept.find(owner);
				if (hold && last != s_last_kept.end() && now - last->second <= hold)
					score *= 0.7f;
				casters.push_back({ owner, score, 1, in_view, false });
			}
			std::sort(casters.begin(), casters.end(), [](const Caster& a, const Caster& b)
			{
				if (a.owner->flags.bHudMode != b.owner->flags.bHudMode)
					return a.owner->flags.bHudMode > b.owner->flags.bHudMode;
				return a.score < b.score;
			});
			const u32 budget = u32(ps_r__light_shadow_budget);
			u32 used = 0, in_view_maps = 0, in_view_dropped = 0;
			for (Caster& c : casters)
			{
				if (!used || c.owner->flags.bHudMode || used + c.maps <= budget)
				{
					c.keep = true;
					used += c.maps;
					if (c.in_view)
						in_view_maps += c.maps;
					s_last_kept[c.owner] = now;
				}
				else if (c.in_view)
					++in_view_dropped;
			}
			if (s_last_kept.size() > 1024)
			{
				for (auto it = s_last_kept.begin(); it != s_last_kept.end();)
					it = (now - it->second > 10000) ? s_last_kept.erase(it) : std::next(it);
			}
			const u32 wanted = (u32)LP.v_shadowed.size();
			LP.v_shadowed.erase(std::remove_if(LP.v_shadowed.begin(), LP.v_shadowed.end(), [](light* L)
			{
				light* owner = L->m_parent ? L->m_parent : L;
				return std::find_if(casters.begin(), casters.end(), [owner](const Caster& c) { return c.owner == owner && c.keep; }) == casters.end();
			}), LP.v_shadowed.end());
			u32 dropped = 0;
			for (const Caster& c : casters)
			{
				if (c.keep)
					continue;
				// Cleared for this frame only (restored at the end of render_lights), so accum_point /
				// accum_spot pick the unshadowed shader. Not set_shadow(): that would delete the omniparts.
				c.owner->flags.bShadow = FALSE;
				s_shadow_capped.push_back(c.owner);
				if (c.owner->flags.type == IRender_Light::POINT)
					LP.v_point.push_back(c.owner);
				else
					LP.v_spot.push_back(c.owner);
				++dropped;
			}
			static u32 s_next_log_ms = 0;
			if (now >= s_next_log_ms)
			{
				Msg("* [ShadowBudget] %u shadow maps wanted, %u drawn (%u of them in the %d deg cone); %u light(s) without a shadow, %u of them in the cone (r__light_shadow_budget %d)",
					wanted, (u32)LP.v_shadowed.size(), in_view_maps, ps_r__light_shadow_budget_fov, dropped, in_view_dropped, ps_r__light_shadow_budget);
				s_next_log_ms = now + 60000;
			}
		}

		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(PHASE_CALC_POOLS);
#endif
			xr_vector<light*>& source = LP.v_shadowed;
			static xr_vector<light*> refactored;
			refactored.clear();
			layout_shadow_atlases(source, refactored, LP_smap_pool, o.smapsize);

			std::reverse(refactored.begin(), refactored.end());
			LP.v_shadowed = refactored;
		}

		//////////////////////////////////////////////////////////////////////////
		// sort lights by importance???
		// while (has_any_lights_that_cast_shadows) {
		//		if (has_point_shadowed)		->	generate point shadowmap
		//		if (has_spot_shadowed)		->	generate spot shadowmap
		//		switch-to-accumulator
		//		if (has_point_unshadowed)	-> 	accum point unshadowed
		//		if (has_spot_unshadowed)	-> 	accum spot unshadowed
		//		if (was_point_shadowed)		->	accum point shadowed
		//		if (was_spot_shadowed)		->	accum spot shadowed
		//	}
		//	if (left_some_lights_that_doesn't cast shadows)
		//		accumulate them
		while (!LP.v_shadowed.empty())
		{
			// if (has_spot_shadowed)
			static xr_vector<light*> L_spot_s;
			{
#if defined(USE_DX10) || defined(USE_DX11)
				PIX_EVENT(GENERATE_SHMAPS);
#endif
				// This atlas's lights (one smap_ID): the CPU side first (graph captures), then the GPU side.
				static xr_vector<SmapLight> group;
				group.clear();
				{
					xr_vector<light*>& source = LP.v_shadowed;
					const u16 sid = source.back()->vis.smap_ID;
					while (!source.empty() && source.back()->vis.smap_ID == sid)
					{
						group.push_back({ source.back() });
						source.pop_back();
					}
				}
				phase = PHASE_SMAP;
				const u32 epoch = DEV->shader_reload_epoch;
#ifdef USE_DX11
				CTimer count_timer;
				if (probe_light::g_countLamps) count_timer.Start();
#endif
				for (SmapLight& g : group)
				{
					light* L = g.L;
#ifdef USE_DX11
					g.rays = probe_light::LampRaysAlone(L);
					if (g.rays)
						continue;
					if (probe_light::g_countLamps)
					{
						++count_maps;
						const light* lamp = L->m_parent ? L->m_parent : L;
						if (std::find(count_lamps.begin(), count_lamps.end(), lamp) == count_lamps.end())
							count_lamps.push_back(lamp);
					}
#endif
					for (int f = 0; f < 6; f++)
					{
						if (L->decor_object[f] && !L->decor_object[f]->getDestroy())
							g.decorative = true;
					}
					if (g.decorative)
					{
						for (int f = 0; f < 6; f++)
						{
							if (L->decor_object[f] && !L->decor_object[f]->getDestroy())
								L->decor_object[f]->renderable_Render(&L->GMLight);
						}
					}
					else
					{
						// a shader reload replaced the constant tables the static casters' packets hold (r__shader_reload)
						if (L->m_moving_frames<32u || L->m_static_epoch != epoch)
						{
							L->m_static_epoch = epoch;
							L->GMLight.RGraph.clear_static<false>();
							L->GMLight.traverse((CSector*)L->SpatialComponent->spatial.sector, L->X.S.frustum, L->position, L->X.S.combine);
							L->GMLight.r_dsgraph_capture_static();
							if (L->m_moving_frames < 32u)
								L->m_moving_frames++;
						}
						L->GMLight.r_dsgraph_capture_dynamic(L->ignore_object);
					}
					g.deferred = L->GMLight.RGraph.mapStaticPasses[0][0].size() || L->GMLight.RGraph.mapDynamicPasses[0][0].size();
					g.forward = L->GMLight.RGraph.mapStaticPasses[1][0].size() || L->GMLight.RGraph.mapDynamicPasses[1][0].size() || L->GMLight.RGraph.mapStaticSorted.Sorted.size() || L->GMLight.RGraph.mapDynamicSorted.Sorted.size();
					// Its static casters' depth may come from the cache: a still light, not on the HUD, not decorative.
					g.cached = !g.decorative && !L->flags.bHudMode && L->m_moving_frames >= 32u && L->m_static_epoch == epoch &&
						L->GMLight.RGraph.mapStaticPasses[0][0].size();
				}

				auto render_static_depth = [&](light* L)
				{
					Target->phase_smap_spot(L);
					RCache.set_xform_world(Fidentity);
					RCache.set_xform_view(L->X.S.view);
					RCache.set_xform_project(L->X.S.project);
					L->GMLight.r_dsgraph_render_static(0, false);
				};

				// Static shadow cache: each still light's level geometry depth comes from its own copy.
				Target->phase_smap_spot_clear();
#if RENDER == R_R4
				{
					static xr_vector<std::pair<light*, SmapCacheEntry*>> blits;
					blits.clear();
					ID3DDepthStencilView* atlas_dsv = Target->rt_smap_depth ? Target->rt_smap_depth->pZRT : nullptr;
					ID3DTexture2D* atlas_tex = Target->rt_smap_depth ? (ID3DTexture2D*)Target->rt_smap_depth->pSurface : nullptr;
					for (SmapLight& g : group)
					{
						if (!g.cached)
							continue;
						light* L = g.L;
						SmapCacheEntry* e = smap_cache_get(L, atlas_dsv, atlas_tex, [&](ID3DDepthStencilView* dsv, u32 size)
						{
							Target->u_setrt(size, size, nullptr, nullptr, nullptr, dsv);
							D3D_VIEWPORT VP = { 0, 0, (float)size, (float)size, 0, 1 };
							HW.pContext->RSSetViewports(1, &VP);
							RCache.set_CullMode(CULL_CCW);
							RCache.set_Stencil(FALSE);
							RCache.set_ColorWriteEnable(FALSE);
							RCache.set_xform_world(Fidentity);
							RCache.set_xform_view(L->X.S.view);
							RCache.set_xform_project(L->X.S.project);
							SmapStaticFilter only_cacheable(1);
							L->GMLight.r_dsgraph_render_static(0, false);
						});
						if (e)
							blits.push_back({ L, e });
						else
							g.cached = false;
					}
					smap_cache_blit(blits, atlas_dsv);
				}
#else
				for (SmapLight& g : group)
					g.cached = false;
#endif

				for (SmapLight& g : group)
				{
					light* L = g.L;
#if defined(USE_DX10) || defined(USE_DX11)
					PIX_EVENT(RENDER_SHADOWS);
#endif
					if (g.rays)
					{
						L_spot_s.push_back(L);
						L->X.S.transluent = FALSE;
						if (Details && Details->dtSlots && check_grass_shadow(L, ViewBase) && L->flags.bShadow)
						{
							Target->phase_smap_spot(L);
							RCache.set_xform_world(Fidentity);
							RCache.set_xform_view(L->X.S.view);
							RCache.set_xform_project(L->X.S.project);
							Details->fade_distance = -1;
							Details->light_position.set(L->position);
							Details->hw_Render(L);
						}
						continue;
					}
					if (g.deferred || g.forward)
					{
						L_spot_s.push_back(L);
						++g_spike.smaps;
						if (g.cached)
						{
							Target->phase_smap_spot(L);
							RCache.set_xform_world(Fidentity);
							RCache.set_xform_view(L->X.S.view);
							RCache.set_xform_project(L->X.S.project);
							// the static casters the cache does not hold (alpha-tested, trees, animated) every frame
							SmapStaticFilter only_live(2);
							L->GMLight.r_dsgraph_render_static(0, false);
						}
						else
						{
							render_static_depth(L);
							++g_spike.cache_misses;
						}
						L->GMLight.r_dsgraph_render_dynamic(0, true);
						if (Details && Details->dtSlots && check_grass_shadow(L, ViewBase) && L->flags.bShadow && !g.decorative)
						{
							Details->fade_distance = -1; // Use light position to calc "fade"
							Details->light_position.set(L->position);
							Details->hw_Render(L);
						}

						L->X.S.transluent = FALSE;
						if (g.forward)
						{
							L->X.S.transluent = TRUE;
							Target->phase_smap_spot_tsh(L);

							L->GMLight.r_dsgraph_render_static(1, false);
							L->GMLight.r_dsgraph_render_dynamic(1, true);

							L->GMLight.r_dsgraph_render_sorted();			// strict-sorted geoms
						}
					}
					else if (L->flags.bVolumetric && ps_r2_ls_flags.test(R2FLAG_VOLUMETRIC_LIGHTS))
					{
						L_spot_s.push_back(L);
					}
				}
#ifdef USE_DX11
				if (probe_light::g_countLamps) count_ms += count_timer.GetElapsed_ms_f();
#endif
			}
			//		if (was_spot_shadowed)		->	accum spot shadowed
			if (!L_spot_s.empty())
			{
				PROF_EVENT("ACCUM_SPOT", PROF_CAT(Rendering));
#if defined(USE_DX10) || defined(USE_DX11)
				PIX_EVENT(SPOT_LIGHTS_ACCUM_SH);
#endif
				stats.ls_shadowed_rendered += (u32)L_spot_s.size();
				// pip shared-shadow, this group's smaps are built on the main atlas, accumulate the
				// group into the main viewport then replay it into the SVP (the hook re-points the atlas
				// at the main maps so the SVP reads them, no second smap render)
				auto accum_group = [&](xr_vector<light*>& list)
				{
					for (light* L : list)
					{
						Target->accum_spot(L);
						render_indirect(L);
#ifdef USE_DX11
                        if(ps_pfx_volumetric_debug){
                            auto& v=g_peak_volumetric_debug.For(Device.dwFrame,Device.m_SecondViewport.IsSVPFrame());
                            ++v.candidates;
                            using PeakVolumetricDebug::Skip;
                            if(!L->flags.bVolumetric)++v.skipped[unsigned(Skip::NotVolumetric)];
                            else if(!RImplementation.o.advancedpp)++v.skipped[unsigned(Skip::AdvancedPpOff)];
                            else if(!ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))++v.skipped[unsigned(Skip::VolumetricOff)];
                            else if(ps_pfx_volumetric_mode!=1)++v.skipped[unsigned(Skip::OtherMode)];
                        }
#endif
						// r__svp_skip_volumetric: the scope combine never composites them (phase_combine)
						const bool svp_skips_volumetric =
							Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp && ps_r__svp_skip_volumetric;
						if (L->flags.bVolumetric && RImplementation.o.advancedpp && ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS) &&
							!svp_skips_volumetric
#ifdef USE_DX11
							&& !probe_light::HasBeam(Target, L)
#endif
							)
						{
#ifdef USE_DX11
						float w = float(RenderScreenWidth());
						float h = float(RenderScreenHeight());

							if (RImplementation.o.ssfx_volumetric)
								Target->set_viewport_size(HW.pContext, w / RImplementation.o.volsize, h / RImplementation.o.volsize);
#endif

							if (ps_pfx_volumetric_mode == 1)
								Target->accum_volumetric_lv(L);
							else
								Target->accum_volumetric(L);

#ifdef USE_DX11
							// Restore resolution
							if (RImplementation.o.ssfx_volumetric)
								Target->set_viewport_size(HW.pContext, w, h);
#endif
						}
					}
				};
				accum_group(L_spot_s);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(L_spot_s,true);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_group(mlist); });
				}

				L_spot_s.clear();
			}
		}
	}

	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(UNSHADOWED_LIGHTS);
#else
        PROF_EVENT("UNSHADOWED_LIGHTS");
#endif
		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(POINT_LIGHTS_ACCUM_UNSH);
#endif
			// Point lighting (unshadowed, if left), pip accumulate into both viewports (no smap)
			if (!LP.v_point.empty())
			{
				auto accum_point = [&](xr_vector<light*>& list)
				{
					for (light* L : list)
					{
						L->vis_update();
						if (!L->vis.visible)
							continue;

						Target->accum_point(L);
						++stats.ls_unshadowed_point_rendered;
#ifdef USE_DX11
						++count_unshadowed;
#endif
						render_indirect(L);
					}
				};
				accum_point(LP.v_point);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(LP.v_point);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_point(mlist); });
				}
				LP.v_point.clear();
			}
		}
		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(SPOT_LIGHTS_ACCUM_UNSH);
#endif
			// Spot lighting (unshadowed, if left), pip accumulate into both viewports (no smap)
			if (!LP.v_spot.empty())
			{
				auto accum_spot = [&](xr_vector<light*>& list)
				{
					for (light* L : list)
					{
						L->vis_update();
						if (!L->vis.visible)
							continue;

						Target->accum_spot(L);
						++stats.ls_unshadowed_spot_rendered;
#ifdef USE_DX11
						++count_unshadowed;
#endif
						render_indirect(L);
					}
				};
				accum_spot(LP.v_spot);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(LP.v_spot);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_spot(mlist); });
				}
				LP.v_spot.clear();
			}
		}
	}

#ifdef USE_DX11
	if (probe_light::g_countLamps) probe_light::CountLamps(u32(count_lamps.size()), count_maps, count_unshadowed, count_ms);
#endif
	for (light* L : s_shadow_capped)
		L->flags.bShadow = TRUE;
	s_shadow_capped.clear();

#if RENDER == R_R4
	static u32 s_next_cache_log_ms = 0;
	if (ps_r__light_shadow_cache > 0 && Device.dwTimeGlobal >= s_next_cache_log_ms && (s_smap_hits + s_smap_builds + s_smap_uncached))
	{
		const u32 total = s_smap_hits + s_smap_builds + s_smap_uncached;
		Msg("* [ShadowCache] last minute: %u still-light shadow maps, %u%% copied from the cache, %u redrawn into it, %u drawn without it; %u static casters drawn every frame over a copy (alpha-tested, trees, animated: %u a map); %u lights kept in %u of %u MB%s, %u MB freed for low video memory (r__light_shadow_cache %d, _mb %d)",
			total, s_smap_hits * 100 / total, s_smap_builds, s_smap_uncached, g_smap_static_live, (s_smap_hits + s_smap_builds) ? g_smap_static_live / (s_smap_hits + s_smap_builds) : 0,
			(u32)s_smap_cache.size(), u32(s_smap_bytes >> 20), u32(smap_cache_cap_bytes() >> 20),
			s_smap_pressure ? ", video memory short now" : "", s_smap_pressure_freed, ps_r__light_shadow_cache, ps_r__light_shadow_cache_mb);
		s_smap_hits = s_smap_builds = s_smap_uncached = s_smap_pressure_freed = 0;
		g_smap_static_live = 0;
		s_next_cache_log_ms = Device.dwTimeGlobal + 60000;
	}
#endif
}

void CRender::render_indirect(light* L)
{
	if (!ps_r2_ls_flags.test(R2FLAG_GI)) return;

	light LIGEN;
	LIGEN.set_type(IRender_Light::REFLECTED);
	LIGEN.set_shadow(false);
	LIGEN.set_cone(PI_DIV_2 * 2.f);

	xr_vector<light_indirect>& Lvec = L->indirect;
	if (Lvec.empty()) return;
	float LE = L->color.intensity();
	for (u32 it = 0; it < Lvec.size(); it++)
	{
		light_indirect& LI = Lvec[it];

		// energy and color
		float LIE = LE * LI.E;
		if (LIE < ps_r2_GI_clip) continue;
		Fvector T;
		T.set(L->color.r, L->color.g, L->color.b).mul(LI.E);
		LIGEN.set_color(T.x, T.y, T.z);

		// geometric
		Fvector L_up, L_right;
		L_up.set(0, 1, 0);
		if (_abs(L_up.dotproduct(LI.D)) > .99f) L_up.set(0, 0, 1);
		L_right.crossproduct(L_up, LI.D).normalize();
		LIGEN.SpatialComponent->spatial.sector = LI.S;
		LIGEN.set_position(LI.P);
		LIGEN.set_rotation(LI.D, L_right);

		// range
		// dist^2 / range^2 = A - has infinity number of solutions
		// approximate energy by linear fallof Emax / (1 + x) = Emin
		float Emax = LIE;
		float Emin = 1.f / 255.f;
		float x = (Emax - Emin) / Emin;
		if (x < 0.1f) continue;
		// Set directly, set_range skips a change under 10%
		LIGEN.range = x;
		LIGEN.spatial_move();

		// Clear the frame guard so xform_calc runs for each reflected light
		LIGEN.m_parent_u_frame = 0;
		LIGEN.xform_calc();

		Target->accum_reflected(&LIGEN);
	}
}
