#include "stdafx.h"
#include "DlssIntegration.h"
#include "DlssD3D11.h"
#include "Fsr3D3D11.h"
#include "../../../xrEngine/igame_persistent.h"
#include "../../../xrEngine/RendererError.h"
#ifdef XR_DX12_BRIDGE
#include "../../xrRenderDX10/D3D12PresentBridge.h"
#endif

namespace
{
#ifdef XR_DX12_BRIDGE
// AMD FSR through the DX12 bridge: FSR 4.1.2 on Radeon RX 6000/7000/9000 & supported Ryzen AI APUs, the runtime's 3.1
// fallback elsewhere. Owned by the bridge; this only tracks history and failure.
class FsrD3D12Backend
{
public:
    bool Create(dlss::Size render, dlss::Size display, bool hdr)
    {
        Destroy();
        auto* bridge = HW.PresentationBridge();
        if (!bridge || FAILED(bridge->CreateUpscaler(render.width, render.height, display.width, display.height, hdr)))
            return false;
        m_render = render;
        m_created = true;
        return true;
    }
    void Destroy()
    {
        if (m_created)
            if (auto* bridge = HW.PresentationBridge()) bridge->DestroyUpscaler();
        m_created = m_failed = false;
        m_history.Invalidate();
    }
    bool Evaluate(const fsr3::D3D11Backend::Frame& frame)
    {
        if (!Ready()) return false;
        UpscaleInputs inputs;
        inputs.jitterX = frame.jitter.x;
        inputs.jitterY = frame.jitter.y;
        const auto scale = dlss::MotionScale(m_render);
        inputs.motionScaleX = scale.x;
        inputs.motionScaleY = scale.y;
        inputs.frameTimeDelta = frame.deltaMilliseconds;
        inputs.cameraNear = frame.cameraNear;
        inputs.cameraFar = frame.cameraFar;
        inputs.verticalFov = frame.verticalFov;
        inputs.reset = m_history.Begin(frame.frame, frame.cameraCut);
        if (FAILED(HW.PresentationBridge()->Upscale(frame.color, frame.depth, frame.motion, inputs)))
        {
            m_failed = true;
            m_history.Invalidate();
            return false;
        }
        m_history.Commit(frame.frame);
        return true;
    }
    void ResetHistory() { m_history.Invalidate(); }
    bool Ready() const
    {
        auto* bridge = HW.PresentationBridge();
        return m_created && !m_failed && bridge && bridge->UpscalerReady();
    }
    ID3D11Texture2D* Output() const
    {
        auto* bridge = HW.PresentationBridge();
        return m_created && bridge ? bridge->UpscaleOutput() : nullptr;
    }
private:
    dlss::Size m_render;
    dlss::History m_history;
    bool m_created = false, m_failed = false;
};
FsrD3D12Backend fsrDx12Backend;

// Native DX12 NGX DLSS through the DX12 bridge. Owned by the bridge; this only tracks history and failure.
class DlssD3D12Backend
{
public:
    bool Probe(const wchar_t* dataPath, std::string* failReason = nullptr)
    {
        auto* bridge = HW.PresentationBridge();
        return bridge && bridge->ProbeDlssUpscaler(dataPath, failReason);
    }
    bool OptimalSize(int quality, dlss::Size display, dlss::Size& outRender, float& outSharpness) const
    {
        auto* bridge = HW.PresentationBridge();
        UINT rw = 0, rh = 0;
        if (!bridge || !bridge->DlssOptimalSize(display.width, display.height, quality, rw, rh, outSharpness))
            return false;
        outRender = {rw, rh};
        return true;
    }
    bool Create(dlss::Size render, dlss::Size display, int quality, int preset, bool hdr, float sharpness)
    {
        Destroy();
        auto* bridge = HW.PresentationBridge();
        if (!bridge || FAILED(bridge->CreateDlssUpscaler(render.width, render.height, display.width, display.height, quality, preset, hdr)))
            return false;
        m_render = render;
        m_sharpness = sharpness;
        m_created = true;
        return true;
    }
    void Destroy()
    {
        if (m_created)
            if (auto* bridge = HW.PresentationBridge()) bridge->DestroyDlssUpscaler();
        m_created = m_failed = false;
        m_sharpness = 0.0f;
        m_history.Invalidate();
    }
    bool Evaluate(const fsr3::D3D11Backend::Frame& frame)
    {
        if (!Ready()) return false;
        UpscaleInputs inputs;
        inputs.jitterX = frame.jitter.x;
        inputs.jitterY = frame.jitter.y;
        const auto scale = dlss::MotionScale(m_render);
        inputs.motionScaleX = scale.x;
        inputs.motionScaleY = scale.y;
        inputs.frameTimeDelta = frame.deltaMilliseconds;
        inputs.cameraNear = frame.cameraNear;
        inputs.cameraFar = frame.cameraFar;
        inputs.verticalFov = frame.verticalFov;
        inputs.reset = m_history.Begin(frame.frame, frame.cameraCut);
        // Slop-Ray runs its own shared CAS pass after upscaling; pass 0.0f to avoid deprecated NGX double-sharpening.
        if (FAILED(HW.PresentationBridge()->DlssUpscale(frame.color, frame.depth, frame.motion, inputs, 0.0f)))
        {
            m_failed = true;
            m_history.Invalidate();
            return false;
        }
        m_history.Commit(frame.frame);
        return true;
    }
    void ResetHistory() { m_history.Invalidate(); }
    bool Ready() const
    {
        auto* bridge = HW.PresentationBridge();
        return m_created && !m_failed && bridge && bridge->DlssUpscalerReady();
    }
    ID3D11Texture2D* Output() const
    {
        auto* bridge = HW.PresentationBridge();
        return m_created && bridge ? bridge->UpscaleOutput() : nullptr;
    }
private:
    dlss::Size m_render;
    dlss::History m_history;
    float m_sharpness = 0.0f;
    bool m_created = false, m_failed = false;
};
DlssD3D12Backend dlssDx12Backend;
#endif

enum class Upscaler { Dlss, Fsr3, FsrDx12, DlssDx12 };
dlss::D3D11Backend backend;
fsr3::D3D11Backend fsrBackend;
Upscaler method = Upscaler::Dlss;
Microsoft::WRL::ComPtr<ID3D11Texture2D> sceneDepth;
Microsoft::WRL::ComPtr<ID3D11DepthStencilView> sceneDepthView;
dlss::Size renderSize;
dlss::Offset rasterJitter;
dlss::Offset previousJitter;
bool inScene = false, mainView = false, configured = false;
bool hdrInput = false;
// The main view's mip bias for this scene (BeginScene), while sceneMipBiasSet.
float sceneMipBias = 0.f;
bool sceneMipBiasSet = false;
unsigned jitterIndex = 0;
Fvector lastPosition, lastDirection;
float lastFov = 0;
bool haveCamera = false;
bool reportedEvaluation = false;
string512 backendError = {};

const char* Method()
{
    switch (method)
    {
    case Upscaler::Fsr3: return "FSR3";
    case Upscaler::FsrDx12: return "FSR";
    case Upscaler::DlssDx12: return "DLSS-DX12";
    default: return "DLSS";
    }
}
bool UsesFsr() { return method == Upscaler::Fsr3 || method == Upscaler::FsrDx12; }
void ShowBackendError(const char* method)
{
    string128 summary;
    xr_sprintf(summary, "%s is not active.", method);
    SetRendererError(summary, "See the console/log for details.");
}
void LogBackendError(const char* method, const char* stage, unsigned result)
{
    xr_sprintf(backendError, "%s (0x%08X)", stage, result);
    Msg("! [%s] %s", method, backendError);
    string128 summary;
    xr_sprintf(summary, "[%s] Renderer error", method);
    SetRendererError(summary, backendError, "See the console/log for details. Reapply Upscaling or switch it Off in Video settings.");
}
void LogDlss(const char* stage, unsigned result) { LogBackendError("DLSS", stage, result); }
void LogFsr(const char* stage, unsigned result) { LogBackendError("FSR3", stage, result); }
void ActivationFailed(const char* reason, const char* recovery)
{
    string128 summary;
    xr_sprintf(summary, "[%s] NOT ACTIVE - rendering at native resolution", Method());
    Msg("! %s: %s", summary, reason);
    Msg("! [%s] %s", Method(), recovery);
    SetRendererError(summary, reason, recovery);
}
const char* BackendReason(const char* fallback) { return backendError[0] ? backendError : fallback; }
int dlssSupport = -1; // Per-device NGX probe: -1 unknown, 0 unavailable, 1 available.
int dlssSupportAllowNonNvidia = -1;
int dlssSupportDx12 = -1;
const char* AmdDlss5OsProfileName()
{
    switch (r_amd_dlss5_effective_os())
    {
    case 2u: return "Linux/Proton";
    case 3u: return "Windows";
    default: return "Off";
    }
}
bool NgxCachePath(wchar_t (&wide)[MAX_PATH])
{
    string_path cache;
    FS.update_path(cache, "$app_data_root$", "");
    return MultiByteToWideChar(CP_ACP, 0, cache, -1, wide, MAX_PATH) != 0;
}
// Logs without the renderer-error overlay: a probe is not an activation failure.
void LogProbe(const char* stage, unsigned result) { Msg("- [DLSS] Support probe: %s (0x%08X)", stage, result); }
void ResetHistory()
{
    backend.ResetHistory();
    fsrBackend.ResetHistory();
#ifdef XR_DX12_BRIDGE
    fsrDx12Backend.ResetHistory();
    dlssDx12Backend.ResetHistory();
#endif
}
bool BackendReady()
{
    switch (method)
    {
    case Upscaler::Fsr3: return fsrBackend.Ready();
#ifdef XR_DX12_BRIDGE
    case Upscaler::FsrDx12: return fsrDx12Backend.Ready();
    case Upscaler::DlssDx12: return dlssDx12Backend.Ready();
#endif
    default: return backend.Ready();
    }
}
}

