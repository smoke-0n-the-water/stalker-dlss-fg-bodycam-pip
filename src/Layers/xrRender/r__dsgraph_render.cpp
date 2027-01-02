#include "stdafx.h"
#include "r__dsgraph_bus_mask.h"
#include "../xrRenderPC_R4/rt/probe_light.h"

#include "../../xrEngine/render.h"
#include "../../xrEngine/irenderable.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"
#include "../../xrEngine/CustomHUD.h"

#include "FBasicVisual.h"
#include "CHudInitializer.h"
#include "svp_depth_split.h"

#include "fhierrarhyvisual.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "../../xrEngine/fmesh.h"
#include "flod.h"
#include "particlegroup.h"

#include "../../xrEngine/xr_object.h"
#if RENDER == R_R4
#include "../xrRenderPC_R4/Dlss/DlssNativeUi.h"
#endif

#include "../../Include/xrRender/ParticleCustom.h"

using namespace R_dsgraph;
// True while the forward lists are replayed into the Reference capture. Everything in the world is
// drawn then (fences, windows, cobwebs, particles), but no HUD item, physical glass or laser: those
// have their own passes. Shaders that declare scope_reference_particle_transfer get x = 1.
bool g_svp_reference_particle_replay = false;
static bool s_physical_glass_replay = false;
static ScopeGlassPass s_physical_glass_pass = ScopeGlassPass::forward;
// Interned once: these run per queued packet in every pass (shadow maps too), and a lookup by a C string
// builds a shared_str under the string-container lock each time.
static shared_str& reference_particle_constant()
{
    static shared_str name("scope_reference_particle_transfer");
    return name;
}
static shared_str& physical_glass_constant()
{
    static shared_str name("scope_reference_physical_glass");
    return name;
}
// Static shadow cache (lights_render.cpp): which static casters a light's cached depth may hold.
// 0 = draw every static caster, 1 = only cacheable ones (the bake), 2 = only the others (drawn every frame
// over the cached copy). Cacheable = a plain level mesh whose pass reads no texture in any stage and has no
// tessellation: its depth cannot change while the light and the mesh stand still. Alpha-tested casters
// (fences, foliage cards) read their base texture, so texture streaming changes their shadow and they are
// never cached. Trees (wind in the vertex shader) and animated level models are never cached either.
int g_smap_static_filter = 0;
u32 g_smap_static_live = 0; // casters drawn every frame over a cached copy, for the [ShadowCache] log
static bool smap_static_cacheable(const RenderPacket& p)
{
    switch (p.item.pVisual->Type)
    {
    case MT_NORMAL:
    case MT_PROGRESSIVE:
    case MT_LOD:
        break;
    default:
        return false;
    }
#ifdef USE_DX11
    if (p.pHS || p.pDS)
        return false;
#endif
    if (p.pCS)
    {
        p.pCS->ensure_fast_cache();
        if (p.pCS->has_dx10_texture)
            return false;
    }
    return true;
}
static bool physical_glass_shader(R_constant_table* constants)
{
    if (!constants)
        return false;
    constants->ensure_fast_cache();
    return constants->c_physical_glass != nullptr;
}
static void reference_particle_bind()
{
    if (g_svp_reference_particle_replay)
        RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    if (R_constant_table* ct = RCache.get_ctable())
        if (R_constant* C = ct->c_ref_particle_transfer)
            RCache.set_c(C, g_svp_reference_particle_replay ? 1.f : 0.f, 0.f, 0.f, 0.f);
}

extern float r_ssaDISCARD;
extern float r_ssaLOD_A; // lod-out threshold, the overlay counts main-view draws below it
extern float r_ssaDONTSORT;
extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

// pip svp stats overlay, tallies the cull skips only while the overlay is on
extern int ps_r__svp_stats;
extern u32 svp_ledger_ssa_culled;
extern u32 svp_ledger_lod_scale;
ICF bool R4FullDetailRejectSpatial(ISpatial* spatial, bool normalPhase)
{
#if RENDER == R_R4
	if (ps_r4_full_detail_distance_scale >= 1.f || !normalPhase || !spatial || !g_pGamePersistent ||
		!g_pGamePersistent->Environment().CurrentEnv)
		return false;
	// pip the scope renders from this main-view graph and magnifies past the full-detail range
	if (Device.m_SecondViewport.IsSVPActive())
		return false;

	const float farPlane = g_pGamePersistent->Environment().CurrentEnv->far_plane;
	const float fullDetailDistance = std::max(100.f, farPlane * ps_r4_full_detail_distance_scale);
	if (Device.vCameraPosition.distance_to_sqr(spatial->spatial.sphere.P) <=
		_sqr(fullDetailDistance + spatial->spatial.sphere.R))
		return false;

	if (spatial->spatial.type & STYPE_LIGHTSOURCE)
	{
		light* L = (light*)spatial->dcast_Light();
		if (L && L->flags.bHudMode)
			return false;
	}

	return true;
#else
	return false;
#endif
}

ICF float calcLOD(float ssa/*fDistSq*/, float R)
{
	return _sqrt(clampr((ssa - r_ssaGLOD_end) / (r_ssaGLOD_start - r_ssaGLOD_end), 0.f, 1.f));
}

// pip SVP LOD, scales the captured main-frustum ssa to the SVP's true pixel coverage,
// armed only for the SVP gbuffer pass
static float s_svp_ssa_scale = 1.f;
static bool s_svp_lod_on = false;
ICF float svp_ssa(float ssa) { return s_svp_lod_on ? ssa * s_svp_ssa_scale : ssa; }

// pip SVP small-object cull, skips items below an ssa threshold pre-scaled for the SVP
// coverage, 0 = off, armed only for the SVP gbuffer pass
static float s_svp_ssa_cull = 0.f;

// armed only around current frame objective HUD lists
static bool s_svp_objective_suppress_wpnfx = false;
static LPCSTR s_svp_objective_hud_bucket = nullptr;

static bool svp_exact_hud_pose_window()
{
#if RENDER == R_R4
	extern bool svp_objective_hud_current();
	return svp_objective_hud_current() && Device.true_pip_on;
#else
	return false;
#endif
}

static bool svp_mode2_hud_window()
{
#if RENDER == R_R4
	extern int scope_svp_enabled;
	auto& vp = Device.m_SecondViewport;
	return scope_svp_enabled >= 2 && Device.true_pip_on && vp.IsSVPFrame();
#else
	return false;
#endif
}

static bool svp_objective_hud_window()
{
#if RENDER == R_R4
	auto& vp = Device.m_SecondViewport;
	return svp_mode2_hud_window() && vp.svp_camera_frame == Device.dwFrame
		&& vp.svp_camera_session == vp.GetSVPSession()
		&& vp.svp_front_use_m > EPS;
#else
	return false;
#endif
}

static bool svp_reject_hud_window()
{
	return svp_mode2_hud_window() && !svp_objective_hud_window();
}

// The frozen HUD pose for one pass when active, else the current pose unchanged (V0.4 ESvpHudPose, SkeletonX.h).
struct SSvpHudPosePass
{
#if RENDER == R_R4
	SvpHudPoseScope scope;
	SSvpHudPosePass(bool active, bool write_history)
		: scope(!active ? g_svp_hud_pose : write_history ? ESvpHudPose::frozen_history : ESvpHudPose::frozen)
	{
	}
#else
	SSvpHudPosePass(bool, bool) {}
#endif
};

// pip lod for the SVP weapon drain, the inline lod helpers stay reachable from the drain's own TU
float CDSGraphManager::svp_drain_lod(float ssa, float R) { return calcLOD(svp_ssa(ssa), R); }

void CDSGraphManager::svp_set_lod_scale(float s)
{
	s_svp_ssa_scale = s;
	s_svp_lod_on = (s < 0.999f); // active only when it actually lowers detail
	if (s_svp_lod_on && ps_r__svp_stats) ++svp_counters.lod_scale; // overlay proof the lod scale armed this frame
	if (s_svp_lod_on) svp_ledger_lod_scale = 1; // ledger ever-armed latch
}

// strength scales the LOD-out ssa, cov divides it back to a main-frustum ssa so the loop can test item.ssa
// directly. higher strength culls bigger items, lower cov (low mag) culls more (objects are tiny in the scope)
void CDSGraphManager::svp_set_ssa_cull(float strength, float cov)
{
	s_svp_ssa_cull = (strength > 0.f && cov > 1e-4f) ? (r_ssaGLOD_end * strength / cov) : 0.f;
}
#ifdef USE_DX11
// Previous-frame world matrix for dynamic visuals, keyed by the object's xform pointer.
// Only the sky set m_w_prev before, so rigid dynamic meshes (props, items, doors)
// built m_wvp_prev with an identity world and wrote garbage motion vectors.
// Skinned meshes still override m_wvp_prev themselves in CSkeletonX::_Render.
struct PrevWorldXform
{
	Fmatrix prev;
	Fmatrix last;
	u32 frame;
};
static xr_unordered_map<const Fmatrix*, PrevWorldXform> g_prev_world_xforms;

static void set_dynamic_world_prev(const Fmatrix* M)
{
	if (!RImplementation.o.ssfx_motionvectors || RImplementation.phase == CRender::PHASE_SMAP)
		return;

	const size_t count = g_prev_world_xforms.size();
	PrevWorldXform& X = g_prev_world_xforms[M];
	if (g_prev_world_xforms.size() != count)
	{
		X.prev = *M;
		X.frame = Device.dwFrame;
	}
	else if (X.frame != Device.dwFrame)
	{
		// Not drawn last frame: no usable history, so assume no object motion
		X.prev = (X.frame + 1 == Device.dwFrame) ? X.last : *M;
		X.frame = Device.dwFrame;
	}
	X.last = *M;

	RCache.set_xform_world_prev(X.prev);
}

static void prune_dynamic_world_prev()
{
	static u32 last_prune = 0;
	if (Device.dwFrame - last_prune < 600)
		return;
	last_prune = Device.dwFrame;

	for (auto it = g_prev_world_xforms.begin(); it != g_prev_world_xforms.end();)
	{
		if (Device.dwFrame - it->second.frame > 2)
			it = g_prev_world_xforms.erase(it);
		else
			++it;
	}
}
#endif

namespace
{
class CCustomFOVInitializer
{
	bool enabled;
	bool near_depth;
	Fmatrix saved_project;
	Fmatrix saved_full;

public:
	explicit CCustomFOVInitializer(float fov, bool adjust_depth = false)
		: enabled(fov != 0.f), near_depth(adjust_depth)
	{
		if (!enabled) return;
		saved_project = RCache.get_xform_project();
		saved_full = Device.mFullTransform;
		Fmatrix project;
		project.build_projection(deg2rad(fov), Device.fASPECT, R_VIEWPORT_NEAR,
			g_pGamePersistent->Environment().CurrentEnv->far_plane);
		if (near_depth) RImplementation.rmNear();
		Device.mFullTransform.mul(project, Device.mView);
		RCache.set_xform_project(project);
	}

