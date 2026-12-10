#include "stdafx.h"
#pragma hdrstop

#include "cl_intersect.h"
#include "SoundRender_Core.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_TargetA.h"
#include "SoundRender_Source.h"
#include "SoundRender_CoreA.h"
#include "steam_audio.h" // EngineUpdateLock (steam_audio.cpp)
#include "../xrCore/perf_slow_event.h"

namespace
{
	constexpr u32 target_prime_count_budget = 64;
	constexpr u32 target_prime_minimum_progress = 2;
	constexpr u32 target_prime_time_budget_us = 3000;
}

CSoundRender_Emitter* CSoundRender_Core::i_play(ref_sound* S, BOOL _loop, float delay)
{
	PROF_EVENT("CSoundRender_Core::i_play", PROF_CAT(Audio));
	std::lock_guard<std::recursive_mutex> game(game_mutex); // scripts may play from the main thread during the update
	VERIFY(S->_p->feedback==0);
	CSoundRender_Emitter* E = xr_new<CSoundRender_Emitter>();
	S->_p->feedback = E;
	E->start(S, _loop, delay);
	s_emitters.push_back(E);
	return E;
}

// Game thread, once per frame (_SoundProcessor): the game half of every emitter, then the frame is published to the
// audio thread, which renders it while the game goes on; the next update first waits for that render, so render
// results reach the game one frame later, as they did when one update did both.
void CSoundRender_Core::update(const Fvector& P, const Fvector& D, const Fvector& N)
{
	PROF_EVENT("CSoundRender_Core::update", PROF_CAT(Audio));
	u32 it;

	if (0 == bReady) return;
	std::lock_guard<std::recursive_mutex> game(game_mutex);
	start_audio_thread();
	{
		PERF_SCOPE("sound_stage", "wait render");
		wait_render();
	}
	{
		std::lock_guard<std::recursive_mutex> render(render_mutex);
		const auto steam_audio_update = SteamAudio::EngineUpdateLock(); // its mixer decodes between renders (RefillStarved)
		for (it = 0; it < s_emitters.size(); it++)
			s_emitters[it]->take_render_results();
		// ended last update: that render stopped their targets. Out of the render list first, which a device switch
		// (restart_emitters) may walk before the next publish.
		const auto ended = [this](CSoundRender_Emitter* E)
		{ return std::find(s_emitters_ended.begin(), s_emitters_ended.end(), E) != s_emitters_ended.end(); };
		if (!s_emitters_ended.empty())
			r_emitters.erase(std::remove_if(r_emitters.begin(), r_emitters.end(), ended), r_emitters.end());
		for (it = 0; it < s_emitters_ended.size(); it++)
		{
			R_ASSERT(!s_emitters_ended[it]->target);
			xr_delete(s_emitters_ended[it]);
		}
		s_emitters_ended.clear();
	}

	InterlockedExchange(&bLocked, TRUE);
	float new_tm = Timer.GetElapsed_sec();
	fTimer_Delta = new_tm - fTimer_Value;
	//.	float dt					= float(Timer_Delta)/1000.f;
	float dt_sec = fTimer_Delta;
	fTimer_Value = new_tm;

	// Game half, in list order; the render list keeps the ended ones where they were, so a target freed by one is free
	// for the emitters after it, as before
	xr_vector<CSoundRender_Emitter*> published;
	{
		PERF_SCOPE("sound_stage", "emitters");
		published.reserve(s_emitters.size());
		for (it = 0; it < s_emitters.size(); it++)
		{
			CSoundRender_Emitter* pEmitter = s_emitters[it];
			pEmitter->update(dt_sec);
			published.push_back(pEmitter);
			if (!pEmitter->isPlaying())
			{
				s_emitters_ended.push_back(pEmitter);
				s_emitters.erase(s_emitters.begin() + it);
				it--;
			}
		}
	}

	// The listener moved before the events (update_listener ran before update_events)
	if (!g_listener_position.similar(P))
		g_listener_position.set(P);

	{
		std::lock_guard<std::recursive_mutex> render(render_mutex);
		const auto steam_audio_update = SteamAudio::EngineUpdateLock();
		for (CSoundRender_Emitter* E : published)
			E->publish();
		r_emitters.swap(published);
		r_P = P;
		r_D = D;
		r_N = N;
		r_dt = dt_sec;
		r_timer_value = fTimer_Value;
		r_timer_delta = fTimer_Delta;
	}
	{
		std::lock_guard<std::mutex> signal(render_signal_mutex);
		render_pending = true;
	}
	render_signal.notify_all();

	// Events
	{
		PERF_SCOPE("sound_stage", "events");
		update_events();
	}

	InterlockedExchange(&bLocked, FALSE);
}

