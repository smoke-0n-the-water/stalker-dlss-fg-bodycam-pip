#include "stdafx.h"
#include "probe_movers.h"

#ifdef XR_RT

#include <algorithm>
#include "probe_scene.h"
#include "../../xrRender/FSkinned.h"
#include "../../xrRender/SkeletonCustom.h"
#include "../../../xrEngine/Fmesh.h"
#include "../../../xrEngine/IGame_Level.h"
#include "../../../xrEngine/IRenderable.h"
#include "../../../xrEngine/xr_object.h"

extern ECORE_API int ps_r_rt_debug;

namespace
{
constexpr float kReach = 40.f, kShadowReach = 85.f;
constexpr float kSmall = 0.012f; // radius by distance below which a thing is left out
constexpr u32 kTriangles = 400000, kShadowTriangles = 800000; // of all of them together, the nearest first
constexpr u32 kMeshTriangles = 5000; // a mesh with levels of detail uses the finest one below this
constexpr u32 kKeepBody = 60, kKeepModel = 900, kRetry = 300; // frames

struct Drawn
{
	CKinematics* skeleton;
	Fmatrix xform;
	float distance;
	bool player;
};

// Takes down what an object would draw.
class Collector final : public IDSGraphManager
{
public:
	std::vector<Drawn> list;
	float reach = kReach;
	bool player = false;
	u32 other = 0; // without a skeleton
	std::vector<std::pair<IRenderVisual*, u32>> seen; // when it was last on the screen: only the renderer may change that