	~CCustomFOVInitializer()
	{
		if (!enabled) return;
		if (near_depth) RImplementation.rmNormal();
		Device.mFullTransform = saved_full;
		RCache.set_xform_project(saved_project);
	}
};
}

template<typename Item>
static bool classify_svp_laser_item(const Item& item, bool& is_dot)
{
	is_dot = false;
	if (!item.pSE)
		return false;
	for (const auto& pass : item.pSE->passes)
	{
		const char* name = pass->ps ? pass->ps->cName.c_str() : nullptr;
		if (!name)
			continue;
		if (!strncmp(name, "models_laserbeam", 16) || !strncmp(name, "models_scope_laserbeam", 22))
		{
			is_dot = (strstr(name, "_dot") != nullptr);
			return true;
		}
		if (!strcmp(name, "base_lplanes") && item.pVisual)
		{
			auto tx = item.pVisual->GetTexture();
			const char* tname = tx ? tx->cName.c_str() : nullptr;
			if (tname && strstr(tname, "laser"))
			{
				is_dot = (strstr(tname, "dot") != nullptr);
				return true;
			}
		}
	}
	return false;
}

template<typename T, bool Reverse, bool BusMask>
void CDSGraphManager::r_dsgraph_render_graph_sorted(R_dsgraph::mapDSGraphItems<T, Reverse>& graph, bool _clear)
{
    if (graph.empty())
        return;

    if constexpr (!BusMask)
        std::sort(graph.begin(), graph.end());
#ifdef USE_DX11
	const bool lit_particles = !BusMask && probe_light::BeginParticles(RImplementation.Target);
#endif

	for (auto& item : graph)
	{
		if (svp_cull_reject(item.pVisual, item.pMatrix)) { if (ps_r__svp_stats) ++svp_counters.cull_reject; continue; } // pip skip off-cone SVP geometry
		if (s_svp_ssa_cull > 0.f && !item.pMatrix && item.ssa < s_svp_ssa_cull) { if (ps_r__svp_stats) ++svp_counters.ssa_culled; if (!svp_ledger_ssa_culled) svp_ledger_ssa_culled = 1; continue; } // pip skip tiny STATIC clutter only (null matrix), never dynamic NPCs/items (matrix carriers)
		if (ps_r__svp_stats && !Device.m_SecondViewport.m_render_pass_is_svp && item.ssa < r_ssaLOD_A) ++svp_counters.tiny; // overlay count only, main view
		dxRender_Visual* V = item.pVisual;
		VERIFY(V && V->shader._get());
#ifdef USE_DX11
		// texture streaming: the magnified scope pass asks for its own detail
		if (Device.m_SecondViewport.m_render_pass_is_svp) texture_stream::hint(V->shader._get(), item.ssa, item.b_hud_mode);
#endif
		if (s_svp_objective_suppress_wpnfx)
		{
			SSvpHudAdmission admission;
			svp_classify_objective_hud(V, item.pMatrix, item.hud_role, admission);
			extern int ps_r__svp_cop_diag;
			static u32 s_admission_diag_ms = 0;
			if (admission.candidate && ps_r__svp_cop_diag
				&& Device.dwTimeGlobal - s_admission_diag_ms > 3000)
			{
				s_admission_diag_ms = Device.dwTimeGlobal;
				auto texture = V->GetTexture();
				PipMsg("[SVP-ADMIT] %s queue=%s role=%u t=%.2f rad=%.1fcm R=%.1fcm reason=%s visual=%p root=%p lensVisual=%p lensRoot=%p %s",
					admission.reject ? "SUPPRESS" : "retain",
					s_svp_objective_hud_bucket ? s_svp_objective_hud_bucket : "sorted",
					item.hud_role,
					admission.objective > EPS ? admission.axial / admission.objective : 0.f,
					admission.radial * 100.f, admission.radius * 100.f, admission.reason,
					(void*)V, (void*)item.pMatrix,
					Device.m_SecondViewport.svp_lens_visual,
					Device.m_SecondViewport.svp_lens_root,
					texture ? texture->cName.c_str() : "?");
			}
			if (admission.reject)
				continue;
			IParticleCustom* particle = V->dcast_ParticleCustom();
			if (particle && particle->GetHudMode() && particle->GetWeaponFX())
				continue;
		}
        if (g_svp_reference_particle_replay)
        {
            bool is_dot = false;
            // r_dsgraph_render_svp_lasers(true) draws the lasers
            if (item.pSE->passes.empty() || item.b_hud_mode || classify_svp_laser_item(item, is_dot))
                continue;
        }
#if RENDER == R_R4
        const bool physicalGlass = !item.pSE->passes.empty() && physical_glass_shader(item.pSE->passes[0]->constants._get());
        if (g_svp_reference_particle_replay && physicalGlass)
            continue;
        const bool enhancedGlass = physicalGlass && !Device.m_SecondViewport.m_render_pass_is_svp
            && RImplementation.Target->prepare_scope_physical_glass();
        // Defer admitted HUD glass, and suppress HUD physical glass overlays while the primary PiP viewport is active.
        if (physicalGlass && item.b_hud_mode && !s_physical_glass_replay &&
            (enhancedGlass || (!Device.m_SecondViewport.m_render_pass_is_svp && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive())))
            continue;
#endif
#if RENDER == R_R4
        if (physicalGlass && s_physical_glass_pass != ScopeGlassPass::forward)
        {
            // The visual's native material compilation context (SKIN_0 must unpack the single-bone
            // vertex normals); scope_glass_material builds each pass's variant (svp_optics.cpp).
            const int skinning = V->skinning;
            VERIFY(skinning >= -1 && skinning <= 4);
            if (skinning < -1 || skinning > 4) continue;
            RCache.set_Element(RImplementation.Target->scope_glass_material(s_physical_glass_pass, skinning, V->hud)->E[0]);
        }
        else
#endif
        RCache.set_Element(item.pSE);
#if RENDER == R_R4
        if (physicalGlass) {
            RImplementation.Target->bind_scope_physical_glass(enhancedGlass);
            if (s_physical_glass_pass == ScopeGlassPass::shade || s_physical_glass_pass == ScopeGlassPass::shade_night_vision ||
                s_physical_glass_pass == ScopeGlassPass::shade_image || s_physical_glass_pass == ScopeGlassPass::shade_edge)
                RImplementation.Target->scope_glass_shade_bind();
            extern int ps_r__svp_lens_debug;
            if (s_physical_glass_replay && ps_r__svp_lens_debug == 9) {
                RCache.set_Z(FALSE);
                RCache.set_CullMode(CULL_NONE);
            }
        }
#endif
        reference_particle_bind();
		// hud matrices resolve through the pose latch, everything else passes through untouched
#if defined(USE_DX10) || defined(USE_DX11)
		if constexpr (BusMask)
			bus_mask_apply(item.bus_tag);
#endif
		CCustomFOVInitializer projection(item.fov);
		RCache.set_xform_world(*svp_pose_of(item.pMatrix));
#ifdef USE_DX11
		set_dynamic_world_prev(item.pMatrix);
#endif
		RImplementation.apply_object(item.pObject);
		RImplementation.apply_lmaterial();
#ifdef USE_DX11
		if constexpr (!BusMask)
			if (probe_light::g_markGun) probe_light::MarkHudItem(item.bus_tag & ShaderBus::hud_lens ? u8(hud_unknown) : item.hud_role);
		if (lit_particles) probe_light::g_particlePass = item.pSE->passes[0]._get();
#endif
		//if (item.b_hud_mode)
		//{
		//	//new feature
		//}
		V->Render(calcLOD(svp_ssa(item.ssa), V->vis.sphere.R));
#if RENDER == R_R4
		if (s_svp_objective_suppress_wpnfx)
		{
			extern void svp_objective_hud_note_draw(u8);
			svp_objective_hud_note_draw(item.hud_role);
		}
#endif
	}
#ifdef USE_DX11
	if (lit_particles) probe_light::EndParticles();
#endif

	if (_clear)
		graph.clear();

	RCache.set_xform_world(Fidentity);
#ifdef USE_DX11
	RCache.set_xform_world_prev(Fidentity);
#endif
}

