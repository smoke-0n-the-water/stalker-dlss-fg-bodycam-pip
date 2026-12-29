#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DlssD3D12.h"
#include "../../../sdk/DLSS/include/nvsdk_ngx.h"
#include "../../../sdk/DLSS/include/nvsdk_ngx_helpers.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dlss
{
namespace
{
// Mirrors dlss::Quality token IDs from DlssTemporal.h:
// 0=Off, 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=UltraPerformance, 6=UltraQuality.
constexpr int kQualityDLAA = 1;
constexpr int kQualityQuality = 2;
constexpr int kQualityBalanced = 3;
constexpr int kQualityPerformance = 4;
constexpr int kQualityUltraPerformance = 5;
constexpr int kQualityUltraQuality = 6;
constexpr float kUltraQualityRatio = 1.3f;

// Mirrors dlss::Preset values from DlssTemporal.h (F is deprecated in runtime 310.9.1).
bool IsValidPreset(int preset)
{
    return preset == NVSDK_NGX_DLSS_Hint_Render_Preset_Default ||
        preset == NVSDK_NGX_DLSS_Hint_Render_Preset_J ||
        preset == NVSDK_NGX_DLSS_Hint_Render_Preset_K ||
        preset == NVSDK_NGX_DLSS_Hint_Render_Preset_L ||
        preset == NVSDK_NGX_DLSS_Hint_Render_Preset_M;
}

NVSDK_NGX_PerfQuality_Value NgxQuality(int quality)
{
    switch (quality)
    {
    case kQualityQuality:
    case kQualityUltraQuality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case kQualityBalanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
    case kQualityPerformance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case kQualityUltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    default: return NVSDK_NGX_PerfQuality_Value_DLAA;
    }
}

uint32_t ScaledDim(uint32_t displayDim, float ratio)
{
    return (std::max)(1u, static_cast<uint32_t>(std::lround(static_cast<double>(displayDim) / ratio)));
}
} // namespace

D3D12Backend::~D3D12Backend()
{
    Shutdown();
}

void D3D12Backend::RecordError(const char* stage, unsigned result, std::string* failReason) const
{
    char buffer[256]{};
    snprintf(buffer, sizeof(buffer), "%s (0x%08X)", stage, result);
    m_lastError = buffer;
    if (failReason) *failReason = m_lastError;
    if (m_log) m_log(stage, result);
}

bool D3D12Backend::Check(unsigned result, const char* stage, std::string* failReason) const
{
    if (NVSDK_NGX_SUCCEED(static_cast<NVSDK_NGX_Result>(result))) return true;
    RecordError(stage, result, failReason);
    return false;
}

bool D3D12Backend::Initialize(ID3D12Device* device, const wchar_t* dataPath, std::string* failReason)
{
    if (failReason) failReason->clear();
    if (m_initialized && m_device.Get() == device) return m_params != nullptr;
    Shutdown();
    m_lastError.clear();

    if (!device || !dataPath || !*dataPath)
    {
        RecordError("DLSS DX12 initialization requires a D3D12 device and a valid cache path",
            static_cast<unsigned>(E_INVALIDARG), failReason);
        return false;
    }

    m_device = device;
    // Stable project identifier shared with D3D11Backend (not a borrowed NVIDIA app ID).
    const NVSDK_NGX_Result initResult = NVSDK_NGX_D3D12_Init_with_ProjectID(
        "6f27fb13-3c63-4b18-8f66-503897a6aabe",
        NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        "xray-monolith",
        dataPath,
        m_device.Get(),
        nullptr,
        NVSDK_NGX_Version_API);
    if (!Check(static_cast<unsigned>(initResult), "NGX D3D12 initialization", failReason))
    {
        // Init did not succeed; release our device ref without calling Shutdown1.
        m_device.Reset();
        return false;
    }
    m_initialized = true;

    const NVSDK_NGX_Result capResult = NVSDK_NGX_D3D12_GetCapabilityParameters(&m_params);
    if (!Check(static_cast<unsigned>(capResult), "NGX D3D12 capabilities", failReason))
    {
        Shutdown();
        return false;
    }

    int available = 0;
    const NVSDK_NGX_Result availResult = m_params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    if (!Check(static_cast<unsigned>(availResult), "DLSS DX12 availability query", failReason))
    {
        Shutdown();
        return false;
    }
    if (!available)
    {
        RecordError("DLSS DX12 is unavailable on this GPU/driver/runtime", 0, failReason);
        Shutdown();
        return false;
    }

    return true;
}

bool D3D12Backend::QueryOptimalSettings(uint32_t displayW, uint32_t displayH, int quality,
    uint32_t& outRenderW, uint32_t& outRenderH, float& outSharpness) const
{
    outRenderW = 0;
    outRenderH = 0;
    outSharpness = 0.0f;

    if (!m_params || quality < kQualityDLAA || quality > kQualityUltraQuality || !displayW || !displayH)
    {
        RecordError("DLSS DX12 optimal dimensions: missing capabilities, invalid quality or display size",
            static_cast<unsigned>(E_INVALIDARG));
        return false;
    }

    if (quality == kQualityDLAA)
    {
        outRenderW = displayW;
        outRenderH = displayH;
        return true;
    }

    unsigned int optimalW = 0, optimalH = 0;
    unsigned int maxW = 0, maxH = 0;
    unsigned int minW = 0, minH = 0;
    float sharpness = 0.0f;
    const NVSDK_NGX_Result result = NGX_DLSS_GET_OPTIMAL_SETTINGS(
        m_params,
        displayW,
        displayH,
        NgxQuality(quality),
        &optimalW,
        &optimalH,
        &maxW,
        &maxH,
        &minW,
        &minH,
        &sharpness);
    if (!Check(static_cast<unsigned>(result), "DLSS DX12 optimal dimensions"))
        return false;

    if (!optimalW || !optimalH || optimalW > displayW || optimalH > displayH)
    {
        RecordError("NGX returned invalid DLSS DX12 render dimensions", static_cast<unsigned>(E_INVALIDARG));
        return false;
    }

    outRenderW = optimalW;
    outRenderH = optimalH;
    outSharpness = sharpness;

    // Ultra Quality uses the MaxQuality feature at a larger render size, kept
    // inside the dynamic range NGX reports for that mode.
    if (quality == kQualityUltraQuality && minW && minH && maxW && maxH)
    {
        const uint32_t wantedW = ScaledDim(displayW, kUltraQualityRatio);
        const uint32_t wantedH = ScaledDim(displayH, kUltraQualityRatio);
        outRenderW = std::clamp(wantedW, minW, (std::min)(maxW, displayW));
        outRenderH = std::clamp(wantedH, minH, (std::min)(maxH, displayH));
    }

    return true;
}

bool D3D12Backend::Create(ID3D12GraphicsCommandList* cmdList, uint32_t renderW, uint32_t renderH,
    uint32_t displayW, uint32_t displayH, int quality, int preset, bool hdrInput, bool autoExposure)
{
    DestroyFeature();
    if (!m_params || !cmdList || !IsValidPreset(preset) ||
        quality < kQualityDLAA || quality > kQualityUltraQuality ||
        !renderW || !renderH || !displayW || !displayH ||
        renderW > displayW || renderH > displayH)
    {
        RecordError("DLSS DX12 feature creation: invalid capabilities, command list, quality, preset or dimensions",
            static_cast<unsigned>(E_INVALIDARG));
        return false;
    }

    // Parameters survive vid_restart; always overwrite every quality hint so
    // choosing Default cannot inherit the previous feature's explicit preset.
    for (const char* hint : {
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance,
        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality})
    {
        m_params->Set(hint, static_cast<unsigned int>(preset));
    }

    NVSDK_NGX_DLSS_Create_Params createParams = {};
    createParams.Feature.InWidth = renderW;
    createParams.Feature.InHeight = renderH;
    createParams.Feature.InTargetWidth = displayW;
    createParams.Feature.InTargetHeight = displayH;
    createParams.Feature.InPerfQualityValue = NgxQuality(quality);
    createParams.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    if (hdrInput)
    {
        createParams.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
        if (autoExposure)
            createParams.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    }

    // Caller owns opening, closing, executing, and waiting on cmdList (non-copy queue).
    const NVSDK_NGX_Result result = NGX_D3D12_CREATE_DLSS_EXT(
        cmdList, 1u, 1u, &m_handle, m_params, &createParams);
    if (!Check(static_cast<unsigned>(result), "DLSS DX12 feature creation"))
    {
        m_handle = nullptr;
        return false;
    }

    m_renderW = renderW;
    m_renderH = renderH;
    m_displayW = displayW;
    m_displayH = displayH;
    m_failed = false;
    return true;
}

bool D3D12Backend::ValidateEval(const D3D12EvalParams& evalParams) const
{
    if (!evalParams.color || !evalParams.depth || !evalParams.motionVectors || !evalParams.output)
        return false;
    if (evalParams.color == evalParams.output)
        return false;
    if (!evalParams.renderW || !evalParams.renderH ||
        evalParams.renderW > m_renderW || evalParams.renderH > m_renderH)
        return false;
    if (!std::isfinite(evalParams.jitterX) || !std::isfinite(evalParams.jitterY) ||
        !std::isfinite(evalParams.mvScaleX) || !std::isfinite(evalParams.mvScaleY) ||
        !std::isfinite(evalParams.sharpness) || !std::isfinite(evalParams.preExposure) ||
        !std::isfinite(evalParams.frameTimeDeltaMs) || evalParams.frameTimeDeltaMs < 0.0f)
        return false;

    for (ID3D12Resource* input : {evalParams.color, evalParams.depth, evalParams.motionVectors})
    {
        const D3D12_RESOURCE_DESC desc = input->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            desc.Width != m_renderW || desc.Height != m_renderH ||
            desc.SampleDesc.Count != 1 || desc.DepthOrArraySize != 1)
            return false;
    }

    const D3D12_RESOURCE_DESC outputDesc = evalParams.output->GetDesc();
    if (outputDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        outputDesc.Width != m_displayW || outputDesc.Height != m_displayH ||
        outputDesc.SampleDesc.Count != 1 || outputDesc.DepthOrArraySize != 1 ||
        !(outputDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
        return false;

    const D3D12_RESOURCE_DESC depthDesc = evalParams.depth->GetDesc();
    if (depthDesc.Format != DXGI_FORMAT_R32_FLOAT &&
        depthDesc.Format != DXGI_FORMAT_R32_TYPELESS &&
        depthDesc.Format != DXGI_FORMAT_R24G8_TYPELESS &&
        depthDesc.Format != DXGI_FORMAT_R24_UNORM_X8_TYPELESS)
        return false;

    const D3D12_RESOURCE_DESC motionDesc = evalParams.motionVectors->GetDesc();
    return motionDesc.Format == DXGI_FORMAT_R16G16_FLOAT ||
        motionDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
        motionDesc.Format == DXGI_FORMAT_R32G32_FLOAT;
}

bool D3D12Backend::Evaluate(ID3D12GraphicsCommandList* cmdList, const D3D12EvalParams& evalParams)
{
    if (!HasFeature() || !m_params || !cmdList) return false;
    if (!ValidateEval(evalParams))
    {
        RecordError("Invalid DLSS DX12 input resources; disabling until render-target reset",
            static_cast<unsigned>(E_INVALIDARG));
        m_failed = true;
        return false;
    }

    NVSDK_NGX_D3D12_DLSS_Eval_Params ngxEval = {};
    ngxEval.Feature.pInColor = evalParams.color;
    ngxEval.Feature.pInOutput = evalParams.output;
    ngxEval.Feature.InSharpness = evalParams.sharpness;
    ngxEval.pInDepth = evalParams.depth;
    ngxEval.pInMotionVectors = evalParams.motionVectors;
    ngxEval.InJitterOffsetX = evalParams.jitterX;
    ngxEval.InJitterOffsetY = evalParams.jitterY;
    ngxEval.InMVScaleX = evalParams.mvScaleX;
    ngxEval.InMVScaleY = evalParams.mvScaleY;
    ngxEval.InRenderSubrectDimensions = {evalParams.renderW, evalParams.renderH};
    ngxEval.InReset = evalParams.reset ? 1 : 0;
    ngxEval.InPreExposure = evalParams.preExposure;
    ngxEval.InExposureScale = 1.0f;
    ngxEval.InFrameTimeDeltaInMsec = evalParams.frameTimeDeltaMs;

    const NVSDK_NGX_Result result = NGX_D3D12_EVALUATE_DLSS_EXT(
        cmdList, m_handle, m_params, &ngxEval);
    if (!Check(static_cast<unsigned>(result),
        "DLSS DX12 evaluation failed; disabling until render-target reset"))
    {
        m_failed = true;
        return false;
    }
    return true;
}

void D3D12Backend::InvalidateFeatureOnReset()
{
    // Keep m_handle until DestroyFeature()/Shutdown() runs after queue drain so
    // the feature handle is not leaked on reset.
    if (m_handle) m_failed = true;
}

void D3D12Backend::DestroyFeature()
{
    if (m_handle)
    {
        Check(static_cast<unsigned>(NVSDK_NGX_D3D12_ReleaseFeature(m_handle)), "DLSS DX12 feature release");
        m_handle = nullptr;
    }
    m_renderW = 0;
    m_renderH = 0;
    m_displayW = 0;
    m_displayH = 0;
    m_failed = false;
}

void D3D12Backend::Shutdown()
{
    DestroyFeature();
    if (m_params)
    {
        Check(static_cast<unsigned>(NVSDK_NGX_D3D12_DestroyParameters(m_params)), "NGX D3D12 parameter release");
        m_params = nullptr;
    }
    if (m_initialized)
    {
        Check(static_cast<unsigned>(NVSDK_NGX_D3D12_Shutdown1(m_device.Get())), "NGX D3D12 shutdown");
        m_initialized = false;
    }
    m_device.Reset();
}
} // namespace dlss