	void add_Static(IRenderVisual*, CFrustum&, u32) override {}
	void add_RenderableUI(IRenderable*) override {}
	void set_Object(IRenderable* object) override { val_pObject = object; }
	void add_Dynamic(IRenderVisual* visual, Fmatrix* xform) override
	{
		if (!visual || !xform) return;
		seen.push_back({visual, visual->getVisData().hom_frame});
		const u32 type = static_cast<dxRender_Visual*>(visual)->Type;
		if (type != MT_SKELETON_ANIM && type != MT_SKELETON_RIGID)
		{
			other += type != MT_PARTICLE_EFFECT && type != MT_PARTICLE_GROUP;
			return;
		}
		if (!_valid(*xform)) return;
		CKinematics* skeleton = static_cast<CKinematics*>(static_cast<dxRender_Visual*>(visual));
		Fvector centre;
		const Fsphere& sphere = skeleton->vis.sphere;
		xform->transform_tiny(centre, sphere.P);
		const float distance = _max(Device.vCameraPosition.distance_to(centre) - sphere.R, 0.f);
		if (distance > reach || sphere.R < kSmall * distance) return;
		list.push_back({skeleton, *xform, distance, player});
	}
};

const CSkeletonX* SkinnedMesh(const dxRender_Visual* v)
{
	if (v->Type == MT_SKELETON_GEOMDEF_ST) return static_cast<const CSkeletonX_ST*>(v);
	if (v->Type == MT_SKELETON_GEOMDEF_PM) return static_cast<const CSkeletonX_PM*>(v);
	return nullptr;
}

u8 Weight(float w) { return u8(clampr(w, 0.f, 1.f) * 255.f + 0.5f); }

void AddVertex(ProbeTracer::BodyModel& to, const Fvector& p, float u, float v, const u16 bones[4], const float weights[3])
{
	ProbeTracer::BodyVertex o{};
	CopyMemory(o.position, &p, sizeof(o.position));
	int left = 255;
	for (int i = 0; i < 4; ++i)
	{
		o.bones[i] = bones[i] < ProbeTracer::kMaxBones ? bones[i] : 0;
		if (i == 3) break;
		o.weights[i] = u8(_min(int(Weight(weights[i])), left));
		left -= o.weights[i];
	}
	o.uv = ProbeTracer::PackUv(u, v);
	to.vertices.push_back(o);
}

struct Source
{
	CSkeletonX::BindMesh mesh;
	u32 first, indices, vertices, texture;
	bool cutout;
};

// Which part of a mesh to use. false = none, it is not usable.
bool Choose(const FSlideWindowItem* levels, Source& s)
{
	const auto& m = s.mesh;
	s.vertices = *m.v1 ? m.v1.size() : *m.v2 ? m.v2.size() : *m.v3 ? m.v3.size() : m.v4.size();
	s.first = 0;
	s.indices = m.indices.size();
	if (levels && levels->count && levels->sw)
	{
		u32 pick = 0;
		while (pick + 1 < levels->count && levels->sw[pick].num_tris > kMeshTriangles) ++pick;
		s.first = levels->sw[pick].offset;
		s.indices = u32(levels->sw[pick].num_tris) * 3;
		s.vertices = _min(u32(levels->sw[pick].num_verts), s.vertices);
	}
	s.indices -= s.indices % 3;
	return s.vertices && s.indices && u64(s.first) + s.indices <= m.indices.size();
}

void AddMesh(const Source& s, ProbeTracer::BodyModel& to)
{
	const CSkeletonX::BindMesh& from = s.mesh;
	const u32 vertices = s.vertices, indices = s.indices;
	const u16* index = *from.indices + s.first;
	if (*std::max_element(index, index + indices) >= vertices) return;

	to.meshes.push_back({u32(to.vertices.size()), vertices, u32(to.indices.size()), indices, s.texture, s.cutout});
	to.indices.insert(to.indices.end(), index, index + indices);
	if (to.indices.size() & 1) to.indices.push_back(0); // the next mesh starts at a whole word
	to.vertices.reserve(to.vertices.size() + vertices);
	for (u32 i = 0; i < vertices; ++i)
	{
		if (*from.v1)
		{
			const vertBoned1W& v = from.v1[i];
			const u16 b[4] = {u16(v.matrix), 0, 0, 0};
			const float w[3] = {1.f, 0.f, 0.f};
			AddVertex(to, v.P, v.u, v.v, b, w);
		}
		else if (*from.v2)
		{
			const vertBoned2W& v = from.v2[i];
			const u16 b[4] = {v.matrix1, 0, 0, v.matrix0}; // the last one gets the rest
			const float w[3] = {v.w, 0.f, 0.f};
			AddVertex(to, v.P, v.u, v.v, b, w);
		}
		else if (*from.v3)
		{
			const vertBoned3W& v = from.v3[i];
			const u16 b[4] = {v.m[0], v.m[1], 0, v.m[2]};
			const float w[3] = {v.w[0], v.w[1], 0.f};
			AddVertex(to, v.P, v.u, v.v, b, w);
		}
		else
		{
			const vertBoned4W& v = from.v4[i];
			AddVertex(to, v.P, v.u, v.v, v.m, v.w);
		}
	}
}
} // namespace