template<bool BusMask>
void CDSGraphManager::r_dsgraph_render_graph(RenderQueueArray& queues, u32 _priority, bool _clear, bool static_geometry)
{
	RCache.set_xform_world(Fidentity);
#ifdef USE_DX11
	RCache.set_xform_world_prev(Fidentity);
	if (!static_geometry)
		prune_dynamic_world_prev();
	// smoke is drawn here: particles are never strictly sorted
	const bool lit_particles = !BusMask && !static_geometry && _priority == 1 && !queues[1][0].empty() && probe_light::BeginParticles(RImplementation.Target);
#endif

	for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
	{
		auto& queue = queues[_priority][iPass];
		if (queue.empty())
			continue;

		// 1. Sort by generated sort key to replicate previous fixed map behaviour
		// the memo skips a queue nothing appended to since its last sort, the counters tally real invocations only
		// the bus mask redraw reuses the order its scene draw already sorted
		if (!BusMask && (!ps_r__dsgraph_sort_memo || !queue.sorted))
		{
			PROF_EVENT("r_dsgraph_sort", PROF_CAT(Rendering));
			if (ps_r__svp_stats)
			{
				++svp_counters.sort_calls;
				svp_counters.sort_packets += (u32)queue.size();
			}
			if (queue.size() < 4096)
				std::sort(queue.begin(), queue.end());
			else
				xr_parallel_sort(queue.begin(), queue.end());
			queue.sorted = true;
		}

		// 2. Render
		PROF_EVENT("r_dsgraph_submit", PROF_CAT(Rendering));
		vs_type pVS = nullptr;

#if defined(USE_DX10) || defined(USE_DX11)
		gs_type pGS = nullptr;
#endif

		ps_type pPS = nullptr;

#ifdef USE_DX11
		hs_type pHS = nullptr;
		ds_type pDS = nullptr;
#endif
		
		R_constant_table* pCS = nullptr;
		ID3DState* pState = nullptr;
		STextureList* pTextures = nullptr;

        for (auto& packet : queue)
        {
#if defined(USE_DX10) || defined(USE_DX11)
            u32 value = 0;
            if constexpr (BusMask)
            {
                value = bus_mask_value(packet.item.pObject, packet.item.bus_tag);
                if (!value)
                    continue;
            }
#endif

            if (static_geometry && g_smap_static_filter)
            {
                if (smap_static_cacheable(packet) != (g_smap_static_filter == 1))
                    continue;
                if (g_smap_static_filter == 2)
                    ++g_smap_static_live;
            }
            if (g_svp_reference_particle_replay && (packet.item.b_hud_mode || physical_glass_shader(packet.pCS))) continue;
            if (svp_cull_reject(packet.item.pVisual, packet.item.pMatrix)) { if (ps_r__svp_stats) ++svp_counters.cull_reject; continue; } // pip skip off-cone SVP geometry
            if (s_svp_ssa_cull > 0.f && !packet.item.pMatrix && packet.item.ssa < s_svp_ssa_cull) { if (ps_r__svp_stats) ++svp_counters.ssa_culled; if (!svp_ledger_ssa_culled) svp_ledger_ssa_culled = 1; continue; } // pip skip tiny STATIC clutter only (null matrix), never dynamic NPCs/items (matrix carriers)
            if (ps_r__svp_stats && !Device.m_SecondViewport.m_render_pass_is_svp && packet.item.ssa < r_ssaLOD_A) ++svp_counters.tiny; // overlay count only, main view
            // The render state and the domain shader live in the low half of the sort
            // key, so a change in the high half alone cannot gate them.
            if (packet.pState != pState)
            {
                pState = packet.pState;
                RCache.set_States(pState);
            }

#if defined(USE_DX10) || defined(USE_DX11)
            if (packet.pGS != pGS)
            {
                pGS = packet.pGS;
                RCache.set_GS(pGS);
            }
#endif

#ifdef USE_DX11
            if (packet.pHS != pHS)
            {
                pHS = packet.pHS;
                RCache.set_HS(pHS);
            }
            if (packet.pDS != pDS)
            {
                pDS = packet.pDS;
                RCache.set_DS(pDS);
            }
#endif

            // Compare low key stuff regardless, too high collision probability
            if (packet.pVS != pVS)
            {
                pVS = packet.pVS;
                RCache.set_VS(pVS);
            }

            if constexpr (!BusMask)
            {
                if (packet.pPS != pPS)
                {
                    pPS = packet.pPS;
                    RCache.set_PS(pPS);
                }
            }

            if (packet.pCS != pCS)
            {
                pCS = packet.pCS;
                RCache.set_Constants(pCS);
            }

            if (packet.pTextures != pTextures)
            {
                pTextures = packet.pTextures;
                RCache.set_Textures(pTextures);
                if (static_geometry)
                    RImplementation.apply_lmaterial();
            }

            if (RImplementation.phase != CRender::PHASE_SMAP)
                reference_particle_bind();
			auto& item = packet.item;
#ifdef USE_DX11
			if (Device.m_SecondViewport.m_render_pass_is_svp) texture_stream::hint(item.pVisual->shader._get(), item.ssa, item.b_hud_mode);
#endif
			// Opaque custom-FOV geometry keeps all of its original material passes.
			CCustomFOVInitializer projection(item.fov, true);
			if (!static_geometry)
			{
				RCache.set_xform_world(*item.pMatrix);
#ifdef USE_DX11
				set_dynamic_world_prev(item.pMatrix);
#endif
				RImplementation.apply_object(item.pObject);
				RImplementation.apply_lmaterial();
			}

			float LOD = calcLOD(svp_ssa(item.ssa), item.pVisual->vis.sphere.R);
#ifdef USE_DX11
			RCache.LOD.set_LOD(LOD);
#endif
#if defined(USE_DX10) || defined(USE_DX11)
			if constexpr (BusMask)
				bus_mask_apply(value);
#endif
#ifdef USE_DX11
			if (lit_particles && item.pVisual->dcast_ParticleCustom())
			{
				probe_light::g_particlePass = item.pSE->passes[iPass]._get();
				pVS = nullptr; // it may get another one
			}
#endif
			item.pVisual->Render(LOD);
#ifdef USE_DX11
			if (lit_particles) probe_light::g_particlePass = nullptr;
#endif
		}

		if (_clear)
		{
			queue.clear();
			queue.sorted = false;
		}
	}

#ifdef USE_DX11
	if (lit_particles) probe_light::EndParticles();
	if (!static_geometry)
		RCache.set_xform_world_prev(Fidentity);
#endif
}

#if defined(USE_DX10) || defined(USE_DX11)
// tagged world draws redraw with the matrix values part 0 used
static xr_vector<Fmatrix> bus_world_xforms;
#endif

void CDSGraphManager::r_dsgraph_bus_keep_xforms()
{
#if defined(USE_DX10) || defined(USE_DX11)
	bus_world_xforms.clear();
	u32 count = 0;
	for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
		for (auto& packet : RGraph.mapDynamicPasses[0][iPass])
			if (packet.item.bus_tag)
				++count;
	bus_world_xforms.reserve(count);
	for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
		for (auto& packet : RGraph.mapDynamicPasses[0][iPass])
			if (packet.item.bus_tag)
			{
				bus_world_xforms.push_back(*packet.item.pMatrix);
				packet.item.pMatrix = &bus_world_xforms.back();
			}
#endif
}

#if defined(USE_DX10) || defined(USE_DX11)
void CDSGraphManager::r_dsgraph_render_bus_mask()
{
	PROF_EVENT("r_dsgraph_render_bus_mask", PROF_CAT(Rendering));
	ID3DRenderTargetView* saved[4];
	const bool ids = RImplementation.Target->rt_bus_object_id;
	const u32 layer = bus_layer_bits;
	bus_mask_bind(saved);
	r_dsgraph_render_graph<true>(RGraph.mapDynamicPasses, 0, !ids && !layer, false);
	// the object ids draw in a second walk of the same items with the same depth test
	if (ids)
	{
		bus_mask_pass_begin(bus_pass_id, RImplementation.Target->rt_bus_object_id->pRT, 0);
		r_dsgraph_render_graph<true>(RGraph.mapDynamicPasses, 0, !layer, false);
	}
	// the layer bits draw again with no depth buffer, so walls hide nothing
	if (layer)
	{
		ID3DDepthStencilView* zb = RCache.get_ZB();
		bus_mask_pass_begin(bus_pass_layer, RImplementation.Target->rt_bus_mask_layer->pRT, layer);
		r_dsgraph_render_graph<true>(RGraph.mapDynamicPasses, 0, true, false);
		RCache.set_ZB(zb);
	}
	bus_mask_unbind(saved);
}

// a leaf with its per-object constants over the states the caller set, in its own field of view when it has one
template <typename Item>
static void bus_leaf_render(const Item& item)
{
	// queue draws take the near depth range, sorted ones keep the scene's
	CCustomFOVInitializer projection(item.fov, !item.pSE->flags.bStrictB2F);
	RCache.set_xform_world(*item.pMatrix);
	RImplementation.apply_object(item.pObject);
	RImplementation.apply_lmaterial();

	float LOD = calcLOD(item.ssa, item.pVisual->vis.sphere.R);
#ifdef USE_DX11
	RCache.LOD.set_LOD(LOD);
#endif
	item.pVisual->Render(LOD);
}

// one tagged forward draw into the bound mask target over states already set, a particle covers what it draws and a mesh copies its pass coverage
template <typename Item>
static void bus_forward_draw(const Item& item, u32 value)
{
	bool moved = false;
	if (item.pVisual->dcast_ParticleCustom())
		bus_mask_apply_particle(value, item.pSE->passes[0]._get());
	else
		moved = bus_mask_apply_mesh(value, item.pSE->passes[0]._get());
	bus_leaf_render(item);
	if (moved)
		bus_mask_slot0_restore();
}

// what a tagged item writes in the walk that runs, a particle its tag in the particle pass alone, a HUD particle or an additive mesh nothing
// a mesh keeps the bits of mesh_bits, the forward opt-in for kept items and every bit for hidden ones
template <typename Item>
static u32 bus_forward_value(const Item& item, u32 mesh_bits)
{
	if (!item.bus_tag)
		return 0;
	if (IParticleCustom* p = item.pVisual->dcast_ParticleCustom())
		return bus_mask_pass == bus_pass_particle && !p->GetHudMode() ? item.bus_tag : 0;
	const u32 tag = item.bus_tag & mesh_bits;
	if (!tag || bus_mask_pass == bus_pass_particle || !bus_mask_mesh_draws(item.pSE->passes[0]._get()))
		return 0;
	return bus_mask_value(item.pObject, tag);
}

// notes whether a tagged item is a mesh of the given bits or a world particle, HUD particles count as neither
template <typename Item>
static void bus_forward_kind(const Item& item, u32 mesh_bits, bool& meshes, bool& particles)
{
	if (!item.bus_tag)
		return;
	if (IParticleCustom* p = item.pVisual->dcast_ParticleCustom())
		particles |= !p->GetHudMode();
	else
		meshes |= !!(item.bus_tag & mesh_bits);
}

// the kept queue 1 packets, the kept sorted items and the hidden list into the target the walk points at
template <typename Packets, typename Sorted, typename Hidden>
static void bus_forward_walk(Packets& packets, Sorted& sorted, Hidden& hidden)
{
	for (auto& packet : packets)
	{
		auto& item = packet.item;
		const u32 value = bus_forward_value(item, CDSGraphManager::bus_forward_bits);
		if (!value)
			continue;
		RCache.set_States(packet.pState);
		RCache.set_GS(packet.pGS);
#ifdef USE_DX11
		RCache.set_HS(packet.pHS);
		RCache.set_DS(packet.pDS);
#endif
		RCache.set_VS(packet.pVS);
		RCache.set_Constants(packet.pCS);
		RCache.set_Textures(packet.pTextures);
		bus_forward_draw(item, value);
	}
	auto elements = [](auto& list, u32 mesh_bits)
	{
		for (auto& item : list)
		{
			const u32 value = bus_forward_value(item, mesh_bits);
			if (!value)
				continue;
			RCache.set_Element(item.pSE);
			bus_forward_draw(item, value);
		}
	};
	elements(sorted, CDSGraphManager::bus_forward_bits);
	elements(hidden, 0u);
}

// the hidden leaves of this walk that write depth, with their own elements into the hidden depth and no colour target
template <typename Hidden>
static void bus_hidden_depth_pass(Hidden& list, ID3DRenderTargetView* rt)
{
	RCache.set_RT(nullptr, 0);
	RCache.set_ZB(RImplementation.Target->rt_bus_hidden_depth->pZRT);
	for (auto& item : list)
	{
		if (item.pVisual->dcast_ParticleCustom())
			continue;
		const SPass* pass = item.pSE->passes[0]._get();
		if (!bus_hidden_writes_depth(pass) || !bus_mask_value(item.pObject, item.bus_tag))
			continue;
		RCache.set_Element(item.pSE);
		bus_hidden_depth_apply();
		bus_leaf_render(item);
	}
	RCache.set_RT(rt, 0);
}

// the hidden leaves into the target the walk points at, over the bound hidden depth
// a leaf that writes depth draws where it is nearest, one that does not keeps its own depth test
template <typename Hidden>
static void bus_hidden_redraw(Hidden& list)
{
	for (auto& item : list)
	{
		if (item.pVisual->dcast_ParticleCustom())
			continue;
		const SPass* pass = item.pSE->passes[0]._get();
		const u32 value = bus_mask_mesh_draws(pass) ? bus_mask_value(item.pObject, item.bus_tag) : 0;
		if (!value)
			continue;
		RCache.set_Element(item.pSE);
		bool moved = false;
		if (bus_hidden_writes_depth(pass))
			bus_mask_apply(value);
		else
			moved = bus_mask_apply_mesh(value, pass);
		bus_leaf_render(item);
		if (moved)
			bus_mask_slot0_restore();
	}
}

