#include "stdafx.h"
#include "probe_scene.h"

#ifdef XR_RT

#include "../../xrRender/FBasicVisual.h"
#include "../../xrRender/FVisual.h"
#include "../../../xrEngine/Fmesh.h"
#include "../../xrRender/FProgressive.h"
#include "../../xrRender/FTreeVisual.h"
#include "../../../xrEngine/xrLevel.h"
#include "../../../xrCore/stream_reader.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace
{
const SPass* FirstPass(Shader* sh)
{
	ShaderElement* se = sh ? sh->E[0]._get() : nullptr;
	return se && !se->passes.empty() ? se->passes[0]._get() : nullptr;
}

CTexture* BaseTexture(const SPass& pass)
{
	const STextureList* list = pass.T._get();
	if (!list) return nullptr;
	if (pass.constants._get())
	{
		ref_constant c = pass.constants->get("s_base");
		if (c._get())
			for (const auto& t : *list)
				if (t.first == c->samp.index && t.second._get())
					return t.second._get();
	}
	for (const auto& t : *list)
	{
		CTexture* tex = t.second._get();
		if (tex && tex->cName.size() && !strstr(tex->cName.c_str(), "lmap#") && !strstr(tex->cName.c_str(), "$user$"))
			return tex;
	}
	return nullptr;
}

enum class Surface { Skip, Solid, AlphaTest, Blend };

// Skip: no deferred element, distortion only, depth-disabled sky/horizon/overlay shells
// (e.g. VAsgen's New Horizons 1m camera cylinder, Falling Stars aurora), or a blend that is
// no surface (light cones, darkening decals).
Surface SurfaceOf(Shader* sh)
{
	const SPass* pass = FirstPass(sh);
	if (!pass || sh->E[0]->flags.bDistort) return Surface::Skip;
	if (pass->state._get())
	{
		D3D_DEPTH_STENCIL_DESC dsd{};
		dsd.DepthEnable = TRUE;
		dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		dsd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		pass->state->state_code.UpdateDesc(dsd);
		// PassSET_ZB(false, false) records D3DRS_ZFUNC = D3DCMP_ALWAYS + ZWRITEENABLE = FALSE
		// rather than D3DRS_ZENABLE = FALSE (Blender_Recorder.cpp), so check both.
		if (!dsd.DepthEnable || (dsd.DepthFunc == D3D11_COMPARISON_ALWAYS && dsd.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ZERO))
			return Surface::Skip;

		D3D_BLEND_DESC bd{};
		bd.RenderTarget[0].BlendEnable = FALSE;
		pass->state->state_code.UpdateDesc(bd);
		const auto& rt = bd.RenderTarget[0];
		if (rt.BlendEnable && rt.DestBlend == D3D11_BLEND_INV_SRC_ALPHA && rt.SrcBlend == D3D11_BLEND_SRC_ALPHA) return Surface::Blend;
		if (rt.BlendEnable && !(rt.SrcBlend == D3D11_BLEND_ONE && rt.DestBlend == D3D11_BLEND_ZERO)) return Surface::Skip;
	}
	if (pass->ps._get() && pass->ps->cName.size() && strstr(pass->ps->cName.c_str(), "_aref")) return Surface::AlphaTest;
	return Surface::Solid;
}

template <typename T> struct ComHold
{
	T* p = nullptr;
	~ComHold() { _RELEASE(p); }
};

// One mesh of level.geom: a level mesh, or a tree shape that instances place.
struct Range
{
	u32 vb, vBase, vCount;
	u32 ib, iBase, iCount;
	CTexture* texture;
	Surface surface;
	float uvScale;
	u32 firstTriangle; // in the colour pass; u32(-1) = the range is broken
	bool ground = false; // drawn by the ground's shader
};

struct Vertices
{
	std::vector<float> positions; // xyz
	std::vector<float> uvs; // raw, see Range::uvScale; empty = none
	bool uvReady = false; // floats that need no scale
};

// Average colour and solid share of every triangle, from 64 points of its base texture. r, g, b, solid share in bytes.
bool TriangleColours(const std::vector<Range>& ranges, const std::vector<float>& uvs, std::vector<u32>& out)
{
	const UINT n = UINT(uvs.size() / 6);
	out.assign(n, 0xFF808080u);
	if (!n) return true;

	static const char source[] =
		"Texture2D<float4> T : register(t0);\n"
		"Buffer<float2> UV : register(t1);\n"
		"SamplerState S : register(s0);\n"
		"RWBuffer<uint> O : register(u0);\n"
		"cbuffer C : register(b0) { uint First; uint Count; uint Mode; uint Pad; };\n"
		"[numthreads(64, 1, 1)] void main(uint id : SV_DispatchThreadID) {\n"
		"  if (id >= Count) return;\n"
		"  uint k = (First + id) * 3;\n"
		"  float2 a = UV[k], b = UV[k + 1] - a, c = UV[k + 2] - a;\n"
		"  uint w, h, levels; T.GetDimensions(0, w, h, levels);\n"
		"  float texels = abs(b.x * c.y - b.y * c.x) * 0.5 * w * h;\n"
		"  float mip = max(0.5 * log2(max(texels, 1.0) / 64.0), 0.0);\n"
		"  if (Mode == 1) mip = min(mip, 1.0);\n" // coarse mips lose the holes of an alpha test
		"  float4 sum = 0;\n"
		"  [loop] for (uint i = 0; i < 64; ++i) {\n"
		"    float2 r = frac(0.5 + (i + 1) * float2(0.7548777, 0.5698403));\n"
		"    if (r.x + r.y > 1) r = 1 - r;\n"
		"    float4 t = T.SampleLevel(S, a + b * r.x + c * r.y, mip);\n"
		"    float solid = Mode == 0 ? 1 : Mode == 1 ? (t.a >= 200.0 / 255.0 ? 1 : 0) : saturate(t.a);\n"
		"    sum += float4(pow(saturate(t.rgb), 2.2) * solid, solid);\n"
		"  }\n"
		"  uint3 rgb = uint3(pow(saturate(sum.rgb / max(sum.a, 1e-3)), 1 / 2.2) * 255 + 0.5);\n"
		"  O[First + id] = rgb.r | rgb.g << 8 | rgb.b << 16 | uint(sum.a / 64 * 255 + 0.5) << 24;\n"
		"}\n";
	ComHold<ID3DBlob> blob, errors;
	if (FAILED(D3DCompile(source, sizeof(source) - 1, "triangle colours", nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob.p, &errors.p)))
	{
		Msg("! [RT] triangle colour shader: %s", errors.p ? static_cast<const char*>(errors.p->GetBufferPointer()) : "compile failed");
		return false;
	}
	ComHold<ID3D11ComputeShader> cs;
	HW.pDevice->CreateComputeShader(blob.p->GetBufferPointer(), blob.p->GetBufferSize(), nullptr, &cs.p);
	ComHold<ID3D11Buffer> in, buf, staging, cb;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = UINT(uvs.size() * sizeof(float));
	bd.Usage = D3D11_USAGE_IMMUTABLE;
	bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA data{uvs.data()};
	HW.pDevice->CreateBuffer(&bd, &data, &in.p);
	bd.ByteWidth = n * sizeof(u32);
	bd.Usage = D3D11_USAGE_DEFAULT;
	bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	data.pSysMem = out.data();
	HW.pDevice->CreateBuffer(&bd, &data, &buf.p);
	bd.Usage = D3D11_USAGE_STAGING;
	bd.BindFlags = 0;
	bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	HW.pDevice->CreateBuffer(&bd, nullptr, &staging.p);
	bd = {};
	bd.ByteWidth = 16;
	bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	HW.pDevice->CreateBuffer(&bd, nullptr, &cb.p);
	ComHold<ID3D11ShaderResourceView> uvView;
	D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
	vd.Format = DXGI_FORMAT_R32G32_FLOAT;
	vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	vd.Buffer.NumElements = n * 3;
	if (in.p) HW.pDevice->CreateShaderResourceView(in.p, &vd, &uvView.p);
	ComHold<ID3D11UnorderedAccessView> uav;
	D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
	ud.Format = DXGI_FORMAT_R32_UINT;
	ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	ud.Buffer.NumElements = n;
	if (buf.p) HW.pDevice->CreateUnorderedAccessView(buf.p, &ud, &uav.p);
	ComHold<ID3D11SamplerState> smp;
	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	HW.pDevice->CreateSamplerState(&sd, &smp.p);
	if (!cs.p || !uvView.p || !uav.p || !staging.p || !cb.p || !smp.p) return false;

	ID3D11DeviceContext* ctx = HW.pContext;
	ctx->CSSetShader(cs.p, nullptr, 0);
	ctx->CSSetShaderResources(1, 1, &uvView.p);
	ctx->CSSetUnorderedAccessViews(0, 1, &uav.p, nullptr);
	ctx->CSSetConstantBuffers(0, 1, &cb.p);
	ctx->CSSetSamplers(0, 1, &smp.p);
	for (const Range& r : ranges)
	{
		if (r.firstTriangle == u32(-1) || !r.texture) continue;
		ComHold<ID3DBaseTexture> surface;
		surface.p = r.texture->surface_get(); // loads it if needed
		ID3D11ShaderResourceView* srv = r.texture->get_SRView();
		if (!srv) continue;
		srv->GetDesc(&vd);
		if (vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) continue;
		const UINT c[4] = {r.firstTriangle, r.iCount / 3, UINT(r.surface) - UINT(Surface::Solid), 0};
		ctx->UpdateSubresource(cb.p, 0, nullptr, c, 0, 0);
		ctx->CSSetShaderResources(0, 1, &srv);
		ctx->Dispatch((c[1] + 63) / 64, 1, 1);
	}
	ID3D11ShaderResourceView* noSrv[2]{};
	ID3D11UnorderedAccessView* noUav = nullptr;
	ctx->CSSetShaderResources(0, 2, noSrv);
	ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
	ctx->CSSetShader(nullptr, nullptr, 0);
	ctx->CopyResource(staging.p, buf.p);
	D3D11_MAPPED_SUBRESOURCE map{};
	const bool read = SUCCEEDED(ctx->Map(staging.p, 0, D3D11_MAP_READ, 0, &map));
	if (read)
	{
		CopyMemory(out.data(), map.pData, n * sizeof(u32));
		ctx->Unmap(staging.p, 0);
	}
	RCache.Invalidate();
	return read;
}

// Every wanted vertex buffer's positions and first texture coordinates. Same layout as CRender::LoadBuffers.
bool ReadVertices(CStreamReader* geom, const std::vector<bool>& wanted, std::vector<Vertices>& out)
{
	CStreamReader* fs = geom->open_chunk(fsL_VB);
	if (!fs) return false;
	const u32 count = fs->r_u32();
	out.resize(count);
	const u32 declBytes = (MAXD3DDECLLENGTH + 1) * sizeof(D3DVERTEXELEMENT9);
	std::vector<u8> raw;
	for (u32 i = 0; i < count; ++i)
	{
		D3DVERTEXELEMENT9 decl[MAXD3DDECLLENGTH + 1];
		fs->r(decl, declBytes);
		fs->advance(-int(declBytes));
		fs->advance((D3DXGetDeclLength(decl) + 1) * sizeof(D3DVERTEXELEMENT9));
		const u32 vertices = fs->r_u32();
		const u32 stride = D3DXGetDeclVertexSize(decl, 0);
		int offset = -1, uvOffset = -1;
		bool uvFloat = false;
		for (const D3DVERTEXELEMENT9& e : decl)
		{
			if (e.Stream == 0xFF) break;
			if (e.Stream != 0 || e.UsageIndex != 0) continue;
			if (e.Usage == D3DDECLUSAGE_POSITION && (e.Type == D3DDECLTYPE_FLOAT3 || e.Type == D3DDECLTYPE_FLOAT4))
				offset = e.Offset;
			else if (e.Usage == D3DDECLUSAGE_TEXCOORD)
			{
				uvFloat = e.Type == D3DDECLTYPE_FLOAT2 || e.Type == D3DDECLTYPE_FLOAT3 || e.Type == D3DDECLTYPE_FLOAT4;
				if (uvFloat || e.Type == D3DDECLTYPE_SHORT2 || e.Type == D3DDECLTYPE_SHORT4) uvOffset = e.Offset;
			}
		}
		if (i >= wanted.size() || !wanted[i] || offset < 0)
		{
			fs->advance(int(vertices * stride));
			continue;
		}
		raw.resize(size_t(vertices) * stride);
		fs->r(raw.data(), vertices * stride);
		Vertices& o = out[i];
		o.uvReady = uvFloat;
		o.positions.resize(size_t(vertices) * 3);
		if (uvOffset >= 0) o.uvs.resize(size_t(vertices) * 2);
		for (u32 v = 0; v < vertices; ++v)
		{
			const u8* from = raw.data() + size_t(v) * stride;
			CopyMemory(&o.positions[size_t(v) * 3], from + offset, sizeof(float) * 3);
			if (uvOffset < 0) continue;
			float* uv = &o.uvs[size_t(v) * 2];
			if (uvFloat)
				CopyMemory(uv, from + uvOffset, sizeof(float) * 2);
			else
			{
				s16 tc[2];
				CopyMemory(tc, from + uvOffset, sizeof(tc));
				uv[0] = float(tc[0]);
				uv[1] = float(tc[1]);
			}
		}
	}
	fs->close();
	return true;
}

bool ReadIndices(CStreamReader* geom, const std::vector<bool>& wanted, std::vector<std::vector<u16>>& out)
{
	CStreamReader* fs = geom->open_chunk(fsL_IB);
	if (!fs) return false;
	const u32 count = fs->r_u32();
	out.resize(count);
	for (u32 i = 0; i < count; ++i)
	{
		const u32 indices = fs->r_u32();
		if (i >= wanted.size() || !wanted[i])
		{
			fs->advance(int(indices * 2));
			continue;
		}
		out[i].resize(indices);
		fs->r(out[i].data(), indices * 2);
	}
	fs->close();
	return true;
}

// The same for a triangle and its copy that faces the other way.
u64 TriangleKey(const float* positions, const u16* index)
{
	u64 sum = 0, mix = 0;
	for (int i = 0; i < 3; ++i)
	{
		u32 p[3];
		CopyMemory(p, positions + size_t(index[i]) * 3, sizeof(p));
		u64 h = 0xCBF29CE484222325ull;
		for (const u32 c : p) h = (h ^ (c == 0x80000000u ? 0 : c)) * 0x100000001B3ull;
		h ^= h >> 29;
		sum += h * 0x9E3779B97F4A7C15ull;
		mix ^= h;
	}
	return sum ^ mix;
}

bool FacesDown(const float* positions, const u16* index)
{
	const float *a = positions + size_t(index[0]) * 3, *b = positions + size_t(index[1]) * 3, *c = positions + size_t(index[2]) * 3;
	return (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]) < 0.f;
}

