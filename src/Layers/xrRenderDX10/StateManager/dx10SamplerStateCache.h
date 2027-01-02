#ifndef	dx10SamplerStateCache_included
#define	dx10SamplerStateCache_included
#pragma once


class dx10SamplerStateCache
{
public:
	enum
	{
		hInvalidHandle = 0xFFFFFFFF
	};

	//	State handle
	typedef u32 SHandle;
	typedef xr_vector<SHandle> HArray;
public:
	dx10SamplerStateCache();
	~dx10SamplerStateCache();

	void ClearStateArray();

	SHandle GetState(D3D_SAMPLER_DESC& desc);

	void VSApplySamplers(HArray& samplers);
	void PSApplySamplers(HArray& samplers);
	void GSApplySamplers(HArray& samplers);
#ifdef USE_DX11
	void HSApplySamplers(HArray& samplers);
	void DSApplySamplers(HArray& samplers);
	void CSApplySamplers(HArray& samplers);
#endif

	void SetMaxAnisotropy(u32 uiMaxAniso);
	void SetMipLODBias(float uiMipLODBias);

	//	Marks all device sample as unused
	void ResetDeviceState();
	void InvalidatePS();
#ifdef USE_DX11
	void InvalidateCS();
#endif

	//	Private declarations
private:
	typedef ID3DSamplerState IDeviceState;
	typedef D3D_SAMPLER_DESC StateDecs;

	struct StateVariant
	{
		IDeviceState* m_pState = nullptr;
		float m_mipLODBias = 0.0f;
		u32 m_maxAnisotropy = 1;
	};

	struct StateRecord
	{
		u32 m_crc;
		bool m_usesAnisotropy;
		// MRU first, active state at index 0. Four entries cover both scene/UI
		// biases at selected/1x AF, with bounded LRU eviction after user changes.
		StateVariant m_variants[4];
	};

private:
	void CreateState(StateDecs desc, IDeviceState** ppIState);
	void SelectVariant(StateRecord& rec);
	SHandle FindState(const StateDecs& desc, u32 StateCRC);

	bool PrepareSamplerStates(
		u32 stage,
		HArray& samplers,
		ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT],
		u32& uiMin,
		u32& uiMax
	);

	//	Private data
private:
	//	This must be cleared on device destroy
	xr_vector<StateRecord> m_StateArray;

	enum
	{
		eStageVS = 0,
		eStagePS = 1,
		eStageGS = 2,
		eStageHS = 3,
		eStageDS = 4,
		eStageCS = 5,
		eStageCount = 6
	};
	ID3DSamplerState* m_pBoundSamplers[eStageCount][D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u16 m_boundMask[eStageCount];

	u32 m_uiMaxAnisotropy;
	float m_uiMipLODBias;	
};

extern dx10SamplerStateCache SSManager;

#endif	//	dx10SamplerStateCache_included