// tagged queue 1 and sorted items keep their packets and a copy of their matrix, which their own draw then reads too
void CDSGraphManager::r_dsgraph_bus_keep_forward()
{
	bus_forward_packets.clear();
	bus_forward_sorted.clear();
	bus_forward_xforms.clear();
	u32 count = 0;
	for (auto& packet : RGraph.mapDynamicPasses[1][0])
		count += packet.item.bus_tag != 0;
	for (auto* sorted : { &RGraph.mapDynamicSorted.Sorted, &RGraph.mapCustomFOVSorted.Sorted })
		for (auto& item : *sorted)
			count += item.bus_tag != 0;
	if (!count)
		return;
	bus_forward_xforms.reserve(count);
	for (auto& packet : RGraph.mapDynamicPasses[1][0])
		if (packet.item.bus_tag)
		{
			bus_forward_xforms.push_back(*packet.item.pMatrix);
			packet.item.pMatrix = &bus_forward_xforms.back();
			bus_forward_packets.push_back(packet);
		}
	for (auto* sorted : { &RGraph.mapDynamicSorted.Sorted, &RGraph.mapCustomFOVSorted.Sorted })
		for (auto& item : *sorted)
			if (item.bus_tag)
			{
				bus_forward_xforms.push_back(*item.pMatrix);
				item.pMatrix = &bus_forward_xforms.back();
				bus_forward_sorted.push_back(item);
			}
}

// tagged forward, sorted and hidden items into the coverage targets and particles into their own target, after queue 1 and the sorted draw
void CDSGraphManager::r_dsgraph_render_bus_forward()
{
	PROF_EVENT("r_dsgraph_render_bus_forward", PROF_CAT(Rendering));
	CRenderTarget* T = RImplementation.Target;
	bool meshes = false;
	bool particles = false;
	for (auto& packet : bus_forward_packets)
		bus_forward_kind(packet.item, bus_forward_bits, meshes, particles);
	for (auto& item : bus_forward_sorted)
		bus_forward_kind(item, bus_forward_bits, meshes, particles);
	for (auto& item : bus_hidden)
		bus_forward_kind(item, ~0u, meshes, particles);
	particles = particles && T->rt_bus_particle_mask;
	meshes = meshes && T->rt_bus_cover_mask;
	const bool hidden = !bus_hidden.empty() && !bus_hidden_rects.empty() && T->rt_bus_hidden_depth;
	if (meshes || hidden || particles)
	{
		ID3DRenderTargetView* saved[4];
		bus_mask_bind(saved);
		ID3DDepthStencilView* zb = RCache.get_ZB();
		if (meshes || hidden)
		{
			bus_mask_pass_begin(bus_pass_tag, T->rt_bus_cover_mask->pRT, 0);
			bus_forward_walk(bus_forward_packets, bus_forward_sorted, bus_hidden);
			if (hidden)
			{
				bus_hidden_depth_resolve(bus_hidden_rects);
				bus_hidden_depth_pass(bus_hidden, T->rt_bus_cover_mask->pRT);
				bus_hidden_redraw(bus_hidden);
				RCache.set_ZB(zb);
			}
			if (T->rt_bus_cover_object_id)
			{
				bus_mask_pass_begin(bus_pass_id, T->rt_bus_cover_object_id->pRT, 0);
				bus_forward_walk(bus_forward_packets, bus_forward_sorted, bus_hidden);
				if (hidden)
				{
					RCache.set_ZB(T->rt_bus_hidden_depth->pZRT);
					bus_hidden_redraw(bus_hidden);
					RCache.set_ZB(zb);
				}
			}
			if (bus_layer_bits && T->rt_bus_cover_layer)
			{
				bus_mask_pass_begin(bus_pass_layer, T->rt_bus_cover_layer->pRT, bus_layer_bits);
				bus_forward_walk(bus_forward_packets, bus_forward_sorted, bus_hidden);
				// hidden leaves on the layer cover through walls, so their depth starts empty
				if (hidden)
				{
					HW.pContext->ClearDepthStencilView(T->rt_bus_hidden_depth->pZRT, D3D_CLEAR_DEPTH, 1.f, 0);
					bus_hidden_depth_pass(bus_hidden, T->rt_bus_cover_layer->pRT);
					bus_hidden_redraw(bus_hidden);
				}
				RCache.set_ZB(zb);
			}
		}
		// particles draw their tags into their own target alone, so the mask keeps the objects behind them
		if (particles)
		{
			bus_mask_pass_begin(bus_pass_particle, T->rt_bus_particle_mask->pRT, 0);
			bus_forward_walk(bus_forward_packets, bus_forward_sorted, bus_hidden);
		}
		bus_mask_unbind(saved);
	}
	bus_hidden.clear();
	bus_hidden_rects.clear();
	bus_hidden_xforms.clear();
	bus_forward_packets.clear();
	bus_forward_sorted.clear();
	bus_forward_xforms.clear();
}

// the tagged objects of the hidden bits the frame drew nowhere, into the hidden mask list far to near
void CDSGraphManager::r_dsgraph_add_bus_hidden()
{
	static xr_vector<IRenderable*> holders;
	static xr_vector<std::pair<float, CObject*>> found;
	static bool truncated = false;
	bus_hidden.clear();
	bus_hidden_rects.clear();
	bus_hidden_xforms.clear();
	bus_hidden_xforms.reserve(bus_hidden_max);
	ShaderBus::mask_holders(bus_hidden_bits, holders);
	found.clear();
	for (IRenderable* r : holders)
	{
		CObject* O = fast_dynamic_cast<CObject*>(r);
		ISpatial* S = r->SpatialComponent.get();
		dxRender_Visual* V = (dxRender_Visual*)r->renderable.visual;
		if (!O || !S || O->H_Parent() || !V || !S->spatial.node_ptr || V->vis.hom_frame == Device.dwFrame)
			continue;
		if (!(S->spatial.type & STYPE_RENDERABLE))
			S->spatial_updatesector();
		if (R4FullDetailRejectSpatial(S, true))
			continue;
		CSector* sector = (CSector*)S->spatial.sector;
		if (!sector || !is_sector_visible(sector))
			continue;
		bool seen = false;
		for (CFrustum& frustum : m_sector_frustums.find(sector)->val.first)
			if (frustum.testSphere_dirty(S->spatial.sphere.P, S->spatial.sphere.R))
			{
				seen = true;
				break;
			}
		if (!seen)
			continue;
		if (!(r->renderable.bus_mask & bus_hidden_bits & bus_layer_bits) && !RImplementation.HOM.visible(S->spatial.sphere))
			continue;
		found.emplace_back(Device.vCameraPosition.distance_to_sqr(S->spatial.sphere.P), O);
	}
	if (found.empty())
		return;

	std::sort(found.begin(), found.end(), [](const std::pair<float, CObject*>& a, const std::pair<float, CObject*>& b) { return a.first < b.first; });
	if (found.size() > bus_hidden_max)
	{
		if (!truncated)
			Msg("! [SHADER-BUS] more than %u hidden tagged objects in view, the farthest draw no mask", bus_hidden_max);
		truncated = true;
		found.resize(bus_hidden_max);
	}
	for (auto it = found.rbegin(); it != found.rend(); ++it)
	{
		CObject* O = it->second;
		dxRender_Visual* V = (dxRender_Visual*)O->renderable.visual;
		set_Object(O);
		val_busTag &= bus_hidden_bits;
		bus_hidden_xforms.push_back(O->renderable.xform);
		Fmatrix& xform = bus_hidden_xforms.back();
		const size_t listed = bus_hidden.size();
		bus_mask_only = true;
		add_Dynamic(O->renderable.visual, &xform);
		bus_mask_only = false;
		// the rectangle of the current pose, for an object whose insert listed a mesh leaf
		bool mesh = false;
		for (size_t i = listed; i < bus_hidden.size(); ++i)
			mesh |= !bus_hidden[i].pVisual->dcast_ParticleCustom();
		if (mesh)
		{
			Fbox3 box = bus_hidden_box(V);
			box.xform(xform);
			const Fvector4 rect = bus_hidden_rect(box);
			if (rect.x < rect.z && rect.y < rect.w)
				bus_hidden_rects.push_back(rect);
		}
		// stamped as drawn and made a crow, so the game updates it like a seen object at any range
		V->vis.hom_frame = Device.dwFrame;
		O->MakeMeCrow();
	}
	set_Object();
}
#endif

//////////////////////////////////////////////////////////////////////////
// HUD render
#if defined(USE_DX10) || defined(USE_DX11)
// the redraw draws with the matrix values the list's own draw used
static xr_vector<Fmatrix> bus_hud_xforms;
#endif

void CDSGraphManager::r_dsgraph_render_hud(bool _clear)
{
	PROF_EVENT("r_dsgraph_render_hud", PROF_CAT(Rendering));
	const bool mask = bus_mask_begin();
	CHudInitializer initializer(true);

	// Rendering
	RImplementation.rmNear();
	if (mask) r_dsgraph_render_hud_mask(RGraph.mapHUD);
	else r_dsgraph_render_graph_sorted(RGraph.mapHUD, _clear);
	if (mask) r_dsgraph_render_hud_mask(RGraph.mapCustomFOV);
	else r_dsgraph_render_graph_sorted(RGraph.mapCustomFOV);

	if (!RGraph.mapCamAttached.empty())
	{
		initializer.SetCamMode();
		if (mask) r_dsgraph_render_hud_mask(RGraph.mapCamAttached);
		else r_dsgraph_render_graph_sorted(RGraph.mapCamAttached);
	}
	RImplementation.rmNormal();

#if defined(USE_DX11) //  Redotix99: for 3D Shader Based Scopes 		
	if (scope_3D_fake_enabled)
	{
		RCache.set_RT(RImplementation.Target->rt_ssfx_temp->pRT, 3); // Render scope_3D to any buffer

		initializer.SetHudMode();
		if (mask) r_dsgraph_render_hud_mask(RGraph.mapScopeHUD);
		else r_dsgraph_render_graph_sorted(RGraph.mapScopeHUD);
		initializer.SetCamMode();
		r_dsgraph_render_graph_sorted(RGraph.mapScopeCamAttached);
		initializer.SetHudMode();

		if (!RImplementation.o.ssfx_motionvectors)
			RCache.set_RT(NULL, 3);
		else
			RCache.set_RT(RImplementation.Target->rt_ssfx_motion_vectors->pRT, 3);
	}
	RGraph.mapScopeHUD.clear();
	RGraph.mapScopeCamAttached.clear();
#endif
}

void CDSGraphManager::r_dsgraph_render_hud_mask(R_dsgraph::mapDSGraphItems<float, false>& list)
{
#if defined(USE_DX10) || defined(USE_DX11)
	bus_hud_xforms.clear();
	bus_hud_xforms.reserve(list.size());
	for (auto& item : list)
	{
		bus_hud_xforms.push_back(*item.pMatrix);
		item.pMatrix = &bus_hud_xforms.back();
	}
	r_dsgraph_render_graph_sorted(list, false);

	PROF_EVENT("r_dsgraph_render_hud_mask", PROF_CAT(Rendering));
	ID3DRenderTargetView* rt[4];
	bus_mask_bind(rt);
	r_dsgraph_render_graph_sorted<float, false, true>(list, true);
	bus_mask_unbind(rt);
#endif
}