// Some levels (the Bar) hold all their ground twice, the copy facing down. It is never seen, but the ground is drawn below its
// triangles (parallax), and there the copy would be a lid on every dip: no sun, no light of the room.
bool IsGround(Shader* sh)
{
	if (!FirstPass(sh)) return false;
	for (const auto& pass : sh->E[0]->passes) // r2_terrain_z_prepass puts one before it
		if (pass->ps._get() && pass->ps->cName.size() && strstr(pass->ps->cName.c_str(), "deffer_terrain")) return true;
	return false;
}

// The flow map screenspace_wind.h moves leaves with, as the shaders see it. Empty = there is none.
std::vector<u32> WindWaves()
{
	static const char source[] =
		"Texture2D<float4> T : register(t0); SamplerState S : register(s0); RWBuffer<uint> O : register(u0);\n"
		"[numthreads(8, 8, 1)] void main(uint2 p : SV_DispatchThreadID) {\n"
		"  uint3 c = uint3(saturate(T.SampleLevel(S, (p + 0.5) / 256.0, 0).rgb) * 255 + 0.5);\n"
		"  O[p.y * 256 + p.x] = c.r | c.g << 8 | c.b << 16;\n"
		"}\n";
	std::vector<u32> out;
	string_path file;
	if (!FS.exist(file, "$game_textures$", "fx\\wind_wave", ".dds")) return out;
	ref_texture texture;
	texture.create("fx\\wind_wave");
	ComHold<ID3DBaseTexture> surface;
	surface.p = texture->surface_get(); // loads it if needed
	ID3D11ShaderResourceView* srv = texture->get_SRView();
	ComHold<ID3DBlob> blob, errors;
	if (!surface.p || !srv || FAILED(D3DCompile(source, sizeof(source) - 1, "wind waves", nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob.p, &errors.p))) return out;
	ComHold<ID3D11ComputeShader> cs;
	HW.pDevice->CreateComputeShader(blob.p->GetBufferPointer(), blob.p->GetBufferSize(), nullptr, &cs.p);
	ComHold<ID3D11Buffer> buf, staging;
	D3D11_BUFFER_DESC bd{256 * 256 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
	HW.pDevice->CreateBuffer(&bd, nullptr, &buf.p);
	bd = {256 * 256 * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
	HW.pDevice->CreateBuffer(&bd, nullptr, &staging.p);
	ComHold<ID3D11UnorderedAccessView> uav;
	D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
	ud.Format = DXGI_FORMAT_R32_UINT;
	ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	ud.Buffer.NumElements = 256 * 256;
	if (buf.p) HW.pDevice->CreateUnorderedAccessView(buf.p, &ud, &uav.p);
	ComHold<ID3D11SamplerState> smp;
	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	HW.pDevice->CreateSamplerState(&sd, &smp.p);
	if (!cs.p || !uav.p || !staging.p || !smp.p) return out;
	ID3D11DeviceContext* ctx = HW.pContext;
	ctx->CSSetShader(cs.p, nullptr, 0);
	ctx->CSSetShaderResources(0, 1, &srv);
	ctx->CSSetUnorderedAccessViews(0, 1, &uav.p, nullptr);
	ctx->CSSetSamplers(0, 1, &smp.p);
	ctx->Dispatch(32, 32, 1);
	ID3D11ShaderResourceView* noView = nullptr;
	ID3D11UnorderedAccessView* noTarget = nullptr;
	ctx->CSSetShaderResources(0, 1, &noView);
	ctx->CSSetUnorderedAccessViews(0, 1, &noTarget, nullptr);
	ctx->CSSetShader(nullptr, nullptr, 0);
	ctx->CopyResource(staging.p, buf.p);
	D3D11_MAPPED_SUBRESOURCE m{};
	if (FAILED(ctx->Map(staging.p, 0, D3D11_MAP_READ, 0, &m))) return out;
	const u32* from = static_cast<const u32*>(m.pData);
	out.assign(from, from + 256 * 256);
	ctx->Unmap(staging.p, 0);
	return out;
}

// How the game's shaders for this tree move it: blender_tree.cpp picks them, and only Screen Space Shaders' wind is followed.
ProbeTracer::Sway SwayOf(Shader* sh)
{
	const SPass* pass = FirstPass(sh);
	if (!RImplementation.o.ssfx_branches || !pass || !pass->vs._get() || !pass->vs->cName.size()) return ProbeTracer::Sway::None;
	const char* vs = pass->vs->cName.c_str();
	if (strstr(vs, "deffer_tree_branch")) return ProbeTracer::Sway::Branches;
	if (!strstr(vs, "deffer_tree") || strstr(vs, "deffer_tree_s_")) return ProbeTracer::Sway::None; // a wreck drawn as a tree
	return ProbeTracer::Sway::Trunk;
}

// Adds a range's triangles to the scene as up to two meshes: solid ones, and ones rays can pass through.
struct Builder
{
	ProbeTracer::Scene& scene;
	std::vector<ref_texture>& textures;
	const std::vector<float>& uvs; // of every range's corners
	std::unordered_map<CTexture*, u32> textureIndex;
	std::unordered_map<u64, std::pair<u32, u32>> placed; // vertex range already copied: first vertex, count
	std::unordered_set<u64> groundUp; // the ground's triangles that face up
	u32 seeThrough = 0, hiddenGround = 0;

	u32 TextureOf(const Range& r)
	{
		if (!r.texture) return ProbeTracer::kNoTexture;
		const auto known = textureIndex.find(r.texture);
		u32 index;
		if (known != textureIndex.end())
			index = known->second;
		else
		{
			if (textures.size() >= ProbeTracer::kMaxPictures) return ProbeTracer::kNoTexture;
			index = textureIndex[r.texture] = u32(textures.size());
			textures.push_back(r.texture);
		}
		return index | (r.surface == Surface::Blend ? ProbeTracer::kBlended : 0);
	}

	// every: a tree's leaves all stay, for mirror rays. true = they did not, or would not without it.
	bool Add(const Range& r, bool tree, bool every, const Vertices& from, const std::vector<u16>& idx, const std::vector<u32>& colours)
	{
		const u32 triangles = r.iCount / 3;
		const u16* index = idx.data() + r.iBase;
		const u32* colour = colours.data() + r.firstTriangle;
		const float* positions = &from.positions[size_t(r.vBase) * 3];
		// trunks use the leaf shader with a solid texture: those are normal solid meshes
		bool holes = false;
		if (r.surface != Surface::Solid)
		{
			u64 sum = 0;
			for (u32 t = 0; t < triangles; ++t) sum += colour[t] >> 24;
			holes = sum < u64(triangles) * 250;
		}

		std::vector<u32> solid, cut;
		std::unordered_set<u64> seen;
		if (holes) seen.reserve(triangles);
		for (u32 t = 0; t < triangles; ++t)
		{
			if (r.ground && FacesDown(positions, index + t * 3) && groundUp.count(TriangleKey(positions, index + t * 3)))
			{
				++hiddenGround;
				continue;
			}
			const u32 opacity = colour[t] >> 24;
			if (holes && opacity < 6) continue; // nothing there
			if (holes && !seen.insert(TriangleKey(positions, index + t * 3)).second) continue; // the other side of the same leaf
			(!holes || opacity >= 248 ? solid : cut).push_back(t);
		}
		// Testing every leaf a ray crosses costs more than the rest of the trace. A tree has enough leaves to settle it
		// here: it keeps as much leaf area as is solid, as whole leaves, and loses the others.
		const bool settle = tree && cut.size() >= 64;
		if (settle && !every)
		{
			float owed = 0.f;
			for (const u32 t : cut)
			{
				Fvector a, b, c, n;
				a.set(positions[index[t * 3] * 3], positions[index[t * 3] * 3 + 1], positions[index[t * 3] * 3 + 2]);
				b.set(positions[index[t * 3 + 1] * 3], positions[index[t * 3 + 1] * 3 + 1], positions[index[t * 3 + 1] * 3 + 2]);
				c.set(positions[index[t * 3 + 2] * 3], positions[index[t * 3 + 2] * 3 + 1], positions[index[t * 3 + 2] * 3 + 2]);
				b.sub(a);
				c.sub(a);
				const float area = n.crossproduct(b, c).magnitude();
				owed += area * float(colour[t] >> 24) / 255.f;
				if (owed < area * 0.5f) continue;
				owed -= area;
				solid.push_back(t);
			}
			cut.clear();
		}
		if (solid.empty() && cut.empty()) return false;

		u32 firstVertex;
		const u64 key = u64(r.vb) << 32 | r.vBase;
		const auto known = placed.find(key);
		if (known != placed.end() && known->second.second >= r.vCount)
			firstVertex = known->second.first;
		else
		{
			firstVertex = u32(scene.positions.size() / 3);
			scene.positions.insert(scene.positions.end(), positions, positions + size_t(r.vCount) * 3);
			placed[key] = {firstVertex, r.vCount};
			scene.loose.resize(scene.positions.size() / 3);
			if (tree && !from.uvs.empty())
				for (u32 v = 0; v < r.vCount; ++v) scene.loose[size_t(firstVertex) + v] = 1.f - from.uvs[(size_t(r.vBase) + v) * 2 + 1] * (from.uvReady ? 1.f : r.uvScale);
		}
		for (int pass = 0; pass < 2; ++pass)
		{
			const std::vector<u32>& list = pass ? cut : solid;
			if (list.empty()) continue;
			scene.meshes.push_back({firstVertex, r.vCount, u32(scene.indices.size()), u32(list.size() * 3), pass == 1});
			scene.meshTextures.push_back(TextureOf(r));
			for (const u32 t : list)
			{
				scene.indices.insert(scene.indices.end(), index + t * 3, index + t * 3 + 3);
				const u32 c = colour[t];
				scene.colours.push_back(ProbeTracer::TriangleColour(u8(c), u8(c >> 8), u8(c >> 16), pass ? u8(c >> 24) : 255, holes));
				u32 detail[4];
				ProbeTracer::Detail(positions + size_t(index[t * 3]) * 3, positions + size_t(index[t * 3 + 1]) * 3, positions + size_t(index[t * 3 + 2]) * 3,
				                    &uvs[(size_t(r.firstTriangle) + t) * 6], detail);
				scene.details.insert(scene.details.end(), detail, detail + 4);
			}
			if (pass) seeThrough += u32(list.size());
		}
		return settle;
	}
};

// The box from -1 to 1 that a door leaf is traced as.
void AddDoorModel(ProbeTracer::Scene& scene)
{
	const u32 firstVertex = u32(scene.positions.size() / 3), firstIndex = u32(scene.indices.size());
	for (int i = 0; i < 8; ++i)
		for (int axis = 0; axis < 3; ++axis) scene.positions.push_back(i >> axis & 1 ? 1.f : -1.f);
	for (const u16 i : {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5})
		scene.indices.push_back(i);
	scene.loose.resize(scene.positions.size() / 3);
	scene.colours.insert(scene.colours.end(), 12, ProbeTracer::TriangleColour(110, 105, 95, 255, true));
	scene.doorModel = u32(scene.models.size());
	scene.models.push_back({u32(scene.meshes.size()), 1});
	scene.meshes.push_back({firstVertex, 8, firstIndex, 36, false});
	scene.meshTextures.push_back(ProbeTracer::kNoTexture);
	scene.details.insert(scene.details.end(), 12 * 4, 0);
}
} // namespace

bool ProbeSurfaceHasHoles(Shader* shader) { return SurfaceOf(shader) == Surface::AlphaTest; }

bool ProbeSurface(Shader* shader, CTexture*& texture, bool& solid)
{
	const Surface surface = SurfaceOf(shader);
	if (surface == Surface::Skip) return false;
	texture = BaseTexture(*FirstPass(shader));
	solid = surface == Surface::Solid;
	return true;
}

bool CollectProbeScene(ProbeTracer::Scene& scene, std::vector<ref_texture>& textures)
{
	CTimer timer;
	timer.Start();
	std::unordered_map<ID3DVertexBuffer*, u32> vbIndex;
	std::unordered_map<ID3DIndexBuffer*, u32> ibIndex;
	for (u32 i = 0; i < u32(RImplementation.nVB.size()); ++i) vbIndex[RImplementation.nVB[i]] = i;
	for (u32 i = 0; i < u32(RImplementation.nIB.size()); ++i) ibIndex[RImplementation.nIB[i]] = i;

	std::vector<Range> level, trees; // trees: each shape once
	std::unordered_map<u64, std::vector<u32>> shapes; // tree shapes by their place in the buffers
	std::vector<std::pair<u32, const FTreeVisual*>> placedTrees;
	std::vector<bool> wantVb(RImplementation.nVB.size()), wantIb(RImplementation.nIB.size());
	u32 skipped = 0;
	for (dxRender_Visual* v : RImplementation.Visuals)
	{
		if (!v) continue;
		const bool tree = v->Type == MT_TREE_ST || v->Type == MT_TREE_PM;
		if (!tree && v->Type != MT_NORMAL && v->Type != MT_PROGRESSIVE) continue;
		Shader* sh = v->shader._get();
		const Surface surface = SurfaceOf(sh);
		if (surface == Surface::Skip) { ++skipped; continue; }
		const IRender_Mesh* mesh = tree ? static_cast<const IRender_Mesh*>(static_cast<const FTreeVisual*>(v)) : static_cast<const IRender_Mesh*>(static_cast<const Fvisual*>(v));
		// texture coordinates: 32 / 32768 a step (unpack_tc_base), trees 16 / 32768 (FTreeVisual_quant)
		Range r{0, mesh->vBase, mesh->vCount, 0, mesh->iBase, mesh->iCount, BaseTexture(*FirstPass(sh)), surface, tree ? 1.f / 2048.f : 1.f / 1024.f, u32(-1)};
		const FSlideWindowItem* swi = nullptr;
		if (v->Type == MT_PROGRESSIVE) swi = &static_cast<const FProgressive*>(v)->slide_windows();
		if (v->Type == MT_TREE_PM) swi = static_cast<const FTreeVisual_PM*>(v)->slide_windows();
		if (swi && swi->count && swi->sw)
		{
			r.vCount = swi->sw[0].num_verts;
			r.iBase += swi->sw[0].offset;
			r.iCount = swi->sw[0].num_tris * 3u;
		}
		r.iCount -= r.iCount % 3;
		const auto vb = vbIndex.find(mesh->p_rm_Vertices);
		const auto ib = ibIndex.find(mesh->p_rm_Indices);
		if (vb == vbIndex.end() || ib == ibIndex.end() || !r.vCount || !r.iCount) { ++skipped; continue; }
		r.vb = vb->second;
		r.ib = ib->second;
		wantVb[r.vb] = wantIb[r.ib] = true;
		if (!tree)
		{
			r.ground = IsGround(sh);
			level.push_back(r);
			continue;
		}
		std::vector<u32>& same = shapes[(u64(r.ib) << 32 | r.iBase) ^ u64(r.vb) << 48];
		u32 shape = u32(-1);
		for (const u32 s : same)
			if (trees[s].vb == r.vb && trees[s].ib == r.ib && trees[s].vBase == r.vBase && trees[s].iBase == r.iBase && trees[s].iCount == r.iCount && trees[s].texture == r.texture && trees[s].surface == r.surface)
				shape = s;
		if (shape == u32(-1))
		{
			shape = u32(trees.size());
			same.push_back(shape);
			trees.push_back(r);
		}
		placedTrees.push_back({shape, static_cast<const FTreeVisual*>(v)});
	}

	std::vector<Vertices> vertices;
	std::vector<std::vector<u16>> indices;
	CStreamReader* geom = FS.rs_open("$level$", "level.geom");
	if (!geom)
	{
		Msg("! [RT] level.geom could not be opened");
		return false;
	}
	const bool read = ReadVertices(geom, wantVb, vertices) && ReadIndices(geom, wantIb, indices);
	FS.r_close(geom);
	if (!read)
	{
		Msg("! [RT] the level geometry could not be read");
		return false;
	}
	const float readMs = timer.GetElapsed_ms_f();

	std::vector<Range> ranges(level); // level meshes first, then the tree shapes
	ranges.insert(ranges.end(), trees.begin(), trees.end());
	std::vector<float> uvs;
	for (Range& r : ranges)
	{
		const Vertices& from = vertices[r.vb];
		const std::vector<u16>& idx = indices[r.ib];
		if (u64(r.vBase) + r.vCount > from.positions.size() / 3 || u64(r.iBase) + r.iCount > idx.size() ||
		    *std::max_element(idx.begin() + r.iBase, idx.begin() + r.iBase + r.iCount) >= r.vCount)
		{
			++skipped;
			continue;
		}
		r.firstTriangle = u32(uvs.size() / 6);
		if (from.uvs.empty()) r.texture = nullptr; // stays grey
		const float scale = from.uvReady ? 1.f : r.uvScale;
		for (u32 i = 0; i < r.iCount; ++i)
		{
			const size_t at = (size_t(r.vBase) + idx[r.iBase + i]) * 2;
			uvs.push_back(from.uvs.empty() ? 0.f : from.uvs[at] * scale);
			uvs.push_back(from.uvs.empty() ? 0.f : from.uvs[at + 1] * scale);
		}
	}
	std::vector<u32> colours;
	if (!TriangleColours(ranges, uvs, colours))
	{
		Msg("! [RT] the triangle colours could not be made");
		return false;
	}
	const float colourMs = timer.GetElapsed_ms_f() - readMs;

	Builder builder{scene, textures, uvs};
	const auto add = [&](const Range& r, bool tree, bool every = false) {
		return r.firstTriangle != u32(-1) && builder.Add(r, tree, every, vertices[r.vb], indices[r.ib], colours);
	};
	for (const Range& r : ranges)
	{
		if (!r.ground || r.firstTriangle == u32(-1)) continue;
		const float* positions = &vertices[r.vb].positions[size_t(r.vBase) * 3];
		const u16* index = indices[r.ib].data() + r.iBase;
		for (u32 i = 0; i < r.iCount; i += 3)
			if (!FacesDown(positions, index + i)) builder.groundUp.insert(TriangleKey(positions, index + i));
	}
	for (size_t i = 0; i < level.size(); ++i) add(ranges[i], false);
	if (scene.meshes.empty()) return false;
	scene.models.push_back({0, u32(scene.meshes.size())});
	scene.instances.push_back({0, {{1.f, 0.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}, {0.f, 0.f, 1.f, 0.f}}});
	std::vector<u32> modelOf(trees.size(), 0), leavesOf(trees.size(), 0); // 0 = none
	u32 shapeCount = 0, leafTriangles = 0;
	for (size_t i = 0; i < trees.size(); ++i)
	{
		const u32 first = u32(scene.meshes.size());
		const bool settled = add(ranges[level.size() + i], true);
		if (scene.meshes.size() == first) continue;
		modelOf[i] = u32(scene.models.size());
		scene.models.push_back({first, u32(scene.meshes.size()) - first});
		++shapeCount;
		if (!settled) continue;
		const u32 leaves = u32(scene.meshes.size()), before = u32(scene.colours.size());
		add(ranges[level.size() + i], true, true);
		leavesOf[i] = u32(scene.models.size());
		scene.models.push_back({leaves, u32(scene.meshes.size()) - leaves});
		leafTriangles += u32(scene.colours.size()) - before;
	}
	u32 swaying = 0;
	for (const auto& t : placedTrees)
	{
		if (!modelOf[t.first]) continue;
		const Fmatrix& m = t.second->tree_xform();
		scene.instances.push_back({modelOf[t.first], {{m.i.x, m.j.x, m.k.x, m.c.x}, {m.i.y, m.j.y, m.k.y, m.c.y}, {m.i.z, m.j.z, m.k.z, m.c.z}}});
		ProbeTracer::Instance& tree = scene.instances.back();
		tree.sway = SwayOf(t.second->shader._get());
		if (tree.sway != ProbeTracer::Sway::None)
		{
			const Range& r = trees[t.first];
			const std::vector<float>& p = vertices[r.vb].positions;
			float low = FLT_MAX, high = -FLT_MAX;
			for (size_t v = size_t(r.vBase) * 3; v < (size_t(r.vBase) + r.vCount) * 3; v += 3)
			{
				const float h = m.i.y * p[v] + m.j.y * p[v + 1] + m.k.y * p[v + 2]; // above the root, as the shaders count it
				low = _min(low, h);
				high = _max(high, h);
			}
			ProbeTracer::LeanOf(low, high, tree.lean);
			++swaying;
		}
		if (!leavesOf[t.first]) continue;
		scene.instances.back().rays = ProbeTracer::kLightRays;
		ProbeTracer::Instance leaves = scene.instances.back();
		leaves.model = leavesOf[t.first];
		leaves.rays = ProbeTracer::kLeafRays;
		scene.instances.push_back(leaves);
	}
	if (swaying) scene.waves = WindWaves();
	AddDoorModel(scene);
	Msg("* [RT] level read: %u meshes, %u tree shapes placed %u times, %u triangles (%u let light through, %u in trees for reflections only), %u of %u ground triangles left out as hidden copies, %u meshes skipped; file %.0f ms, colours %.0f ms, sorting %.0f ms",
	    scene.models[0].meshCount, shapeCount, u32(placedTrees.size()), u32(scene.colours.size()), builder.seeThrough, leafTriangles, builder.hiddenGround, u32(builder.groundUp.size()) + builder.hiddenGround, skipped,
	    readMs, colourMs, timer.GetElapsed_ms_f() - readMs - colourMs);
	return true;
}

#endif
