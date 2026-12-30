#include "stdafx.h"
#include "FrameGeneration.h"
#include "../../xrRenderDX10/D3D12PresentBridge.h"
#include "../../../xrEngine/IGame_Persistent.h"
#include "../../../xrEngine/IGame_Level.h"
#include "../../../xrEngine/RendererError.h"
#pragma comment(lib, "version.lib") // RuntimeVersions

extern u32 ps_r_frame_generation;
extern u32 ps_r_frame_generation_pip;
extern int ps_r_fg_fsr_frames_max;
extern int ps_r_fg_diagnostics;
extern int ps_framelimiter;
extern u32 ps_r_smart_frame_cap;
extern bool IsMainMenuActive();
extern bool use_reshade;

namespace fg
{
namespace
{
bool simulationFrame{}, renderStarted{}, scopeFrame{}, havePrevious{};
// dlss::Active() is only true between BeginScene and EndScene. Decide eligibility
// once at scene capture; the later HUD-less capture and Present reuse it.
bool sceneCaptured{};
Fmatrix previousTransform;
Fvector previousPosition, previousDirection;
float previousFov{};
u32 previousFrame{};
const char* lastReason{};

enum Method : u32 { Off = 0, Dlss = 1, Fsr = 2, Dlss3x = 3, Dlss4x = 4, Fsr3x = 5, Fsr4x = 6, Fsr5x = 7, Fsr6x = 8 };

bool IsFsrMode(u32 mode)
{
    return mode == Fsr || (mode >= Fsr3x && mode <= Fsr6x);
}

void Status(const char* reason)
{
    if (reason == lastReason) return;
    lastReason = reason;
    if (ps_r_frame_generation) Msg("[%s FG] %s", IsFsrMode(ps_r_frame_generation) ? "FSR" : "DLSS", reason);
}

// The bridge runtime is fixed until vid_restart rebuilds it for the selected method.
bool RuntimeMatchesSetting(const D3D12PresentBridge& bridge)
{
    const PresentRuntime runtime = bridge.Runtime();
    return IsFsrMode(ps_r_frame_generation) ? runtime == PresentRuntime::Fsr : runtime == PresentRuntime::Streamline;
}

// r_frame_generation, or r_frame_generation_pip's choice while a true-PiP scope is up.
// Both DLSS-G (2x-4x) and FSR MFG via NoExcuse-FG (2x-6x) can change multiplier per scope;
// with stock FSR (2x only), the per-scope choice clamps to 2x (or off). The runtime (DLSS vs FSR)
// always follows r_frame_generation, which is what vid_restart builds the bridge from.
// The scope state the multiplier follows, held for a few frames after each change: every change
// reconfigures frame generation with a new frame count, which repaces its output, so the
// raise and lower transitions, where the scope state can flicker, must not switch it repeatedly.
bool ScopedForGeneration()
{
    constexpr u32 holdFrames = 8;
    static bool latched = false;
    static u32 changedFrame = 0, evaluatedFrame = u32(-1);
    if (evaluatedFrame == Device.dwFrame)
        return latched;
    evaluatedFrame = Device.dwFrame;
    const bool scoped = Device.true_pip_on && Device.m_SecondViewport.IsSVPActive();
    if (scoped == latched)
        changedFrame = Device.dwFrame;
    else if (Device.dwFrame - changedFrame >= holdFrames)
    {
        latched = scoped;
        changedFrame = Device.dwFrame;
    }
    return latched;
}

u32 EffectiveMode()
{
    const u32 pip = ps_r_frame_generation_pip;
    if (!pip || !ps_r_frame_generation) return ps_r_frame_generation;
    if (!ScopedForGeneration()) return ps_r_frame_generation;
    if (pip == 1) return Off;
    if (IsFsrMode(ps_r_frame_generation))
    {
        if (pip >= 5 && pip <= 9)
        {
            const u32 mapped = pip == 5 ? u32(Fsr) : (pip - 1u); // 5->2, 6->5, 7->6, 8->7, 9->8
            const u32 maxGen = u32(ps_r_fg_fsr_frames_max > 1 ? (ps_r_fg_fsr_frames_max < 5 ? ps_r_fg_fsr_frames_max : 5) : 1);
            const u32 maxMode = maxGen == 1 ? u32(Fsr) : (u32(Fsr3x) + (maxGen - 2u));
            if (mapped == Fsr) return Fsr;
            return mapped > maxMode ? maxMode : mapped;
        }
        return ps_r_frame_generation;
    }
    if (pip >= 5) return ps_r_frame_generation;
    return pip == 2 ? u32(Dlss) : pip; // pip ids 3/4 are the same as Dlss3x/Dlss4x
}

// Generated frames per rendered frame: 1 = 2x, 2 = 3x, 3 = 4x, 4 = 5x, 5 = 6x.
UINT FramesToGenerate(u32 mode)
{
    switch (mode)
    {
    case Dlss3x:
    case Fsr3x: return 2;
    case Dlss4x:
    case Fsr4x: return 3;
    case Fsr5x: return 4;
    case Fsr6x: return 5;
    default: return 1;
    }
}

bool Eligible()
{
    if (!ps_r_frame_generation) { Status("Off"); return false; }
    if (!EffectiveMode()) { Status("Paused while scoped (r_frame_generation_pip off)."); return false; }
    auto* bridge = HW.PresentationBridge();
    if (!bridge) return false;
    if (!RuntimeMatchesSetting(*bridge))
    {
        Status(!IsFsrMode(ps_r_frame_generation) && !StreamlineIntegration::CanInitialize() ?
            "DLSS frame generation needs a game restart after FSR frame generation was used." :
            "Selected method is not active: Apply/vid_restart to switch, or it failed to start (see [DX12 bridge] lines).");
        return false;
    }
    if (bridge->GenerationFailed()) { Status("Disabled after a runtime error."); return false; }
    if (!bridge->FrameGenerationReady()) { Status("Unavailable: the runtime did not start. See the log."); return false; }
    if (!Device.b_is_Active || Device.Paused() || !g_pGameLevel || Device.dwPrecacheFrame || IsMainMenuActive())
    { Status("Suspended: menu, loading, pause or inactive window."); return false; }
    if (bridge->VSyncBlocksGeneration())
    { Status("Suspended: this DLSS-G runtime cannot generate frames with VSync on. Turn VSync off."); return false; }
    if (RImplementation.o.dx10_msaa || !RImplementation.o.ssfx_motionvectors || !dlss::Active())
    { Status("Requires an active temporal upscaler and SSS motion vectors, with MSAA off."); return false; }
    // Scopes and thermal vision are post effects over the same main-view inputs. A 3D
    // scope's lens updates at its own rate and may ghost slightly inside the lens.
    Status("Eligible: generating frames.");
    return true;
}

void ToFloats(float (&target)[16], const Fmatrix& source)
{
    static_assert(sizeof(Fmatrix) == sizeof(target), "Fmatrix layout");
    memcpy(target, &source, sizeof(target));
}
}

void LogFrameCap(D3D12PresentBridge& bridge, float targetFps, UINT limitUs);

void BeginSimulation()
{
    auto* bridge = HW.PresentationBridge();
    if (!bridge) return;
    simulationFrame = true;
    renderStarted = false;
    // dwFrame advances in FrameMove, after this call. A 3D-scope (SVP) frame renders
    // the scope view without presenting; it belongs to the next presented frame and
    // must neither sleep in Reflex nor consume a frame token.
    // TRUE PIP HAS NO SUCH FRAME: renderViewports draws the main and SVP gbuffers in
    // one frame and every frame presents (IsSVPFrame() is m_render_pass_is_svp, not a
    // frame-parity test). Applying the legacy parity rule there stripped the frame
    // token and the Reflex/PCL markers from half of the PRESENTED frames, and
    // StreamlineIntegration::Tag then silently reused the previous frame's constants
    // (m_tagFrame == m_frameNumber), so DLSS-G interpolated from stale data and paced
    // against a frame count that never advanced - presenting ~4.7x the real rate from
    // a 2x generator, measured 2026-10-23.
    auto& svp = Device.m_SecondViewport;
    scopeFrame = !Device.true_pip_on && svp.IsSVPActive() &&
        (Device.dwFrame + 1) % svp.GetSVPFrameDelay() == 0;
    if (scopeFrame) return;
    // Presented-frame target: r__framelimit or Smart Frame Cap, whichever is lower. Sent to Reflex as is:
    // with DLSS-G running, Reflex's frameLimitUs limits the PRESENTED frames, generated ones included.
    // Measured 2026-12-17 (240 Hz, 4x): a 17865 us limit gave 56.0 fps presented from 14.0 rendered, so
    // dividing the target by the multiplier first (as this code did) capped the render rate at 1/16.
    float targetFps = ReflexLimitsFrames() ? float(ps_framelimiter) : 0.f;
    if (const float capFps = SmartFrameCapFps(); capFps > 0.f && (targetFps <= 0.f || capFps < targetFps))
        targetFps = capFps;
    const UINT limitUs = targetFps > 0.f ? UINT(1e6f / targetFps) : 0;
    LogFrameCap(*bridge, targetFps, limitUs);
    const u32 mode = EffectiveMode();
    R_CHK(bridge->BeginFrame(limitUs, mode != Off, FramesToGenerate(mode)));
}

void EndSimulation()
{
    auto* bridge = HW.PresentationBridge();
    if (!bridge || !simulationFrame || renderStarted) return;
    renderStarted = true;
    if (scopeFrame) return;
    if (auto* runtime = bridge->GetStreamline())
    {
        runtime->Marker(sl::PCLMarker::eSimulationEnd);
        runtime->Marker(sl::PCLMarker::eRenderSubmitStart);
    }
}

void BeginRender()
{
    // Loading-screen draws can bypass on_idle's simulation path. They get their
    // own token and paired markers, but never reuse an old scene capture.
    if (!simulationFrame) BeginSimulation();
    EndSimulation();
}

void EndPresent()
{
    simulationFrame = renderStarted = scopeFrame = false;
    auto* bridge = HW.PresentationBridge();
    // A runtime error turned FG off (the game keeps running). Reflect that in the
    // setting so the menu shows Off, and let the player turn it on again to retry.
    static u32 disabledNoticeUntil = 0;
    static bool disabledOutOfVram = false;
    if (ps_r_frame_generation && bridge && bridge->GenerationFailed())
    {
        Msg("! [FG] Frame generation was turned off after an error (see above). It can be turned on again in Video settings.");
        ps_r_frame_generation = Off;
        // Read before ClearGenerationFailure, which forgets the VRAM warning.
        disabledOutOfVram = bridge->GenerationOutOfVram();
        bridge->ClearGenerationFailure();
        disabledNoticeUntil = Device.dwTimeGlobal + 8000;
    }
    if (!ps_r_frame_generation)
        SetFrameGenerationError(Device.dwTimeGlobal >= disabledNoticeUntil ? nullptr : disabledOutOfVram ?
            "OUT OF VRAM FG STOPPED WORKING" :
            "Frame generation was turned off after an error. You can turn it on again in Video settings.");
    else if (!bridge || bridge->GenerationFailed() || !bridge->FrameGenerationReady())
        SetFrameGenerationError("Frame generation is unavailable. See the game log.");
    else if (!RuntimeMatchesSetting(*bridge))
        SetFrameGenerationError(!IsFsrMode(ps_r_frame_generation) && !StreamlineIntegration::CanInitialize() ?
            "DLSS frame generation needs a game restart after using FSR frame generation." :
            "Selected frame generation method is not active. Apply again or see the game log.");
    // Upscaling Off is the player's choice, not an error: the menu hides the frame
    // generation row then, and generation resumes when an upscaler is selected again.
    // Eligible() logs why it is not generating.
    else SetFrameGenerationError(nullptr);
}

// ReShade on DX12 runs on the presenting D3D12 device and never sees the game's depth
// buffer: the bridge copies the scene depth over. Only with ReShade loaded, so nobody
// else pays for it. Frame generation's own capture covers the frames it runs on.
static bool depthExportFailed{};

static void CaptureDepth(D3D12PresentBridge& bridge)
{
    if (!use_reshade || depthExportFailed) return;
    ID3D11Resource* depth = dlss::Active() ? dlss::SceneDepthTexture() : nullptr;
    ID3D11Resource* native{};
    if (!depth && HW.pBaseZB)
    {
        HW.pBaseZB->GetResource(&native);
        depth = native;
    }
    if (depth && FAILED(bridge.CaptureDepth(depth)))
    {
        depthExportFailed = true;
        bridge.SetDepthExport(false);
        Msg("! [ReShade] Depth for DX12 disabled: %s", bridge.LastFailure());
    }
    _RELEASE(native);
}

void CaptureScene()
{
    auto* bridge = HW.PresentationBridge();
    sceneCaptured = false;
    // The scope view has its own camera; leave the main view's history untouched.
    if (Device.m_SecondViewport.IsSVPFrame()) return;
    if (bridge) bridge->SetDepthExport(use_reshade && !depthExportFailed);
    if (!bridge || !Eligible() || !bridge->NeedsFGInputs()) { havePrevious = false; if (bridge) CaptureDepth(*bridge); return; }
    // Main frames are not consecutive while a 3D scope renders on alternate frames.
    // Under true PiP they are consecutive again (the SVP pass is in-frame), so keep the
    // tight gap there or a genuine discontinuity goes undetected and the history is not cut.
    const u32 maxGap = (!Device.true_pip_on && Device.m_SecondViewport.IsSVPActive())
        ? Device.m_SecondViewport.GetSVPFrameDelay() : 1;
    const float fgFovCutThreshold = ps_r_upscaler_no_ads_reset ? 60.f : 10.f;
    const bool cut = !havePrevious || Device.dwFrame <= previousFrame || Device.dwFrame - previousFrame > maxGap ||
        previousPosition.distance_to_sqr(Device.vCameraPosition) > 64.f ||
        previousDirection.dotproduct(Device.vCameraDirection) < .25f || _abs(previousFov - Device.fFOV) > fgFovCutThreshold;
    Fmatrix inverseProjection, inverseCurrent, clipToPrevious, previousToClip;
    // Projective matrices: Fmatrix::invert is a 4x3 affine inverse, so use the full 4x4 one.
    D3DXMatrixInverse((D3DXMATRIX*)&inverseProjection, nullptr, (D3DXMATRIX*)&Device.mProject);
    D3DXMatrixInverse((D3DXMATRIX*)&inverseCurrent, nullptr, (D3DXMATRIX*)&Device.mFullTransform);
    clipToPrevious.mul(cut ? Device.mFullTransform : previousTransform, inverseCurrent);
    D3DXMatrixInverse((D3DXMATRIX*)&previousToClip, nullptr, (D3DXMATRIX*)&clipToPrevious);
    FrameGenerationInputs inputs;
    ToFloats(inputs.viewToClip, Device.mProject);
    ToFloats(inputs.clipToView, inverseProjection);
    ToFloats(inputs.clipToPrevClip, clipToPrevious);
    ToFloats(inputs.prevClipToClip, previousToClip);
    const auto jitter = dlss::RasterJitter();
    inputs.jitterX = jitter.x;
    inputs.jitterY = jitter.y;
    // SSS stores current UV minus previous UV (unlike OGSR's NDC vectors).
    inputs.motionToUvX = inputs.motionToUvY = -1.f;
    const Fvector* vectors[]{&Device.vCameraPosition, &Device.vCameraTop, &Device.vCameraRight, &Device.vCameraDirection};
    float* targets[]{inputs.cameraPosition, inputs.cameraUp, inputs.cameraRight, inputs.cameraForward};
    for (int i = 0; i < 4; ++i) { targets[i][0] = vectors[i]->x; targets[i][1] = vectors[i]->y; targets[i][2] = vectors[i]->z; }
    inputs.cameraNear = -Device.mProject._43 / Device.mProject._33;
    inputs.cameraFar = -Device.mProject._43 / (Device.mProject._33 - 1.f);
    inputs.verticalFov = 2.f * atanf(1.f / Device.mProject._22);
    inputs.aspectRatio = Device.mProject._22 / Device.mProject._11;
    inputs.frameTimeDelta = Device.fTimeDelta * 1000.f;
    inputs.reset = cut;
    const HRESULT result = bridge->CaptureScene(dlss::SceneDepthTexture(), RImplementation.Target->rt_ssfx_motion_vectors->pSurface, inputs);
    if (FAILED(result)) { R_CHK(bridge->FailGeneration(bridge->LastFailure())); havePrevious = false; return; }
    if (ps_r_fg_diagnostics && (cut || Device.dwFrame % 240 == 0))
        Msg("[FG DIAG] Capture engineFrame=%u previous=%u cut=%u scope=%u render=%ux%u display=%ux%u",Device.dwFrame,previousFrame,unsigned(cut),
            unsigned(Device.m_SecondViewport.IsSVPActive()),dlss::RenderWidth(),dlss::RenderHeight(),Device.dwWidth,Device.dwHeight);
    previousFrame = Device.dwFrame;
    previousTransform = Device.mFullTransform;
    previousPosition = Device.vCameraPosition;
    previousDirection = Device.vCameraDirection;
    previousFov = Device.fFOV;
    havePrevious = true;
    sceneCaptured = true;
}

bool NeedsSceneInputs()
{
    auto* bridge = HW.PresentationBridge();
    return bridge && Eligible() && bridge->NeedsFGInputs();
}

void CaptureHudless(ID3D11Texture2D* source)
{
    auto* bridge = HW.PresentationBridge();
    if (!bridge) return;
    const HRESULT result = bridge->CaptureHudless(sceneCaptured, source);
    sceneCaptured = false;
    if (FAILED(result)) R_CHK(bridge->FailGeneration(bridge->LastFailure()));
}

namespace
{
// File version of a loaded module, "none" when it is not loaded.
void ModuleVersion(const wchar_t* module, char* out, size_t size)
{
    xr_strcpy(out, size, "none");
    HMODULE handle = GetModuleHandleW(module);
    wchar_t path[MAX_PATH]{};
    if (!handle || !GetModuleFileNameW(handle, path, MAX_PATH)) return;
    DWORD ignored = 0;
    const DWORD bytes = GetFileVersionInfoSizeW(path, &ignored);
    xr_vector<u8> data(bytes);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!bytes || !GetFileVersionInfoW(path, 0, bytes, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", (void**)&info, &length) || !info)
    {
        xr_strcpy(out, size, "loaded, no version");
        return;
    }
    xr_sprintf(out, size, "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
        HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
}
}

const char* RuntimeVersions()
{
    static string512 text;
    auto* bridge = HW.PresentationBridge();
    if (!bridge) return "no DX12 presentation bridge";
    string64 dlssg, sl;
    ModuleVersion(L"nvngx_dlssg.dll", dlssg, sizeof(dlssg));
    ModuleVersion(L"sl.dlss_g.dll", sl, sizeof(sl));
    const char* fsr = bridge->FsrFrameGenerationVersion();
    string64 mfg{};
    if (bridge->HasNoExcuseFg())
        xr_sprintf(mfg, ", NoExcuse-FG max %ux", bridge->FsrMaxFramesToGenerate() + 1u);
    xr_sprintf(text, "runtime %s, FSR frame generation %s, nvngx_dlssg %s, sl.dlss_g %s%s",
        bridge->RuntimeName(), fsr && *fsr ? fsr : "none", dlssg, sl, mfg);
    return text;
}

void Reset()
{
    havePrevious = simulationFrame = renderStarted = scopeFrame = sceneCaptured = false;
    lastReason = nullptr;
    if (auto* bridge = HW.PresentationBridge()) bridge->ResetHistory();
}

namespace
{
// Refresh of the monitor holding the game window, re-read every few seconds (the window can move).
float WindowRefreshHz()
{
    static float hz = 0.f;
    static DWORD readAt = 0;
    const DWORD now = GetTickCount();
    if (hz <= 0.f || now - readAt > 3000)
    {
        readAt = now;
        MONITORINFOEXA mi = {};
        mi.cbSize = sizeof(mi);
        DEVMODEA dm = {};
        dm.dmSize = sizeof(dm);
        if (GetMonitorInfoA(MonitorFromWindow(HW.m_hWnd, MONITOR_DEFAULTTONEAREST), &mi) &&
            EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            hz = float(dm.dmDisplayFrequency);
    }
    return hz;
}
}

// Smart Frame Cap (r_smart_frame_cap): OptiScaler's VRR Frame Cap Calculator, done for the player. Same
// formula, 1000 / (1000/Hz + 0.3 ms) to one decimal (223.9 at 240 Hz, 138.0 at 144 Hz), from the refresh of
// the monitor holding the window (re-read every 3 s, so a monitor or refresh change is picked up). Applied
// with frame generation on or off; menus and pause keep the engine's eco limiter. Without a cap the
// generated frames outran the display: the compositor dropped 17-20% of them (PresentMon, 240 Hz, 4x,
// 2026-12-17).
// While Smart Frame Cap is on: the target, the Reflex limit sent, and what was measured over a second,
// rendered frames per second and the frames DLSS-G actually presented per rendered frame (Streamline's
// numFramesActuallyPresented), so a run shows the presented rate the player sees. Logged when the target
// or the multiplier changes (after a settling second), not every second.
void LogFrameCap(D3D12PresentBridge& bridge, float targetFps, UINT limitUs)
{
    static DWORD since = 0;
    static u32 frames = 0;
    static UINT64 presented0 = 0, rendered0 = 0;
    if (!ps_r_smart_frame_cap)
    {
        since = 0;
        return;
    }
    const DWORD now = GetTickCount();
    if (!since)
    {
        since = now;
        frames = 0;
        presented0 = bridge.TotalPresented();
        rendered0 = bridge.EnabledPresents();
        return;
    }
    ++frames;
    if (now - since < 1000)
        return;
    static float stateTarget = -1.f, stateScale = -1.f;
    static int secondsInState = 0;
    if (targetFps != stateTarget || FrameLimitScale() != stateScale)
    {
        stateTarget = targetFps;
        stateScale = FrameLimitScale();
        secondsInState = 0;
    }
    const bool log = ++secondsInState == 2; // the second full second in this state
    const float seconds = float(now - since) / 1000.f;
    const UINT64 fgRendered = bridge.EnabledPresents() - rendered0;
    const float perFrame = fgRendered ? float(bridge.TotalPresented() - presented0) / float(fgRendered) : 1.f;
    const float renderedFps = float(frames) / seconds;
    if (log) Msg("[Smart Frame Cap] refresh %.0f Hz, target %.1f fps presented, multiplier %.0f, Reflex limit %u us (%.1f fps); "
        "measured %.1f fps rendered x %.2f presented per frame = %.1f fps presented",
        WindowRefreshHz(), targetFps, FrameLimitScale(), limitUs, limitUs ? 1e6f / float(limitUs) : 0.f,
        renderedFps, perFrame, renderedFps * perFrame);
    since = now;
    frames = 0;
    presented0 = bridge.TotalPresented();
    rendered0 = bridge.EnabledPresents();
}

float SmartFrameCapFps()
{
    if (!ps_r_smart_frame_cap)
        return 0.f;
    auto* bridge = HW.PresentationBridge();
    if (!bridge || (!bridge->GetStreamline() && bridge->Runtime() != PresentRuntime::Fsr) || Device.Paused() || IsMainMenuActive())
        return 0.f;
    const float hz = WindowRefreshHz();
    if (hz <= 30.f)
        return 0.f;
    constexpr float marginMs = 0.3f;
    return std::round(10000.f / (1000.f / hz + marginMs)) / 10.f;
}

bool ReflexLimitsFrames()
{
    auto* bridge = HW.PresentationBridge();
    // Menus and pause keep the engine's own eco limiter. Reflex also applies Smart Frame Cap when active.
    return (ps_framelimiter > 0 || SmartFrameCapFps() > 0.f) && bridge && bridge->GetStreamline() &&
        !bridge->GenerationFailed() && !Device.Paused() && !IsMainMenuActive();
}

float FrameLimitScale()
{
    auto* bridge = HW.PresentationBridge();
    return bridge && bridge->GenerationActive() ? float(bridge->GenerationMultiplier()) : 1.f;
}
}