void CDSGraphManager::r_dsgraph_render_hud_ui()
{
	PROF_EVENT("r_dsgraph_render_hud_ui", PROF_CAT(Rendering));
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	g_hud->RenderActiveItemUI();
	RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_render_cam_ui()
{
	PROF_EVENT("r_dsgraph_render_cam_ui", PROF_CAT(Rendering));

	// Change projection
	CHudInitializer initializer(2);
	
	// Rendering
	RImplementation.rmNear();
	g_hud->RenderCamAttachedUI();
	RImplementation.rmNormal();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_sorted(bool render_hud)
{
	r_dsgraph_render_ui();
	{
		PROF_EVENT("r_dsgraph_render_sorted", PROF_CAT(Rendering));
		// combine order, only the last pass (main) clears the shared sorted list, else main loses translucents
		const bool clear_sorted = svp_clear_shared_list(true);
		r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Sorted, clear_sorted);
		r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Sorted, clear_sorted);
		r_dsgraph_render_graph_sorted(RGraph.mapCustomFOVSorted.Sorted, clear_sorted);
	}

	if (render_hud)
		r_dsgraph_render_sorted_hud();

	// Camera Script Attachments
	if (!g_svp_reference_particle_replay && RGraph.mapCamAttachedSorted.Sorted.size())
	{
		RImplementation.rmNear();
		// Change projection
		CHudInitializer initializer(2);

		// Rendering
		// combine order, main clears last so cam-attached overlays survive the scope pass
		r_dsgraph_render_graph_sorted(RGraph.mapCamAttachedSorted.Sorted, svp_clear_shared_list(true));
		RImplementation.rmNormal();
	}
}

void CDSGraphManager::r_dsgraph_capture_hud()
{
	if (g_hud)
	{
		g_hud->Render_Last(dcast_IPortalTraverser());
		set_Object();
	}
}

#if defined(USE_DX11)
//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_ScopeSorted()  //  Redotix99: for 3D Shader Based Scopes 	
{
	// Change projection
	CHudInitializer initializer(true);

	// Rendering
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapScopeHUDSorted, true);
	initializer.SetCamMode();
	r_dsgraph_render_graph_sorted(RGraph.mapScopeCamAttachedSorted, true);
	RImplementation.rmNormal();
}

// pip the 3DSS late pass for meshes kept out of the eyepiece capture (transparent ADS housings,
// cutouts, thermal-overlay reticles), same projection and order as r_dsgraph_render_ScopeSorted
void CDSGraphManager::r_dsgraph_render_ScopeOverlay()
{
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapScopeHUDOverlay, true);
	RImplementation.rmNormal();
}

// 3DSS reflex reticles, drawn in the reticle pass where the reticle glow targets are bound
void CDSGraphManager::r_dsgraph_render_ReflexSorted()
{
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapScopeReflexHUD, true);
	RImplementation.rmNormal();
}
#endif

#if RENDER == R_R4
void CDSGraphManager::r_dsgraph_extract_native_ui()
{
	// Hold PDA screens and WearableDevices screen glass for the native pass.
	// Attachment widgets draw directly through RenderActiveItemUI, outside these
	// queues. Their glass must follow them instead of being baked into the scene.
	RGraph.hasNativeHudAttachments = false;
	dlss::ExtractNativeUi(RGraph.mapHUDSorted.Sorted, RGraph.mapHUDNativeUi, [this](const auto& item)
	{
		for (const auto& pass : item.pSE->passes)
		{
			if (!pass->T) continue;
			for (const auto& texture : *pass->T)
			{
				if (!texture.second) continue;
				if (texture.second->cName == "$user$ui") return true;
				if (dlss::IsWearableScreenGlass(texture.second->cName.c_str()))
				{
					RGraph.hasNativeHudAttachments = true;
					return true;
				}
			}
		}
		return false;
	});
	// Do not leave a second copy in an emissive or distortion scene pass.
	dlss::RemoveNativeUiDuplicates(RGraph.mapHUDSorted.Emissive, RGraph.mapHUDNativeUi);
	dlss::RemoveNativeUiDuplicates(RGraph.mapHUDSorted.Distort, RGraph.mapHUDNativeUi);
}

void CDSGraphManager::r_dsgraph_render_native_ui(bool renderHudUi)
{
	PROF_EVENT("r_dsgraph_render_native_ui");
	// Draw widgets once, at display resolution with the unjittered HUD projection,
	// before the sorted PDA/glass meshes, preserving the forward-pass ordering.
	if (renderHudUi) r_dsgraph_render_hud_ui();
	CHudInitializer initializer(true);
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapHUDNativeUi, true);
	RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_extract_dlss_effects()
{
	// Laser beams are thin and bright, and follow the weapon without motion
	// vectors of their own; reconstructed, they flickered. Hold them, on the
	// weapon and on NPCs, for the pass after the upscaler.
	const auto isLaser = [](const auto& item)
	{
		for (const auto& pass : item.pSE->passes)
		{
			const char* name = pass->ps ? pass->ps->cName.c_str() : nullptr;
			if (name && !strncmp(name, "models_laserbeam", 16)) return true;
		}
		return false;
	};
	// Holo and red dot reticles on the weapon too (brodrigz 332f9328d): reconstructed
	// from fewer pixels they came out blurred. Reticles with the scope lens flag are in
	// the scope lists instead and already drawn after the upscaler; the magnified PiP
	// reticle has its own list (mapReflexHUDSorted) and is not touched here.
	const auto isEffect = [&](const auto& item)
	{
		if (isLaser(item)) return true;
		for (const auto& pass : item.pSE->passes)
		{
			const char* name = pass->ps ? pass->ps->cName.c_str() : nullptr;
			if (name && !strncmp(name, "models_reflex_reticle", 21)) return true;
		}
		return false;
	};
	dlss::ExtractNativeUi(RGraph.mapHUDSorted.Sorted, RGraph.mapDlssHudEffects, isEffect);
	auto& world = RGraph.mapDynamicSorted.Sorted;
	world.erase(std::remove_if(world.begin(), world.end(), [&](const auto& item)
	{
		if (!isLaser(item)) return false;
		RGraph.mapDlssEffects.push_back(item);
		return true;
	}), world.end());
}

// The scope (SVP) view and its Reference particle replay: the world effects the main view holds for after
// the upscaler (translucent particles, laser beams), drawn with the scope camera and its culling. The scope
// is never upscaled and has no pass after it; without this, blood and muzzle flash particles were missing
// from the scope once the post chain ran after reconstruction. The main view draws and clears the list later.
void CDSGraphManager::r_dsgraph_render_dlss_effects_scope()
{
	PROF_EVENT("r_dsgraph_render_dlss_effects_scope");
	r_dsgraph_render_graph_sorted(RGraph.mapDlssEffects, false);
}