void CSoundRender_Core::wait_render()
{
	std::unique_lock<std::mutex> signal(render_signal_mutex);
	render_signal.wait(signal, [this] { return !render_pending || render_quit; });
}

void CSoundRender_Core::start_audio_thread()
{
	if (audio_thread.joinable())
		return;
	render_quit = false;
	render_pending = false;
	audio_thread = std::thread(&CSoundRender_Core::audio_thread_main, this);
}

void CSoundRender_Core::stop_audio_thread()
{
	if (!audio_thread.joinable())
		return;
	{
		std::lock_guard<std::mutex> signal(render_signal_mutex);
		render_quit = true;
	}
	render_signal.notify_all();
	audio_thread.join();
	render_pending = false;
}

void CSoundRender_Core::audio_thread_main()
{
	thread_name("X-Ray Audio");
	std::unique_lock<std::mutex> signal(render_signal_mutex);
	for (;;)
	{
		render_signal.wait(signal, [this] { return render_pending || render_quit; });
		if (render_quit)
			break;
		signal.unlock();
		{
			std::lock_guard<std::recursive_mutex> render(render_mutex);
			render_update();
		}
		signal.lock();
		render_pending = false;
		render_signal.notify_all();
	}
}

// Audio thread: the render half of the published frame, in the old update's order.
void CSoundRender_Core::render_update()
{
	PROF_EVENT("CSoundRender_Core::render_update");
	u32 it;

	const auto steam_audio_update = SteamAudio::EngineUpdateLock(); // voices decode ahead between updates (steam_audio.cpp)

	if (InterlockedExchange(&bPendingDeviceListRefresh, FALSE)) // v0.7.7 keeps its LONG flags (NotificationClient)
	{
		refresh_devices();
	}
	if (InterlockedExchange(&bPendingDefaultDeviceSwitch, FALSE))
	{
		default_device_changed();
	}

	float dt_sec = r_dt;
	const Fvector& P = r_P;

	s_emitters_u ++;
	m_occlusion_queries = 0;
	m_occlusion_query_time_ticks = 0;
	m_occlusion_resume_stagger_active =
		InterlockedExchange(&m_occlusion_resume_stagger_pending, FALSE) != FALSE;
	// Render-target emitters are processed first. Count and CPU-time limits therefore
	// preserve the freshest occlusion for audible sounds while cached results let the
	// remaining simulated emitters retry over subsequent updates. Query cost varies
	// sharply when level/SOM pages are cold, so a count-only limit cannot bound the
	// sound worker's contribution to the frame barrier. Setting
	// snd_occlusion_update_ms to 0 keeps the legacy every-update behavior and
	// intentionally disables both limits.
	constexpr u32 occlusion_time_budget_us = 2000;
	const u32 target_count = static_cast<u32>(s_targets.size());
	m_occlusion_query_budget = _min(128u, _max(64u, (target_count + 1u) / 2u));
	m_occlusion_query_time_budget_ticks = CPU::qpc_freq
		? CPU::qpc_freq * occlusion_time_budget_us / 1000000u
		: 0;

	// Firstly update emitters, which are now being rendered
	//Msg	("! update: r-emitters");
	{
		PERF_SCOPE("sound_stage", "target emitters");
		for (it = 0; it < s_targets.size(); it++)
		{
			CSoundRender_Target* T = s_targets[it];
			CSoundRender_Emitter* E = T->get_emitter();
			if (E)
			{
				E->render(dt_sec);
				E->marker = s_emitters_u;
				E = T->get_emitter(); // update can stop itself
				if (E) T->priority = E->priority();
				else T->priority = -1;
			}
			else
			{
				T->priority = -1;
			}
		}
	}

	// Update emmitters
	//Msg	("! update: emitters");
	{
		PERF_SCOPE("sound_stage", "other emitters");
		for (it = 0; it < r_emitters.size(); it++)
		{
			CSoundRender_Emitter* pEmitter = r_emitters[it];
			if (pEmitter->marker != s_emitters_u)
			{
				pEmitter->render(dt_sec);
				pEmitter->marker = s_emitters_u;
			}
		}
	}

	PROF_TAG("sound emitters", r_emitters.size());

	// Get currently rendering emitters
	//Msg	("! update: targets");
	s_targets_defer.clear();
	{
		PERF_SCOPE("sound_stage", "fill and update");
		m_target_buffers_primed = 0;
		m_target_prime_time_ticks = 0;
		m_target_prime_time_budget_ticks = CPU::qpc_freq
			? CPU::qpc_freq * target_prime_time_budget_us / 1000000u
			: 0;

		// Every newly started target already owns a short playback block. Prime the
		// second/third safety blocks under a global budget instead of letting hundreds
		// of targets decode in one update. The rotating start index makes all targets
		// receive their second block before any fixed prefix can monopolize the budget.
		const u32 target_count_for_update = static_cast<u32>(s_targets.size());
		const u32 target_update_start = target_count_for_update
			? s_targets_pu % target_count_for_update
			: 0;
		u32 prime_cursor_advance = 1;
		for (u32 offset = 0; offset < target_count_for_update; ++offset)
		{
			const u32 target_index = (target_update_start + offset) % target_count_for_update;
			CSoundRender_Target* T = s_targets[target_index];
			if (T->get_emitter() && T->get_Rendering())
			{
				T->fill_parameters();
				const u32 primed_before = m_target_buffers_primed;
				T->update();
				if (m_target_buffers_primed != primed_before)
					prime_cursor_advance = offset + 1;
			}
		}
		if (target_count_for_update)
			s_targets_pu = (target_update_start + prime_cursor_advance) % target_count_for_update;

		// Preserve the stable target order for physical starts and parameter commits.
		for (it = 0; it < s_targets.size(); ++it)
		{
			CSoundRender_Target* T = s_targets[it];
			if (T->get_emitter() && !T->get_Rendering())
				s_targets_defer.push_back(T);
		}

		// Commit parameters from pending targets
		if (!s_targets_defer.empty())
		{
			//Msg	("! update: start render - commit");
			s_targets_defer.erase(std::unique(s_targets_defer.begin(), s_targets_defer.end()), s_targets_defer.end());
			for (it = 0; it < s_targets_defer.size(); it++)
				s_targets_defer[it]->fill_parameters();
		}
	}

	// update EFX
	if (m_is_supported)
	{
		if (bListenerMoved)
		{
			bListenerMoved = FALSE;
			e_target_ptr = get_environment(P);
			if (!e_target_ptr)
				e_target_ptr = &e_identity;
		}

		// demonized: Interpolate from e_current to 95% of e_target in close to exact time
		constexpr float percent = 0.95f;
		float alpha = 1.f;
		if (snd_efx_environment_change_time > EPS_S)
			alpha = 1.0f - std::exp(std::log(1.0f - percent) * dt_sec / snd_efx_environment_change_time);
		clamp(alpha, 0.f, 1.f);
		e_current.lerp(e_current, *e_target_ptr, alpha);

		set_listener(e_current);
		commit();
	}

	// update listener
	update_listener(P, r_D, r_N, dt_sec);
	r_delays_world_sounds = SteamAudio::DelaysWorldSounds();

	// Start rendering of pending targets
	if (!s_targets_defer.empty())
	{
		PERF_SCOPE("sound_stage", "deferred render");
		CSoundRender_CoreA* Core = (CSoundRender_CoreA*)this;
		//Msg	("! update: start render");
		for (it = 0; it < s_targets_defer.size(); it++)
		{
			CSoundRender_TargetA* Ptr = (CSoundRender_TargetA*)s_targets_defer[it];
			if (m_is_supported)
				Ptr->SetSlot(Core->slot);
			Ptr->render();
		}
	}
}

