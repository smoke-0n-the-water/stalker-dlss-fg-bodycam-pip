#pragma once

#ifdef XR_RT
#include <future>
#include <unordered_map>
#include <vector>
#include "probe_pictures.h"
#include "probe_tracer.h"
#include "../../xrRender/SkeletonX.h"

class IRenderVisual;

// The people, mutants and objects around the camera with their pose, for RT Reflections and sun shadows: what the renderer would draw of
// them, on or off the screen, and the player's whole body. Models without a skeleton are left out.
class ProbeMovers
{
public:
	// Once per frame at most, on the render thread, before the first trace that needs them. shadows: they shade the sun, so
	// farther ones count too; without, the list is empty while nothing on the screen reflects.
	void Update(ProbeTracer& tracer, ProbePictures& pictures, bool shadows);
	const std::vector<ProbeTracer::Body>& Bodies() const { return m_bodies; }
	void Stop(); // the tracer drops its side with ReleaseReflections

private:
	struct Model
	{
		std::vector<CSkeletonX::BindMesh> meshes; // held, so that their addresses stay theirs
		std::vector<ref_shader> shaders;
		std::vector<u32> textures;
		int id = -1; // the tracer's; -1 = nothing to trace, or no room before retry
		u32 triangles = 0;
		u32 used = 0, retry = 0; // frames
		bool preparing = false; // m_ready is for this one
	};
	struct Slot
	{
		const IRenderVisual* visual = nullptr;
		u64 model = 0;
		u32 used = 0;
	};
	struct Pose
	{
		float bones[ProbeTracer::kMaxBones][3][4];
	};
	Model* FindModel(ProbeTracer& tracer, ProbePictures& pictures, class CKinematics& skeleton, u64& key);
	void TakePrepared(ProbeTracer& tracer, ProbePictures& pictures);
	void Forget(ProbeTracer& tracer, ProbePictures& pictures, u32 unusedFor);

	std::unordered_map<u64, Model> m_models;
	std::future<std::shared_ptr<ProbeTracer::Prepared>> m_ready; // one model at a time, on another thread
	Slot m_slots[ProbeTracer::kMaxBodies];
	std::vector<Pose> m_poses;
	std::vector<ProbeTracer::Body> m_bodies;
	xr_vector<ISpatialShared> m_found;
	u32 m_frame = 0;
	float m_ms = 0.f, m_worstMs = 0.f; // CPU time since the last log line, r_rt_debug
	u32 m_frames = 0;
};
#endif