ProbeMovers::Model* ProbeMovers::FindModel(ProbeTracer& tracer, ProbePictures& pictures, CKinematics& skeleton, u64& key)
{
	key = 0xCBF29CE484222325ull;
	const auto mix = [&](const void* p) {
		key = (key ^ u64(p)) * 0x100000001B3ull;
		key ^= key >> 31;
	};
	for (IRenderVisual* child : skeleton.children)
	{
		const auto* v = static_cast<const dxRender_Visual*>(child);
		const CSkeletonX* mesh = SkinnedMesh(v);
		if (!mesh) continue;
		const auto data = mesh->BindMeshKey();
		mix(data.first);
		mix(data.second);
		mix(v->shader._get());
	}
	const auto known = m_models.find(key);
	if (known != m_models.end() && (known->second.id >= 0 || known->second.preparing || m_frame < known->second.retry))
	{
		known->second.used = m_frame;
		return known->second.id >= 0 ? &known->second : nullptr;
	}
	if (m_ready.valid()) return nullptr; // busy with another one

	Model& m = m_models[key];
	m = {};
	m.used = m_frame;
	m.retry = u32(-1); // nothing to trace: it stays that way
	std::vector<Source> sources;
	for (IRenderVisual* child : skeleton.children)
	{
		const auto* v = static_cast<const dxRender_Visual*>(child);
		const CSkeletonX* mesh = SkinnedMesh(v);
		if (!mesh) continue;
		Source s{};
		mesh->GetBindMesh(s.mesh);
		m.meshes.push_back(s.mesh);
		m.shaders.push_back(v->shader);
		CTexture* texture = nullptr;
		bool solid = true;
		if (!ProbeSurface(v->shader._get(), texture, solid)) continue;
		if (!Choose(v->Type == MT_SKELETON_GEOMDEF_PM ? &static_cast<const CSkeletonX_PM*>(v)->slide_windows() : nullptr, s)) continue;
		s.texture = pictures.Acquire(texture);
		s.cutout = !solid;
		m.textures.push_back(s.texture);
		m.triangles += s.indices / 3;
		sources.push_back(std::move(s));
	}
	if (sources.empty()) return nullptr;
	m.preparing = true;
	m_ready = std::async(std::launch::async, [&tracer, sources = std::move(sources)] {
		ProbeTracer::BodyModel out;
		for (const Source& s : sources) AddMesh(s, out);
		return tracer.PrepareModel(out);
	});
	return nullptr;
}