// The upscaler render size belongs to the MAIN viewport only; during an SVP pass
// every consumer must read the live Device dims instead.
static bool SvpPassBound() { return Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp; }
unsigned RenderScreenWidth() { return inScene && !SvpPassBound() ? dlss::RenderWidth() : Device.dwWidth; }
unsigned RenderScreenHeight() { return inScene && !SvpPassBound() ? dlss::RenderHeight() : Device.dwHeight; }

#ifdef XR_DX12_BRIDGE
extern int ps_r_fg_dlss_frames_max;
#endif

namespace dlss
{
void InitializeTargets()
{
    // Tripwire: a re-init while a scene is in progress means some mid-frame path (e.g. an
    // SVP scope target create/destroy) still reaches here; that frame loses the temporal
    // upscale and its viewports fall back to native dims (visible one-frame crop).
    if (inScene)
        Msg("! [Upscaler] reconfiguration requested mid-frame (frame=%u); one frame may fall back to spatial upscale", Device.dwFrame);
    ReleaseTargets();
    renderSize = {Device.dwWidth, Device.dwHeight};
    backendError[0] = 0;
    if (!ps_r_upscaler || (ps_r_upscaler == 1 && !ps_r_dlss_quality))
    {
        SetRendererError(nullptr);
        Msg("[Upscaler] Off: rendering at native resolution.");
        return;
    }
    method = ps_r_upscaler == 2 ? Upscaler::Fsr3 : ps_r_upscaler == 3 ? Upscaler::FsrDx12 : Upscaler::Dlss;
    string_path marker;
    for (const char* shader : {"r3\\screenspace_mvectors.h", "r3\\dlss_contract.h", "r3\\dlss_ui_depth.ps",
        "r3\\dlss_copy.ps", "r3\\dlss_sharpen.ps", "r3\\dlss_cas.h"})
    {
        if (FS.exist(marker, "$game_shaders$", shader)) continue;
        string256 reason;
        xr_sprintf(reason, "Required shader is missing: %s", shader);
        ActivationFailed(reason, "Install the shader compatibility patch matching this engine, then restart the game.");
        return;
    }
    if (!RImplementation.o.ssfx_motionvectors)
    {
        ActivationFailed("SSS motion vectors are unavailable.",
            "Install the matching SSS 23 shader compatibility patch, then restart the game.");
        return;
    }
    if (RImplementation.o.dx10_msaa)
    {
        ActivationFailed("MSAA is enabled and cannot be combined with temporal upscaling.",
            "Turn MSAA Off in Video settings and Apply again (or run vid_restart).");
        return;
    }
    Size size;
    const Size display{Device.dwWidth, Device.dwHeight};
    if (UsesFsr())
    {
        // Release NGX as well when switching methods; FSR does not require NVIDIA.
        backend.Shutdown();
        // FSR 3.1 and FSR 4 share the quality-mode ratios.
        if (!fsr3::D3D11Backend::OptimalSize(ps_r_fsr3_quality, display, size))
        {
            ActivationFailed("Could not determine the FSR render resolution.",
                "Select a valid display resolution and FSR quality, then Apply again.");
            return;
        }
#ifdef XR_DX12_BRIDGE
        if (method == Upscaler::FsrDx12)
        {
            if (!fsrDx12Backend.Create(size, display, RImplementation.o.dx11_hdr10))
            {
                ActivationFailed("AMD FSR (DX12) could not start; see the [FSR] lines in the log.",
                    "Check that the amd_fidelityfx_*.dll files are beside the executable, or select DLSS or FSR 3.");
                return;
            }
        }
        else
#endif
        if (!fsrBackend.Create(HW.pDevice, size, display, RImplementation.o.dx11_hdr10, LogFsr))
        {
            ActivationFailed(BackendReason("FSR 3 context creation failed."),
                "FSR 3 requires Direct3D feature level 11.1. Check the console/log, then reapply or switch Upscaling Off.");
            return;
        }
    }
    else
    {
        wchar_t wideCache[MAX_PATH] = {};
        if (!NgxCachePath(wideCache))
        {
            LogDlss("Cannot convert the application-data path for NGX", GetLastError());
            ActivationFailed(backendError, "Check the application-data path in fsgame.ltx, then restart the game.");
            return;
        }
#ifdef XR_DX12_BRIDGE
        bool dx12Initialized = false;
        const bool allowNonNvidia = r_amd_dlss5_allow_non_nvidia();
        const bool useDx12 = r_amd_dlss5_use_dlss_dx12();
        if (useDx12 && HW.PresentationBridge() &&
            (HW.Caps.id_vendor == 0x10DE || allowNonNvidia))
        {
            std::string reason;
            float dx12Sharpness = 0.0f;
            hdrInput = ps_r_dlss_hdr_input && RImplementation.o.dlss_hdr_input;
            const bool hdr = RImplementation.o.dx11_hdr10 || hdrInput;
            if (!dlssDx12Backend.Probe(wideCache, &reason))
            {
                Msg("! [DLSS] DX12 NGX probe failed (%s); falling back to DX11 NGX.",
                    reason.empty() ? "unknown" : reason.c_str());
            }
            else if (!dlssDx12Backend.OptimalSize(int(ps_r_dlss_quality), display, size, dx12Sharpness))
            {
                HW.PresentationBridge()->ShutdownDlssUpscaler();
                Msg("! [DLSS] DX12 optimal render size query failed; falling back to DX11 NGX.");
            }
            else if (!dlssDx12Backend.Create(size, display, int(ps_r_dlss_quality), int(ps_r_dlss_preset), hdr, dx12Sharpness))
            {
                HW.PresentationBridge()->ShutdownDlssUpscaler();
                Msg("! [DLSS] DX12 feature creation failed; falling back to DX11 NGX.");
            }
            else
            {
                backend.Shutdown();
                method = Upscaler::DlssDx12;
                dlssSupport = 1;
                dlssSupportAllowNonNvidia = allowNonNvidia ? 1 : 0;
                dlssSupportDx12 = 1;
                dx12Initialized = true;
                if (ps_r_amd_dlss5_mode != 0)
                    Msg("[DLSS] AMD DLSS5 mode active (%s profile) via DX12 NGX.", AmdDlss5OsProfileName());
            }
        }
        if (!dx12Initialized)
#endif
        {
            const bool allowNonNvidiaDx11 = r_amd_dlss5_allow_non_nvidia();
#ifdef XR_DX12_BRIDGE
            const bool wantDx12 = r_amd_dlss5_use_dlss_dx12();
#else
            const bool wantDx12 = false;
#endif
            if (!backend.Initialize(HW.pDevice, wideCache, LogDlss))
            {
                dlssSupport = 0;
                dlssSupportAllowNonNvidia = allowNonNvidiaDx11 ? 1 : 0;
                dlssSupportDx12 = wantDx12 ? 1 : 0;
                ActivationFailed(BackendReason("NVIDIA NGX initialization failed."),
                    "Check RTX GPU/driver support and nvngx_dlss.dll beside the executable, then restart the game.");
                return;
            }
            dlssSupport = 1;
            dlssSupportAllowNonNvidia = allowNonNvidiaDx11 ? 1 : 0;
            dlssSupportDx12 = wantDx12 ? 1 : 0;
            if (ps_r_amd_dlss5_mode != 0 && HW.Caps.id_vendor != 0x10DE && allowNonNvidiaDx11)
                Msg("[DLSS] AMD DLSS5 mode active (%s profile) for non-NVIDIA GPU via DX11 NGX.", AmdDlss5OsProfileName());
            const auto quality = static_cast<Quality>(ps_r_dlss_quality);
            if (!backend.OptimalSize(quality, display, size))
            {
                ActivationFailed(BackendReason("Could not determine the DLSS render resolution."),
                    "Select a valid display resolution and DLSS quality, then Apply again.");
                return;
            }
            hdrInput = ps_r_dlss_hdr_input && RImplementation.o.dlss_hdr_input;
            if (!backend.Create(quality, size, display, RImplementation.o.dx11_hdr10 || hdrInput, static_cast<Preset>(ps_r_dlss_preset)))
            {
                ActivationFailed(BackendReason("DLSS feature creation failed."),
                    "Check the console/log and GPU driver/runtime. Reapply Upscaling or switch it Off.");
                return;
            }
        }
    }

    D3D11_TEXTURE2D_DESC depth = {};
    depth.Width = size.width;
    depth.Height = size.height;
    depth.MipLevels = depth.ArraySize = depth.SampleDesc.Count = 1;
    depth.Format = DXGI_FORMAT_R24G8_TYPELESS;
    depth.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC view = {};
    view.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    view.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    HRESULT result = HW.pDevice->CreateTexture2D(&depth, nullptr, &sceneDepth);
    if (SUCCEEDED(result)) result = HW.pDevice->CreateDepthStencilView(sceneDepth.Get(), &view, &sceneDepthView);
    if (FAILED(result))
    {
        (UsesFsr() ? LogFsr : LogDlss)("Scene depth allocation failed; retaining native resolution", result);
        ActivationFailed(backendError, "Check GPU memory/device errors in the console/log, then restart the game.");
        ReleaseTargets();
        return;
    }
    renderSize = size;
    configured = true;
    if (UsesFsr())
        Msg("[%s] Initialized; awaiting first scene evaluation: quality=%u scene=%ux%u display=%ux%u",
            Method(), ps_r_fsr3_quality, size.width, size.height, display.width, display.height);
    else
        Msg("[%s] Initialized; awaiting first scene evaluation: quality=%u requested preset=%u scene=%ux%u display=%ux%u",
            Method(), ps_r_dlss_quality, ps_r_dlss_preset, size.width, size.height, display.width, display.height);
}

void ReleaseTargets()
{
    inScene = mainView = configured = hdrInput = false;
    jitterIndex = 0;
    haveCamera = false;
    reportedEvaluation = false;
    rasterJitter = {};
    previousJitter = {};
    backend.ReleaseFeature();
    fsrBackend.Destroy();
#ifdef XR_DX12_BRIDGE
    fsrDx12Backend.Destroy();
    dlssDx12Backend.Destroy();
#endif
    method = Upscaler::Dlss;
    sceneDepthView.Reset();
    sceneDepth.Reset();
    renderSize = {};
}

void ShutdownDevice()
{
    ReleaseTargets();
    backend.Shutdown();
#ifdef XR_DX12_BRIDGE
    if (auto* bridge = HW.PresentationBridge())
        bridge->ShutdownDlssUpscaler();
#endif
    dlssSupport = -1;
    dlssSupportAllowNonNvidia = -1;
    dlssSupportDx12 = -1;
}

bool UpscalerSupported(unsigned id)
{
    switch (id)
    {
    case 0: return true;
    case 1:
    {
        const int allowNonNvidia = r_amd_dlss5_allow_non_nvidia() ? 1 : 0;
#ifdef XR_DX12_BRIDGE
        const int wantDx12 = r_amd_dlss5_use_dlss_dx12() ? 1 : 0;
#else
        const int wantDx12 = 0;
#endif
        if (dlssSupport >= 0 && dlssSupportAllowNonNvidia == allowNonNvidia && dlssSupportDx12 == wantDx12)
            return dlssSupport == 1;
        if (backend.Initialized())
        {
            dlssSupportAllowNonNvidia = allowNonNvidia;
            dlssSupportDx12 = wantDx12;
            return (dlssSupport = 1) == 1;
        }
        // NGX exists only for NVIDIA GPUs unless non-NVIDIA probing is explicitly allowed; RTX/proxy is decided by NGX itself.
        wchar_t cache[MAX_PATH] = {};
        if ((HW.Caps.id_vendor != 0x10DE && !allowNonNvidia) || !NgxCachePath(cache))
        {
            dlssSupportAllowNonNvidia = allowNonNvidia;
            dlssSupportDx12 = wantDx12;
            return (dlssSupport = 0) == 1;
        }
#ifdef XR_DX12_BRIDGE
        if (wantDx12 && HW.PresentationBridge())
        {
            std::string reason;
            if (dlssDx12Backend.Probe(cache, &reason))
            {
                if (method != Upscaler::DlssDx12 || !configured)
                    HW.PresentationBridge()->ShutdownDlssUpscaler();
                dlssSupportAllowNonNvidia = allowNonNvidia;
                dlssSupportDx12 = wantDx12;
                dlssSupport = 1;
                Msg("[Upscaler] DLSS support probe (DX12): available");
                return true;
            }
            Msg("- [DLSS] DX12 support probe unavailable (%s); falling back to DX11 NGX probe",
                reason.empty() ? "unknown" : reason.c_str());
        }
#endif
        dlssSupportAllowNonNvidia = allowNonNvidia;
        dlssSupportDx12 = wantDx12;
        dlssSupport = backend.Initialize(HW.pDevice, cache, LogProbe) ? 1 : 0;
        // Keep NGX loaded only while DLSS is the selected method.
        if (method != Upscaler::Dlss || !configured) backend.Shutdown();
        Msg("[Upscaler] DLSS support probe: %s", dlssSupport ? "available" : "unavailable");
        return dlssSupport == 1;
    }
    case 2: return HW.pDevice && HW.pDevice->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1;
#ifdef XR_DX12_BRIDGE
    case 3: return HW.PresentationBridge() && HW.PresentationBridge()->FsrRuntimeAvailable() &&
        *HW.PresentationBridge()->FsrUpscalerVersion();
#endif
    default: return false;
    }
}

bool FrameGenerationSupported(unsigned id)
{
#ifdef XR_DX12_BRIDGE
    switch (id)
    {
    case 0: return true;
    case 1:
        switch (StreamlineIntegration::FrameGenerationSupport())
        {
        case StreamlineIntegration::Support::Supported:
        case StreamlineIntegration::Support::RestartRequired: return true;
        case StreamlineIntegration::Support::Unsupported: return false;
        default: return HW.Caps.id_vendor == 0x10DE || r_amd_dlss5_allow_non_nvidia(); // Streamline not started yet this session.
        }
    case 2: return HW.PresentationBridge() && HW.PresentationBridge()->FsrRuntimeAvailable() &&
        *HW.PresentationBridge()->FsrFrameGenerationVersion();
    case 3: // DLSS 3x and 4x: DLSS-G that allows 2 or 3 generated frames (RTX 50, or an MFG unlock).
    case 4:
    {
        if (!FrameGenerationSupported(1)) return false;
        // Streamline reports its limit once it starts. Until then use what it last
        // reported; offered only if never known, and run as 2x if the runtime says less.
        UINT max = StreamlineIntegration::MaxFramesToGenerate();
        if (!max) max = UINT(ps_r_fg_dlss_frames_max);
        return !max || max >= id - 1;
    }
    default: return false;
    }
#else
    return id == 0;
#endif
}

void SupportSummary(char* text, unsigned size)
{
    const char* fsrUpscaler = "0";
    const char* fsrGeneration = "0";
    const char* dlssGeneration = "0";
#ifdef XR_DX12_BRIDGE
    if (auto* bridge = HW.PresentationBridge(); bridge && bridge->FsrRuntimeAvailable())
    {
        if (*bridge->FsrUpscalerVersion()) fsrUpscaler = bridge->FsrUpscalerVersion();
        if (*bridge->FsrFrameGenerationVersion()) fsrGeneration = bridge->FsrFrameGenerationVersion();
    }
    if (FrameGenerationSupported(1))
    {
        // Usable now if Streamline runs, or if it has not started in this process yet.
        auto* bridge = HW.PresentationBridge();
        const bool running = bridge && bridge->Runtime() == PresentRuntime::Streamline && bridge->FrameGenerationReady();
        dlssGeneration = running || StreamlineIntegration::CanInitialize() ? "1" : "restart";
    }
#endif
    xr_sprintf(text, size, "dlss=%u fsr3=%u fsr_dx12=%s fg_dlss=%s fg_fsr=%s",
        unsigned(UpscalerSupported(1)), unsigned(UpscalerSupported(2)), fsrUpscaler, dlssGeneration, fsrGeneration);
}
unsigned RenderWidth() { return renderSize.Valid() ? renderSize.width : Device.dwWidth; }
unsigned RenderHeight() { return renderSize.Valid() ? renderSize.height : Device.dwHeight; }
bool Configured() { return configured; }
void InvalidateHistory() { ResetHistory(); }
bool HdrInput() { return configured && hdrInput; }
bool Active() { return configured && inScene && mainView && BackendReady(); }
unsigned UpscalerKind() { return Active() ? (UsesFsr() ? 1u : 2u) : 0u; }
// The scope (SVP) pass is drawn unjittered: its projection carries no jitter, so its
// shaders (raster offset, position decode, texgen) must not apply the main view's.
Offset RasterJitter() { return SvpPassBound() ? Offset{} : rasterJitter; }
Offset PreviousRasterJitter() { return previousJitter; }
ID3DDepthStencilView* SceneDepth() { return inScene && configured ? sceneDepthView.Get() : HW.pBaseZB; }
ID3D11Texture2D* SceneDepthTexture() { return sceneDepth.Get(); }
ID3D11Texture2D* Output()
{
    switch (method)
    {
    case Upscaler::Fsr3: return fsrBackend.Output();
#ifdef XR_DX12_BRIDGE
    case Upscaler::FsrDx12: return fsrDx12Backend.Output();
    case Upscaler::DlssDx12: return dlssDx12Backend.Output();
#endif
    default: return backend.Output();
    }
}

void BeginScene()
{
    inScene = true;
    if (configured)
    {
        const D3D11_VIEWPORT viewport{0, 0, float(RenderWidth()), float(RenderHeight()), 0, 1};
        HW.pContext->RSSetViewports(1, &viewport);
    }
    // Scope frames must neither consume a jitter sample nor overwrite the history.
    mainView = !Device.m_SecondViewport.IsSVPFrame();
    if (Active())
    {
        const float fovCutThreshold = ps_r_upscaler_no_ads_reset ? 60.0f : 10.0f;
        if (haveCamera && (lastPosition.distance_to_sqr(Device.vCameraPosition) > 64.0f * 64.0f ||
            lastDirection.dotproduct(Device.vCameraDirection) < 0.25f || _abs(lastFov - Device.fFOV) > fovCutThreshold))
        {
            ResetHistory();
            jitterIndex = 0;
        }
        lastPosition = Device.vCameraPosition;
        lastDirection = Device.vCameraDirection;
        lastFov = Device.fFOV;
        haveCamera = true;
        // Display-resolution texture detail, as NVIDIA and AMD specify: log2(render / display) alone.
        // r__tf_mipbias stacked on top of it made thin foliage shimmer under the DLSS 4 presets.
        sceneMipBias = log2f(float(RenderWidth()) / Device.dwWidth);
        sceneMipBiasSet = true;
        SSManager.SetMipLODBias(sceneMipBias);
    }
    else
        sceneMipBiasSet = false;
    // Single gate for the whole jitter chain (binders, NGX/FSR3 jitterOffset).
    rasterJitter = (Active() && ps_r_upscaler_jitter != 0)
        ? Jitter(jitterIndex++, renderSize, {Device.dwWidth, Device.dwHeight}) : Offset{};
}

void SelectMipBias(bool scopePass)
{
    if (sceneMipBiasSet && inScene)
        SSManager.SetMipLODBias(scopePass ? ps_r__tf_Mipbias : sceneMipBias);
}

void EndScene(bool invalidateHistory)
{
    if (configured && inScene && mainView) previousJitter = rasterJitter;
    if (configured && inScene) SSManager.SetMipLODBias(ps_r__tf_Mipbias);
    inScene = mainView = false;
    sceneMipBiasSet = false;
    rasterJitter = {};
    if (invalidateHistory) { ResetHistory(); jitterIndex = 0; haveCamera = false; previousJitter = {}; }
}

bool Evaluate(ID3D11Texture2D* color, ID3D11Texture2D* motion)
{
    if (!Active()) return false;
    fsr3::D3D11Backend::Frame frame;
    frame.color = color;
    frame.depth = sceneDepth.Get();
    frame.motion = motion;
    frame.jitter = rasterJitter;
    frame.deltaMilliseconds = Device.fTimeDelta * 1000.0f;
    frame.frame = Device.dwFrame;
    // Near/far/FOV from the actual projection, including camera overrides.
    frame.cameraNear = -Device.mProject._43 / Device.mProject._33;
    frame.cameraFar = -Device.mProject._43 / (Device.mProject._33 - 1.0f);
    frame.verticalFov = 2.0f * atanf(1.0f / Device.mProject._22);
    bool success;
    switch (method)
    {
    case Upscaler::Fsr3: success = fsrBackend.Evaluate(frame); break;
#ifdef XR_DX12_BRIDGE
    case Upscaler::FsrDx12: success = fsrDx12Backend.Evaluate(frame); break;
    case Upscaler::DlssDx12: success = dlssDx12Backend.Evaluate(frame); break;
#endif
    default: success = backend.Evaluate(frame); break;
    }
    if (success && !reportedEvaluation)
    {
        SetRendererError(nullptr);
        Msg("- [%s] ACTIVE - first scene evaluation succeeded: frame=%u, scene=%ux%u, jitter=(%.4f,%.4f), MV scale=(-%u,-%u)",
            Method(), Device.dwFrame, RenderWidth(), RenderHeight(), rasterJitter.x, rasterJitter.y, RenderWidth(), RenderHeight());
        reportedEvaluation = true;
    }
    else if (!success)
    {
        string128 summary;
        xr_sprintf(summary, "[%s] STOPPED - using spatial upscale without temporal reconstruction", Method());
        const char* reason = BackendReason("Scene evaluation failed.");
        const char* recovery = "Check the console/log. Reapply Upscaling (vid_restart) or switch it Off in Video settings.";
        Msg("! %s: %s", summary, reason);
        Msg("! [%s] %s", Method(), recovery);
        SetRendererError(summary, reason, recovery);
    }
    return success;
}
}