// Render player weapon lasers (and optionally NPC world lasers for the Reference capture replay)
// directly into TargetSVP using the magnified scope camera and latched HUD weapon pose.
void CDSGraphManager::r_dsgraph_render_svp_lasers(bool include_world_lasers)
{
	PROF_EVENT("r_dsgraph_render_svp_lasers");
	if (include_world_lasers)
	{
		R_dsgraph::mapDSGraphItems<float, true> world_lasers;
		auto collect_world = [&](const auto& list)
		{
			for (const auto& item : list)
			{
				bool is_dot = false;
				if (classify_svp_laser_item(item, is_dot))
					world_lasers.push_back(item);
			}
		};
		collect_world(RGraph.mapDlssEffects);
		collect_world(RGraph.mapDynamicSorted.Sorted);
		if (!world_lasers.empty())
		{
			RImplementation.rmNormal();
			r_dsgraph_render_graph_sorted(world_lasers, true);
		}
	}

	if (!svp_objective_hud_window())
		return;

	R_dsgraph::mapDSGraphItems<float, true> hud_laser_beams;
	R_dsgraph::mapDSGraphItems<float, true> hud_laser_dots;
	auto collect_hud = [&](const auto& list)
	{
		for (const auto& item : list)
		{
			bool is_dot = false;
			if (!classify_svp_laser_item(item, is_dot))
				continue;
			if (is_dot)
				hud_laser_dots.push_back(item);
			else
				hud_laser_beams.push_back(item);
		}
	};
	collect_hud(RGraph.mapDlssHudEffects);
	collect_hud(RGraph.mapHUDSorted.Sorted);
	if (hud_laser_beams.empty() && hud_laser_dots.empty())
		return;

	const bool frozen_hud = svp_exact_hud_pose_window();
	CRenderTarget* T = RImplementation.Target;

#if RENDER == R_R4
	// Real LWIR thermal sensors cannot see visible/NIR weapon lasers; skip laser rendering in thermal mode.
	extern bool svp_thermal_overlay_active();
	if (svp_thermal_overlay_active())
	{
		if (T)
			T->svp_laser_dot_frame = u32(-1);
		return;
	}
#endif

	// Hard electrical blackout pulse from anomaly/poltergeist interference.
	if (ps_r__svp_laser_flicker_enable && ps_r__svp_laser_flicker_live < 0.02f)
	{
		if (T)
			T->svp_laser_dot_frame = u32(-1);
		return;
	}

	CHudInitializer initializer(CHudInitializer::SvpWeapon);
	SSvpHudPosePass pose(frozen_hud, true);

	// Save active RTVs/DSV so isolated laser passes restore the exact caller bindings.
	ID3DRenderTargetView* savedRT0 = RCache.get_RT(0);
	ID3DRenderTargetView* savedRT1 = RCache.get_RT(1);
	ID3DRenderTargetView* savedRT2 = RCache.get_RT(2);
	ID3DDepthStencilView* savedZB = RCache.get_ZB();
	const float clearZero[4] = { 0.f, 0.f, 0.f, 0.f };

	if (!hud_laser_beams.empty())
	{
		const bool need_beam_blur = ps_r__svp_laser_blur_enable && ps_r__svp_laser_blur_strength > 0.1f;
		const bool need_beam_dust = ps_r__svp_laser_dust_enable && ps_r__svp_laser_dust_strength > 0.001f;
		const bool need_beam_flicker = ps_r__svp_laser_flicker_enable && ps_r__svp_laser_flicker_live < 0.999f;
		const bool use_beam_blur = T && savedRT0 && (need_beam_blur || need_beam_dust || need_beam_flicker)
			&& T->svp_ensure_laser_beam_rt();
		if (use_beam_blur)
		{
			HW.pContext->ClearRenderTargetView(T->rt_svp_laser_beam->pRT, clearZero);
			T->u_setrt(T->Width, T->Height, T->rt_svp_laser_beam->pRT, nullptr, nullptr, savedZB);
			RImplementation.rmNormal();
			RCache.set_CullMode(CULL_CCW);
			RCache.set_Stencil(FALSE);
			RCache.set_ColorWriteEnable();
			svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(hud_laser_beams, last); });
			// Composite the isolated beam additively with exclusive edge-to-center optical blur.
			T->svp_laser_beam_blur_composite(savedRT0);
			T->u_setrt(T->Width, T->Height, savedRT0, savedRT1, savedRT2, savedZB);
		}
		else
		{
			RImplementation.rmNormal();
			svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(hud_laser_beams, last); });
		}
	}
	if (!hud_laser_dots.empty())
	{
		const bool use_dot_fix = T && ps_r__svp_laser_dot_fix && T->svp_ensure_laser_dot_rt();
		if (use_dot_fix)
		{
			extern float g_pip_scope_magnification;
			const float mag = _max(g_pip_scope_magnification, 1.0f);
			const float dot_scale = clampr(ps_r__svp_laser_dot_size / powf(mag, 0.85f), 0.03f, 2.5f);

			HW.pContext->ClearRenderTargetView(T->rt_svp_laser_dot->pRT, clearZero);
			T->u_setrt(T->Width, T->Height, T->rt_svp_laser_dot->pRT, nullptr, nullptr, savedZB);
			RImplementation.rmNear();
			RCache.set_CullMode(CULL_CCW);
			RCache.set_Stencil(FALSE);
			RCache.set_ColorWriteEnable();

			const Fmatrix saved_proj = Device.mProject;
			const Fmatrix saved_ft = Device.mFullTransform;
			for (const auto& item : hud_laser_dots)
			{
				Fmatrix dot_proj = saved_proj;
				if (item.pVisual && item.pMatrix)
				{
					Fmatrix W = *svp_pose_of(item.pMatrix);
					if (CSkeletonX* sk = fast_dynamic_cast<CSkeletonX*>(item.pVisual))
					{
						Fmatrix bone;
						if (sk->SVP_LensBoneXform(bone))
							W.mulB_43(bone);
					}
					Fvector c_hud;
					W.transform_tiny(c_hud, item.pVisual->vis.sphere.P);
					Fvector c_view;
					Device.mView.transform_tiny(c_view, c_hud);
					if (_valid(c_view) && c_view.z > EPS_S)
					{
						const float cx = (c_view.x * saved_proj._11 + c_view.z * saved_proj._31) / c_view.z;
						const float cy = (c_view.y * saved_proj._22 + c_view.z * saved_proj._32) / c_view.z;
						if (_valid(cx) && _valid(cy) && _abs(cx) < 2.0f && _abs(cy) < 2.0f)
						{
							// Shrink the dot quad around its exact projected NDC center (0 px drift).
							dot_proj._11 = dot_scale * saved_proj._11;
							dot_proj._22 = dot_scale * saved_proj._22;
							dot_proj._31 = dot_scale * saved_proj._31 + (1.f - dot_scale) * cx;
							dot_proj._32 = dot_scale * saved_proj._32 + (1.f - dot_scale) * cy;
						}
					}
				}
				Device.mProject = dot_proj;
				Device.mFullTransform.mul(dot_proj, Device.mView);
				Device.m_pRender->SetCacheXform(Device.mView, dot_proj);

				R_dsgraph::mapDSGraphItems<float, true> single_dot;
				single_dot.push_back(item);
				r_dsgraph_render_graph_sorted(single_dot, true);
			}
			Device.mProject = saved_proj;
			Device.mFullTransform = saved_ft;
			Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
			T->svp_laser_dot_frame = Device.dwFrame;
			T->u_setrt(T->Width, T->Height, savedRT0, savedRT1, savedRT2, savedZB);
		}
		else
		{
			if (T)
				T->svp_laser_dot_frame = u32(-1);
			RImplementation.rmNear();
			r_dsgraph_render_graph_sorted(hud_laser_dots, true);
		}
	}
	else if (T)
	{
		T->svp_laser_dot_frame = u32(-1);
	}
	RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_render_dlss_effects()
{
	PROF_EVENT("r_dsgraph_render_dlss_effects");
	r_dsgraph_render_graph_sorted(RGraph.mapDlssEffects, true);
	if (RGraph.mapDlssHudEffects.empty()) return;
	CHudInitializer initializer(true);
	RImplementation.rmNear();
	// Mirror anomaly/poltergeist electrical flicker cutouts onto 1x hipfire weapon lasers
	// without interfering with reflex reticles or third-party laser shader parameters.
	if (ps_r__svp_laser_flicker_enable && ps_r__svp_laser_flicker_live < 0.35f)
	{
		R_dsgraph::mapDSGraphItems<float, true> filtered;
		for (const auto& item : RGraph.mapDlssHudEffects)
		{
			bool is_dot = false;
			if (!classify_svp_laser_item(item, is_dot))
				filtered.push_back(item);
		}
		if (!filtered.empty())
			r_dsgraph_render_graph_sorted(filtered, true);
	}
	else
	{
		r_dsgraph_render_graph_sorted(RGraph.mapDlssHudEffects, true);
	}
	RImplementation.rmNormal();
}

// Reflex sight reticles without the scope lens flag stay in the scene with the HUD
// when effects are not held for after the upscaler. Keep copies for frame
// generation's mask, drawn after the upscaler. Held reticles are already gone from
// these lists and go into the mask with the laser beams.
void CDSGraphManager::r_dsgraph_extract_fg_reticles()
{
	RGraph.mapFgReticles.clear();
	for (const auto& item : RGraph.mapHUDSorted.Sorted)
	{
		for (const auto& pass : item.pSE->passes)
		{
			const char* name = pass->ps ? pass->ps->cName.c_str() : nullptr;
			if (!name || strncmp(name, "models_reflex_reticle", 21)) continue;
			RGraph.mapFgReticles.push_back(item);
			break;
		}
	}
}

void CDSGraphManager::r_dsgraph_render_fg_reticles()
{
	PROF_EVENT("r_dsgraph_render_fg_reticles");
	CHudInitializer initializer(true);
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapFgReticles, true);
	RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_render_fg_mask(bool reticles)
{
#ifdef XR_DX12_BRIDGE
	PROF_EVENT("r_dsgraph_render_fg_mask");
	// Only these: the effects lists may hold particles, and the scope list lenses.
	// The HUD effects list also holds the reflex reticles taken out of the scene.
	// Collect matching items BEFORE calling fg_mask_begin() so empty masks never clear 4K
	// rt_fg_mask or trigger the 4K 9-tap dlss_fg_laser_fill pass on non-laser/non-reflex frames.
	static R_dsgraph::mapDSGraphItems<float, true> items;
	const auto matches = [&](const char* name)
	{
		if (!strncmp(name, "models_reflex_reticle", 21)) return true;
		return !reticles && !strncmp(name, "models_laserbeam", 16);
	};
	const auto collect = [&](const auto& from)
	{
		items.clear_not_free();
		for (const auto& item : from)
		{
			for (const auto& pass : item.pSE->passes)
			{
				const char* name = pass->ps ? pass->ps->cName.c_str() : nullptr;
				if (!name || !matches(name)) continue;
				items.push_back(item);
				break;
			}
		}
		return !items.empty();
	};
	bool mask_started = false;
	if (!reticles && collect(RGraph.mapDlssEffects))
	{
		if (!RImplementation.Target->fg_mask_begin()) return;
		mask_started = true;
		r_dsgraph_render_graph_sorted(items, true);
	}
	if (!collect(reticles ? RGraph.mapScopeHUDSorted : RGraph.mapDlssHudEffects)) return;
	if (!mask_started && !RImplementation.Target->fg_mask_begin()) return;
	CHudInitializer initializer(true);
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(items, true);
	RImplementation.rmNormal();
#else
	(void)reticles;
#endif
}
#endif

void CDSGraphManager::r_dsgraph_render_sorted_hud()
{
	PROF_EVENT("r_dsgraph_render_sorted_hud", PROF_CAT(Rendering));
#if	RENDER==R_R4
	{
		// guard the seed CopyResource, it is a silent no-op + debug-layer spam when accum and generic0
		// formats mismatch (MSAA vs 1x, or HDR-off A8 vs A16F)
		auto* dst = (ID3DTexture2D*)RImplementation.Target->rt_Accumulator->pSurface;
		auto* src = (ID3DTexture2D*)RImplementation.Target->rt_Generic_0->pSurface;
		D3D_TEXTURE2D_DESC dd, sd;
		dst->GetDesc(&dd);
		src->GetDesc(&sd);
		// With an 8-bit scene the formats differ and the copy does nothing. Keep it so
		// when the scene is held in floating point for the upscaler.
		if (!RImplementation.Target->dlss_hdr_swapped
			&& dd.Format == sd.Format && dd.SampleDesc.Count == sd.SampleDesc.Count && dd.Width == sd.Width && dd.Height == sd.Height)
			HW.pContext->CopyResource(dst, src);
	}
#endif
	const bool clear_hud = svp_clear_shared_list(true);
	if (svp_reject_hud_window())
	{
		if (clear_hud)
			RGraph.mapHUDSorted.Sorted.clear();
		return;
	}
	const bool objective_hud = svp_objective_hud_window();
	const bool frozen_hud = svp_exact_hud_pose_window();
	CHudInitializer initializer(!objective_hud);
	SSvpHudPosePass pose(frozen_hud, true);
	if (objective_hud)
		RImplementation.rmNormal();
	else
		RImplementation.rmNear();
	// combine order, main clears last so hud-sorted overlays survive the scope pass
	s_svp_objective_suppress_wpnfx = objective_hud;
	s_svp_objective_hud_bucket = objective_hud ? "sorted" : nullptr;
#if RENDER == R_R4
	if (objective_hud && !RGraph.mapHUDSorted.Sorted.empty())
	{
		// Lasers are already rendered by r_dsgraph_render_svp_lasers() with SvpWeapon; skip them here
		// so non-Reference PiP without DLSS does not double-draw them with the world camera.
		R_dsgraph::mapDSGraphItems<float, true> non_laser_hud;
		non_laser_hud.reserve(RGraph.mapHUDSorted.Sorted.size());
		for (const auto& item : RGraph.mapHUDSorted.Sorted)
		{
			bool is_dot = false;
			if (!classify_svp_laser_item(item, is_dot))
				non_laser_hud.push_back(item);
		}
		svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(non_laser_hud, last); });
		if (clear_hud)
			RGraph.mapHUDSorted.Sorted.clear();
	}
	else
#endif
	r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Sorted, clear_hud);
	s_svp_objective_suppress_wpnfx = false;
	s_svp_objective_hud_bucket = nullptr;
	RImplementation.rmNormal();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_emissive(bool clear, bool renderHUD)
{
	PROF_EVENT("r_dsgraph_render_emissive", PROF_CAT(Rendering));
#if	RENDER!=R_R1
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Emissive, clear);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Emissive, clear);
	r_dsgraph_render_graph_sorted(RGraph.mapCustomFOVSorted.Emissive, clear);
	if (svp_reject_hud_window())
	{
		if (clear)
			RGraph.mapHUDSorted.Emissive.clear();
		return;
	}
	
	const bool objective_hud = svp_objective_hud_window();
	const bool frozen_hud = svp_exact_hud_pose_window();
	CHudInitializer initializer(!objective_hud);
	SSvpHudPosePass pose(frozen_hud, true);
	if (objective_hud)
		RImplementation.rmNormal();
	else
		RImplementation.rmNear();
	s_svp_objective_suppress_wpnfx = objective_hud;
	s_svp_objective_hud_bucket = objective_hud ? "emissive" : nullptr;
	if (objective_hud)
		svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Emissive, clear && last); });
	else
		r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Emissive, clear);
	
	if (renderHUD)
	{
		s_svp_objective_hud_bucket = objective_hud ? "sorted" : nullptr;
		if (objective_hud)
			svp_draw_split([&](bool) { r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Sorted, false); });
		else
			r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Sorted, false);
	}
	s_svp_objective_suppress_wpnfx = false;
	s_svp_objective_hud_bucket = nullptr;

	RImplementation.rmNormal();
