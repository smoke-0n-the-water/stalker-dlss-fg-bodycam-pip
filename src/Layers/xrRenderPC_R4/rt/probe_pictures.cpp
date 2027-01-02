#include "stdafx.h"
#include "probe_pictures.h"

#ifdef XR_RT

extern ECORE_API int ps_r_rt_debug;

namespace
{
constexpr u32 kLevelBytes = 48u << 20, kMovingBytes = 24u << 20; // for all copies together
constexpr u32 kLevelSize = 512, kMovingSize = 256; // longest side
constexpr u32 kTerrainSize = 2048; // one texture covers the whole level there
constexpr u32 kLooks = 64, kCopies = 2, kCopyBytes = 512u << 10; // per frame, at most (one larger texture can start)

// bytes in a row of blocks or pixels; 0 = a format reflections do not use
u32 RowBytes(DXGI_FORMAT format, u32 width, bool& blocks)
{
	blocks = true;
	switch (format)
	{
	case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: return (width + 3) / 4 * 8;
	case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
	case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
	case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: return (width + 3) / 4 * 16;
	case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
	case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
	case DXGI_FORMAT_B8G8R8X8_UNORM: blocks = false; return width * 4;
	default: return 0;
	}
}

// The largest mip within the limit that can start a texture. false = a kind of texture reflections do not use.
bool FirstMip(const D3D11_TEXTURE2D_DESC& d, u32 limit, u32& first, u32& bytes)
{
	bool blocks;
	if (!RowBytes(d.Format, 4, blocks) || d.SampleDesc.Count != 1 || d.ArraySize != 1) return false;
	first = 0;
	while (first + 1 < d.MipLevels && _max(d.Width, d.Height) >> first > limit) ++first;
	// a compressed texture has to start with whole blocks
	while (first && ((d.Width >> first) % 4 || (d.Height >> first) % 4)) --first;
	bytes = 0;
	for (u32 m = first; m < d.MipLevels; ++m)
	{
		const u32 h = _max(d.Height >> m, 1u), row = RowBytes(d.Format, _max(d.Width >> m, 1u), blocks);
		bytes += row * (blocks ? (h + 3) / 4 : h);
	}
	return true;
}

// What the game has loaded of it now, without asking it to load more. The caller releases it.
ID3D11Texture2D* Loaded(CTexture& texture)
{
	if (texture.IsLoading()) return nullptr;
	ID3D11ShaderResourceView* view = texture.get_SRView();
	if (!view) return nullptr;
	ID3D11Resource* resource = nullptr;
	view->GetResource(&resource);
	ID3D11Texture2D* out = nullptr;
	if (resource) resource->QueryInterface(IID_PPV_ARGS(&out));
	_RELEASE(resource);
	return out;
}
} // namespace

void ProbePictures::Start(const std::vector<ref_texture>& level)
{
	Stop();
	m_entries.resize(level.size());
	std::vector<D3D11_TEXTURE2D_DESC> descs(level.size());
	std::vector<bool> terrain(level.size());
	for (size_t i = 0; i < level.size(); ++i)
	{
		Entry& e = m_entries[i];
		e.texture = level[i];
		e.users = 1;
		e.level = true;
		m_index[level[i]._get()] = u32(i);
		ID3DBaseTexture* surface = e.texture->surface_get(); // loads it if needed
		_RELEASE(surface);
		if (ID3D11Texture2D* t = Loaded(*e.texture._get()))
		{
			t->GetDesc(&descs[i]);
			t->Release();
		}
		terrain[i] = level[i]->cName.size() && strstr(level[i]->cName.c_str(), "terrain\\terrain_");
	}
	// the largest size that keeps all of them within the budget
	for (u32 size = kLevelSize;; size /= 2)
	{
		u64 total = 0;
		for (size_t i = 0; i < level.size(); ++i)
		{
			u32 first, bytes;
			m_entries[i].limit = terrain[i] ? _min(kTerrainSize, size * 8) : size;
			if (descs[i].Width && FirstMip(descs[i], m_entries[i].limit, first, bytes)) total += bytes;
		}
		if (total <= kLevelBytes || size <= 32) break;
	}
}

void ProbePictures::Stop()
{
	for (Job& j : m_jobs) _RELEASE(j.staging);
	m_jobs.clear();
	m_entries.clear();
	m_index.clear();
	m_free.clear();
	m_next = 0;
	m_bytes[0] = m_bytes[1] = 0;
	m_copied = 0;
}

u32 ProbePictures::Acquire(CTexture* texture)
{
	if (!texture) return ProbeTracer::kNoTexture;
	const auto known = m_index.find(texture);
	if (known != m_index.end())
	{
		++m_entries[known->second].users;
		return known->second;
	}
	u32 index;
	if (!m_free.empty())
	{
		index = m_free.back();
		m_free.pop_back();
	}
	else
	{
		if (m_entries.size() >= ProbeTracer::kMaxPictures) return ProbeTracer::kNoTexture;
		index = u32(m_entries.size());
		m_entries.emplace_back();
	}
	Entry& e = m_entries[index];
	e.texture = texture;
	e.users = 1;
	e.limit = kMovingSize;
	m_index[texture] = index;
	return index;
}

void ProbePictures::Free(u32 index, ProbeTracer& tracer)
{
	if (index >= m_entries.size()) return;
	Entry& e = m_entries[index];
	if (!e.users || --e.users) return;
	tracer.ClearPicture(index);
	m_index.erase(e.texture._get());
	m_bytes[e.level] -= e.bytes;
	const u32 generation = e.generation + 1; // a copy on its way is for the texture that was here
	e = {};
	e.generation = generation;
	m_free.push_back(index);
}

