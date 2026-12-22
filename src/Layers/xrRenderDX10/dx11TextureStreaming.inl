// Included by dx10SH_Texture.cpp. Disk texture streaming, the DX11 texture load path.
#include "../xrRender/texture_stream_dds.h"
#include "../xrRender/texture_file.h"
#include "../../xrCore/stream_reader.h"
#include <deque>
#include <vector>
#include <cmath>
#include <D3DX11tex.h>
#include <d3d11_1.h>

extern int get_texture_load_lod(LPCSTR name);
namespace texture_stream
{
namespace
{
constexpr size_t max_requests = 256;
constexpr size_t max_retired = 4;
// The driver's VRAM budget for this process (DXGI 1.4; DXVK reports VK_EXT_memory_budget).
// The target is the smaller of r__tex_stream_vram_pct of it and the player's r__tex_stream_budget.
// Over the target no texture is upgraded (a nearly full card makes DXVK texture creation stall); well under it
// (`rich`) every visible texture streams to full detail, since the on-screen size estimate undershoots tiled
// textures on large objects (terrain, walls) and leaves them blurry.
struct vram_budget
{
	IDXGIAdapter1* source = nullptr; // HW adapter the query interface came from (changes on device re-creation)
	IDXGIAdapter3* adapter = nullptr;
	bool over = false;
	bool rich = false;
	u64 budget = 0, usage = 0, target = 0, card = 0;
	u32 checked = 0;
	u32 setting = ~0u;
	u32 logged = 0;
};
// Fast start: for 20 s after a level load (from the first smooth frame) or a texture budget change, issues are not
// spaced and uploads go twice as fast, so the low streaming bases (and the textures of a mid-game Off) sharpen in
// seconds. Frames slower than usual still skip uploads.
u32 burst_until = 0;
bool burst_pending = false;
bool burst(u32 now)
{
	return now < burst_until;
}
void start_burst(u32 now, LPCSTR why)
{
	burst_until = now + 20000;
	burst_pending = false;
	Msg("* [STREAM-VRAM] fast start for 20 s (%s)", why);
}
vram_budget& vram()
{
	static vram_budget value;
	return value;
}
void update_vram(u32 now)
{
	auto& v = vram();
	if (now - v.checked < 250)
		return;
	v.checked = now;
	if (v.source != HW.m_pAdapter)
	{
		_RELEASE(v.adapter);
		v.source = HW.m_pAdapter;
		if (v.source)
			v.source->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&v.adapter);
		Msg("* [STREAM-VRAM] budget query %s", v.adapter ? "available" : "unavailable; no VRAM budget");
		DXGI_ADAPTER_DESC1 desc{};
		v.card = v.source && SUCCEEDED(v.source->GetDesc1(&desc)) ? u64(desc.DedicatedVideoMemory) : 0;
		v.setting = ~0u;
	}
	DXGI_QUERY_VIDEO_MEMORY_INFO info{};
	if (!v.adapter || FAILED(v.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) || !info.Budget)
	{
		v.over = false;
		v.budget = v.usage = 0;
		return;
	}
	v.budget = info.Budget;
	v.usage = info.CurrentUsage;
	const bool was = v.over;
	u64 target = ps_r__tex_stream_vram_pct > 0 ? v.budget / 100 * u64(ps_r__tex_stream_vram_pct) : v.budget;
	const u32 gb = ps_r__tex_stream_budget;
	u64 cap = 0;
	if (gb == 0 && v.card)   // auto: the card's memory less 1.5 GB or 15%, whichever is more
		cap = v.card - (std::min)(v.card / 2, (std::max)(u64(1536) << 20, v.card / 100 * 15));
	else if (gb > 0 && gb < 100)
		cap = u64(gb) << 30;
	if (cap)
		target = (std::min)(target, cap);
	v.target = target;
	if (v.setting != gb)
	{
		const bool changed = v.setting != ~0u;
		v.setting = gb;
		Msg("* [STREAM-VRAM] texture budget %s: %llu MB (card %llu MB, driver budget %llu MB, %d%%)",
			gb == 0 ? "auto" : gb == 200 ? "off" : gb >= 100 ? "unlimited" : "fixed", target >> 20, v.card >> 20, v.budget >> 20,
			ps_r__tex_stream_vram_pct);
		if (changed)
			start_burst(now, "budget changed");
	}
	// 3% hysteresis so the policy does not flip every query near the target
	v.over = ps_r__tex_stream_vram_pct > 0 && (was ? v.usage + v.budget / 100 * 3 > target : v.usage > target);
	// full detail while at least 768 MB or 1/8 of the target is still free (3% hysteresis)
	const u64 headroom = (std::max)(u64(768) << 20, target / 8);
	const bool was_rich = v.rich;
	v.rich = !v.over && (was_rich ? v.usage + headroom < target + v.budget / 100 * 3 : v.usage + headroom < target);
	if (was_rich != v.rich && now - v.logged > 10000)
	{
		v.logged = now;
		Msg("* [STREAM-VRAM] %s: game uses %llu of %llu MB", v.rich ? "full detail streaming" : "near the texture budget, on-screen size picks the detail",
			v.usage >> 20, target >> 20);
	}
	if (was != v.over && perf_capture::enabled())
		Msg("[STREAM-VRAM] async=%u frame=%u over=%u usage_mb=%llu budget_mb=%llu", now, RDEVICE.dwFrame, unsigned(v.over),
			v.usage >> 20, v.budget >> 20);
}
// r__tex_stream 0, or the menu's Off budget: textures load whole and stay at full detail.
bool stream_on()
{
	return ps_r__tex_stream && ps_r__tex_stream_budget != 200;
}
// Streaming speed follows the texture budget: a small card gets textures slowly (less disk and upload work per
// frame, less to hold), a big one fast. Index 0-3 by the budget in GB: under 3.5, 7, 13, more.
u32 stream_speed()
{
	const u64 gb = vram().target >> 30;
	return gb == 0 ? 1u : gb < 4 ? 0u : gb < 7 ? 1u : gb < 13 ? 2u : 3u;
}
u64 stream_rate() // nominal payload rate, bytes/s
{
	static const u64 rates[] = { 32, 64, 128, 256 };
	return rates[stream_speed()] << 20;
}
u32 stream_chunks() // 2 MiB upload command lists per frame, doubled in a fast start
{
	static const u32 chunks[] = { 1, 1, 2, 4 };
	return chunks[stream_speed()] * (burst(timeGetTime()) ? 2 : 1);
}
// Mips that can head a texture: block-compressed formats need the top mip's width and height in multiples of 4
// (CreateTexture2D fails otherwise, and a failed upgrade stopped streaming the texture: it stayed at its low base).
bool block_format(u32 format)
{
	return (format >= 70 && format <= 84) || (format >= 94 && format <= 99);
}
u32 chain_tops(const dds_layout& layout)
{
	u32 tops = 0;
	for (u32 m = 0; m < layout.count && m < 32; ++m)
		if (!block_format(layout.format) || (layout.mips[m].width % 4 == 0 && layout.mips[m].height % 4 == 0))
			tops |= 1u << m;
	return tops;
}
// The nearest mip at or more detailed than `mip` that can head a texture; `floor` must be one.
u32 snap_top(u32 tops, u32 mip, u32 floor)
{
	while (mip > floor && !(tops >> mip & 1))
		--mip;
	return mip;
}
constexpr u64 fnv_basis = 14695981039346656037ull;
void fnv1a(u64& hash, const void* data, size_t size)
{
	auto* p = static_cast<const u8*>(data);
	for (size_t i = 0; i < size; ++i)
	{
		hash ^= p[i];
		hash *= 1099511628211ull;
	}
}
HRESULT create_texture(const D3D11_TEXTURE1D_DESC& d, const D3D11_SUBRESOURCE_DATA* data, ID3DBaseTexture*& out)
{
	ID3D11Texture1D* t = nullptr;
	const HRESULT hr = HW.pDevice->CreateTexture1D(&d, data, &t);
	out = t;
	return hr;
}
HRESULT create_texture(const D3D11_TEXTURE2D_DESC& d, const D3D11_SUBRESOURCE_DATA* data, ID3DBaseTexture*& out)
{
	ID3D11Texture2D* t = nullptr;
	const HRESULT hr = HW.pDevice->CreateTexture2D(&d, data, &t);
	out = t;
	return hr;
}
HRESULT create_texture(const D3D11_TEXTURE3D_DESC& d, const D3D11_SUBRESOURCE_DATA* data, ID3DBaseTexture*& out)
{
	ID3D11Texture3D* t = nullptr;
	const HRESULT hr = HW.pDevice->CreateTexture3D(&d, data, &t);
	out = t;
	return hr;
}
// Calls visit(desc) with the 1D/2D/3D description of a texture resource.
template <typename Visit>
void visit_desc(ID3DBaseTexture* resource, Visit&& visit)
{
	D3D11_RESOURCE_DIMENSION type;
	resource->GetType(&type);
	if (type == D3D11_RESOURCE_DIMENSION_TEXTURE1D)
	{
		D3D11_TEXTURE1D_DESC d;
		static_cast<ID3D11Texture1D*>(resource)->GetDesc(&d);
		visit(d);
	}
	else if (type == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
	{
		D3D11_TEXTURE2D_DESC d;
		static_cast<ID3D11Texture2D*>(resource)->GetDesc(&d);
		visit(d);
	}
	else if (type == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
	{
		D3D11_TEXTURE3D_DESC d;
		static_cast<ID3D11Texture3D*>(resource)->GetDesc(&d);
		visit(d);
	}
}
struct input_file
{
	CStreamReader* stream = nullptr;
	IReader* memory = nullptr;
	~input_file()
	{
		if (stream)
			FS.r_close(stream);
		if (memory)
			FS.r_close(memory);
	}
	u32 length() const { return stream ? stream->length() : memory->length(); }
	void read(u32 offset, void* bytes, u32 count)
	{
		if (stream)
		{
			stream->seek(int(offset));
			stream->r(bytes, count);
		}
		else
		{
			memory->seek(offset);
			memory->r(bytes, count);
		}
	}
};
// Identity of the resolved source file and LOD setting; 0 when it cannot be resolved.
u64 source_key(LPCSTR name, string_path& path)
{
	CLocatorAPI::file f;
	if (!texture_file(path, name) || !FS.file_info(path, f))
		return 0;
	u64 key = fnv_basis;
	fnv1a(key, path, strlen(path));
	const u32 fields[] = { f.vfs, f.crc, f.ptr, f.size_real, f.size_compressed, f.modif, u32(psTextureLOD) };
	fnv1a(key, fields, sizeof(fields));
	if (f.vfs == u32(-1))
	{
		WIN32_FILE_ATTRIBUTE_DATA a = {};
		if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a))
			return 0;
		fnv1a(key, &a.nFileSizeHigh, sizeof(a.nFileSizeHigh));
		fnv1a(key, &a.nFileSizeLow, sizeof(a.nFileSizeLow));
		fnv1a(key, &a.ftLastWriteTime, sizeof(a.ftLastWriteTime));
	}
	return key ? key : 1;
}
// Opens a path resolved by source_key() and parses its raw DDS layout.
bool open_layout(LPCSTR path, input_file& file, dds_layout& layout)
{
	CLocatorAPI::file f;
	if (!FS.file_info(path, f))
		return false;
	if (f.vfs != u32(-1) && f.size_real != f.size_compressed)
		file.memory = FS.r_open(path);
	else
		file.stream = FS.rs_open(nullptr, path);
	if (!file.stream && !file.memory)
		return false;
	uint8_t header[148] = {};
	const u32 n = (std::min)(u32(sizeof(header)), file.length());
	file.read(0, header, n);
	return parse_dds(header, n, file.length(), layout);
}
struct product
{
	ID3DBaseTexture* texture = nullptr;
	ID3DShaderResourceView* view = nullptr;
	u32 bytes = 0;
	u32 mip = 0;
	u32 start_async = 0;
	u32 ready_async = 0;
	u64 expected = 0;
	dds_layout layout;
	float read_ms = 0;
	float create_ms = 0;
	float allocate_ms = 0;
	float upload_ms = 0;
	float upload_max_ms = 0;
	xr_vector<ID3D11CommandList*> uploads;
	size_t next_upload = 0;
	ID3D11Query* uploaded = nullptr;
	bool upload_signaled = false;
	bool down_fading = false;
	void release()
	{
		for (auto*& command : uploads)
			_RELEASE(command);
		uploads.clear();
		_RELEASE(uploaded);
		_RELEASE(view);
		_RELEASE(texture);
	}
};
// Creates the texture for mips [first, count). A base (upgrade == false) is created with
// its initial data on the loading thread; an upgrade also gets a view, and payloads over
// 2 MiB are recorded as command lists that tick() submits one per frame.
bool create_product(input_file& file, const dds_layout& layout, u32 first, product& out, bool upgrade)
{
	if (first >= layout.count || layout.bytes_from(first) > 0x7fffffffull)
		return false;
	CTimer timer;
	timer.Start();
	// One read of the requested chain; demand can jump straight to it.
	const u32 bytes = u32(layout.bytes_from(first));
	const u32 mips = layout.count - first;
	xr_vector<uint8_t> data(bytes);
	xr_vector<D3D11_SUBRESOURCE_DATA> initial(mips * layout.arrays);
	u32 cursor = 0;
	for (u32 a = 0; a < layout.arrays; ++a)
		for (u32 m = first; m < layout.count; ++m)
		{
			const auto& span = layout.mips[m];
			const u64 offset = span.offset + a * layout.chain_bytes;
			if (offset > 0x7fffffffull)
				return false;
			// Small reads keep memory-map windows and host I/O submissions bounded.
			for (u32 done = 0; done < span.bytes;)
			{
				const u32 n = (std::min)(1024u * 1024u, span.bytes - done);
				file.read(u32(offset) + done, data.data() + cursor + done, n);
				done += n;
			}
			auto& sub = initial[a * mips + m - first];
			sub.pSysMem = data.data() + cursor;
			sub.SysMemPitch = span.pitch;
			sub.SysMemSlicePitch = span.slice;
			cursor += span.bytes;
		}
	out.read_ms = timer.GetElapsed_ms_f();
	static const bool verify = !!strstr(Core.Params, "-perf_verify_texture_stream");
	static std::atomic<unsigned> verify_count{ 0 };
	if (upgrade && verify && verify_count.fetch_add(1) < 32)
	{
		out.expected = fnv_basis;
		fnv1a(out.expected, data.data(), data.size());
		out.layout = layout;
	}
	timer.Start();
	HRESULT hr = E_FAIL;
	ID3D11DeviceContext1* deferred = nullptr;
	if (upgrade && bytes > 2u * 1024u * 1024u)
	{
		ID3D11DeviceContext* context = nullptr;
		if (SUCCEEDED(HW.pDevice->CreateDeferredContext(0, &context)))
		{
			context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&deferred));
			context->Release();
		}
	}
	// UpdateSubresource1 avoids the D3D11 software-command-list box offset bug.
	// Without context1 the texture is created with its initial data instead.
	const D3D11_SUBRESOURCE_DATA* initial_data = deferred ? nullptr : initial.data();
	const auto& top = layout.mips[first];
	if (layout.dimension == 4)
	{
		D3D11_TEXTURE3D_DESC d = {};
		d.Width = top.width;
		d.Height = top.height;
		d.Depth = top.depth;
		d.MipLevels = mips;
		d.Format = DXGI_FORMAT(layout.format);
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		d.MiscFlags = D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
		hr = create_texture(d, initial_data, out.texture);
	}
	else if (layout.dimension == 2)
	{
		D3D11_TEXTURE1D_DESC d = {};
		d.Width = top.width;
		d.MipLevels = mips;
		d.ArraySize = layout.arrays;
		d.Format = DXGI_FORMAT(layout.format);
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		d.MiscFlags = D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
		hr = create_texture(d, initial_data, out.texture);
	}
	else
	{
		D3D11_TEXTURE2D_DESC d = {};
		d.Width = top.width;
		d.Height = top.height;
		d.MipLevels = mips;
		d.ArraySize = layout.arrays;
		d.Format = DXGI_FORMAT(layout.format);
		d.SampleDesc.Count = 1;
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		d.MiscFlags = D3D11_RESOURCE_MISC_RESOURCE_CLAMP | (layout.cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0);
		hr = create_texture(d, initial_data, out.texture);
	}
	out.allocate_ms = timer.GetElapsed_ms_f();
	if (SUCCEEDED(hr) && deferred)
	{
		u32 queued_bytes = 0;
		HRESULT record_hr = S_OK;
		auto finish = [&]()
		{
			if (!queued_bytes || FAILED(record_hr))
				return;
			ID3D11CommandList* command = nullptr;
			record_hr = deferred->FinishCommandList(FALSE, &command);
			if (SUCCEEDED(record_hr))
				out.uploads.push_back(command);
			else
				_RELEASE(command);
			queued_bytes = 0;
		};
		const u32 block_height = (layout.format >= 70 && layout.format <= 84) || (layout.format >= 94 && layout.format <= 99) ? 4 : 1;
		for (u32 a = 0; a < layout.arrays && SUCCEEDED(record_hr); ++a)
			for (u32 m = first; m < layout.count && SUCCEEDED(record_hr); ++m)
			{
				const auto& span = layout.mips[m];
				const auto& sub = initial[a * mips + m - first];
				const u32 rows = (span.height + block_height - 1) / block_height;
				const u32 batch_rows = (std::max)(1u, (2u * 1024u * 1024u) / span.pitch);
				// Pass nullptr for whole-subresource uploads: D3D11 silently drops UpdateSubresource1
				// with a non-null box on block-compressed mips smaller than 4x4 (e.g. 2x8, 1x4, 2x2, 1x1).
				if (span.depth == 1 && rows <= batch_rows)
				{
					if (queued_bytes + span.bytes > 2u * 1024u * 1024u)
						finish();
					if (FAILED(record_hr))
						break;
					deferred->UpdateSubresource1(out.texture, a * mips + m - first, nullptr, sub.pSysMem, span.pitch, span.slice, 0);
					queued_bytes += span.bytes;
					continue;
				}
				for (u32 z = 0; z < span.depth && SUCCEEDED(record_hr); ++z)
					for (u32 y = 0; y < rows && SUCCEEDED(record_hr);)
					{
						const u32 n = (std::min)(batch_rows, rows - y);
						const u32 part = n * span.pitch;
						if (queued_bytes + part > 2u * 1024u * 1024u)
							finish();
						if (FAILED(record_hr))
							break;
						const u32 box_right = (span.width + block_height - 1) & ~(block_height - 1);
						const u32 box_bottom = ((std::min)(span.height, (y + n) * block_height) + block_height - 1) & ~(block_height - 1);
						const D3D11_BOX box = { 0, y * block_height, z, box_right, box_bottom, z + 1 };
						const auto* source = static_cast<const u8*>(sub.pSysMem) + size_t(z) * span.slice + size_t(y) * span.pitch;
						deferred->UpdateSubresource1(out.texture, a * mips + m - first, &box, source, span.pitch, span.slice, 0);
						queued_bytes += part;
						y += n;
					}
			}
		finish();
		hr = record_hr;
		if (SUCCEEDED(hr))
		{
			D3D11_QUERY_DESC q = { D3D11_QUERY_EVENT, 0 };
			hr = HW.pDevice->CreateQuery(&q, &out.uploaded);
		}
	}
	_RELEASE(deferred);
	if (SUCCEEDED(hr) && upgrade)
		hr = HW.pDevice->CreateShaderResourceView(out.texture, nullptr, &out.view);
	out.create_ms = timer.GetElapsed_ms_f();
	if (FAILED(hr))
	{
		out.release();
		return false;
	}
	out.bytes = bytes;
	out.mip = first;
	return true;
}
// Legacy DDS layouts requiring conversion use the existing D3DX decoder with the same
// mip policy. It reads the whole source file, so these save VRAM but not I/O.
// With `metadata` (the base) the first mip comes from the 256-pixel policy, otherwise
// it is `requested`. An upgrade is copied into a clamp-capable texture in bounded
// command lists.
bool decoder_product(LPCSTR name, LPCSTR path, u32 requested, product& out, dds_layout* metadata, bool upgrade)
{
	IReader* input = FS.r_open(path);
	if (!input)
		return false;
	CTimer timer;
	timer.Start();
	D3DX11_IMAGE_INFO info = {};
	HRESULT hr = D3DX11GetImageInfoFromMemory(input->pointer(), input->length(), nullptr, &info, nullptr);
	if (FAILED(hr) || !info.MipLevels || info.MipLevels > 15)
	{
		FS.r_close(input);
		return false;
	}
	const u32 minimum =
		(info.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) ? 0u : (std::min)(u32(get_texture_load_lod(path)), info.MipLevels - 1);
	u32 first = requested;
	if (metadata)
	{
		metadata->count = info.MipLevels;
		metadata->format = u32(info.Format);
		metadata->arrays = info.ArraySize;
		metadata->dimension = u32(info.ResourceDimension);
		metadata->cube = (info.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) != 0;
		u32 w = info.Width;
		u32 h = info.Height;
		u32 d = (std::max)(1u, info.Depth);
		for (u32 m = 0; m < info.MipLevels; ++m)
		{
			metadata->mips[m].width = w;
			metadata->mips[m].height = h;
			metadata->mips[m].depth = d;
			w = (std::max)(1u, w / 2);
			h = (std::max)(1u, h / 2);
			d = (std::max)(1u, d / 2);
		}
		first = metadata->first_at_most(256, minimum);
	}
	if (first >= info.MipLevels)
	{
		FS.r_close(input);
		return false;
	}
	out.read_ms = timer.GetElapsed_ms_f();
	timer.Start();
	D3DX11_IMAGE_LOAD_INFO load;
	load.Width = (std::max)(1u, info.Width >> first);
	load.Height = (std::max)(1u, info.Height >> first);
	if (info.ResourceDimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
		load.Depth = (std::max)(1u, info.Depth >> first);
	load.FirstMipLevel = first;
	load.MipLevels = info.MipLevels - first;
	load.Usage = D3D11_USAGE_DEFAULT;
	load.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	load.CpuAccessFlags = 0;
	load.MiscFlags = info.MiscFlags;
	load.pSrcInfo = &info;
	hr = D3DX11CreateTextureFromMemory(HW.pDevice, input->pointer(), input->length(), &load, nullptr, &out.texture, nullptr);
	FS.r_close(input);
	if (SUCCEEDED(hr) && upgrade)
	{
		ID3DBaseTexture* source = out.texture;
		out.texture = nullptr;
		ID3D11DeviceContext* copy = nullptr;
		hr = HW.pDevice->CreateDeferredContext(0, &copy);
		u32 width = 0;
		u32 height = 0;
		u32 depth = 1;
		u32 mips = 0;
		u32 arrays = 1;
		D3D11_RESOURCE_DIMENSION type;
		source->GetType(&type);
		if (SUCCEEDED(hr) && type == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
		{
			D3D11_TEXTURE2D_DESC d;
			static_cast<ID3D11Texture2D*>(source)->GetDesc(&d);
			width = d.Width;
			height = d.Height;
			mips = d.MipLevels;
			arrays = d.ArraySize;
			d.MiscFlags |= D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
			hr = create_texture(d, nullptr, out.texture);
		}
		else if (SUCCEEDED(hr) && type == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
		{
			D3D11_TEXTURE3D_DESC d;
			static_cast<ID3D11Texture3D*>(source)->GetDesc(&d);
			width = d.Width;
			height = d.Height;
			depth = d.Depth;
			mips = d.MipLevels;
			d.MiscFlags |= D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
			hr = create_texture(d, nullptr, out.texture);
		}
		else if (SUCCEEDED(hr))
			hr = E_NOTIMPL;
		for (u32 a = 0; a < arrays && SUCCEEDED(hr); ++a)
			for (u32 m = 0; m < mips && SUCCEEDED(hr); ++m)
			{
				const u32 w = (std::max)(1u, width >> m);
				const u32 h = (std::max)(1u, height >> m);
				const u32 d = (std::max)(1u, depth >> m);
				// At most 2 MiB even for 128-bit formats; block-compressed boxes stay aligned.
				const u32 rows = (std::max)(4u, ((2u * 1024u * 1024u) / (w * 16u)) & ~3u);
				if (d == 1 && h <= rows)
				{
					copy->CopySubresourceRegion(out.texture, a * mips + m, 0, 0, 0, source, a * mips + m, nullptr);
					ID3D11CommandList* command = nullptr;
					hr = copy->FinishCommandList(FALSE, &command);
					if (SUCCEEDED(hr))
						out.uploads.push_back(command);
					else
						_RELEASE(command);
					continue;
				}
				for (u32 z = 0; z < d && SUCCEEDED(hr); ++z)
					for (u32 y = 0; y < h && SUCCEEDED(hr); y += rows)
					{
						D3D11_BOX box = { 0, y, z, w, (std::min)(h, y + rows), z + 1 };
						copy->CopySubresourceRegion(out.texture, a * mips + m, 0, y, z, source, a * mips + m, &box);
						ID3D11CommandList* command = nullptr;
						hr = copy->FinishCommandList(FALSE, &command);
						if (SUCCEEDED(hr))
							out.uploads.push_back(command);
						else
							_RELEASE(command);
					}
			}
		_RELEASE(copy);
		_RELEASE(source);
		if (SUCCEEDED(hr))
		{
			D3D11_QUERY_DESC q = { D3D11_QUERY_EVENT, 0 };
			hr = HW.pDevice->CreateQuery(&q, &out.uploaded);
		}
		if (SUCCEEDED(hr))
			hr = HW.pDevice->CreateShaderResourceView(out.texture, nullptr, &out.view);
	}
	out.create_ms = timer.GetElapsed_ms_f();
	if (FAILED(hr))
	{
		if (perf_capture::enabled())
			Msg("[TEXTURE-STREAM-COVERAGE] path=decoder_error hr=%08x mip=%u mips=%u w=%u h=%u format=%u flags=%u name=%s", u32(hr), first,
				info.MipLevels, load.Width, load.Height, u32(load.Format), load.MiscFlags, name);
		out.release();
		return false;
	}
	// Conservative accounting for converted layouts; raw DDS paths have exact bytes.
	const u64 estimate = u64(load.Width) * load.Height * (std::max)(1u, info.Depth >> first) * (std::max)(1u, info.ArraySize) * 16;
	out.bytes = u32((std::min)(estimate, 0x7fffffffull));
	out.mip = first;
	return true;
}
// Explicit diagnostic only: read back completed uploads and compare every
// payload byte (excluding GPU row padding). Never enabled in timing captures.
bool verify_product(const product& value)
{
	ID3DBaseTexture* staging = nullptr;
	HRESULT hr = E_FAIL;
	visit_desc(value.texture,
		[&](auto d)
		{
			d.Usage = D3D11_USAGE_STAGING;
			d.BindFlags = 0;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			d.MiscFlags = 0;
			hr = create_texture(d, nullptr, staging);
		});
	if (FAILED(hr))
		return false;
	HW.pContext->CopyResource(staging, value.texture);
	u64 hash = fnv_basis;
	const auto& l = value.layout;
	const u32 mips = l.count - value.mip;
	for (u32 a = 0; a < l.arrays && SUCCEEDED(hr); ++a)
		for (u32 m = value.mip; m < l.count && SUCCEEDED(hr); ++m)
		{
			D3D11_MAPPED_SUBRESOURCE map = {};
			const u32 sub = a * mips + m - value.mip;
			hr = HW.pContext->Map(staging, sub, D3D11_MAP_READ, 0, &map);
			if (FAILED(hr))
				break;
			const auto& span = l.mips[m];
			const u32 rows = span.slice / span.pitch;
			for (u32 z = 0; z < span.depth; ++z)
				for (u32 y = 0; y < rows; ++y)
				{
					const u8* data = static_cast<const u8*>(map.pData) + size_t(z) * map.DepthPitch + size_t(y) * map.RowPitch;
					fnv1a(hash, data, span.pitch);
				}
			HW.pContext->Unmap(staging, sub);
		}
	_RELEASE(staging);
	return SUCCEEDED(hr) && hash == value.expected;
}
struct retired
{
	ID3DBaseTexture* texture = nullptr;
	ID3DShaderResourceView* view = nullptr;
	ID3D11Query* fence = nullptr;
	u32 bytes = 0;
	void release()
	{
		_RELEASE(view);
		_RELEASE(texture);
		_RELEASE(fence);
	}
};
struct state
{
	std::vector<ref_texture> requests, residents;
	std::deque<retired> old;
	ref_texture owner;
	product result;
	xr_task_group worker;
	std::atomic<bool> done{ false };
	bool active = false;
	u64 key = 0;
	ULONGLONG next_issue = 0;
	size_t cursor = 0;
	unsigned completed = 0, failed = 0, discarded = 0, downshifts = 0;
	u64 hint_calls = 0;
	u64 hint_skips = 0;
	u64 hint_bindings = 0;
	u64 hint_verified = 0;
	float queue_floor = 0.f;
	u64 queue_calls = 0;
	u64 queue_scans = 0;
	u64 queue_rejects = 0;
	u64 queue_verified = 0;
	float frame_average = .0167f;
	float create_average = 1.f;
};
state& current()
{
	static state value;
	return value;
}
void memory_report(const char* event)
{
	if (!perf_capture::enabled())
		return;
	auto& s = current();
	u64 tracked = 0;
	u64 retired_bytes = 0;
	unsigned orphaned = 0;
	for (auto& t : s.residents)
	{
		tracked += t->streamAccountedBytes;
		if (!t->streamSourceKey)
			++orphaned;
	}
	for (auto& old : s.old)
		retired_bytes += old.bytes;
	Msg("[STREAM-MEMORY] async=%u frame=%u event=%s texture_objects=%llu live_surfaces=%llu "
		"live_bytes=%llu tracked=%u tracked_bytes=%llu queued=%u retired=%u retired_bytes=%llu active=%u "
		"orphaned_tracked=%u vram_usage_mb=%llu vram_budget_mb=%llu vram_over=%u",
		timeGetTime(), RDEVICE.dwFrame, event, stream_live_objects.load(), stream_live_surfaces.load(), stream_live_bytes.load(),
		u32(s.residents.size()), tracked, u32(s.requests.size()), u32(s.old.size()), retired_bytes, unsigned(s.active), orphaned,
		vram().usage >> 20, vram().budget >> 20, unsigned(vram().over));
}
std::atomic<unsigned> bases{ 0 };
std::atomic<unsigned> fallbacks{ 0 };
std::atomic<unsigned long long> base_bytes{ 0 };
std::atomic<unsigned long long> deferred_bytes{ 0 };
void queue(const ref_texture& texture)
{
	auto& s = current();
	++s.queue_calls;
	if (texture->streamRequested)
		return;
	static const bool linear = !!strstr(Core.Params, "-perf_stream_linear_queue");
	static const bool verify = !!strstr(Core.Params, "-perf_verify_stream_queue");
	if (s.requests.size() >= max_requests)
	{
		// Conservative lower bound, not a stale cached minimum: every queued
		// priority decrease lowers it; increases/removals only make it looser.
		if (!linear && texture->streamPriority <= s.queue_floor)
		{
			if (verify && s.queue_verified < 10000)
			{
				for (auto& t : s.requests)
					R_ASSERT2(t->streamPriority >= s.queue_floor, "Streaming queue lower bound invalid");
				++s.queue_verified;
			}
			++s.queue_rejects;
			return;
		}
		++s.queue_scans;
		auto low = std::min_element(s.requests.begin(), s.requests.end(),
			[](const ref_texture& a, const ref_texture& b) { return a->streamPriority < b->streamPriority; });
		s.queue_floor = (*low)->streamPriority;
		if ((*low)->streamPriority >= texture->streamPriority)
		{
			++s.queue_rejects;
			return;
		}
		(*low)->streamRequested = false;
		*low = s.requests.back();
		s.requests.pop_back();
	}
	s.queue_floor = (std::min)(s.queue_floor, texture->streamPriority);
	s.requests.push_back(texture);
	texture->streamRequested = true;
}
// First mip with at most one texel per covered pixel. Sphere SSA is a proxy, not UV derivatives.
u32 visible_demand(const CTexture& t, float pixels)
{
	const float size = float((std::max)(t.streamWidth, t.streamHeight));
	u32 demand = t.streamMinimumMip;
	while (demand < t.streamBaseMip && size / float(1u << (demand - t.streamMinimumMip)) > pixels)
		++demand;
	return snap_top(t.streamTops, demand, t.streamMinimumMip);
}
// r__tex_stream_priority: queue order above every scene texture (HUD first, the scope pass last)
constexpr float kPrioHud = 1000000.f;
constexpr float kPrioGrass = 500000.f;
constexpr float kPrioTerrain = 450000.f;
constexpr float kPrioCharacter = 400000.f;
constexpr float kPrioScope = 100000.f;
constexpr u32 kHold = 5000; // ms unseen, or at a lower stable demand, before a downgrade
constexpr u32 kHoldTop = 25000; // the same for grass, terrain and animated models
// per thread: only binds on the thread drawing the grass count as grass, not a worker binding meanwhile
thread_local bool g_in_grass_pass = false;
bool priority_on() { return ps_r__tex_stream_priority != 0; }
u32 hold_for(const CTexture& t) { return t.streamTopPriority && priority_on() ? kHoldTop : kHold; }
}
void set_grass_pass(bool active)
{
	g_in_grass_pass = active;
}
// Over the VRAM budget only full-detail demand (UI, sky, the HUD weapon; with r__tex_stream_priority also grass, terrain
// and animated models) is upgraded; the rest waits until textures out of view have dropped back to their base.
bool upgrade_allowed(const CTexture& t)
{
	return !stream_on() || !vram().over || t.streamDemand == t.streamMinimumMip;
}
void request(const ref_texture& texture)
{
	if (!texture || !texture->streamSourceKey)
		return;
	auto& t = *texture;
	auto& s = current();
	if (!t.streamTracked)
	{
		s.residents.push_back(texture);
		t.streamTracked = true;
	}
	// Grass textures bound during CDetailManager::Render go to the top of the queue at full detail.
	if (g_in_grass_pass && priority_on())
	{
		t.streamTopPriority = true;
		t.streamDemand = t.streamMinimumMip;
		t.streamPriority = (std::max)(t.streamPriority, kPrioGrass);
	}
	// Without a geometry hint in the last two frames (UI, sky, LOD billboard atlases, grass, postprocessing) demand full detail.
	else if (RDEVICE.dwFrame - t.streamHintFrame > 2)
		t.streamDemand = t.streamMinimumMip;
	t.streamLastVisible = timeGetTime();
	if (t.streamMip > t.streamDemand && upgrade_allowed(t))
		queue(texture);
}
void hint(Shader* shader, float ssa, bool hud, bool character)
{
	if (!shader)
		return;
	auto& s = current();
	++s.hint_calls;
	// Bounding-sphere diameter in pixels: sqrt(ssa) is its angular radius, _22 = 1/tan(fov_y/2).
	// Device height and projection belong to the viewport being drawn (the scope pass switches both).
	// Under DLSS/FSR the upscaled scene samples display-size detail (negative mip bias); RDEVICE.dwHeight is
	// already the display height here (the native upscaler keeps the render size apart, dlss::RenderHeight).
	const float projection = (hud ? RDEVICE.mProjectHud : RDEVICE.mProject)._22;
	const float pixels = sqrtf((std::max)(ssa, 0.f)) * projection * float(RDEVICE.dwHeight);
	const bool urgent = hud || RDEVICE.m_SecondViewport.m_render_pass_is_svp;
	float priority = (std::max)(pixels, urgent ? kPrioScope : 0.f);
	bool high_priority = false;
	if (priority_on())
	{
		const auto landscape = [](const ShaderElement* e) { return e && (e->flags.isLandscape || e->flags.bLandscape); };
		const bool terrain = !hud && (landscape(shader->E[0]._get()) || landscape(shader->E[1]._get()));
		high_priority = terrain || (character && !hud);
		if (hud)
			priority = kPrioHud + pixels;
		else if (terrain)
			priority = kPrioTerrain + pixels;
		else if (character)
			priority = kPrioCharacter + pixels;
	}
	// The HUD weapon is always close and large on screen; a sphere misjudges its unwrapped textures. Zero SSA has no
	// size estimate. With r__tex_stream_priority terrain and animated models also ask for full detail.
	const bool fullDemand = hud || high_priority || pixels <= 0.f || !stream_on() || vram().rich;
	static const bool coalesce = !strstr(Core.Params, "-perf_stream_uncached_hints");
	static const bool verify = !!strstr(Core.Params, "-perf_verify_stream_hints");
	if (coalesce && shader->streamHintFrame == RDEVICE.dwFrame &&
		(shader->streamHintFull || (!fullDemand && shader->streamHintPixels >= pixels)) && shader->streamHintPriority >= priority)
	{
		if (verify && s.hint_verified < 4096)
		{
			for (auto& e : shader->E)
				if (e)
					for (auto& pass : e->passes)
						if (pass && pass->T)
							for (auto& b : *pass->T)
							{
								auto& t = b.second;
								if (!t || t->IsLoading() || !t->streamSourceKey)
									continue;
								const u32 demand = fullDemand ? t->streamMinimumMip : visible_demand(*t, pixels);
								R_ASSERT2(
									t->streamHintFrame == RDEVICE.dwFrame && t->streamDemand <= demand && t->streamPriority >= priority,
									"Coalesced texture hint lost demand/priority");
							}
			++s.hint_verified;
		}
		++s.hint_skips;
		return;
	}
	if (shader->streamHintFrame != RDEVICE.dwFrame)
	{
		shader->streamHintPixels = pixels;
		shader->streamHintPriority = priority;
		shader->streamHintFull = fullDemand;
	}
	else
	{
		shader->streamHintPixels = (std::max)(shader->streamHintPixels, pixels);
		shader->streamHintPriority = (std::max)(shader->streamHintPriority, priority);
		shader->streamHintFull |= fullDemand;
	}
	shader->streamHintFrame = RDEVICE.dwFrame;
	bool pending = false;
	for (auto& element : shader->E)
		if (element)
			for (auto& pass : element->passes)
				if (pass && pass->T)
					for (auto& binding : *pass->T)
					{
						++s.hint_bindings;
						auto& ref = binding.second;
						if (!ref)
							continue;
						if (ref->IsLoading())
						{
							pending = true;
							continue;
						}
						if (!ref->streamSourceKey)
							continue;
						auto& t = *ref;
						if (high_priority)
							t.streamTopPriority = true;
						const u32 demand = fullDemand ? t.streamMinimumMip : visible_demand(t, pixels);
						if (t.streamHintFrame != RDEVICE.dwFrame)
						{
							t.streamDemand = demand;
							t.streamPriority = priority;
						}
						else
						{
							t.streamDemand = (std::min)(t.streamDemand, demand);
							t.streamPriority = (std::max)(t.streamPriority, priority);
						}
						if (t.streamRequested)
							s.queue_floor = (std::min)(s.queue_floor, t.streamPriority);
						t.streamHintFrame = RDEVICE.dwFrame;
						request(ref); // prewarm geometry before its draw/occlusion result
					}
	if (pending)
		shader->streamHintFrame = u32(-1); // recheck resources completing within this frame
}
void tick()
{
	PERF_SCOPE("texture_stream_tick", "frame_boundary", RDEVICE.dwFrame);
	auto& s = current();
	const u32 now = timeGetTime();
	update_vram(now);
	if (burst_pending && RDEVICE.fTimeDelta < .05f && !s.residents.empty())
		start_burst(now, "level loaded");
	static u32 last_report = 0;
	if (now - last_report >= 30000)
	{
		memory_report("tick");
		last_report = now;
	}
	const float prior = s.frame_average;
	s.frame_average = .98f * prior + .02f * (std::min)(.1f, RDEVICE.fTimeDelta);
	while (!s.old.empty())
	{
		HRESULT hr = HW.pContext->GetData(s.old.front().fence, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
		if (hr == S_FALSE)
			break;
		s.old.front().release();
		s.old.pop_front();
	}
	// Bound residency maintenance to 32 owners/frame. No VFS calls on this path.
	for (unsigned n = 0; n < 32 && !s.residents.empty(); ++n)
	{
		if (s.cursor >= s.residents.size())
			s.cursor = 0;
		auto ref = s.residents[s.cursor];
		auto& t = *ref;
		if (!t.streamSourceKey || !t.flags.bLoaded)
		{
			t.streamTracked = false;
			s.residents[s.cursor] = s.residents.back();
			s.residents.pop_back();
			continue;
		}
		const u32 age = now - t.streamLastVisible;
		const u32 hold = hold_for(t);
		if (t.streamStableDemand != t.streamDemand)
		{
			t.streamStableDemand = t.streamDemand;
			t.streamDemandSince = now;
		}
		if (age <= hold && now - t.streamDemandSince > hold && !t.streamRequested && t.streamMip < t.streamDemand)
			queue(ref);
		if (stream_on() && age > hold && !t.streamRequested && t.streamMip < t.streamBaseMip)
		{
			t.streamDemand = t.streamBaseMip;
			t.streamPriority = 0;
			queue(ref);
		}
		if (age > (std::max)(15000u, hold + 10000u) && !t.streamRequested && t.streamMip >= t.streamBaseMip)
		{
			t.streamTracked = false;
			s.residents[s.cursor] = s.residents.back();
			s.residents.pop_back();
			continue;
		}
		++s.cursor;
	}
	// Fractional resource MinLOD smooths an upgrade without shader changes or
	// sampling an old resource. Only the immediate/render context changes clamps.
	for (auto& ref : s.residents)
		if (ref->streamFade != 0.f)
		{
			if (ref->streamFade < 0.f && ref->streamDemand <= ref->streamMip)
			{
				ref->SetStreamMinLOD(0.f);
				ref->streamFade = 0.f;
				continue;
			}
			const float elapsed = (now - ref->streamFadeStart) * .001f;
			const float lod =
				ref->streamFade > 0.f ? (std::max)(0.f, ref->streamFade - elapsed * 8.f) : (std::min)(-ref->streamFade, elapsed * 8.f);
			ref->SetStreamMinLOD(lod);
			if ((ref->streamFade > 0.f && lod == 0.f) || (ref->streamFade < 0.f && lod >= -ref->streamFade))
				ref->streamFade = 0.f;
		}
	if (s.active && s.done.load(std::memory_order_acquire))
	{
		if (s.old.size() >= max_retired)
			return;
		s.worker.wait();
		auto& t = *s.owner;
		if (s.result.texture && s.result.uploaded)
		{
			if (s.result.next_upload < s.result.uploads.size())
			{
				if (RDEVICE.fTimeDelta > (std::max)(.025f, s.frame_average * 1.2f))
					return;
				// 1-4 command lists (at most 2 MiB each) per frame by the texture budget, even when a submission is cheap.
				for (u32 n = stream_chunks(); n && s.result.next_upload < s.result.uploads.size(); --n)
				{
					CTimer upload_timer;
					upload_timer.Start();
					PERF_SCOPE("texture_stream_upload", *t.cName, RDEVICE.dwFrame);
					auto*& command = s.result.uploads[s.result.next_upload++];
					HW.pContext->ExecuteCommandList(command, TRUE);
					_RELEASE(command);
					const float cost = upload_timer.GetElapsed_ms_f();
					s.result.upload_ms += cost;
					s.result.upload_max_ms = (std::max)(s.result.upload_max_ms, cost);
					if (cost > 2.f)
						break;
				}
				return;
			}
			if (!s.result.upload_signaled)
			{
				HW.pContext->End(s.result.uploaded);
				s.result.upload_signaled = true;
				return;
			}
			const HRESULT uploaded = HW.pContext->GetData(s.result.uploaded, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (uploaded == S_FALSE)
				return;
			if (FAILED(uploaded))
				s.result.release();
		}
		if (s.result.texture && s.result.expected)
		{
			const bool good = verify_product(s.result);
			Msg("[TEXTURE-STREAM-VERIFY] pass=%u bytes=%u chunks=%u arrays=%u dimension=%u format=%u name=%s", unsigned(good),
				s.result.bytes, u32(s.result.uploads.size()), s.result.layout.arrays, s.result.layout.dimension, s.result.layout.format,
				*t.cName);
			R_ASSERT2(good, "Texture streaming GPU payload differs from source mip chain");
			s.result.expected = 0;
		}
		bool adopted = false;
		// The owner may have been unloaded, reloaded or replaced since the request was issued.
		const bool same_source = t.flags.bLoaded && !t.IsLoading() && t.streamSourceKey == s.key;
		const bool valid = s.result.texture && same_source;
		const bool down = s.result.mip > t.streamMip;
		const u32 hold = hold_for(t);
		const bool wanted = down ? (now - t.streamLastVisible >= hold || t.streamDemand >= s.result.mip) : now - t.streamLastVisible < hold;
		if (valid && wanted && down && now - t.streamLastVisible < hold)
		{
			if (!s.result.down_fading)
			{
				t.streamFade = -float(s.result.mip - t.streamMip);
				t.streamFadeStart = now;
				s.result.down_fading = true;
				return;
			}
			if (t.streamFade != 0.f)
				return;
		}
		if (valid && wanted)
		{
			retired previous;
			D3D11_QUERY_DESC q = { D3D11_QUERY_EVENT, 0 };
			if (SUCCEEDED(HW.pDevice->CreateQuery(&q, &previous.fence)))
			{
				HW.pContext->End(previous.fence);
				const u32 oldMip = t.streamMip;
				previous.bytes = t.streamAccountedBytes;
				t.AdoptStreamTexture(s.result.texture, s.result.view, s.result.mip, s.result.bytes, previous.texture, previous.view);
				t.streamFade = down ? 0.f : float(oldMip - s.result.mip);
				t.streamFadeStart = now;
				t.SetStreamMinLOD(t.streamFade);
				s.result.texture = nullptr;
				s.result.view = nullptr;
				s.old.push_back(previous);
				adopted = true;
				++s.completed;
				if (down)
					++s.downshifts;
			}
		}
		if (!adopted)
		{
			if (s.result.down_fading && !t.IsLoading())
			{
				t.SetStreamMinLOD(0.f);
				t.streamFade = 0.f;
			}
			++s.discarded;
			if (!valid)
			{
				// Stop streaming a source that failed; a reloading texture owns its new key.
				if (same_source)
					t.streamSourceKey = 0;
				++s.failed;
			}
		}
		s.create_average = .8f * s.create_average + .2f * s.result.create_ms;
		// Space issues so measured creation work stays near 1 ms per 16.7 ms frame
		// and the nominal payload rate under 32-256 MiB/s by the texture budget.
		if (burst(now))
			s.next_issue = GetTickCount64() + (std::max)(u64(s.result.bytes) * 1000 / (stream_rate() * 4), u64(s.create_average * 4.f));
		else
		{
			const u64 spacing = (std::max)(u64(16), u64(s.result.bytes) * 1000 / stream_rate());
			// top-priority textures (grass, terrain, animated models) only wait a frame
			s.next_issue = GetTickCount64() + (t.streamTopPriority && priority_on() ? u64(16) : (std::max)(spacing, u64(s.create_average * 17.f)));
		}
		if (perf_capture::enabled() && s.completed + s.discarded <= 8192)
			Msg("[TEXTURE-STREAM] frame=%u adopted=%u mip=%u bytes=%u read_ms=%.3f create_ms=%.3f start_async=%u "
				"ready_async=%u down=%u allocate_ms=%.3f upload_ms=%.3f upload_max_ms=%.3f chunks=%u name=%s",
				RDEVICE.dwFrame, unsigned(adopted), s.result.mip, s.result.bytes, s.result.read_ms, s.result.create_ms,
				s.result.start_async, s.result.ready_async, unsigned(down), s.result.allocate_ms, s.result.upload_ms,
				s.result.upload_max_ms, u32(s.result.uploads.size()), *t.cName);
		s.result.release();
		s.result = product();
		t.streamRequested = false;
		s.owner.destroy();
		s.active = false;
	}
	if (s.active || s.old.size() >= max_retired || RDEVICE.dwPrecacheFrame || RDEVICE.fTimeDelta > (std::max)(.025f, prior * 1.2f))
		return;
	// While the rate throttle waits, only top-priority requests (r__tex_stream_priority) may still go out.
	const bool throttled = GetTickCount64() < s.next_issue;
	if (throttled && (!priority_on() || std::none_of(s.requests.begin(), s.requests.end(),
		[](const ref_texture& r) { return r->streamPriority >= kPrioCharacter; })))
		return;
	while (!s.requests.empty())
	{
		auto best = std::max_element(s.requests.begin(), s.requests.end(),
			[](const ref_texture& a, const ref_texture& b) { return a->streamPriority < b->streamPriority; });
		if (throttled && (*best)->streamPriority < kPrioCharacter)
			break;
		ref_texture owner = *best;
		*best = s.requests.back();
		s.requests.pop_back();
		auto& t = *owner;
		if (!t.streamSourceKey || t.IsLoading() || !t.flags.bLoaded || t.streamMip == t.streamDemand || t.streamFade != 0.f)
		{
			t.streamRequested = false;
			continue;
		}
		const bool down = t.streamDemand > t.streamMip;
		const u32 hold = hold_for(t);
		if ((!down && (!upgrade_allowed(t) || now - t.streamLastVisible >= hold)) ||
			(down && now - t.streamLastVisible < hold && (t.streamStableDemand != t.streamDemand || now - t.streamDemandSince <= hold)))
		{
			t.streamRequested = false;
			continue;
		}
		s.owner = owner;
		s.key = t.streamSourceKey;
		const xr_string name = *t.cName;
		const u32 mip = t.streamDemand;
		s.active = true;
		s.done.store(false, std::memory_order_relaxed);
		try
		{
			s.worker.run(
				[name, mip, &s]()
				{
					s.result.start_async = timeGetTime();
					try
					{
						string_path path;
						if (source_key(name.c_str(), path) == s.key)
						{
							input_file input;
							dds_layout layout;
							if (open_layout(path, input, layout))
								create_product(input, layout, mip, s.result, true);
							else
								decoder_product(name.c_str(), path, mip, s.result, nullptr, true);
						}
						// The file may have changed while it was read.
						if (source_key(name.c_str(), path) != s.key)
							s.result.release();
					}
					catch (...)
					{
						// the result is invalid, so the adopt step stops streaming this source
						Msg("! [TEXTURE-STREAM] %s: reading mip %u failed; the texture keeps its loaded mips", name.c_str(), mip);
						s.result.release();
					}
					s.result.ready_async = timeGetTime();
					s.done.store(true, std::memory_order_release);
				});
		}
		catch (...)
		{
			Msg("! [TEXTURE-STREAM] %s: the streaming worker could not start", name.c_str());
			s.owner->streamRequested = false;
			s.owner.destroy();
			s.active = false;
			s.result.release();
			++s.failed;
		}
		break;
	}
}
void drain()
{
	auto& s = current();
	memory_report("drain_before");
	if (s.active)
	{
		s.worker.wait();
		s.result.release();
		s.result = product();
		s.owner->streamRequested = false;
		s.owner.destroy();
		s.active = false;
	}
	for (auto& t : s.requests)
		t->streamRequested = false;
	s.requests.clear();
	for (auto& t : s.residents)
	{
		t->streamTracked = false;
		if (t->streamFade != 0.f)
		{
			t->SetStreamMinLOD(0.f);
			t->streamFade = 0.f;
		}
	}
	s.residents.clear();
	for (auto& r : s.old)
		r.release();
	s.old.clear();
	s.next_issue = 0;
	burst_pending = true;
	s.queue_floor = 0.f;
	memory_report("drain_after");
	if (!perf_capture::enabled())
		return;
	Msg("[STREAM-HINTS] calls=%llu skipped=%llu bindings=%llu verified=%llu", s.hint_calls, s.hint_skips, s.hint_bindings, s.hint_verified);
	Msg("[STREAM-QUEUE] calls=%llu scans=%llu rejected=%llu verified=%llu", s.queue_calls, s.queue_scans, s.queue_rejects,
		s.queue_verified);
	Msg("[TEXTURE-STREAM] drain bases=%u base_bytes=%llu deferred_bytes=%llu upgrades=%u discarded=%u failed=%u downshifts=%u fallbacks=%u",
		bases.load(), base_bytes.load(), deferred_bytes.load(), s.completed, s.discarded, s.failed, s.downshifts, fallbacks.load());
}
bool contains_icase(LPCSTR haystack, LPCSTR needle)
{
	if (!haystack || !needle || !*needle)
		return false;
	const size_t nlen = std::strlen(needle);
	for (LPCSTR p = haystack; *p; ++p)
		if (_strnicmp(p, needle, nlen) == 0)
			return true;
	return false;
}

// UI atlases and icons (ui\...): modded ones (ui_icon_equipment) often ship mipmaps and would stream down
// to the 256 px base mip, so HUD and inventory icons blur or flicker. Found by Trohm (v0.7.8).
bool is_ui_texture(LPCSTR name)
{
	return _strnicmp(name, "ui\\", 3) == 0 || _strnicmp(name, "ui/", 3) == 0;
}

bool is_stream_excluded(LPCSTR name)
{
	if (is_ui_texture(name))
		return true;
	// 3DSS and optic bitmap reticles/crosshairs have fine lines that smear at the 256 px stream base mip.
	// Skip bump maps so weapon parts whose brand name happens to contain "crosshair" still stream.
	if (contains_icase(name, "_bump"))
		return false;
	if (contains_icase(name, "scope_reticles\\") || contains_icase(name, "scope_reticles/") ||
		contains_icase(name, "wpn_crosshair") || contains_icase(name, "\\crosshair_") || contains_icase(name, "/crosshair_") ||
		contains_icase(name, "addon_crosshair") || contains_icase(name, "holo_crosshair") || contains_icase(name, "crosshair_dot"))
		return true;
	// v0.7.7: also sight and reticle art, and the PiP scope's own textures (lens reflection, dirt, inside, heat map,
	// rain): the PiP pass samples them through surface_get() with no hint, and they sit under wpn\ beside streamed parts.
	return contains_icase(name, "\\sights\\") || contains_icase(name, "/sights/") || contains_icase(name, "reticle") ||
		contains_icase(name, "scope_utility\\") || contains_icase(name, "scope_utility/") || contains_icase(name, "fx\\svp_") ||
		contains_icase(name, "fx/svp_") || contains_icase(name, "\\dot") || contains_icase(name, "/dot") ||
		contains_icase(name, "red_dot");
}
} // namespace

ID3DBaseTexture* CTexture::TryLoadStreamBase(u32& bytes)
{
	using namespace texture_stream;
	// Disabled bump maps substitute their payloads in texture_load().
	if (!stream_on()) // streaming off: load the whole chain
		return nullptr;
	if (is_stream_excluded(*cName))
	{
		++fallbacks;
		if (perf_capture::enabled())
			Msg("[TEXTURE-STREAM-COVERAGE] path=original reason=%s name=%s", is_ui_texture(*cName) ? "ui_excluded" : "reticle_excluded", *cName);
		return nullptr;
	}
	string_path path;
	const bool disabledBump = texture_bump_replaced(path, *cName);
	input_file input;
	dds_layout layout;
	const u64 key = source_key(*cName, path);
	if (disabledBump || !key)
	{
		++fallbacks;
		if (perf_capture::enabled())
			Msg("[TEXTURE-STREAM-COVERAGE] path=original reason=%s name=%s",
				disabledBump ? "configured_replacement" : "missing_or_unstatable_source", *cName);
		return nullptr;
	}
	const bool direct = open_layout(path, input, layout);
	product base;
	u32 minimum = 0;
	u32 first = 0;
	u32 tops = ~0u;
	if (direct)
	{
		minimum = layout.cube ? 0u : (std::min)(u32(get_texture_load_lod(path)), layout.count - 1);
		tops = chain_tops(layout);
		// Full detail must be able to head a texture (else load whole: odd-sized bump maps); the base is moved
		// to a more detailed mip that can.
		if (!(tops >> minimum & 1))
		{
			++fallbacks;
			if (perf_capture::enabled())
				Msg("[TEXTURE-STREAM-COVERAGE] path=original reason=not_block_aligned width=%u height=%u name=%s",
					layout.mips[minimum].width, layout.mips[minimum].height, *cName);
			return nullptr;
		}
		first = snap_top(tops, layout.first_at_most(256, minimum), minimum);
		if (!create_product(input, layout, first, base, false))
		{
			++fallbacks;
			if (perf_capture::enabled())
				Msg("[TEXTURE-STREAM-COVERAGE] path=create_error format=%u width=%u height=%u name=%s", layout.format,
					layout.mips[first].width, layout.mips[first].height, *cName);
			return nullptr;
		}
	}
	else
	{
		if (!decoder_product(*cName, path, 0, base, &layout, false))
		{
			++fallbacks;
			return nullptr;
		}
		minimum = layout.cube ? 0u : (std::min)(u32(get_texture_load_lod(path)), layout.count - 1);
		first = base.mip;
	}
	streamMip = streamBaseMip = first;
	streamMinimumMip = minimum;
	streamTops = tops;
	streamDemand = minimum;
	streamSourceKey = key;
	streamStableDemand = minimum;
	streamDemandSince = timeGetTime();
	streamWidth = layout.mips[minimum].width;
	streamHeight = layout.mips[minimum].height;
	bytes = base.bytes;
	streamAccountedBytes = bytes;
	stream_live_bytes += bytes;
	++stream_live_surfaces;
	++bases;
	base_bytes += bytes;
	if (direct)
		deferred_bytes += layout.bytes_from(minimum) - bytes;
	if (perf_capture::enabled())
		Msg("[TEXTURE-STREAM-COVERAGE] path=%s mip=%u total_mips=%u arrays=%u dimension=%u format=%u base_bytes=%u full_bytes=%llu name=%s",
			direct ? "stream" : "decoder_stream", first, layout.count, layout.arrays, layout.dimension, layout.format, bytes,
			direct ? layout.bytes_from(minimum) : 0ull, *cName);
	return base.texture;
}
void CTexture::AdoptStreamTexture(ID3DBaseTexture* surface, ID3DShaderResourceView* view, u32 mip, u32 bytes, ID3DBaseTexture*& oldSurface,
	ID3DShaderResourceView*& oldView)
{
	stream_live_bytes.fetch_sub(streamAccountedBytes);
	streamAccountedBytes = bytes;
	stream_live_bytes += bytes;
	oldSurface = pSurface;
	oldView = m_pSRView;
	pSurface = surface;
	m_pSRView = view;
	desc_cache = nullptr;
	streamMip = mip;
	flags.MemoryUsage = (std::min)(bytes, 0x7ffffffu);
	TrueBytes = bytes; // v0.7.7 accounting (tex_res_dump, [TexVRAM])
}
void CTexture::SetStreamMinLOD(float lod)
{
	if (!pSurface)
		return;
	UINT misc = 0;
	texture_stream::visit_desc(pSurface, [&](const auto& d) { misc = d.MiscFlags; });
	if (misc & D3D11_RESOURCE_MISC_RESOURCE_CLAMP)
		HW.pContext->SetResourceMinLOD(pSurface, lod);
}