#endif
}

void CDSGraphManager::r_dsgraph_render_water_ssr()
{
#ifdef USE_DX11
	PROF_EVENT("r_dsgraph_render_water_ssr", PROF_CAT(Rendering));
	std::sort(RGraph.mapWater.begin(), RGraph.mapWater.end());
	// docked once, the LPCSTR overload builds a shared_str per name per item
	static shared_str c_cam_pos = "cam_pos";
	static shared_str c_m_current = "m_current";
	static shared_str c_m_previous = "m_previous";
	const bool rt_reflections = probe_light::Reflecting(RImplementation.Target);
	for (auto& N : RGraph.mapWater)
	{
		dxRender_Visual* V = N.pVisual;
		VERIFY(V);

		ref_shader water = rt_reflections ? probe_light::WaterShader() : RImplementation.Target->s_ssfx_water_ssr;
		RCache.set_Shader(water);
		if (rt_reflections)
			probe_light::SetReflectionConstants();

		RCache.set_xform_world(*N.pMatrix);
		RImplementation.apply_object(N.pObject);
		RImplementation.apply_lmaterial();

		RCache.set_c(c_cam_pos, RImplementation.Target->Position_previous.x, RImplementation.Target->Position_previous.y, RImplementation.Target->Position_previous.z, 0.0f);

		// Previous matrix data
		RCache.set_c(c_m_current, RImplementation.Target->Matrix_current);
		RCache.set_c(c_m_previous, RImplementation.Target->Matrix_previous);

		V->Render(calcLOD(N.ssa, V->vis.sphere.R));
	}
#endif
}

void CDSGraphManager::r_dsgraph_render_water(bool clearGraph)
{
	PROF_EVENT("r_dsgraph_render_water_ssr", PROF_CAT(Rendering));
	if (RGraph.mapWater.empty())
		return;
    std::sort(RGraph.mapWater.begin(), RGraph.mapWater.end());
	// docked once, and the wind is frame constant so the whole setup is loop invariant
	static shared_str c_wind_setup = "wind_setup";
	const float WindDir = g_pGamePersistent->Environment().CurrentEnv->wind_direction;
	const float WindVel = g_pGamePersistent->Environment().CurrentEnv->wind_velocity;
    for (auto& N : RGraph.mapWater)
	{
		dxRender_Visual* V = N.pVisual;
		VERIFY(V);

#ifdef USE_DX11
		if (RImplementation.o.ssfx_water || RImplementation.o.ssfx_ice)
		{
			if (!RImplementation.o.ssfx_ice)
				RCache.set_Shader(RImplementation.Target->s_ssfx_water);
			else
				RCache.set_Shader(RImplementation.Target->s_ssfx_ice);
		}
#endif

		RCache.set_xform_world(*N.pMatrix);
		RImplementation.apply_object(N.pObject);
		RImplementation.apply_lmaterial();

		// Wind settings
		RCache.set_c(c_wind_setup, WindDir, WindVel, 0, 0);

		V->Render(calcLOD(N.ssa, V->vis.sphere.R));
	}
	// pip keep the shared captured water list for the next viewport, only the final (main) pass clears
	// it, the SVP combine runs first and must not consume mapWater or the main loses its periphery water
	if (clearGraph)
		RGraph.mapWater.clear();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_wmarks()
{
	PROF_EVENT("r_dsgraph_render_wmarks", PROF_CAT(Rendering));
#if	RENDER!=R_R1
	// gbuffer order, main drains wmarks first so the last pass (SVP when scoped) clears
	const bool clear_wmark = svp_clear_shared_list(false);
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Wmark, clear_wmark);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Wmark, clear_wmark);
	if (svp_reject_hud_window())
	{
		if (clear_wmark)
			RGraph.mapHUDSorted.Wmark.clear();
		return;
	}
	const bool objective_hud = svp_objective_hud_window();
	const bool frozen_hud = svp_exact_hud_pose_window();
	CHudInitializer initalizer(!objective_hud);
	SSvpHudPosePass pose(frozen_hud, true);
	if (objective_hud)
		RImplementation.rmNormal();
	else
		RImplementation.rmNear();
	s_svp_objective_suppress_wpnfx = objective_hud;
	s_svp_objective_hud_bucket = objective_hud ? "wmark" : nullptr;
	if (objective_hud)
		svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Wmark, clear_wmark && last); });
	else
		r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Wmark, clear_wmark);
	s_svp_objective_suppress_wpnfx = false;
	s_svp_objective_hud_bucket = nullptr;
	RImplementation.rmNormal();
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_distort()
{
	PROF_EVENT("r_dsgraph_render_distort", PROF_CAT(Rendering));
	// combine order, main clears distort last, else main loses distortion + the bDistort-gated screen filters
	const bool _clear = svp_clear_shared_list(true);
	// Rendering
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Distort, _clear);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Distort, _clear);
	r_dsgraph_render_graph_sorted(RGraph.mapCustomFOVSorted.Distort, _clear);
	// pip the muzzle heat billboard sits on the entrance pupil in the scope pass and warps the whole
	// image, world distortion above stays, the hud layer is skipped
	if (ps_r__svp_skip_hud_distort && Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp)
		return;
	if (svp_reject_hud_window())
	{
		if (_clear)
			RGraph.mapHUDSorted.Distort.clear();
		return;
	}
	const bool objective_hud = svp_objective_hud_window();
	const bool frozen_hud = svp_exact_hud_pose_window();
	CHudInitializer initalizer(!objective_hud);
	SSvpHudPosePass pose(frozen_hud, true);
	if (objective_hud)
		RImplementation.rmNormal();
	else
		RImplementation.rmNear();
	s_svp_objective_suppress_wpnfx = objective_hud;
	s_svp_objective_hud_bucket = objective_hud ? "distort" : nullptr;
	if (objective_hud)
		svp_draw_split([&](bool last) { r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Distort, _clear && last); });
	else
		r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Distort, _clear);
	s_svp_objective_suppress_wpnfx = false;
	s_svp_objective_hud_bucket = nullptr;
	RImplementation.rmNormal();
}

#include"LightTrack.h"
void CDSGraphManager::r_dsgraph_capture_static()
{
	PROF_EVENT("r_dsgraph_capture_static", PROF_CAT(Visibility))
	const bool dbg_enabled = PortalTraverseDbg_Enabled();
	PortalTraverseDebugStats* dbg = dbg_enabled ? &PortalTraverseDbg_Get() : nullptr;
	const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);

	if (i_start)
	{
		// Traverse sector/portal structure
		if (psDeviceFlags.test(rsDrawStatic))
		{
			if (dbg)
			{
				const u32 sector_nodes = u32(m_sector_frustums.size());
				dbg->static_sector_nodes += sector_nodes;
				if (opt_bucket)
					dbg->static_sector_nodes_opt += sector_nodes;
				else
					dbg->static_sector_nodes_noopt += sector_nodes;
			}

			// Determine visibility for static geometry hierrarhy
			for (auto& pair : m_sector_frustums)
			{
				xr_vector<CFrustum>& frustums = pair.val.first;
				if (frustums.empty())
					continue;

				if (frustums.size() == 1)
				{
					if (dbg)
					{
						++dbg->static_frustum_nodes;
						++dbg->static_add_root_calls;
						if (opt_bucket)
						{
							++dbg->static_frustum_nodes_opt;
							++dbg->static_add_root_calls_opt;
						}
						else
						{
							++dbg->static_frustum_nodes_noopt;
							++dbg->static_add_root_calls_noopt;
						}
					}
					add_Static((IRenderVisual*)pair.key->root(), frustums.front(), frustums.front().getMask());
					continue;
				}

				xr_vector<u32> masks;
				masks.reserve(frustums.size());
				for (CFrustum& frustum_node : frustums)
					masks.push_back(frustum_node.getMask());

				if (dbg)
				{
					dbg->static_frustum_nodes += u32(frustums.size());
					++dbg->static_add_root_calls;
					if (opt_bucket)
					{
						dbg->static_frustum_nodes_opt += u32(frustums.size());
						++dbg->static_add_root_calls_opt;
					}
					else
					{
						dbg->static_frustum_nodes_noopt += u32(frustums.size());
						++dbg->static_add_root_calls_noopt;
					}
				}

				add_Static_MultiFrustum((IRenderVisual*)pair.key->root(), frustums, masks);
			}
		}
	}
}

void CDSGraphManager::r_dsgraph_capture_lights()
{
	PROF_EVENT("r_dsgraph_capture_lights", PROF_CAT(Visibility))
	g_SpatialSpaceLights->q_frustum
	(
		lstLights,
		ISpatial_DB::O_ORDERED,
		STYPE_LIGHTSOURCE,
		i_frustum
	);

#if	RENDER==R_R1
	std::sort(lstLights.begin(), lstLights.end(), [](const ISpatialShared& _1, const ISpatialShared& _2) noexcept
	{
		if (!_1.get() || !_2.get()) return false;

		return	_1->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved) < _2->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved);
	});
#endif

	for (ISpatialShared spatial : lstLights)
	{
		if (0 == spatial) continue;
		if (R4FullDetailRejectSpatial(spatial.get(), i_mask[CDSGraphManager::fl_normal])) continue;
		spatial->spatial_updatesector();
		CSector* sector = (CSector*)spatial->spatial.sector;
		if (0 == sector) continue;

		if (!RImplementation.HOM.visible(spatial->spatial.sphere)) continue;

		if ((spatial->spatial.type & STYPE_LIGHTSOURCE))
		{
			// lightsource
			if (light* L = (light*)(spatial->dcast_Light()))
			{
#if	RENDER==R_R1
				RImplementation.L_DB->add_light(L);
#else
				if (L->get_LOD() > ps_r2_shadow_lod_min && L->has_light_visible_from_sectors(*this))
				{
					RImplementation.Lights.add_light(L);
				}
#endif
			}
		}
	}
}

// true for a renderable holding a bit on the mask layer or an item with one, particles draw no layer
static bool bus_layer_holder(ISpatial* spatial)
{
	if (spatial->spatial.type & STYPE_PARTICLE)
		return false;
	IRenderable* renderable = spatial->dcast_Renderable();
	return renderable && ((renderable->renderable.bus_mask & CDSGraphManager::bus_layer_bits) || ShaderBus::layer_root(renderable));
}

