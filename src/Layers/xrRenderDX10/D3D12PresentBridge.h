// Adapted from OGSR; credits: OGSR team and xrSimpAI.
#pragma once

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "DlssD3D12.h"
#include "HdrOutput.h"
#include "MochizukiNrBridge.h"
#include "StreamlineIntegration.h"

// FSR SDK 2 headers stay out of this header: the DX11 FSR3 path includes the
// SDK 1.x headers, which define some of the same type names.
class FfxApi;
struct ffxDispatchDescFrameGeneration;

// Who owns the DX12 swapchain. Fixed for the bridge's lifetime; switching rebuilds it.
// Streamline: proxy swapchain with Reflex, optional DLSS-G (also used for FG Off).
// Fsr: AMD FSR frame-generation swapchain. Plain: no runtime (fallback).
enum class PresentRuntime { Plain, Streamline, Fsr };

// API-neutral per-frame data for frame generation, filled by the renderer.
// Matrices are row-major for row vectors (D3DX/X-Ray layout).
struct FrameGenerationInputs
{
    float viewToClip[16]{}, clipToView[16]{}, clipToPrevClip[16]{}, prevClipToClip[16]{};
    float jitterX{}, jitterY{};             // Pixels, as used for the scene raster.
    float motionToUvX{}, motionToUvY{};     // Scale from stored vectors to current->previous UV.
    float cameraPosition[3]{}, cameraUp[3]{}, cameraRight[3]{}, cameraForward[3]{};
    float cameraNear{}, cameraFar{}, verticalFov{}, aspectRatio{}, frameTimeDelta{};
    bool reset{};
};

struct UpscaleInputs
{
    float jitterX{}, jitterY{};         // Pixels.
    float motionScaleX{}, motionScaleY{}; // To current->previous pixels at render size.
    float frameTimeDelta{}, cameraNear{}, cameraFar{}, verticalFov{};
    bool reset{};
};

// Native D3D11 rendering + native D3D12 presentation on the same adapter.
// All methods are called on the render/present thread using the immediate context.
class D3D12PresentBridge final
{
public:
    using Logger = StreamlineIntegration::Logger;
    D3D12PresentBridge();
    ~D3D12PresentBridge();
    D3D12PresentBridge(const D3D12PresentBridge&) = delete;
    D3D12PresentBridge& operator=(const D3D12PresentBridge&) = delete;

    HRESULT Initialize(IDXGIFactory2* factory, IDXGIAdapter* adapter, ID3D11Device* device11,
        ID3D11DeviceContext* context11, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc, bool debug,
        PresentRuntime runtime, Logger logger = nullptr, bool profiling = false,
        bool allowUnsignedProxies = false);
    HRESULT Resize(UINT width, UINT height, DXGI_FORMAT format, UINT flags);
    // HDR output: wanted is read by Initialize and Resize, whiteNits every frame. The game keeps drawing to
    // the SDR format it asked for; only what is presented, and frame generation's HUD-less image, is HDR10.
    void SetHdr(bool wanted, float whiteNits) { m_hdrWanted = wanted; m_hdrWhite = whiteNits; }
    bool HdrActive() const { return m_hdr; }
    HRESULT Present(UINT interval, UINT flags);
    HRESULT GetRenderTargetView(ID3D11RenderTargetView** view) const;
    HRESULT FailGeneration(const char* reason);
    bool GenerationFailed() const { return m_fgFailed; }
    // Runs the device-failure report as if Present had failed with result (r__debug_device_removed).
    void ReportDeviceFailureForTest(HRESULT result);
    // DLSS-G reported low video memory since generation last (re)started.
    bool GenerationOutOfVram() const { return m_runtimeKind == PresentRuntime::Streamline && m_streamline.OutOfVram(); }
    // After an automatic disable, let FG start again when the player re-enables it.
    void ClearGenerationFailure();
    // Acquire BEFORE recording/executing any frame commands that touch the shared targets.
    // Independent of the proxy's backbuffer index, which can change when FG is toggled.
    HRESULT AcquireFrame();
    HRESULT SubmitFrame(); // One color copy: shared D3D11 target -> D3D12 backbuffer.
    HRESULT WaitIdle();
    HRESULT AfterPresent();