// Audio thread (render_update and the emitters it renders): occlusion and buffer priming budgets per render.
bool CSoundRender_Core::try_begin_occlusion_query()
{
	if (psSoundOcclusionUpdateMS <= 0)
		return true;

	const bool count_budget_exhausted = m_occlusion_queries >= m_occlusion_query_budget;
	const bool time_budget_exhausted = m_occlusion_queries != 0 &&
		m_occlusion_query_time_budget_ticks != 0 &&
		m_occlusion_query_time_ticks >= m_occlusion_query_time_budget_ticks;
	return !count_budget_exhausted && !time_budget_exhausted;
}

bool CSoundRender_Core::try_begin_target_prime()
{
	const bool count_budget_exhausted = m_target_buffers_primed >= target_prime_count_budget;
	const bool time_budget_exhausted =
		m_target_buffers_primed >= target_prime_minimum_progress &&
		m_target_prime_time_budget_ticks != 0 &&
		m_target_prime_time_ticks >= m_target_prime_time_budget_ticks;
	return !count_budget_exhausted && !time_budget_exhausted;
}

static u32 g_saved_event_count = 0;

void CSoundRender_Core::update_events()
{
	PROF_EVENT("CSoundRender_Core::update_events", PROF_CAT(Audio));
	g_saved_event_count = s_events.size();
	for (u32 it = 0; it < s_events.size(); it++)
	{
		event& E = s_events[it];
		Handler(E.first, E.second);
	}
	s_events.clear_not_free();
}

