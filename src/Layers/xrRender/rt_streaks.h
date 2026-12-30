#pragma once
// Tracer rounds that give light (docs/rt_tracers/PLAN.md), r_rt_tracers 1. The bullets fill the list at the start of a frame, the renderer
// lights the picture with it, and the streaks drawn at the end of that frame are the same ones.
struct RtStreak
{
	Fvector tail, head; // the way of the last frame, or the end of it that still glows
	u32 color;
	float level; // 1 in flight; after the end of its way it fades to 0
	bool ended;
	// for drawing the round itself
	float speed;
	u16 parent;
	u8 colorID;
};
extern xr_vector<RtStreak> g_rt_streaks;
extern bool g_rt_streaks_on; // set by the renderer: they are on, and rays run