    PresentRuntime Runtime() const { return m_runtimeKind; }
    const char* RuntimeName() const;
    // A frame-generation runtime is loaded and has not failed.
    bool FrameGenerationReady() const;
    // The last presented frame was submitted with generation enabled.
    bool GenerationActive() const { return m_lastGenerated; }
    // frames DLSS-G actually presented since startup, and the rendered frames they came from
    UINT64 TotalPresented() const { return m_totalPresented; }
    UINT64 EnabledPresents() const { return m_enabledPresents; }
    // Displayed frames per rendered frame while generating (2-6 for FSR with NoExcuse-FG, 2 for stock FSR, 2-4 for DLSS-G).
    UINT GenerationMultiplier() const;
    bool VSyncBlocksGeneration() const { return m_vsyncBlocked; }
    StreamlineIntegration* GetStreamline() { return m_streamline.IsReady() ? &m_streamline : nullptr; }
    // framesToGenerate: 1 = 2x, 2 = 3x, 3 = 4x, 4 = 5x, 5 = 6x; applied when this frame is submitted.
    HRESULT BeginFrame(UINT frameLimitUs, bool allowGeneration, UINT framesToGenerate = 1);
    HRESULT CaptureScene(ID3D11Resource* depth, ID3D11Resource* motion, const FrameGenerationInputs& inputs);
    // source: an image to use instead of the presentation surface, same size and format.
    HRESULT CaptureHudless(bool valid, ID3D11Texture2D* source = nullptr);
    bool NeedsFGInputs() const;
    // ReShade runs on this D3D12 device, which never sees the game's depth buffer. When
    // enabled (only with ReShade loaded), the scene depth captured for the frame is also
    // copied into one stable texture that ReShade can bind.
    void SetDepthExport(bool enabled) { m_depthExportWanted = enabled; }
    HRESULT CaptureDepth(ID3D11Resource* depth); // Frames whose depth FG does not capture.
    // This frame's exported depth (R32_FLOAT, render size, shader-resource state while
    // presenting), or null. The generation changes whenever the texture is recreated.
    ID3D12Resource* ExportedDepth() const { return m_depthValid ? m_depthExport12.Get() : nullptr; }
    UINT64 DepthExportGeneration() const { return m_depthExportGeneration; }
    void ResetHistory() { m_resetHistory = true; }
    HRESULT SuspendGeneration();
    void Shutdown();

    // DX12 AMD FSR upscaling (FSR 4 on supported Radeon GPUs, runtime fallback elsewhere).
    // Inputs are copied/converted into shared textures; the DX11 queue waits for the
    // upscaled output on the GPU. The output texture is stable until DestroyUpscaler.
    HRESULT CreateUpscaler(UINT renderWidth, UINT renderHeight, UINT displayWidth, UINT displayHeight, bool hdr);
    void DestroyUpscaler();
    HRESULT Upscale(ID3D11Texture2D* color, ID3D11Texture2D* depth, ID3D11Texture2D* motion, const UpscaleInputs& inputs);
    HRESULT WaitUpscalerIdle();
    ID3D11Texture2D* UpscaleOutput() const { return m_upOutput11.Get(); }
    const char* UpscalerVersion() const { return m_upVersion.c_str(); }
    bool UpscalerReady() const { return m_upContext != nullptr; }
    // Native AMD Mochi Neural Rendering (AMD GPUs only; null/unavailable on NVIDIA & Intel).
    bool IsNnrAvailable() const;
    bool NnrAlive() const { return m_nnr && m_nnr->IsSessionActive(); }
    void HoldNnr(bool hold) { m_nnrHold = hold; } // while ray tracing exists, see rt/neural_guard.h
    void GetNnrTelemetry(NnrTelemetry& out) const;
    void ResetNnrHistory();
    void ReleaseNnrSession();
    // AMD FSR runtime present (signed loader beside the exe) and the versions it would
    // select on this GPU, e.g. "4.1.2" or "3.1.6"; empty when unavailable. Cached.
    bool FsrRuntimeAvailable();
    const char* FsrUpscalerVersion();
    const char* FsrFrameGenerationVersion();
    // 0 = unavailable, 1 = stock 2x, 2..5 = NoExcuse-FG 3x..6x.
    UINT FsrMaxFramesToGenerate() const;
    bool HasNoExcuseFg() const { return m_noExcuseFgLoaded; }
    // Native DX12 NGX/DLSS Super Resolution upscaling on the same shared queue and textures.
    bool ProbeDlssUpscaler(const wchar_t* dataPath, std::string* failReason = nullptr);
    bool DlssOptimalSize(UINT displayWidth, UINT displayHeight, int quality,
        UINT& renderWidth, UINT& renderHeight, float& sharpness) const;
    HRESULT CreateDlssUpscaler(UINT renderWidth, UINT renderHeight, UINT displayWidth, UINT displayHeight,
        int quality, int preset, bool hdr);
    void DestroyDlssUpscaler();
    void ShutdownDlssUpscaler();
    HRESULT DlssUpscale(ID3D11Texture2D* color, ID3D11Texture2D* depth, ID3D11Texture2D* motion,
        const UpscaleInputs& inputs, float sharpness = 0.0f);
    bool DlssUpscalerReady() const;
    const char* LastFailure() const { return m_failureStage ? m_failureStage : "none"; }