void CSoundRender_Core::statistic(CSound_stats* dest, CSound_stats_ext* ext)
{
	std::lock_guard<std::recursive_mutex> game(game_mutex);
	std::lock_guard<std::recursive_mutex> render(render_mutex);
	if (dest)
	{
		dest->_rendered = 0;
		for (u32 it = 0; it < s_targets.size(); it++)
		{
			CSoundRender_Target* T = s_targets[it];
			if (T->get_emitter() && T->get_Rendering()) dest->_rendered++;
		}
		dest->_simulated = s_emitters.size();
		dest->_cache_hits = cache._stat_hit;
		dest->_cache_misses = cache._stat_miss;
		dest->_events = g_saved_event_count;
		cache.stats_clear();
	}
	if (ext)
	{
		for (u32 it = 0; it < s_emitters.size(); it++)
		{
			CSoundRender_Emitter* _E = s_emitters[it];
			CSound_stats_ext::SItem _I;
			_I._3D = !_E->b2D;
			_I._rendered = !!_E->target;
			_I.params = _E->p_source;
			_I.volume = _E->smooth_volume;
			if (_E->owner_data)
			{
				_I.name = _E->game_source()->fname;
				_I.game_object = _E->owner_data->g_object;
				_I.game_type = _E->owner_data->g_type;
				_I.type = _E->owner_data->s_type;
			}
			else
			{
				_I.game_object = 0;
				_I.game_type = 0;
				_I.type = st_Effect;
			}
			ext->append(_I);
		}
	}
}