void ProbeMovers::TakePrepared(ProbeTracer& tracer, ProbePictures& pictures)
{
	if (!m_ready.valid() || m_ready.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	const std::shared_ptr<ProbeTracer::Prepared> ready = m_ready.get();
	for (auto& i : m_models)
	{
		Model& m = i.second;
		if (!m.preparing) continue;
		m.preparing = false;
		m.used = m_frame;
		m.id = tracer.AddModel(ready);
		if (m.id >= 0) return;
		for (const u32 t : m.textures) pictures.Free(t, tracer);
		m.textures.clear();
		m.retry = m_frame + kRetry;
		Forget(tracer, pictures, 2); // makes room for the next try
		return;
	}
}

// Drops the models no one has used for that many frames.
void ProbeMovers::Forget(ProbeTracer& tracer, ProbePictures& pictures, u32 unusedFor)
{
	for (auto i = m_models.begin(); i != m_models.end();)
	{
		Model& m = i->second;
		if (m.preparing || m_frame - m.used < unusedFor)
		{
			++i;
			continue;
		}
		for (Slot& s : m_slots)
			if (s.visual && s.model == i->first) s = {};
		tracer.RemoveModel(m.id);
		for (const u32 t : m.textures) pictures.Free(t, tracer);
		i = m_models.erase(i);
	}
}

void ProbeMovers::Update(ProbeTracer& tracer, ProbePictures& pictures, bool shadows)
{
	m_bodies.clear();
	m_poses.clear();
	++m_frame;
	for (u32 i = 0; i < ProbeTracer::kMaxBodies; ++i)
		if (m_slots[i].visual && m_frame - m_slots[i].used > kKeepBody)
		{
			tracer.FreeBody(i);
			m_slots[i] = {};
		}
	if (m_frame % 64 == 0) Forget(tracer, pictures, kKeepModel);
	CTimer timer;
	timer.Start();
	TakePrepared(tracer, pictures);
	if (!shadows && !tracer.SeesReflections()) return;

	Collector drawn;
	if (shadows) drawn.reach = kShadowReach;
	IRenderable* player = g_pGameLevel ? static_cast<IRenderable*>(g_pGameLevel->CurrentViewEntity()) : nullptr;
	g_SpatialSpace->q_sphere(m_found, 0, STYPE_RENDERABLE, Device.vCameraPosition, drawn.reach);
	for (const ISpatialShared& spatial : m_found)
	{
		if (spatial->spatial.type & STYPE_PARTICLE) continue;
		IRenderable* object = spatial->dcast_Renderable();
		if (!object || object == player || !object->renderable.visual) continue;
		drawn.set_Object(object);
		object->renderable_Render(&drawn);
	}
	if (player && player->renderable.visual)
	{
		drawn.set_Object(player);
		drawn.player = true;
		player->renderable_RenderWhole(&drawn);
	}
	drawn.set_Object(nullptr);
	m_found.clear();
	for (size_t i = drawn.seen.size(); i--;) drawn.seen[i].first->getVisData().hom_frame = drawn.seen[i].second;

	std::sort(drawn.list.begin(), drawn.list.end(), [](const Drawn& a, const Drawn& b) { return a.distance < b.distance; });
	m_poses.reserve(ProbeTracer::kMaxBodies); // the bodies point into it
	u32 triangles = 0;
	for (const Drawn& d : drawn.list)
	{
		if (m_bodies.size() >= ProbeTracer::kMaxBodies) break;
		CKinematics& skeleton = *d.skeleton;
		const u32 bones = skeleton.LL_BoneCount();
		if (!bones || bones > ProbeTracer::kMaxBones) continue;
		u64 key;
		const Model* model = FindModel(tracer, pictures, skeleton, key);
		if (!model || triangles + model->triangles > (shadows ? kShadowTriangles : kTriangles)) continue;

		int slot = -1, empty = -1;
		for (int i = 0; i < int(ProbeTracer::kMaxBodies) && slot < 0; ++i)
		{
			if (m_slots[i].visual == &skeleton) slot = i;
			if (!m_slots[i].visual && empty < 0) empty = i;
		}
		if (slot >= 0 && m_slots[slot].used == m_frame) continue; // drawn twice
		if (slot >= 0 && m_slots[slot].model != key) // new clothes
		{
			tracer.FreeBody(slot);
			m_slots[slot] = {};
			empty = slot;
			slot = -1;
		}
		if (slot < 0)
		{
			if (empty < 0) continue;
			slot = empty;
			m_slots[slot].visual = &skeleton;
			m_slots[slot].model = key;
		}
		m_slots[slot].used = m_frame;
		triangles += model->triangles;

		m_poses.emplace_back();
		Pose& pose = m_poses.back();
		{
			xrCriticalSectionGuard guard(&skeleton.UCalc_Mutex);
			for (u32 b = 0; b < bones; ++b)
			{
				Fmatrix m;
				m.mul_43(d.xform, skeleton.LL_GetTransform_R(u16(b)));
				if (!_valid(m)) ZeroMemory(&m, sizeof(m));
				const Fvector* columns[4] = {&m.i, &m.j, &m.k, &m.c};
				for (int c = 0; c < 4; ++c)
				{
					pose.bones[b][0][c] = columns[c]->x;
					pose.bones[b][1][c] = columns[c]->y;
					pose.bones[b][2][c] = columns[c]->z;
				}
			}
		}
		m_bodies.push_back({u32(slot), model->id, pose.bones, bones, d.player});
	}

	const float ms = timer.GetElapsed_sec() * 1000.f;
	m_ms += ms;
	m_worstMs = _max(m_worstMs, ms);
	if (++m_frames == 500)
	{
		if (ps_r_rt_debug)
			Msg("* [RT] moving things: CPU %.3f ms average, %.3f ms worst per trace; %u found, %u traced, %u without a skeleton left out, %u models kept", m_ms / m_frames, m_worstMs,
			    u32(drawn.list.size()), u32(m_bodies.size()), drawn.other, u32(m_models.size()));
		m_ms = m_worstMs = 0.f;
		m_frames = 0;
	}
}

void ProbeMovers::Stop()
{
	if (m_ready.valid()) m_ready.get();
	m_models.clear();
	for (Slot& s : m_slots) s = {};
	m_bodies.clear();
}

#endif
