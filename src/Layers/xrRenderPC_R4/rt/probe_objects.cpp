#include "stdafx.h"
#include "probe_objects.h"

#ifdef XR_RT

#include <algorithm>
#include "probe_scene.h"
#include "../../xrRender/light.h"
#include "../../xrRender/SkeletonCustom.h"
#include "../../../xrEngine/IRenderable.h"

extern ECORE_API int ps_r_rt_debug;

namespace
{
constexpr float kLampReach = 85.f; // the probes end about 81 m from the camera
constexpr float kDoorReach = 40.f;
constexpr float kSettle = 0.5f; // seconds a light has to stay in place before it counts
constexpr float kForget = 2.f; // a lamp that was off for less (a flicker) counts again at once
constexpr float kQuick = 1.f; // how long the probes let go of old light faster after a change
constexpr float kNear = 25.f; // changes farther away do not hurry them

float Linear(float c) { return c <= 0.04045f ? _max(c, 0.f) / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

Fmatrix BoxTransform(const Fobb& b)
{
	Fmatrix box;
	box.identity();
	box.i.mul(b.m_rotate.i, b.m_halfsize.x);
	box.j.mul(b.m_rotate.j, b.m_halfsize.y);
	box.k.mul(b.m_rotate.k, b.m_halfsize.z);
	box.c.set(b.m_translate);
	return box;
}

float MiddleSide(const Fvector& half)
{
	return _max(_min(half.x, half.y), _min(_max(half.x, half.y), half.z));
}

// A leaf made of planks has a box for each: the box around them all, in the space of the door bone. Parts that broke
// off are left out. false = small, or with gaps (barred gates).
bool PlankBox(CKinematics& model, u16 door, Fmatrix& out)
{
	Fbox all;
	all.invalidate();
	Fvector parts[64];
	u32 count = 0;
	for (u16 i = 0; i < model.LL_BoneCount() && count < 64; ++i)
	{
		const SBoneShape& shape = model.LL_GetData(i).shape;
		if (shape.type != SBoneShape::stBox || !model.LL_GetBoneVisible(i)) continue;
		Fmatrix m = BoxTransform(shape.box);
		u16 bone = i;
		for (u32 depth = 0; bone != door && bone != BI_NONE && depth < 64; ++depth)
		{
			CBoneData& data = model.LL_GetData(bone);
			m.mulA_43(data.bind_transform);
			bone = data.GetParentID();
		}
		if (bone != door) continue;
		Fvector& e = parts[count++];
		e.set(_abs(m.i.x) + _abs(m.j.x) + _abs(m.k.x), _abs(m.i.y) + _abs(m.j.y) + _abs(m.k.y), _abs(m.i.z) + _abs(m.j.z) + _abs(m.k.z));
		all.modify(Fvector().sub(m.c, e));
		all.modify(Fvector().add(m.c, e));
	}
	if (count < 2) return false;
	Fvector half, centre;
	all.getradius(half);
	all.getcenter(centre);
	if (MiddleSide(half) < 0.4f) return false;
	const int thin = half.x <= half.y && half.x <= half.z ? 0 : half.y <= half.z ? 1 : 2;
	const int u = (thin + 1) % 3, v = (thin + 2) % 3;
	float covered = 0.f;
	for (u32 i = 0; i < count; ++i) covered += parts[i][u] * parts[i][v];
	if (covered < half[u] * half[v] * 0.8f) return false;
	out.scale(half);
	out.c.set(centre);
	return true;
}

// The leaf's box as a transform of the box from -1 to 1. false = not a leaf worth tracing (cupboards, bars).
bool LeafBox(const Fmatrix& object, CKinematics& model, u16 bone, ProbeTracer::Door& out)
{
	const SBoneShape& shape = model.LL_GetData(bone).shape;
	if (shape.type != SBoneShape::stBox || !model.LL_GetBoneVisible(bone)) return false;
	Fmatrix box = BoxTransform(shape.box), world;
	if (MiddleSide(shape.box.m_halfsize) < 0.3f && !PlankBox(model, bone, box)) return false;
	world.mul_43(object, model.LL_GetTransform(bone));
	world.mulB_43(box);
	if (!_valid(world) || _abs(world.i.magnitude() - box.i.magnitude()) > 0.05f) return false;
	const Fvector* axes[4] = {&world.i, &world.j, &world.k, &world.c};
	for (int c = 0; c < 4; ++c)
	{
		out.transform[0][c] = axes[c]->x;
		out.transform[1][c] = axes[c]->y;
		out.transform[2][c] = axes[c]->z;
	}
	return true;
}

bool Moved(const ProbeTracer::Door& a, const ProbeTracer::Door& b)
{
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 4; ++c)
			if (_abs(a.transform[r][c] - b.transform[r][c]) > 0.01f) return true;
	return false;
}
} // namespace