    // Stable per-slot native D3D11 resources; cache views at creation, select at frame start.
    HRESULT GetRenderSurface(ID3D11Texture2D** surface) const;
    HRESULT GetRenderSurface(UINT slot, ID3D11Texture2D** surface) const;
    UINT SurfaceCount() const { return UINT(m_slots.size()); }
    UINT CurrentSlot() const { return m_currentSlot; }
    ID3D12Resource* GetCapturedInput(UINT input) const; // Diagnostics, valid until slot reuse/resize.
    struct Statistics
    {
        UINT64 frames{}, sceneCaptures{}, hudlessCaptures{}, inputRebuilds{};
        UINT64 allocatorWaits{}, reuseWaits{}, allocatorWaitTicks{}, maxAllocatorWaitTicks{};
        UINT64 copySamples{}, copyTicks{}, colorBytes{}, inputCopyBytes{};
        UINT64 upscales{};
    };
    const Statistics& GetStatistics() const { return m_statistics; }
    IDXGISwapChain3* GetSwapChain() const { return m_swapChain.Get(); }
    ID3D12Device* GetDevice() const { return m_device12.Get(); }
    ID3D12CommandQueue* GetQueue() const { return m_queue.Get(); }
    const char* FailureStage() const { return m_failureStage; }

private:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Slot
    {
        // What goes to the back buffer. The game draws straight into it, or with HDR output into sdr11.
        ComPtr<ID3D12Resource> shared12;
        ComPtr<ID3D11Texture2D> shared11;
        ComPtr<ID3D11Texture2D> sdr11;
        ComPtr<ID3D11UnorderedAccessView> sharedUAV, hudlessUAV; // HDR output only
        ComPtr<ID3D11RenderTargetView> view11;
        ID3D11Texture2D* Drawn() const { return sdr11 ? sdr11.Get() : shared11.Get(); }
        ComPtr<ID3D12Resource> backBuffer;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> commands;
        UINT64 finished{};
        UINT64 retired{};
        // DLSS-G's "inputs processed" fence for this slot's last generated frame.
        // Checked on the CPU before DX11 rewrites the inputs; never waited on by
        // the presenting queue (see AfterPresent).
        ComPtr<ID3D12Fence> inputFence;
        UINT64 inputValue{};
        bool timestampPending{};
        ComPtr<ID3D12Resource> inputs12[3]; // depth, motion, HUD-less color
        ComPtr<ID3D11Texture2D> inputs11[3];
        ComPtr<ID3D11UnorderedAccessView> depthUAV, motionUAV;
    };

    HRESULT CreateSurfaces();
    void ChooseHdr();
    HRESULT ApplyColorSpace();
    DXGI_FORMAT OutputFormat() const { return m_hdr ? HdrOutput::Format : m_desc.Format; }
    HRESULT ConvertToHdr(ID3D11Texture2D* source, ID3D11UnorderedAccessView* target);
    HRESULT EnsureCaptureState();
    HRESULT CreateSharedFence(ComPtr<ID3D12Fence>& fence12, ComPtr<ID3D11Fence>& fence11);
    HRESULT CreateSharedTexture(UINT width, UINT height, DXGI_FORMAT format, bool unorderedAccess,
        ComPtr<ID3D12Resource>& texture12, ComPtr<ID3D11Texture2D>& texture11);
    void KeepResident(ID3D12Resource* texture12, ID3D11Texture2D* texture11);
    HRESULT WaitFor(ID3D12Fence* fence, UINT64 value, bool allocatorReuse = false);
    void WaitAllInputFences();
    HRESULT Check(HRESULT result, const char* stage);
    // Once per bridge: fence progress and device-removed reasons after a timeout or device loss.
    void ReportStall(const char* stage, HRESULT result);
    // DXGI_FORMAT_UNKNOWN motion: depth only (ReShade export without frame generation).
    HRESULT CreateInputs(UINT width, UINT height, DXGI_FORMAT motionFormat);
    HRESULT PrepareDepthExport();
    // Converts engine depth (D24S8/R32) and SSS motion (RGBA16F) to R32F/RG16F UAVs in a
    // private context state; optionally copies one more resource there (unbound source).
    HRESULT ConvertDepthMotion(ID3D11Texture2D* depth, ID3D11Texture2D* motion,
        ID3D11UnorderedAccessView* depthOut, ID3D11UnorderedAccessView* motionOut, UINT width, UINT height, bool sample,
        ID3D11Resource* copyTarget = nullptr, ID3D11Resource* copySource = nullptr);
    HRESULT SampleInputs();
    void LogDeviceCapabilities();
    void SampleDisplayedFrames();

