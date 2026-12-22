#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

namespace dlss
{
struct D3D12EvalParams
{
    ID3D12Resource* color = nullptr;
    ID3D12Resource* depth = nullptr;         // Normalized hardware depth (e.g. DXGI_FORMAT_R32_FLOAT).
    ID3D12Resource* motionVectors = nullptr; // Current->previous displacement (e.g. DXGI_FORMAT_R16G16_FLOAT).
    ID3D12Resource* output = nullptr;        // Upscaled target with UAV flag (e.g. DXGI_FORMAT_R16G16B16A16_FLOAT).
    uint32_t renderW = 0;
    uint32_t renderH = 0;
    float jitterX = 0.0f;                    // Input/render pixel space.
    float jitterY = 0.0f;
    float mvScaleX = 1.0f;
    float mvScaleY = 1.0f;
    float sharpness = 0.0f;
    bool reset = false;
    float preExposure = 1.0f;
    float frameTimeDeltaMs = 0.0f;
};

// Native DX12 NGX Super Resolution (DLSS) backend.
// Device lifetime, not render-target lifetime. Caller owns the D3D12 command list
// recording/submission/fencing around Create() and Evaluate(), and must drain the
// GPU queue before calling DestroyFeature() or Shutdown().
// Call Shutdown() BEFORE releasing the ID3D12Device.
class D3D12Backend
{
public:
    using Log = void (*)(const char* stage, unsigned result);

    D3D12Backend() = default;
    ~D3D12Backend();
    D3D12Backend(const D3D12Backend&) = delete;
    D3D12Backend& operator=(const D3D12Backend&) = delete;

    void SetLogger(Log log) { m_log = log; }

    bool Initialize(ID3D12Device* device, const wchar_t* dataPath, std::string* failReason = nullptr);
    bool QueryOptimalSettings(uint32_t displayW, uint32_t displayH, int quality,
        uint32_t& outRenderW, uint32_t& outRenderH, float& outSharpness) const;
    bool Create(ID3D12GraphicsCommandList* cmdList, uint32_t renderW, uint32_t renderH,
        uint32_t displayW, uint32_t displayH, int quality, int preset,
        bool hdrInput, bool autoExposure = true);
    bool Evaluate(ID3D12GraphicsCommandList* cmdList, const D3D12EvalParams& evalParams);

    void DestroyFeature();
    void Shutdown();
    void InvalidateFeatureOnReset();

    bool IsInitialized() const { return m_initialized && m_params != nullptr; }
    bool HasFeature() const { return m_handle != nullptr && !m_failed; }
    uint32_t RenderWidth() const { return m_renderW; }
    uint32_t RenderHeight() const { return m_renderH; }
    uint32_t DisplayWidth() const { return m_displayW; }
    uint32_t DisplayHeight() const { return m_displayH; }
    const char* LastError() const { return m_lastError.c_str(); }

private:
    bool Check(unsigned result, const char* stage, std::string* failReason = nullptr) const;
    bool ValidateEval(const D3D12EvalParams& evalParams) const;
    void RecordError(const char* stage, unsigned result, std::string* failReason = nullptr) const;

    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    NVSDK_NGX_Parameter* m_params = nullptr;
    NVSDK_NGX_Handle* m_handle = nullptr;
    Log m_log = nullptr;
    mutable std::string m_lastError;
    uint32_t m_renderW = 0;
    uint32_t m_renderH = 0;
    uint32_t m_displayW = 0;
    uint32_t m_displayH = 0;
    bool m_initialized = false;
    bool m_failed = false;
};
} // namespace dlss