void ProbeObjects::Lamps(const Fvector& camera, float now)
{
	g_SpatialSpaceLights->q_sphere(m_found, 0, STYPE_LIGHTSOURCE, camera, kLampReach);
	struct Candidate
	{
		Known* known;
		float score;
		ProbeTracer::Lamp lamp;
	};
	std::vector<Candidate> list;
	for (const ISpatialShared& spatial : m_found)
	{
		const light* L = static_cast<const light*>(spatial->dcast_Light());
		if (!L || !L->flags.bActive || L->flags.bHudMode || L->sss_is_playerlight) continue;
		if (L->flags.type != IRender_Light::POINT && L->flags.type != IRender_Light::SPOT) continue;
		if (L->flags.bStatic && !ps_r2_ls_flags.test(R2FLAG_R1LIGHTS)) continue; // the renderer does not draw these
		const bool spot = L->flags.type == IRender_Light::SPOT;
		Candidate c;
		c.lamp.position = L->position;
		c.lamp.direction = L->direction;
		c.lamp.color.set(Linear(L->color.r), Linear(L->color.g), Linear(L->color.b));
		c.lamp.brightness = c.lamp.color.x * 0.2126f + c.lamp.color.y * 0.7152f + c.lamp.color.z * 0.0722f;
		const float range = L->range * 0.95f; // as in accum_point and accum_spot
		c.lamp.invRangeSq = 1.f / _max(range * range, 0.01f);
		c.lamp.cosHalfCone = spot ? _cos(L->cone * 0.5f) : -2.f;
		if (!_valid(c.lamp.position) || !_valid(c.lamp.direction) || !_valid(c.lamp.color) || !_valid(range)) continue;

		const auto at = m_known.try_emplace(L, Known{L->position, L->direction, now, now, -100.f, false, false});
		Known& k = at.first->second;
		if (k.position.distance_to(L->position) > 0.3f || (spot && k.direction.dotproduct(L->direction) < 0.97f))
		{
			k.position = L->position;
			k.direction = L->direction;
			k.since = now;
			k.counts = false;
		}
		const bool wasOff = now - k.seen > 0.25f;
		if (wasOff && !k.counts) k.since = now;
		k.seen = now;
		if (c.lamp.brightness < 0.002f || range < 0.5f) continue; // for now: a pulsing lamp is dark at times
		const bool starts = !k.counts && now - k.since >= kSettle;
		if (starts) k.counts = true;
		if (!k.counts) continue;
		const float distance = camera.distance_to(L->position);
		if (starts || wasOff)
		{
			if (distance < kNear && now - k.switched > 5.f) m_changed = now; // but not with every blink
			k.switched = now;
		}
		const float outside = _max(distance - range, 1.f);
		c.score = c.lamp.brightness * range * range / (outside * outside) * (k.chosen ? 1.3f : 1.f);
		c.known = &k;
		list.push_back(c);
	}
	m_found.clear();

	for (auto i = m_known.begin(); i != m_known.end();)
	{
		Known& k = i->second;
		if (k.counts && k.chosen && k.seen < now) // just went out
		{
			if (camera.distance_to(k.position) < kNear && now - k.switched > 5.f) m_changed = now;
			k.switched = now;
		}
		k.chosen = false;
		i = now - k.seen > kForget ? m_known.erase(i) : std::next(i);
	}

	// Most lamps come with a second, weaker light in the same place that only imitates the bounced light traced here.
	const auto imitation = [&](const Candidate& c) {
		if (c.lamp.cosHalfCone > -1.f) return false;
		for (const Candidate& o : list)
			if (o.lamp.brightness > c.lamp.brightness * 1.05f && o.lamp.position.distance_to(c.lamp.position) < 1.f) return true;
		return false;
	};
	std::vector<const Candidate*> pick;
	for (const Candidate& c : list)
		if (!imitation(c)) pick.push_back(&c);
	const size_t count = _min(pick.size(), size_t(ProbeTracer::kMaxLamps));
	std::partial_sort(pick.begin(), pick.begin() + count, pick.end(), [](const Candidate* a, const Candidate* b) { return a->score > b->score; });
	m_lamps.clear();
	for (size_t i = 0; i < count; ++i)
	{
		pick[i]->known->chosen = true;
		m_lamps.push_back(pick[i]->lamp);
	}
}