    // AMD FSR frame generation (Fsr runtime only).
    HRESULT CreateFsrSwapChain(IDXGIFactory2* factory, HWND window, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC& fullscreen,
        ComPtr<IDXGISwapChain1>& swapChain);
    HRESULT CreateFsrFrameGeneration();
    void DestroyFsrFrameGeneration();
    HRESULT ConfigureFsr(bool generate, Slot& slot);
    bool ProbeNoExcuseFg();
    void ApplyNoExcuseMultiplier(UINT framesToGenerate);
    static uint32_t FsrGenerateCallback(ffxDispatchDescFrameGeneration* params, void* user);
    HRESULT SetGeneration(bool enabled);
    HRESULT TagStreamline(Slot& slot);

    HMODULE m_runtime{};
    PresentRuntime m_runtimeKind{PresentRuntime::Plain};
    StreamlineIntegration m_streamline;
    std::unique_ptr<FfxApi> m_ffx;
    void* m_fsrSwapChainContext{}; // ffxContext
    void* m_fsrFrameGeneration{};  // ffxContext
    UINT64 m_fsrFrameId{};
    std::string m_fsrFgVersion;
    HMODULE m_noExcuseModule{};
    bool m_noExcuseOwned{};
    bool m_noExcuseProbed{};
    bool m_noExcuseFgLoaded{};
    uint32_t (*m_noExcuseGetVersion)(){};
    int32_t (*m_noExcuseGetMaxMultiplier)(){};
    int32_t (*m_noExcuseGetMultiplier)(){};
    int32_t (*m_noExcuseSetNativeHost)(int32_t){};
    int32_t (*m_noExcuseSetMultiplier)(int32_t){};
    int32_t (*m_noExcuseSetPrewarmMultiplier)(int32_t){};
    UINT m_fsrMaxFramesToGenerate{0};
    UINT m_fsrLastAppliedMultiplier{};
    UINT m_fsrPrewarmMultiplier{};
    ComPtr<ID3D12Device> m_proxyDevice;
    HANDLE m_fenceEvent{};
    ComPtr<ID3D11Device5> m_device11;
    ComPtr<ID3D11DeviceContext4> m_context11;
    ComPtr<ID3D12Device> m_device12;
    UINT m_adapterVendorId{};
    ComPtr<ID3D12CommandQueue> m_queue;
    ComPtr<IDXGISwapChain3> m_swapChain;
    ComPtr<IDXGIAdapter3> m_adapter;
    // Separate monotonic timelines: DX11 ready, presentation copy done, FG inputs retired.
    ComPtr<ID3D12Fence> m_ready12, m_finished12;
    ComPtr<ID3D11Fence> m_ready11, m_finished11;
    ComPtr<ID3D12Fence> m_retired12;
    ComPtr<ID3D11Fence> m_retired11;
    std::vector<Slot> m_slots;
    DXGI_SWAP_CHAIN_DESC1 m_desc{}; // as the game asked for it; the swap chain's own format is OutputFormat()
    HWND m_window{};
    HdrOutput m_hdrOutput;
    bool m_hdrWanted{}, m_hdr{};
    float m_hdrWhite{200.f};
    UINT64 m_serial{}; // m_ready11 / m_ready12
    UINT64 m_finishedSerial{}, m_retiredSerial{}; // m_finished12, m_retired12: each fence counts by itself
    UINT64 m_lastReady{}, m_lastRetired{}; // last values signalled, for ReportStall
    bool m_stallReported{};
    UINT m_currentSlot{}, m_nextSlot{};
    bool m_acquired{}, m_submitted{}, m_submittedFG{}, m_lastGenerated{}, m_vsyncBlocked{};
    UINT m_inputWidth{}, m_inputHeight{};
    DXGI_FORMAT m_motionFormat{DXGI_FORMAT_UNKNOWN};
    ComPtr<ID3D11Texture2D> m_depthSource;
    ComPtr<ID3D11ShaderResourceView> m_depthSRV;
    ComPtr<ID3D11ComputeShader> m_depthShader, m_diagnosticShader;
    ComPtr<ID3DDeviceContextState> m_captureState;
    ComPtr<ID3D11ShaderResourceView> m_motionSRV;
    ComPtr<ID3D11Texture2D> m_motionSource, m_depthCopy;
    ComPtr<ID3D11Buffer> m_diagnosticBuffer, m_diagnosticReadback;
    ComPtr<ID3D11UnorderedAccessView> m_diagnosticUAV;
    bool m_diagnosticPending{}, m_fgFailed{};
    UINT64 m_diagnosticFrame{};
    FrameGenerationInputs m_inputs{};
    UINT m_framesToGenerate{1};
    bool m_allowGeneration{}, m_sceneValid{}, m_hudlessValid{}, m_resetHistory{true};
    ID3D11Texture2D* m_capturedDepthSrc{};
    ID3D11Texture2D* m_capturedMotionSrc{};
    ComPtr<ID3D12Resource> m_depthExport12;
    UINT64 m_depthExportGeneration{};
    bool m_depthExportWanted{}, m_depthValid{}, m_depthExportFailed{};
    // Logged once per bridge: whether the shared surfaces got their residency priority.
    bool m_residencyLogged{}, m_residencyFailureLogged{};
    Statistics m_statistics{};
    bool m_profiling{};
    UINT64 m_generatedPresents{}, m_enabledPresents{}, m_totalPresented{}, m_markerFrames{};
    UINT64 m_displayPresentBase{}, m_displayFrameBase{};
    Logger m_logger{};
    ComPtr<ID3D12QueryHeap> m_timestampHeap;
    ComPtr<ID3D12Resource> m_timestampReadback;
    UINT64 m_timestampFrequency{};
    void ReportStatistics();
    const char* m_failureStage{"none"};