void CDSGraphManager::r_dsgraph_capture_dynamic(CObject* O)
{
	PROF_EVENT("r_dsgraph_capture_dynamic", PROF_CAT(Visibility))
	const bool dbg_enabled = PortalTraverseDbg_Enabled();
	PortalTraverseDebugStats* dbg = dbg_enabled ? &PortalTraverseDbg_Get() : nullptr;
	const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);

	if (i_start)
	{
		if (psDeviceFlags.test(rsDrawDynamic))
		{
			// Traverse object database
			g_SpatialSpace->q_frustum
			(
				lstRenderables,
				ISpatial_DB::O_ORDERED,
				i_doptions,
				i_frustum
			);
			if (dbg)
			{
				const u32 spatial_count = u32(lstRenderables.size());
				dbg->dynamic_spatials += spatial_count;
				if (opt_bucket)
					dbg->dynamic_spatials_opt += spatial_count;
				else
					dbg->dynamic_spatials_noopt += spatial_count;
			}
			set_Object();
#if	RENDER==R_R1
			if (i_mask[CDSGraphManager::fl_normal])//normal phase
			{
				std::sort(lstRenderables.begin(), lstRenderables.end(), [](const ISpatialShared& _1, const ISpatialShared& _2) noexcept
				{
					if (!_1.get() || !_2.get()) return false;

					return	_1->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved) < _2->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved);
				});

				if (ps_actor_shadow_flags.test(1))
					g_hud->Render_First(dcast_IPortalTraverser());

				r_dsgraph_capture_hud();
			}
#endif
			u32 uID_LTRACK = u32(-1);
			if (i_mask[CDSGraphManager::fl_normal])//normal phase
			{
				// update light-vis for current entity / actor
				if (CObject* O = g_pGameLevel->CurrentViewEntity())
				{
					if (!O->getDestroy())
					{
						if (CROS_impl* R = (CROS_impl*)O->ROS())
							R->update(O);
					}
				}

				RImplementation.uLastLTRACK++;
				if (!lstRenderables.empty())
				{
					uID_LTRACK = RImplementation.uLastLTRACK % lstRenderables.size();
#if	RENDER!=R_R1
					// update light-vis for selected entity
					// track lighting environment
					if (IRenderable* renderable = (IRenderable*)lstRenderables[uID_LTRACK]->dcast_Renderable())
					{
						if (CROS_impl* T = (CROS_impl*)renderable->renderable_ROS())
							T->update(renderable);
					}
#endif
				}

			}

			// Determine visibility for dynamic part of scene
			for (u32 o_it = 0; o_it < lstRenderables.size(); o_it++)
			{
				ISpatialShared spatial = lstRenderables[o_it];
				if (0 == spatial) continue;
				if (R4FullDetailRejectSpatial(spatial.get(), i_mask[CDSGraphManager::fl_normal])) continue;
				CSector* sector = (CSector*)spatial->spatial.sector;
				if (0 == sector) continue;

				// an object holding a layer bit, or holding an item with one, stays in the frame when occlusion hides it
				if (i_mask[CDSGraphManager::fl_normal] && !RImplementation.HOM.visible(spatial->spatial.sphere)
					&& !(CDSGraphManager::bus_layer_bits && bus_layer_holder(spatial.get())))
					continue;

#if	RENDER==R_R1
				if ((spatial->spatial.type & STYPE_GLOW))
				{
					if (CGlow* glow = spatial->dcast_CGlow())
					{
						// It may be an glow
						RImplementation.L_Glows->add(glow);
					}
					continue;
				}
#endif

//				if ((spatial->spatial.type & STYPE_LIGHTSOURCE))
//				{
//					// lightsource
//					if (light* L = (light*)(spatial->dcast_Light()))
//					{
//#if	RENDER==R_R1
//						RImplementation.L_DB->add_light(L);
//#else
//						if (L->get_LOD() > EPS_L && L->has_light_visible_from_sectors(PT))
//						{
//							RImplementation.Lights.add_light(L);
//						}
//#endif
//					}
//					continue;
//				}

				if(!(spatial->spatial.type & STYPE_RENDERABLE) && !(spatial->spatial.type & STYPE_PARTICLE) && !(spatial->spatial.type & STYPE_RENDERABLESHADOW))
					continue;
				sector_frustums_t::TNode* snode = nullptr;
				if (!is_sector_visible(sector, &snode))
					continue;
				if (!snode) // i_start is visible without a lookup, everything else came back with its node
					snode = m_sector_frustums.find(sector);

				for (CFrustum& frustum : snode->val.first)
				{
					if (dbg)
					{
						++dbg->dynamic_frustum_tests;
						if (opt_bucket)
							++dbg->dynamic_frustum_tests_opt;
						else
							++dbg->dynamic_frustum_tests_noopt;
					}

					if (frustum.testSphere_dirty(spatial->spatial.sphere.P, spatial->spatial.sphere.R))
					{
						if (dbg)
						{
							++dbg->dynamic_frustum_hits;
							if (opt_bucket)
								++dbg->dynamic_frustum_hits_opt;
							else
								++dbg->dynamic_frustum_hits_noopt;
						}

						// renderable
						IRenderable* renderable = spatial->dcast_Renderable();
						if (0 == renderable) break;

						if (O && O->dcast_Renderable() == renderable) break;

						// Rendering
#if	RENDER==R_R1
						if (i_mask[CDSGraphManager::fl_normal] && o_it == uID_LTRACK && renderable->renderable_ROS())
						{
							// track lighting environment
							if(CROS_impl* T = (CROS_impl*)renderable->renderable_ROS())
								T->update(renderable);
						}
#endif
						const bool bind = !(spatial->spatial.type & STYPE_PARTICLE) || renderable->renderable.bus_values || (renderable->renderable.bus_mask & bus_live_bits)
							|| (ShaderBus::tint_lane && ShaderBus::tint_lane->bound_forced);
						if (i_mask[CDSGraphManager::fl_normal] && bind)
							set_Object(renderable);

						renderable->renderable_Render(dcast_IPortalTraverser());
						if (dbg)
						{
							++dbg->dynamic_rendered;
							if (opt_bucket)
								++dbg->dynamic_rendered_opt;
							else
								++dbg->dynamic_rendered_noopt;
						}

						if (i_mask[CDSGraphManager::fl_normal] && bind)
							set_Object();
						break;
					}
				}
			}
#if defined(USE_DX10) || defined(USE_DX11)
			// tagged objects the frame drew nowhere join the forward mask draw, in the main capture
			if (i_mask[CDSGraphManager::fl_normal] && bus_hidden_bits)
				r_dsgraph_add_bus_hidden();
#endif
		}
	}
}

void CDSGraphManager::r_dsgraph_capture(bool lights, bool dynamic, CObject* O)
{
	PROF_EVENT("r_dsgraph_capture", PROF_CAT(Visibility))
	r_dsgraph_capture_static();

	if(lights)
		r_dsgraph_capture_lights();

	if (dynamic)
		r_dsgraph_capture_dynamic(O);
}

void CDSGraphManager::r_dsgraph_render_physical_glass(ScopeGlassPass pass)
{
#if RENDER == R_R4
    auto& glass = RGraph.mapPhysicalScopeGlass;
    if (glass.empty() || !RImplementation.Target->prepare_scope_physical_glass()) return;
    CHudInitializer initializer(true);
    // The G-buffer draw owns native motion history; the shading draws repeat its pose and depth.
    SSvpHudPosePass pose(true, pass == ScopeGlassPass::gbuffer);
    RImplementation.rmNear();
    s_physical_glass_replay = true;
    s_physical_glass_pass = pass;
    const auto before = RCache.stat.calls;
    const auto entries = glass.size();
    // Not cleared: the shading draws replay the list after the G-buffer draw; the main pass tail clears it.
    r_dsgraph_render_graph_sorted(glass, false);
    s_physical_glass_replay = false;
    s_physical_glass_pass = ScopeGlassPass::forward;
    RImplementation.rmNormal();
    extern int ps_r__svp_cop_diag;
    static u32 last = 0;
    if (ps_r__svp_cop_diag && Device.dwTimeGlobal - last > 500) {
        last = Device.dwTimeGlobal;
        Msg("[Physical glass] frame=%u entries=%u draws=%u pass=%d", Device.dwFrame, u32(entries),
            u32(RCache.stat.calls - before), int(pass));
    }
#endif
}

void CDSGraphManager::r_dsgraph_render_ui_3d()
{
    const Fmatrix saved_world = RCache.get_xform_world();
    const Fmatrix saved_view = RCache.get_xform_view();
    const Fmatrix saved_project = RCache.get_xform_project();
    const Fmatrix saved_full = Device.mFullTransform;
    Device.mFullTransform = Device.mFullTransform3DIcons;
    RCache.set_xform_view(Device.mView);
    RCache.set_xform_project(Device.mProject3DIcons);
    auto render_icons = [&](auto& graph, bool material_shader = false)
    {
        std::sort(graph.begin(), graph.end());
        for (auto& item : graph)
        {
            dxRender_Visual* visual = item.pVisual;
            VERIFY(visual && visual->shader._get());
            if (material_shader)
            {
                // DX11 sorted icons use main's selected mesh material and distance-based LOD.
                RCache.set_Element(item.pSE);
                RCache.set_xform_world(*item.pMatrix);
                RImplementation.apply_object(item.pObject);
                RImplementation.apply_lmaterial();
                visual->Render(calcLOD(item.sortKey, visual->vis.sphere.R));
                continue;
            }
            R_ASSERT(visual->skinning >= -1 && visual->skinning <= 4);
            RCache.set_Shader(RImplementation.Target->s_ui_icons[visual->skinning + 1]);
            RCache.set_Textures(visual->shader->E[0]->passes[0]->T);
            RCache.set_xform_world(*item.pMatrix);
#if RENDER == R_R4
            RImplementation.apply_object(nullptr);
            RImplementation.apply_lmaterial();
#endif
            visual->Render(0.f);
        }
        graph.clear();
    };
    render_icons(RGraph.mapUI3D);
#if RENDER != R_R1
    render_icons(RGraph.mapUI3DEmissive);
#endif
#if RENDER == R_R4
    render_icons(RGraph.mapUI3DSorted, true);
#else
    render_icons(RGraph.mapUI3DSorted);
#endif
    owned_transforms.clear();
    Device.mFullTransform = saved_full;
    RCache.set_xform_world(saved_world);
    RCache.set_xform_view(saved_view);
    RCache.set_xform_project(saved_project);
}

void CDSGraphManager::r_dsgraph_render_ui()
{
	// Capture may run on workers; UI drawing touches RCache and runs here on the render thread.
	for (IRenderable* object : renderable_ui)
		object->renderable_RenderUI();
	renderable_ui.clear();
}

template void CDSGraphManager::r_dsgraph_render_graph<false>(RenderQueueArray&, u32, bool, bool);
#if defined(USE_DX10) || defined(USE_DX11)
template void CDSGraphManager::r_dsgraph_render_graph<true>(RenderQueueArray&, u32, bool, bool);
#endif