const light* ProbeObjects::Flashlight()
{
	g_SpatialSpaceLights->q_sphere(m_found, 0, STYPE_LIGHTSOURCE, Device.vCameraPosition, 5.f);
	const light* best = nullptr;
	for (const ISpatialShared& spatial : m_found)
	{
		const light* L = static_cast<const light*>(spatial->dcast_Light());
		if (!L || !L->flags.bActive || !L->sss_is_playerlight || L->flags.type != IRender_Light::SPOT) continue;
		if (L->position.distance_to(Device.vCameraPosition) > 5.f) continue; // once the player's, now carried by someone else
		if (L->range < 0.5f || L->cone < 0.05f || L->color.intensity() < 0.01f) continue;
		if (!best || L->color.intensity() > best->color.intensity()) best = L;
	}
	m_found.clear();
	return best;
}

void ProbeObjects::Doors(const Fvector& camera, float now)
{
	g_SpatialSpace->q_sphere(m_found, 0, STYPE_RENDERABLE, camera, kDoorReach);
	std::vector<Leaf> leaves;
	for (const ISpatialShared& spatial : m_found)
	{
		if (spatial->spatial.type & STYPE_PARTICLE) continue;
		IRenderable* object = spatial->dcast_Renderable();
		IRenderVisual* visual = object ? object->renderable.visual : nullptr;
		IKinematics* model = visual ? visual->dcast_PKinematics() : nullptr;
		if (!model) continue;
		CKinematics& skeleton = *static_cast<CKinematics*>(model);
		bool seeThrough = false, checked = false;
		for (const LPCSTR name : {"door", "door_left", "door_right"})
		{
			const u16 bone = skeleton.LL_BoneID(name);
			if (bone == BI_NONE) continue;
			if (!checked)
				for (IRenderVisual* child : skeleton.children)
					seeThrough |= ProbeSurfaceHasHoles(static_cast<dxRender_Visual*>(child)->shader._get());
			checked = true;
			Leaf leaf{model, bone};
			if (seeThrough || !LeafBox(object->renderable.xform, skeleton, bone, leaf.door)) continue;
			const auto& t = leaf.door.transform;
			leaf.distance = camera.distance_to(Fvector().set(t[0][3], t[1][3], t[2][3]));
			leaves.push_back(leaf);
		}
	}
	m_found.clear();
	if (leaves.size() > ProbeTracer::kMaxDoors)
	{
		std::nth_element(leaves.begin(), leaves.begin() + ProbeTracer::kMaxDoors, leaves.end(), [](const Leaf& a, const Leaf& b) { return a.distance < b.distance; });
		leaves.resize(ProbeTracer::kMaxDoors);
	}
	const auto order = [](const Leaf& a, const Leaf& b) { return a.model != b.model ? a.model < b.model : a.bone < b.bone; };
	std::sort(leaves.begin(), leaves.end(), order);
	m_doors.clear();
	for (Leaf& leaf : leaves)
	{
		const auto old = std::lower_bound(m_leaves.begin(), m_leaves.end(), leaf, order);
		if (old != m_leaves.end() && old->model == leaf.model && old->bone == leaf.bone)
		{
			if (!Moved(old->door, leaf.door))
				leaf.door = old->door; // a door at rest must not cost a rebuild
			else if (leaf.distance < kNear)
				m_changed = now;
		}
		else if (ps_r_rt_debug)
		{
			const auto& t = leaf.door.transform;
			const auto side = [&](int c) { return 2.f * _sqrt(_sqr(t[0][c]) + _sqr(t[1][c]) + _sqr(t[2][c])); };
			Msg("* [RT] door at %.1f %.1f %.1f, %.2f x %.2f x %.2f m, %.0f m away", t[0][3], t[1][3], t[2][3], side(0), side(1), side(2), leaf.distance);
		}
		m_doors.push_back(leaf.door);
	}
	m_leaves.swap(leaves);
}

void ProbeShadowLamps::Clear()
{
	for (Slot& s : m_slots) s = {};
}

