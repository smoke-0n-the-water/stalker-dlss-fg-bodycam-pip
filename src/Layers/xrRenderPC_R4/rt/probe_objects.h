#pragma once

#ifdef XR_RT
#include <unordered_map>
#include <vector>
#include "probe_tracer.h"

class light;
class IKinematics;

// What Probe Light takes from the running level besides the static scene: the lamps around the camera and the doors.
// Independent of where the camera looks. Lamps: at most ProbeTracer::kMaxLamps; a light counts once it has stayed in one place for half
// a second, so muzzle flashes and sparks do not. Doors: the collision box of each door leaf.
class ProbeObjects
{
public:
	// Once per frame, on the render thread. Fills the lamps and doors of out, valid until the next call.
	void Update(ProbeTracer::Light& out);
	// The player's own flashlight when it is on (the brightest, if there are more), else null. Valid for this frame.
	const light* Flashlight();
	// Whether this light is one of the lamps of the last Update
	bool Uses(const light* L) const
	{
		const auto i = m_known.find(L);
		return i != m_known.end() && i->second.chosen;
	}

private:
	struct Known
	{
		Fvector position, direction;
		float since, seen; // seconds: in this place, last found lit
		float switched; // last went on or off
		bool counts, chosen;
	};
	struct Leaf
	{
		const IKinematics* model;
		u16 bone;
		float distance;
		ProbeTracer::Door door;
	};
	void Lamps(const Fvector& camera, float now);
	void Doors(const Fvector& camera, float now);

	std::unordered_map<const light*, Known> m_known;
	std::vector<ProbeTracer::Lamp> m_lamps;
	std::vector<Leaf> m_leaves; // by model and bone
	std::vector<ProbeTracer::Door> m_doors;
	xr_vector<ISpatialShared> m_found;
	float m_changed = -100.f; // when a lamp or a door near the camera last changed
	u32 m_tick = 0;
	float m_ms = 0.f, m_worstMs = 0.f; // CPU time since the last log line, r_rt_debug
	u32 m_frames = 0;
};

// The lamps and fires whose shadows the rays make this frame (docs/rt_lamps/STEP2.md): of those that light the picture, the few that light the
// most of it. Only lamps that stand still; one that was carried or swung has to rest for a while first, so people's flashlights stay
// out. A lamp that joins or leaves while it is in the picture goes over from its shadow map to the rays, or back, in a fraction of a second.
class ProbeShadowLamps
{
public:
	static const u32 kMost = 3;
	struct Slot
	{
		const light* L = nullptr; // valid in the frame of the last Update, later only compared
		float share = 0.f; // of the rays in its shadow, the map has the rest; 1 = nobody needs the map
		bool leaving = false;
	};
	// Once per frame, on the render thread, when the frame's lights are known. open: lamps without a shadow map count too.
	// ready: whether there is a shader for this lamp.
	void Update(bool open, bool (*ready)(const light*));
	void Clear();
	const Slot* Slots() const { return m_slots; }

private:
	struct Known
	{
		Fvector position, direction;
		float since; // in this place
		float seen;
		float level; // how much it lights the picture, falls slowly: a fire flickers
		u32 frame; // last seen in
		bool carried; // it has moved
	};
	std::unordered_map<const light*, Known> m_known;
	Slot m_slots[kMost];
	u32 m_frame = 0;
};
#endif
