#include "stdafx.h"
#include "dx10SamplerStateCache.h"

#include "../dx10StateUtils.h"

using dx10StateUtils::operator==;

// fps audit tally, one shared counter across every shader-stage sampler apply, read by the overlay
extern int ps_r__svp_stats;

dx10SamplerStateCache SSManager;

dx10SamplerStateCache::dx10SamplerStateCache():
	m_uiMaxAnisotropy(1), m_uiMipLODBias(0.0f)
{
	static const int iMaxRSStates = 10;
	m_StateArray.reserve(iMaxRSStates);
	ResetDeviceState();
}

dx10SamplerStateCache::~dx10SamplerStateCache()
{
	ClearStateArray();
}

dx10SamplerStateCache::SHandle dx10SamplerStateCache::GetState(D3D_SAMPLER_DESC& desc)
{
	SHandle hResult;

	//	MaxAnisitropy is reset by ValidateState if not aplicable
	//	to the filter mode used.
	desc.MaxAnisotropy = m_uiMaxAnisotropy;
	desc.MipLODBias = m_uiMipLODBias;
	dx10StateUtils::ValidateState(desc);

	u32 crc = dx10StateUtils::GetHash(desc);

	hResult = FindState(desc, crc);

	if (hResult == hInvalidHandle)
	{
		StateRecord rec;
		rec.m_crc = crc;
		rec.m_usesAnisotropy = desc.Filter == D3D_FILTER_ANISOTROPIC ||
			desc.Filter == D3D_FILTER_COMPARISON_ANISOTROPIC;
		rec.m_variants[0].m_mipLODBias = desc.MipLODBias;
		rec.m_variants[0].m_maxAnisotropy = desc.MaxAnisotropy;
		CreateState(desc, &rec.m_variants[0].m_pState);
		hResult = m_StateArray.size();
		m_StateArray.push_back(rec);
	}

	return hResult;
}

void dx10SamplerStateCache::CreateState(StateDecs desc, IDeviceState** ppIState)
{
	CHK_DX(HW.pDevice->CreateSamplerState( &desc, ppIState));
}

dx10SamplerStateCache::SHandle dx10SamplerStateCache::FindState(const StateDecs& desc, u32 StateCRC)
{
	u32 res = 0xffffffff;
	u32 i = 0;
	for (; i < m_StateArray.size(); ++i)
	{
		if (m_StateArray[i].m_crc == StateCRC)
		{
			StateDecs descCandidate;
			m_StateArray[i].m_variants[0].m_pState->GetDesc(&descCandidate);
			if (descCandidate == desc)
				//return i;
				//	TEST
			{
				//return i;
				res = i;
				break;
			}
			//else
			//{
			//	VERIFY(0);
			//}
		}
	}

	return res != 0xffffffff ? i : (u32)hInvalidHandle;
}

void dx10SamplerStateCache::ClearStateArray()
{
	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		for (auto& variant : m_StateArray[i].m_variants)
			_RELEASE(variant.m_pState);
	}

	m_StateArray.clear_not_free();
	ResetDeviceState();
}

bool dx10SamplerStateCache::PrepareSamplerStates(
	u32 stage,
	HArray& samplers,
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT],
	u32& uiMin,
	u32& uiMax
)
{
	if (samplers.empty() && m_boundMask[stage] == 0)
		return false;

	ID3DSamplerState** bound = m_pBoundSamplers[stage];
	const u32 count = samplers.size();
	u32 first = D3D_COMMONSHADER_SAMPLER_SLOT_COUNT;
	u32 last = 0;
	u16 newMask = 0;

	for (u32 i = 0; i < D3D_COMMONSHADER_SAMPLER_SLOT_COUNT; ++i)
	{
		ID3DSamplerState* target = nullptr;
		if (i < count && samplers[i] != hInvalidHandle)
		{
			VERIFY(samplers[i] < m_StateArray.size());
			target = m_StateArray[samplers[i]].m_variants[0].m_pState;
		}
		pSS[i] = target;
		if (target)
			newMask |= static_cast<u16>(1u << i);
		if (bound[i] != target)
		{
			bound[i] = target;
			if (first == D3D_COMMONSHADER_SAMPLER_SLOT_COUNT)
				first = i;
			last = i;
		}
	}

	m_boundMask[stage] = newMask;
	if (first == D3D_COMMONSHADER_SAMPLER_SLOT_COUNT)
		return false;

	uiMin = first;
	uiMax = last;
	return true;
}

