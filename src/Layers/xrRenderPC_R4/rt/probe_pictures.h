#pragma once

#ifdef XR_RT
#include <unordered_map>
#include <vector>
#include "probe_tracer.h"

// Small copies of the game's textures for RT Reflections. The game loads a texture coarse first and finer as it is
// seen, so every copy is made again when the original has become finer. Never waits for the graphics card.
class ProbePictures
{
public:
	// level: what Scene::meshTextures counts through; they keep these numbers
	void Start(const std::vector<ref_texture>& level);
	void Stop();
	// For a person's or object's texture. kNoTexture = none left.
	u32 Acquire(CTexture* texture);
	void Free(u32 index, ProbeTracer& tracer);
	void Update(ProbeTracer& tracer); // once per frame, on the render thread

private:
	struct Entry
	{
		ref_texture texture;
		ID3D11ShaderResourceView* lastSrv = nullptr; // skips redundant GetResource/QueryInterface while texture SRV is unchanged
		u32 users = 0;
		u32 limit = 0; // longest side of the copy
		u32 have = 0; // longest side of the copy made or on its way, 0 = none
		u32 bytes = 0;
		u32 generation = 0;
		bool level = false;
	};
	struct Job
	{
		u32 index, generation, frame;
		ID3D11Texture2D* staging;
		ProbeTracer::Picture picture; // filled over several frames when it is large
		u32 row = 0; // of the mip being copied
	};
	bool Copy(u32 index);

	std::vector<Entry> m_entries;
	std::unordered_map<CTexture*, u32> m_index;
	std::vector<u32> m_free;
	std::vector<Job> m_jobs; // the oldest first
	u32 m_next = 0; // to look at
	u32 m_frame = 0;
	u32 m_bytes[2]{}; // moving things, level
	float m_cpuMax = 0.f, m_readMax = 0.f; // r_rt_debug
	u32 m_copied = 0, m_lastCopy = 0; // since the last log line
};
#endif