float CSoundRender_Core::get_occlusion_to(const Fvector& hear_pt, const Fvector& snd_pt, float dispersion)
{
	PROF_EVENT("CSoundRender_Core::get_occlusion_to", PROF_CAT(Audio));
	float occ_value = 1.f;

	if (0 != geom_SOM)
	{
		// Calculate RAY params
		Fvector pos, dir;
		pos.random_dir();
		pos.mul(dispersion);
		pos.add(snd_pt);
		dir.sub(pos, hear_pt);
		const float range = dir.magnitude();
		if (range <= EPS_S)
			return occ_value;
		dir.div(range);

#ifdef _EDITOR
		ETOOLS::ray_options		(CDB::OPT_CULL);
		ETOOLS::ray_query		(geom_SOM,hear_pt,dir,range);
		u32 r_cnt				= ETOOLS::r_count();
		CDB::RESULT*	_B 		= ETOOLS::r_begin();
#else
		geom_DB.ray_options(CDB::OPT_CULL);
		geom_DB.ray_query(geom_SOM, hear_pt, dir, range);
		u32 r_cnt = geom_DB.r_count();
		CDB::RESULT* _B = geom_DB.r_begin();
#endif
		if (0 != r_cnt)
		{
			for (u32 k = 0; k < r_cnt; k++)
			{
				CDB::RESULT* R = _B + k;
				float triangle_occlusion = 1.f;
				CopyMemory(&triangle_occlusion, &R->dummy, sizeof(triangle_occlusion));
				occ_value *= triangle_occlusion;
			}
		}
	}
	return occ_value;
}

float CSoundRender_Core::get_occlusion(Fvector& P, float R, Fvector* occ)
{
	PROF_EVENT("CSoundRender_Core::get_occlusion", PROF_CAT(Audio));
	++m_occlusion_queries;
	float occ_value = 1.f;

	// Calculate RAY params
	Fvector base = render_listener_position();
	Fvector pos, dir;
	float range;
	pos.random_dir(render_random);
	pos.mul(R);
	pos.add(P);
	dir.sub(pos, base);
	range = dir.magnitude();
	if (range <= EPS_S)
		return occ_value;
	dir.div(range);

	if (0 != geom_MODEL)
	{
		bool bNeedFullTest = true;
		// 1. Check cached polygon
		float _u, _v, _range;
		if (CDB::TestRayTri(base, dir, occ, _u, _v, _range, true))
			if (_range > 0 && _range < range)
			{
				occ_value = psSoundOcclusionScale;
				bNeedFullTest = false;
			}
		// 2. Polygon doesn't picked up - real database query
		if (bNeedFullTest)
		{
#ifdef _EDITOR
			ETOOLS::ray_options		(CDB::OPT_ONLYNEAREST);
			ETOOLS::ray_query		(geom_MODEL,base,dir,range);
			if (0!=ETOOLS::r_count()){ 
				// cache polygon
				const CDB::RESULT*	R = ETOOLS::r_begin			();
#else
			geom_DB_render.ray_options(CDB::OPT_ONLYNEAREST);
			geom_DB_render.ray_query(geom_MODEL, base, dir, range);
			if (0 != geom_DB_render.r_count())
			{
				// cache polygon
				const CDB::RESULT* R = geom_DB_render.r_begin();
#endif
				const CDB::TRI& T = geom_MODEL->get_tris()[R->id];
				const Fvector* V = geom_MODEL->get_verts();
				occ[0].set(V[T.verts[0]]);
				occ[1].set(V[T.verts[1]]);
				occ[2].set(V[T.verts[2]]);
				occ_value = psSoundOcclusionScale;
			}
		}
	}
	if (0 != geom_SOM)
	{
#ifdef _EDITOR
		ETOOLS::ray_options		(CDB::OPT_CULL);
		ETOOLS::ray_query		(geom_SOM,base,dir,range);
		u32 r_cnt				= ETOOLS::r_count();
        CDB::RESULT*	_B 		= ETOOLS::r_begin();
#else
		geom_DB_render.ray_options(CDB::OPT_CULL);
		geom_DB_render.ray_query(geom_SOM, base, dir, range);
		u32 r_cnt = geom_DB_render.r_count();
		CDB::RESULT* _B = geom_DB_render.r_begin();
#endif
		if (0 != r_cnt)
		{
			for (u32 k = 0; k < r_cnt; k++)
			{
				CDB::RESULT* R = _B + k;
				float triangle_occlusion = 1.f;
				CopyMemory(&triangle_occlusion, &R->dummy, sizeof(triangle_occlusion));
				occ_value *= triangle_occlusion;
			}
		}
	}
	return occ_value;
}