void dx10SamplerStateCache::VSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStageVS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->VSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}

void dx10SamplerStateCache::PSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStagePS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->PSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}

void dx10SamplerStateCache::GSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStageGS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->GSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}

#ifdef USE_DX11
void dx10SamplerStateCache::HSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStageHS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->HSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}

void dx10SamplerStateCache::DSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStageDS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->DSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}

void dx10SamplerStateCache::CSApplySamplers(HArray& samplers)
{
	ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	u32 uiMin, uiMax;
	if (!PrepareSamplerStates(eStageCS, samplers, pSS, uiMin, uiMax))
		return;
	if (ps_r__svp_stats) ++svp_counters.sampler_set;
	HW.pContext->CSSetSamplers(uiMin, uiMax - uiMin + 1, &pSS[uiMin]);
}
#endif


void dx10SamplerStateCache::SetMaxAnisotropy(u32 uiMaxAniso)
{
	clamp(uiMaxAniso, (u32)1, (u32)16);

	if (m_uiMaxAnisotropy == uiMaxAniso)
		return;

	m_uiMaxAnisotropy = uiMaxAniso;

	for (auto& rec : m_StateArray)
		SelectVariant(rec);
}

void dx10SamplerStateCache::SetMipLODBias(float uiMipLODBias)
{
    if (m_uiMipLODBias == uiMipLODBias)
        return;

    m_uiMipLODBias = uiMipLODBias;

    for (auto& rec : m_StateArray)
        SelectVariant(rec);
}

void dx10SamplerStateCache::SelectVariant(StateRecord& rec)
{
    // Match ValidateState's effective AF. Point/linear samplers must not gain
    // redundant variants when the renderer enables/disables anisotropy.
    const u32 anisotropy = rec.m_usesAnisotropy ? m_uiMaxAnisotropy : 1;
    const u32 count = sizeof(rec.m_variants) / sizeof(rec.m_variants[0]);
    for (u32 i = 0; i < count; ++i)
    {
        const StateVariant selected = rec.m_variants[i];
        if (selected.m_pState && selected.m_mipLODBias == m_uiMipLODBias &&
            selected.m_maxAnisotropy == anisotropy)
        {
            // Transfer our owned references without AddRef/Release on hits.
            for (u32 j = i; j > 0; --j) rec.m_variants[j] = rec.m_variants[j - 1];
            rec.m_variants[0] = selected;
            return;
        }
    }

    StateDecs desc;
    rec.m_variants[0].m_pState->GetDesc(&desc);
    desc.MipLODBias = m_uiMipLODBias;
    desc.MaxAnisotropy = anisotropy;
    dx10StateUtils::ValidateState(desc);

    // Create before eviction. Cache hits perform no descriptor queries or
    // device calls; misses keep at most four owned states per stable handle.
    StateVariant next;
    next.m_mipLODBias = m_uiMipLODBias;
    next.m_maxAnisotropy = anisotropy;
    CreateState(desc, &next.m_pState);
    _RELEASE(rec.m_variants[count - 1].m_pState);
    for (u32 j = count - 1; j > 0; --j) rec.m_variants[j] = rec.m_variants[j - 1];
    rec.m_variants[0] = next;
}


static ID3DSamplerState* const kInvalidBoundSampler = reinterpret_cast<ID3DSamplerState*>(static_cast<uintptr_t>(-1));

void dx10SamplerStateCache::InvalidatePS()
{
	for (int i = 0; i < D3D_COMMONSHADER_SAMPLER_SLOT_COUNT; ++i)
		m_pBoundSamplers[eStagePS][i] = kInvalidBoundSampler;
	m_boundMask[eStagePS] = 0xFFFFu;
}

#ifdef USE_DX11
void dx10SamplerStateCache::InvalidateCS()
{
	for (int i = 0; i < D3D_COMMONSHADER_SAMPLER_SLOT_COUNT; ++i)
		m_pBoundSamplers[eStageCS][i] = kInvalidBoundSampler;
	m_boundMask[eStageCS] = 0xFFFFu;
}
#endif

void dx10SamplerStateCache::ResetDeviceState()
{
	for (int s = 0; s < eStageCount; ++s)
	{
		for (int i = 0; i < D3D_COMMONSHADER_SAMPLER_SLOT_COUNT; ++i)
			m_pBoundSamplers[s][i] = kInvalidBoundSampler;
		m_boundMask[s] = 0xFFFFu;
	}
}
