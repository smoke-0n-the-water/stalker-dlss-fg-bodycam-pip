#ifndef SH_TEXTURE_H
#define SH_TEXTURE_H
#pragma once

#include "../../xrCore/xr_resource.h"
#include "reticle_glow_settings.h"

class ENGINE_API CAviPlayerCustom;
class CTheoraSurface;
class CGIFAnimationPlayer;

class ECORE_API CTexture : public xr_resource_named
{
public:
	//	Since DX10 allows up to 128 unique textures, 
	//	distance between enum values should be at leas 128
	enum ResourceShaderType //	Don't change this since it's hardware-dependent
	{
		rstPixel = 0,
		//	Default texture offset
		rstVertex = D3DVERTEXTEXTURESAMPLER0,
		rstGeometry = rstVertex + 256,
		rstHull = rstGeometry + 256,
		rstDomain = rstHull + 256,
		rstCompute = rstDomain + 256,
		rstInvalid = rstCompute + 256
	};

public:
	void __stdcall apply_load(u32 stage);
	void __stdcall apply_theora(u32 stage);
	void __stdcall apply_avi(u32 stage);
	void __stdcall apply_seq(u32 stage);
    void __stdcall apply_gif(u32 stage);
	void __stdcall apply_normal(u32 stage);

#if defined(USE_DX10) || defined(USE_DX11)
    std::atomic<bool> loadQueued{false};
#ifdef USE_DX11
    // Texture reuse across a level change: the source this load read, 0 when it cannot be reused.
    u64 transitionSourceKey = 0;
    u64 ReuseSourceKey() const;
    // Texture streaming (dx11TextureStreaming.inl). Published with the initial load;
    // subsequent changes are render-thread only. Mips index the full source chain.
    u64 streamSourceKey = 0; // 0: not streamed
    u32 streamAccountedBytes = 0;
    u32 streamMip = 0; // most detailed resident mip
    u32 streamMinimumMip = 0;
    u32 streamBaseMip = 0;
    u32 streamDemand = 0;
    u32 streamStableDemand = 0;
    u32 streamDemandSince = 0;
    u32 streamWidth = 0;
    u32 streamHeight = 0;
    u32 streamTops = ~0u; // bit m: mip m can head a texture (block-compressed: width and height multiples of 4)
    u32 streamHintFrame = 0;
    u32 streamLastVisible = 0;
    u32 streamFadeStart = 0;
    float streamPriority = 0.f;
    float streamFade = 0.f; // MinLOD fade: >0 from this LOD down to 0, <0 from 0 up to -streamFade
    bool streamTracked = false;
    bool streamRequested = false;
    bool streamTopPriority = false; // grass, terrain and animated models (r__tex_stream_priority): queue first, held longer
    ID3DBaseTexture* TryLoadStreamBase(u32& bytes);
    void AdoptStreamTexture(ID3DBaseTexture* surface, ID3DShaderResourceView* view,
        u32 mip, u32 bytes, ID3DBaseTexture*& oldSurface, ID3DShaderResourceView*& oldView);
    void SetStreamMinLOD(float lod);
    void CancelStreaming();
    void stream_request();
#endif

    // r__tex_holder_diag: where this texture was first created (return addresses captured in
    // CResourceManager::_CreateTexture) and the level generation then (0 = before the first level).
    void* DiagFrames[28] = {};
    u16 DiagFrameCount = 0;
    u16 DiagLevelGen = 0;
#endif
    bool IsLoading() const {
#if defined(USE_DX10) || defined(USE_DX11)
        if(loadQueued.load(std::memory_order_acquire)) return true;
#endif
        return bLoading.load(std::memory_order_acquire);
    }
	void Preload();
	void Load();
	void PostLoad();
	void Unload(void);
	//	void								Apply			(u32 dwStage);

	void surface_set(ID3DBaseTexture* surf);
	ID3DBaseTexture* surface_get();
	// Exchanges surfaces and views with another render target texture, without
	// creating views. Shaders bound by name then read the other storage.
	bool surface_is(const ID3DBaseTexture* surf) const { return pSurface == surf; }
	void surface_swap(CTexture& other);
#if defined(USE_DX10) || defined(USE_DX11)
	// Fast alias bind: reuses an already-created SRV without recreating D3D11 views or calling GetDesc when knownDesc is supplied.
	void bind_existing_view(ID3DBaseTexture* surf, ID3DShaderResourceView* view, const D3D_TEXTURE2D_DESC* knownDesc = nullptr);
#endif

	IC BOOL isUser() { return flags.bUser; }
	IC u32 get_Width()
	{
		desc_enshure();
#ifdef USE_DX11
		if (streamAccountedBytes) return streamWidth; // a streamed texture reports its full size
#endif
		return desc.Width;
	}