// Starts a copy if the game has more of the texture than the last one. false = nothing to do.
bool ProbePictures::Copy(u32 index)
{
	Entry& e = m_entries[index];
	if (!e.users || e.have >= e.limit) return false;
	CTexture* tex = e.texture._get();
	if (!tex || tex->IsLoading()) return false;
	ID3D11ShaderResourceView* srv = tex->get_SRView();
	if (!srv || srv == e.lastSrv) return false;
	ID3D11Texture2D* from = Loaded(*tex);
	if (!from) return false;
	D3D11_TEXTURE2D_DESC d;
	from->GetDesc(&d);
	u32 first = 0, bytes = 0;
	bool copied = false;
	if (FirstMip(d, e.limit, first, bytes))
	{
		const u32 have = _max(d.Width, d.Height) >> first;
		if (have <= e.have)
			e.lastSrv = srv;
		else if (m_bytes[e.level] - e.bytes + bytes <= (e.level ? kLevelBytes : kMovingBytes))
		{
			D3D11_TEXTURE2D_DESC s = d;
			s.Width = _max(d.Width >> first, 1u);
			s.Height = _max(d.Height >> first, 1u);
			s.MipLevels = d.MipLevels - first;
			s.Usage = D3D11_USAGE_STAGING;
			s.BindFlags = s.MiscFlags = 0;
			s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			ID3D11Texture2D* staging = nullptr;
			if (SUCCEEDED(HW.pDevice->CreateTexture2D(&s, nullptr, &staging)))
			{
				for (u32 m = 0; m < s.MipLevels; ++m) HW.pContext->CopySubresourceRegion(staging, m, 0, 0, 0, from, first + m, nullptr);
				m_jobs.push_back({index, e.generation, m_frame, staging, {}, 0});
				m_bytes[e.level] += bytes - e.bytes;
				e.bytes = bytes;
				e.have = have;
				e.lastSrv = srv;
				copied = true;
			}
		}
	}
	else
	{
		e.lastSrv = srv;
	}
	from->Release();
	return copied;
}

void ProbePictures::Update(ProbeTracer& tracer)
{
	++m_frame;
	CTimer timer;
	timer.Start();
	size_t done = 0;
	for (u32 bytes = 0; done < m_jobs.size() && bytes < kCopyBytes; ++done)
	{
		Job& j = m_jobs[done];
		if (m_frame - j.frame < 2) break;
		D3D11_TEXTURE2D_DESC d;
		j.staging->GetDesc(&d);
		D3D11_MAPPED_SUBRESOURCE map{};
		const HRESULT ready = HW.pContext->Map(j.staging, d.MipLevels - 1, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map); // copied last
		if (ready == DXGI_ERROR_WAS_STILL_DRAWING) break;
		if (SUCCEEDED(ready)) HW.pContext->Unmap(j.staging, d.MipLevels - 1);
		if (SUCCEEDED(ready) && m_entries[j.index].generation == j.generation)
		{
			ProbeTracer::Picture& p = j.picture;
			if (p.data.empty())
			{
				p.format = d.Format;
				p.width = d.Width;
				p.height = d.Height;
				p.data.reserve(m_entries[j.index].bytes);
			}
			bool failed = false;
			while (p.mips < d.MipLevels && bytes < kCopyBytes)
			{
				if (FAILED(HW.pContext->Map(j.staging, p.mips, D3D11_MAP_READ, 0, &map)))
				{
					failed = true;
					break;
				}
				bool blocks;
				const u32 row = RowBytes(d.Format, _max(d.Width >> p.mips, 1u), blocks), h = _max(d.Height >> p.mips, 1u), rows = blocks ? (h + 3) / 4 : h;
				for (; j.row < rows && bytes < kCopyBytes; ++j.row, bytes += row)
				{
					const u8* from = static_cast<const u8*>(map.pData) + size_t(j.row) * map.RowPitch;
					p.data.insert(p.data.end(), from, from + row);
				}
				HW.pContext->Unmap(j.staging, p.mips);
				if (j.row < rows) break;
				j.row = 0;
				++p.mips;
			}
			if (!failed && p.mips < d.MipLevels) break; // the rest next time
			tracer.SetPicture(j.index, std::move(p));
			++m_copied;
			m_lastCopy = m_frame;
		}
		_RELEASE(j.staging);
	}
	m_jobs.erase(m_jobs.begin(), m_jobs.begin() + done);
	m_readMax = _max(m_readMax, timer.GetElapsed_ms_f());

	const u32 count = u32(m_entries.size());
	const u32 before = m_bytes[0] + m_bytes[1];
	for (u32 looks = _min(kLooks, count), copies = 0; looks && copies < kCopies && m_bytes[0] + m_bytes[1] < before + kCopyBytes; --looks)
	{
		m_next = m_next + 1 < count ? m_next + 1 : 0;
		copies += Copy(m_next);
	}
	if (count) m_cpuMax = _max(m_cpuMax, timer.GetElapsed_ms_f());
	if (m_copied && m_jobs.empty() && m_frame - m_lastCopy > 300)
	{
		if (ps_r_rt_debug)
			Msg("* [RT] reflections: %u textures copied, now %.1f MB of the level's and %.1f MB of moving things'; CPU %.3f ms worst, reading alone %.3f", m_copied, double(m_bytes[1]) / 1048576.0,
			    double(m_bytes[0]) / 1048576.0, m_cpuMax, m_readMax);
		m_copied = 0;
		m_cpuMax = m_readMax = 0.f;
	}
}

#endif
