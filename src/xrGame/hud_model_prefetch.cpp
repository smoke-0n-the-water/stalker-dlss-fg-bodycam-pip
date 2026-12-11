#include "pch_script.h"
#include "hud_model_prefetch.h"
#include "../xrCore/perf_slow_event.h"
#include <condition_variable>
#include <mutex>

namespace
{
xr_task_group s_tasks;
// models a worker is loading now, by lower-case name
std::mutex s_pending_lock;
std::condition_variable s_pending_done;
xr_vector<xr_string> s_pending;

xr_string pending_key(LPCSTR visual)
{
	xr_string key = visual;
	for (char& c : key)
		c = char(tolower(u8(c)));
	return key;
}
}

LPCSTR hud_model_of(const shared_str& item_section)
{
	if (!item_section.size() || !pSettings->line_exist(item_section, "hud"))
		return nullptr;
	LPCSTR hud = pSettings->r_string(item_section, "hud");
	return pSettings->section_exist(hud) && pSettings->line_exist(hud, "item_visual") ? pSettings->r_string(hud, "item_visual") : nullptr;
}

void hud_model_load(LPCSTR visual)
{
	PERF_SCOPE("hud_model_prefetch", visual);
	const bool hud = ::Render->hud_loading;
	::Render->hud_loading = true; // attachable_hud_item::load creates HUD models with HUD shaders
	::Render->models_PrefetchOne(visual, false);
	::Render->hud_loading = hud;
}

void hud_model_prefetch_async(const shared_str& item_section)
{
	LPCSTR visual = hud_model_of(item_section);
	if (!visual)
		return;
	xr_string key = pending_key(visual);
	{
		std::lock_guard<std::mutex> guard(s_pending_lock);
		if (std::find(s_pending.begin(), s_pending.end(), key) != s_pending.end())
			return;
		s_pending.push_back(key);
	}
	s_tasks.run([key] {
		hud_model_load(key.c_str());
		{
			std::lock_guard<std::mutex> guard(s_pending_lock);
			s_pending.erase(std::find(s_pending.begin(), s_pending.end(), key));
		}
		s_pending_done.notify_all();
	});
}

void hud_model_prefetch_wait_for(LPCSTR visual)
{
	if (!visual || !visual[0])
		return;
	const xr_string key = pending_key(visual);
	std::unique_lock<std::mutex> guard(s_pending_lock);
	s_pending_done.wait(guard, [&] { return std::find(s_pending.begin(), s_pending.end(), key) == s_pending.end(); });
}

void hud_model_prefetch_wait()
{
	s_tasks.wait();
}