	IC u32 get_Height()
	{
		desc_enshure();
#ifdef USE_DX11
		if (streamAccountedBytes) return streamHeight;
#endif
		return desc.Height;
	}

	// Cached resource desc, no wait: desc is refreshed synchronously in surface_set()
	// whenever pSurface changes, so a loaded texture's desc is already current here.
	IC const D3D_TEXTURE2D_DESC& get_desc_nowait() const { return desc; }

	void video_Sync(u32 _time) { m_play_time = _time; }
	void video_Play(BOOL looped, u32 _time = 0xFFFFFFFF);
	void video_Pause(BOOL state);
	void video_Stop();
	BOOL video_IsPlaying();

	CTexture();
	virtual ~CTexture();

#if defined(USE_DX10) || defined(USE_DX11)
	ID3DShaderResourceView*				get_SRView() {return m_pSRView;}
	void								view_set(ID3DBaseTexture* surf, ID3DShaderResourceView* view);
#endif	//	USE_DX10

private:
	IC void wait_for_loading() const { while (IsLoading()){SwitchToThread();} }
	IC BOOL desc_valid() { wait_for_loading(); return pSurface==desc_cache; }
	IC void desc_enshure() { wait_for_loading(); if (!desc_valid()) desc_update(); }
	void desc_update();
#if defined(USE_DX10) || defined(USE_DX11)
	void								Apply			(u32 dwStage);
	void								ProcessStaging();
	D3D_USAGE							GetUsage();
#endif	//	USE_DX10

	//	Class data
public: //	Public class members (must be encapsulated furthur)
	struct
	{
		u32 bLoaded : 1;
		u32 bUser : 1;
		u32 seqCycles : 1;
		u32 MemoryUsage : 27;
#if defined(USE_DX10) || defined(USE_DX11)
		u32					bLoadedAsStaging: 1;
#endif	//	USE_DX10
	} flags;
	std::atomic<bool> bLoading{ false };

    u32 dwLastUsedFrame = 0; // frame index of last Apply() call — used for eviction
    u32 dwLastUsedTime = 0; // Device.dwTimeGlobal of last Apply() call, used by VRAM pressure relief

    // Phase 0 accounting: true bytes of the created 2D resource at its actual mip count/LOD,
    // computed in surface_set(). Independent of flags.MemoryUsage (a legacy 27-bit estimate from
    // the file's on-disk size that overcounts); 0 for non-2D resources (video/seq/gif surfaces).
    u64 TrueBytes = 0;
    // Set by owners that copy the surface instead of applying it, eviction skips these
    bool bNoEvict = false;

	xr_delegate<void(u32)> bind;


	CAviPlayerCustom* pAVI;
	CTheoraSurface* pTheora;
	float m_material;
	shared_str m_bumpmap;

	bool m_is_hot = false;		//--DSR-- HeatVision
	bool m_is_glowing = false;	//--DSR-- SilencerOverheat

#if RENDER == R_R4
	// Reticle atlas metadata follows this resource's lifetime.
	ReticleGlowMetadata reticle_glow;
#endif

	union
	{
		u32 m_play_time; // sync theora time
		u32 seqMSPF; // Sequence data milliseconds per frame
	};

private:
	ID3DBaseTexture* pSurface;
	// Sequence data
	xr_vector<ID3DBaseTexture*> seqDATA;

	// Description
	ID3DBaseTexture* desc_cache;
	D3D_TEXTURE2D_DESC desc;

    CGIFAnimationPlayer* gifPlayer;

#if defined(USE_DX10) || defined(USE_DX11)
	ID3DShaderResourceView*			m_pSRView;
	// Sequence view data
	xr_vector<ID3DShaderResourceView*>m_seqSRView;
#endif	//	USE_DX10
};

struct resptrcode_texture : public resptr_base<CTexture>
{
	void create(LPCSTR _name);
	void destroy() { _set(NULL); }
	shared_str bump_get() { while (_get() && _get()->IsLoading()) { SwitchToThread(); }return _get()->m_bumpmap; }
	bool bump_exist() { while (_get() && _get()->IsLoading()) { SwitchToThread(); }return 0!=bump_get().size(); }
};

typedef resptr_core<CTexture, resptrcode_texture>
ref_texture;

#ifdef USE_DX11
struct Shader;
namespace texture_stream {
    void hint(Shader* shader, float ssa, bool hud = false, bool character = false); // hud: full detail; HUD and scope-pass hints go first
    void set_grass_pass(bool active); // textures bound in between belong to grass (r__tex_stream_priority)
    void request(const ref_texture& texture);
    void tick();
    void drain(); // join/cancel only at load/unload boundaries, never in Apply
}
#endif

#endif
