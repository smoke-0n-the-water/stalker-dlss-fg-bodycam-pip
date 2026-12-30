#pragma once
#include <cstdint>
#include <d3d12.h>

struct NnrTelemetry
{
    bool dllLoaded{};
    bool sessionActive{};
    bool building{};
    bool failed{};
    uint32_t frameW{}, frameH{};
    uint32_t modelW{}, modelH{};
    uint32_t maxPasses{};
    uint32_t networkKind{}; // 0=FP8 RDNA4, 1=RDNA3 FP16, 2=RDNA3 ACO, 3=RDNA2
    uint32_t experimental{};
    uint32_t buildStage{}, buildDone{}, buildTotal{};
    uint32_t historyConsumedPct{};
    uint32_t dispatches{};
    uint64_t frames{};
    float gpuMsMedian{};
    float gpuMsP95{};
    float buildSeconds{};
    char status[128]{};
    char lastError[256]{};
};

struct NnrFrameParams
{
    ID3D12Resource* color{};
    D3D12_RESOURCE_STATES colorState{};
    uint32_t width{};
    uint32_t height{};
    ID3D12Resource* motion{};
    D3D12_RESOURCE_STATES motionState{};
    float motionScaleX{};
    float motionScaleY{};
    ID3D12Resource* depth{};
    D3D12_RESOURCE_STATES depthState{};
    bool depthInverted{};
    bool reset{};
    bool linearInput{};
    float exposure{}; // <=0 uses white_point alone
};

class MochizukiNrBridge
{
public:
    using Logger = void (*)(const char* text);
    MochizukiNrBridge() = default;
    ~MochizukiNrBridge();
    MochizukiNrBridge(const MochizukiNrBridge&) = delete;
    MochizukiNrBridge& operator=(const MochizukiNrBridge&) = delete;

    bool Load(Logger logger);
    bool IsLoaded() const;
    bool IsSessionActive() const;
    bool EnsureSession(ID3D12Device* device, ID3D12CommandQueue* queue);
    bool PrepareFrame(const NnrFrameParams& params, ID3D12GraphicsCommandList* producerCmd, ID3D12Resource*& outColor);
    bool RecordInputs(ID3D12GraphicsCommandList* producerCmd);
    bool Enqueue(ID3D12CommandQueue* queue);
    bool RecordOutputs(ID3D12GraphicsCommandList* consumerCmd);
    void Retire();
    void CancelUnsubmitted();
    void ResetHistory();
    void Drain();
    void ReleaseSession();
    void Shutdown();
    void GetTelemetry(NnrTelemetry& out) const;

private:
    struct Impl;
    Impl* m_impl{};
};