void ProbeShadowLamps::Update(bool open, bool (*ready)(const light*))
{
	constexpr float kFade = 0.3f; // seconds from map to rays
	constexpr float kStill = 1.f, kStillCarried = 30.f; // seconds it has to rest, the second when it was seen moving
	constexpr float kSmallest = 0.04f; // of its distance: the range of a lamp that is worth it
	const float now = Device.fTimeGlobal, dt = _max(Device.fTimeDelta, 0.f);
	const Fvector& camera = Device.vCameraPosition;
	struct Candidate
	{
		const light* L;
		float score;
		bool fresh; // the last picture was without it
	};
	static std::vector<Candidate> list;
	list.clear();
	++m_frame;
	const auto add = [&](const light* part) {
		if (!part->vis.visible) return; // of the last time it was asked
		const light* L = part->m_parent ? part->m_parent : part;
		if (L->flags.bHudMode || L->sss_is_playerlight || (L->flags.type != IRender_Light::POINT && L->flags.type != IRender_Light::SPOT)) return;
		const auto at = m_known.try_emplace(L, Known{L->position, L->direction, now, now, 0.f, 0, false});
		Known& k = at.first->second;
		if (k.frame == m_frame) return; // another of its six parts
		const bool fresh = k.frame + 1 != m_frame;
		k.frame = m_frame;
		k.seen = now;
		if (k.position.distance_to(L->position) > 0.02f || (L->flags.type == IRender_Light::SPOT && k.direction.dotproduct(L->direction) < 0.99999f))
		{
			k.position = L->position;
			k.direction = L->direction;
			k.since = now;
			k.carried = true;
		}
		const float light = _max(Linear(L->color.r) * 0.2126f + Linear(L->color.g) * 0.7152f + Linear(L->color.b) * 0.0722f, 0.f);
		k.level = _max(light, k.level * _max(1.f - dt, 0.f));
		if (now - k.since < (k.carried ? kStillCarried : kStill) || L->range < 0.5f || !(k.level > 0.002f)) return;
		const float distance = camera.distance_to(L->position);
		if (L->range < distance * kSmallest) return;
		const float outside = _max(distance - L->range, 1.f);
		list.push_back({L, k.level * L->range * L->range / (outside * outside), fresh});
	};
	for (const light_Package* p : {&RImplementation.LP_normal, &RImplementation.LP_pending})
	{
		for (const light* L : p->v_shadowed) add(L);
		if (!open) continue;
		const auto alone = [&](const light* L) { // not the weaker second light of a lamp, which only imitates bounced light
			for (const light_Package* q : {&RImplementation.LP_normal, &RImplementation.LP_pending})
				for (const auto* all : {&q->v_shadowed, &q->v_spot, &q->v_point})
					for (const light* o : *all)
						if (o->m_parent != L && o != L && o->range > L->range * 0.99f && o->color.intensity() > L->color.intensity() * 1.05f && o->position.distance_to(L->position) < 1.f) return false;
			return true;
		};
		for (const light* L : p->v_point) if (alone(L)) add(L);
		for (const light* L : p->v_spot) add(L);
	}
	if (m_frame % 512 == 0)
		for (auto i = m_known.begin(); i != m_known.end();) i = now - i->second.seen > 60.f ? m_known.erase(i) : std::next(i);

	const auto used = [&](const light* L) -> Slot* {
		for (Slot& s : m_slots)
			if (s.L == L) return &s;
		return nullptr;
	};
	for (Candidate& c : list)
	{
		const Slot* s = used(c.L);
		if (s && !s->leaving) c.score *= 1.3f;
	}
	std::sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });

	const size_t want = _min(list.size(), size_t(kMost));
	for (Slot& s : m_slots)
	{
		if (!s.L) continue;
		const auto at = std::find_if(list.begin(), list.end(), [&](const Candidate& c) { return c.L == s.L; });
		// Out of the picture, or it was: there is nothing to hide. Or a script gave it another texture, whose shader has to be made first.
		if (at == list.end() || at->fresh || !ready(s.L))
		{
			s = {};
			continue;
		}
		s.leaving = size_t(at - list.begin()) >= want;
		s.share = clampr(s.share + (s.leaving ? -dt : dt) / kFade, 0.f, 1.f);
		if (s.leaving && s.share <= 0.f) s = {};
	}
	for (size_t i = 0; i < want; ++i)
	{
		if (used(list[i].L) || !ready(list[i].L)) continue;
		Slot* s = used(nullptr);
		if (!s) break; // one is still leaving
		s->L = list[i].L;
		s->share = list[i].fresh ? 1.f : 0.f;
	}
}

void ProbeObjects::Update(ProbeTracer::Light& out)
{
	const Fvector& camera = Device.vCameraPosition;
	const float now = Device.fTimeGlobal;
	CTimer timer;
	timer.Start();
	if (m_tick % 3 == 0) Lamps(camera, now);
	if (m_tick % 6 == 1) Doors(camera, now);
	++m_tick;
	const float ms = timer.GetElapsed_sec() * 1000.f;
	m_ms += ms;
	m_worstMs = _max(m_worstMs, ms);
	if (++m_frames == 500)
	{
		if (ps_r_rt_debug)
			Msg("* [RT] lamps and doors: CPU %.3f ms average, %.3f ms worst per frame; %u of %u lights used, %u doors", m_ms / m_frames, m_worstMs,
			    u32(m_lamps.size()), u32(m_known.size()), u32(m_doors.size()));
		m_ms = m_worstMs = 0.f;
		m_frames = 0;
	}
	out.lamps = m_lamps.data();
	out.lampCount = u32(m_lamps.size());
	out.doors = m_doors.data();
	out.doorCount = u32(m_doors.size());
	out.changed = now - m_changed < kQuick;
}

#endif