    // DX12 upscaler: own direct queue so it never waits behind frame generation.
    enum class UpscalerApi { None, Fsr, Dlss };
    static constexpr UINT UpscaleAllocators = 3;
    HRESULT EnsureUpscalerResources(UINT renderWidth, UINT renderHeight, UINT displayWidth, UINT displayHeight,
        const wchar_t* queueName);
    void ReleaseUpscalerResources();
    UpscalerApi m_upscalerApi{UpscalerApi::None};
    bool m_allowUnsignedProxies{};
    bool m_shuttingDown{};
    dlss::D3D12Backend m_dlss;
    std::unique_ptr<MochizukiNrBridge> m_nnr;
    ComPtr<ID3D12CommandAllocator> m_nnrAllocators[UpscaleAllocators];
    ComPtr<ID3D12GraphicsCommandList> m_nnrCommands;
    bool m_nnrWasEnabled{};
    bool m_nnrHold{};
    void* m_upContext{}; // ffxContext
    int m_fsrAvailable{-1};
    std::string m_fsrUpscalerDefault, m_fsrFrameGenerationDefault;
    std::string FsrDefaultVersion(uint64_t createDescType);
    std::string m_upVersion;
    bool m_upHdr{}, m_upNonLinear{}, m_upNonLinearDispatch{};
    UINT m_upRenderWidth{}, m_upRenderHeight{}, m_upDisplayWidth{}, m_upDisplayHeight{};
    ComPtr<ID3D12CommandQueue> m_upQueue;
    ComPtr<ID3D12CommandAllocator> m_upAllocators[UpscaleAllocators];
    UINT64 m_upAllocatorFence[UpscaleAllocators]{};
    ComPtr<ID3D12GraphicsCommandList> m_upCommands;
    ComPtr<ID3D12Fence> m_upReady12, m_upDone12;
    ComPtr<ID3D11Fence> m_upReady11, m_upDone11;
    UINT64 m_upSerial{};
    ComPtr<ID3D12Resource> m_upColor12, m_upDepth12, m_upMotion12, m_upOutput12;
    ComPtr<ID3D11Texture2D> m_upColor11, m_upDepth11, m_upMotion11, m_upOutput11;
    ComPtr<ID3D11UnorderedAccessView> m_upDepthUAV, m_upMotionUAV;
    DXGI_FORMAT m_upColorFormat{DXGI_FORMAT_UNKNOWN};
};
