#include "stdafx.h"
#include "RenderDimensions.h"
#ifdef USE_DX11
#include "../../xrEngine/peak_volumetric_debug.h"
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
};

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
		if (ps_r__light_shadow_budget > 0 && LP.v_shadowed.size() > u32(ps_r__light_shadow_budget))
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
				for (SmapLight& g : group)
				{
					light* L = g.L;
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
				}

				Target->phase_smap_spot_clear();

				for (SmapLight& g : group)
				{
					light* L = g.L;
#if defined(USE_DX10) || defined(USE_DX11)
					PIX_EVENT(RENDER_SHADOWS);
#endif
					if (g.deferred || g.forward)
					{
						L_spot_s.push_back(L);
						++g_spike.smaps;
						Target->phase_smap_spot(L);
						RCache.set_xform_world(Fidentity);
						RCache.set_xform_view(L->X.S.view);
						RCache.set_xform_project(L->X.S.project);
						L->GMLight.r_dsgraph_render_static(0, false);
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
							!svp_skips_volumetric)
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

	for (light* L : s_shadow_capped)
		L->flags.bShadow = TRUE;
	s_shadow_capped.clear();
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
		LIGEN.set_range(x);

		Target->accum_reflected(&LIGEN);
	}
}
