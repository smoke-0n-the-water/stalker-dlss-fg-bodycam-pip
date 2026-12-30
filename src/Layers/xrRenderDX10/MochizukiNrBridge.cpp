#include "MochizukiNrBridge.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

// Engine cvars defined in xrRender_console.cpp.
extern int ps_r_nnr_enable;
extern int ps_r_nnr_model;
extern int ps_r_nnr_style;
extern int ps_r_nnr_style_grade;
extern int ps_r_nnr_auto_mask;
extern int ps_r_nnr_passes;
extern int ps_r_nnr_cascade_detail;
extern int ps_r_nnr_anti_halo;
extern int ps_r_nnr_temporal;
extern int ps_r_nnr_history_precision;
extern int ps_r_nnr_use_depth;
extern int ps_r_nnr_smooth_residual;
extern int ps_r_nnr_linear_input;
extern int ps_r_nnr_enlarge_mode;
extern int ps_r_nnr_classic_scaler;
extern int ps_r_nnr_preprocess;
extern int ps_r_nnr_preprocess_exposure;
extern int ps_r_nnr_preprocess_curve;
extern int ps_r_nnr_aco;

extern float ps_r_nnr_intensity;
extern float ps_r_nnr_detail_strength;
extern float ps_r_nnr_color_strength;
extern float ps_r_nnr_local_tone;
extern float ps_r_nnr_local_structure;
extern float ps_r_nnr_skin_structure;
extern float ps_r_nnr_scale;
extern float ps_r_nnr_anti_halo_margin;
extern float ps_r_nnr_history_strength;
extern float ps_r_nnr_smooth_threshold;
extern float ps_r_nnr_smooth_strength;
extern float ps_r_nnr_max_ratio;
extern float ps_r_nnr_white_point;
extern float ps_r_nnr_preprocess_bias_ev;
extern float ps_r_nnr_preprocess_contrast;
extern float ps_r_nnr_preprocess_saturation;

namespace
{
// Self-contained C ABI for MochizukiNrRuntime.dll (verified against LmxxfNrApi.h & MochizukiNrControls.h).
constexpr uint32_t LMXXF_NR_ABI_VERSION = 1u;
constexpr int32_t LMXXF_NR_OK = 0;

constexpr uint32_t LMXXF_NR_CREATE_FLAG_ZERO_OUTPUT_FALLBACK = 1u << 0;
constexpr uint32_t LMXXF_NR_CREATE_FLAG_ACO = 1u << 1;

constexpr uint32_t LMXXF_NR_FRAME_FLAG_STRENGTH = 1u << 0;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_CODEC_PASSTHROUGH = 1u << 2;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_TEMPORAL = 1u << 3;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_SMOOTH_RESIDUAL = 1u << 4;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_STYLE = 1u << 5;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_VIT_REUSE = 1u << 6;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_COMPACT_1080 = 1u << 7;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_INT4 = 1u << 8;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_PASS3_ESTIMATE = 1u << 9;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_SKIN_PROTECT = 1u << 10;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_CASCADE_DETAIL = 1u << 11;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_ANTI_HALO = 1u << 12;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_ORIGINAL_MODEL = 1u << 13;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_FIRST_PASS = 1u << 14;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_AUTO_WHITE = 1u << 15;
constexpr uint32_t LMXXF_NR_FRAME_FLAG_EXPERIMENTAL = 1u << 16;

constexpr uint32_t MOCHIZUKI_NR_FEATURE_ANY_QUEUE = 1u;

struct LmxxfNrCapabilities
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t max_input_width;
    uint32_t max_input_height;
    uint32_t history_supported;
    uint32_t overlap_supported;
    uint32_t graph_supported;
    uint32_t hip_ready;
    uint32_t gfx1201_target;
};

struct LmxxfNrCreateInfo
{
    uint32_t struct_size;
    void* device;
    void* queue;
    const wchar_t* assets_directory;
    uint32_t flags;
};

struct LmxxfNrFrameInfo
{
    uint32_t struct_size;
    uint64_t session_id;
    uint64_t frame_id;
    uint64_t list_generation;
    void* command_list;
    uint32_t color_width;
    uint32_t color_height;
    void* color;
    uint32_t color_state;
    uint32_t flags;
    float transfer_strength;
    float color_strength;
    uint32_t debug_view;
    float model_scale;
    uint32_t passes;
    void* motion;
    uint32_t motion_state;
    uint32_t motion_width;
    uint32_t motion_height;
    float motion_scale_x;
    float motion_scale_y;
    uint32_t reset;
    float smooth_threshold;
    float smooth_strength;
    uint32_t style;
    void* depth;
    uint32_t depth_state;
    uint32_t depth_inverted;
};

struct LmxxfNrJob
{
    uint32_t struct_size;
    void* handle;
    void* private_output;
    void* first_pass_output;
};

struct LmxxfNrApi
{
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t (*QueryCapabilities)(LmxxfNrCapabilities* out);
    int32_t (*Create)(const LmxxfNrCreateInfo* info, void** context);
    int32_t (*Destroy)(void* context);
    int32_t (*PrepareSession)(void* context);
    int32_t (*PrepareFrame)(void* context, const LmxxfNrFrameInfo* info, LmxxfNrJob* job);
    int32_t (*RecordInputs)(void* context, void* job, void* command_list);
    int32_t (*EnqueueHip)(void* context, void* job, void* command_queue);
    int32_t (*RecordOutputs)(void* context, void* job, void* command_list);
    int32_t (*ExecuteAfterProducer)(void* context, void* job, void* command_queue);
    int32_t (*CancelUnsubmitted)(void* context, void* job);
    int32_t (*Poll)(void* context, void* job, uint32_t* state);
    int32_t (*Retire)(void* context, void* job);
    int32_t (*ResetHistory)(void* context);
    int32_t (*Drain)(void* context);
    int32_t (*GetStatus)(void* context, char* buf, uint32_t buf_chars);
    int32_t (*GetLastError)(char* buf, uint32_t buf_chars);
};

struct MochizukiNrPassControls
{
    uint32_t used;
    uint32_t style;
    float intensity;
    float local_tone;
    float local_structure;
    float skin_structure;
    uint32_t automatic_mask;
    uint32_t reserved;
};

struct MochizukiNrControls
{
    uint32_t struct_size;
    uint32_t flags;
    float intensity;
    uint32_t style;
    float local_tone;
    float local_structure;
    float skin_structure;
    uint32_t automatic_mask;
    float max_ratio;
    float history_strength;
    float white_point;
    uint32_t apply_model;
    uint32_t linear_input;
    uint32_t max_passes;
    uint32_t drs_mode;
    uint32_t reserved[3];
    MochizukiNrPassControls pass[2];
    uint32_t preprocess;
    uint32_t preprocess_exposure;
    float preprocess_bias_ev;
    uint32_t preprocess_curve;
    float preprocess_contrast;
    float preprocess_saturation;
    float anti_halo_margin;
    uint32_t enlarge_mode;
    uint32_t classic_scaler;
    uint32_t noise_every_frame;
    uint32_t renodx;
    uint32_t reno_reserved[85];
    uint32_t style_grade;
    uint32_t history_precision;
    uint32_t preprocess_inverse;
    uint32_t reno_fast_reserved[12];
};

struct MochizukiNrInfo
{
    uint32_t struct_size;
    uint32_t building;
    uint32_t frame_w, frame_h;
    uint32_t model_w, model_h;
    uint32_t max_passes;
    uint32_t motion_refused_dxgi;
    float gpu_ms_median;
    float gpu_ms_p95;
    float build_seconds;
    uint32_t reserved0;
    uint64_t frames;
    uint32_t history_consumed_pct;
    uint32_t failed;
    char last_error[256];
    uint32_t network_dispatches;
    float preprocess_ev;
    float white_point;
    uint32_t build_stage;
    uint32_t build_done;
    uint32_t build_total;
    uint32_t renodx_effective;
    uint32_t network;
    uint32_t experimental;
    uint32_t reserved1;
};

static_assert(sizeof(LmxxfNrApi) == 136, "LmxxfNrApi ABI size mismatch");
static_assert(sizeof(MochizukiNrPassControls) == 32, "MochizukiNrPassControls ABI size mismatch");
static_assert(offsetof(MochizukiNrControls, renodx) == 176, "MochizukiNrControls::renodx offset mismatch");
static_assert(offsetof(MochizukiNrControls, style_grade) == 520, "MochizukiNrControls::style_grade offset mismatch");
static_assert(sizeof(MochizukiNrControls) == 580, "MochizukiNrControls ABI size mismatch");
static_assert(sizeof(MochizukiNrInfo) == 360, "MochizukiNrInfo ABI size mismatch");

using PfnLmxxfNrGetApi = int32_t (*)(uint32_t abi_version, LmxxfNrApi* out);
using PfnMochizukiNrSetControls = int32_t (*)(void* context, const MochizukiNrControls* controls);
using PfnMochizukiNrGetInfo = int32_t (*)(void* context, MochizukiNrInfo* info);
using PfnMochizukiNrGetControlDefaults = int32_t (*)(MochizukiNrControls* controls);
using PfnMochizukiNrSetExposure = int32_t (*)(void* context, float exposure);
using PfnMochizukiNrGetFeatures = uint32_t (*)();

std::wstring GetExeDirectory()
{
    wchar_t path[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path))
        return {};
    std::wstring dir(path, length);
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    dir.resize(slash + 1);
    return dir;
}

float ClampFinite(float value, float minVal, float maxVal, float fallback)
{
    if (!std::isfinite(value))
        return fallback;
    return (std::max)(minVal, (std::min)(maxVal, value));
}

int ClampInt(int value, int minVal, int maxVal)
{
    return (std::max)(minVal, (std::min)(maxVal, value));
}

void CopyCString(char* dst, size_t dstSize, const char* src, size_t srcSize = SIZE_MAX)
{
    if (!dst || dstSize == 0)
        return;
    if (!src)
    {
        dst[0] = '\0';
        return;
    }
    const size_t maxLen = (std::min)(dstSize - 1, srcSize);
    const size_t n = strnlen(src, maxLen);
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}
} // namespace

struct MochizukiNrBridge::Impl
{
    mutable std::mutex mutex;
    Logger logger{};
    HMODULE module{};
    bool pinModule{};
    std::wstring assetsDir;

    LmxxfNrApi api{};
    PfnMochizukiNrSetControls setControls{};
    PfnMochizukiNrGetControlDefaults getControlDefaults{};
    PfnMochizukiNrGetInfo getInfo{};
    PfnMochizukiNrSetExposure setExposure{};
    PfnMochizukiNrGetFeatures getFeatures{};
    uint32_t features{};

    void* ctx{};
    bool acoAtCreate{};
    bool acoMismatch{};
    bool acoMismatchLogged{};

    uint64_t sessionId{};
    uint64_t frameId{};
    uint64_t listGeneration{};
    LmxxfNrJob activeJob{};

    bool hasLastControls{};
    MochizukiNrControls lastControls{};

    char lastError[256]{};
    char lastLoggedError[256]{};
    ULONGLONG lastLogTick{};

    void LogInfo(const char* text) const
    {
        if (logger && text)
            logger(text);
    }

    void LogErrorThrottled(const char* stage, int32_t status, bool readApiError = true)
    {
        char apiErr[192]{};
        if (readApiError && api.GetLastError)
            api.GetLastError(apiErr, static_cast<uint32_t>(sizeof(apiErr)));
        apiErr[sizeof(apiErr) - 1] = '\0';

        char msg[256]{};
        if (apiErr[0] != '\0')
            std::snprintf(msg, sizeof(msg), "! [NNR] %s failed (%d): %s", stage, status, apiErr);
        else
            std::snprintf(msg, sizeof(msg), "! [NNR] %s failed (%d)", stage, status);
        msg[sizeof(msg) - 1] = '\0';

        {
            std::lock_guard<std::mutex> lock(mutex);
            CopyCString(lastError, sizeof(lastError), msg);
        }

        const ULONGLONG now = GetTickCount64();
        const bool same = (std::strcmp(lastLoggedError, msg) == 0);
        if (!same || (now - lastLogTick) >= 5000ULL)
        {
            CopyCString(lastLoggedError, sizeof(lastLoggedError), msg);
            lastLogTick = now;
            LogInfo(msg);
        }
    }

    void SetLastErrorText(const char* text)
    {
        std::lock_guard<std::mutex> lock(mutex);
        CopyCString(lastError, sizeof(lastError), text);
    }

    void CancelActiveJob()
    {
        if (ctx && activeJob.handle && api.CancelUnsubmitted)
        {
            const int32_t rc = api.CancelUnsubmitted(ctx, activeJob.handle);
            if (rc != LMXXF_NR_OK)
                LogErrorThrottled("CancelUnsubmitted", rc);
        }
        activeJob = {};
    }

    void ReleaseSessionLockedOrUnlocked()
    {
        if (!ctx)
        {
            activeJob = {};
            hasLastControls = false;
            return;
        }

        CancelActiveJob();

        if (api.Drain)
        {
            const int32_t rc = api.Drain(ctx);
            if (rc != LMXXF_NR_OK)
                LogErrorThrottled("Drain", rc);
        }

        int32_t destroyRc = LMXXF_NR_OK;
        {
            std::lock_guard<std::mutex> lock(mutex);
            void* oldCtx = ctx;
            ctx = nullptr;
            activeJob = {};
            hasLastControls = false;
            acoMismatch = false;
            acoMismatchLogged = false;
            if (api.Destroy && oldCtx)
            {
                destroyRc = api.Destroy(oldCtx);
                if (destroyRc != LMXXF_NR_OK)
                    pinModule = true;
            }
        }

        if (destroyRc != LMXXF_NR_OK)
            LogErrorThrottled("Destroy", destroyRc);
    }
};

MochizukiNrBridge::~MochizukiNrBridge()
{
    Shutdown();
    delete m_impl;
    m_impl = nullptr;
}

bool MochizukiNrBridge::Load(Logger logger)
{
    if (!m_impl)
        m_impl = new Impl();
    Impl& impl = *m_impl;
    if (logger)
        impl.logger = logger;

    if (impl.module)
        return true;

    const std::wstring exeDir = GetExeDirectory();
    if (exeDir.empty())
    {
        impl.SetLastErrorText("Failed to resolve executable directory");
        impl.LogInfo("! [NNR] Failed to resolve executable directory");
        return false;
    }

    const std::wstring dllPath = exeDir + L"MochizukiNrRuntime.dll";
    const DWORD dllAttr = GetFileAttributesW(dllPath.c_str());
    if (dllAttr == INVALID_FILE_ATTRIBUTES || (dllAttr & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        impl.SetLastErrorText("MochizukiNrRuntime.dll missing beside executable");
        impl.LogInfo("[NNR] Neural rendering for AMD is not installed (optional)");
        return false;
    }

    std::wstring assetsDir = exeDir + L"dlssnr-amd";
    const DWORD dirAttr = GetFileAttributesW(assetsDir.c_str());
    if (dirAttr == INVALID_FILE_ATTRIBUTES || (dirAttr & FILE_ATTRIBUTE_DIRECTORY) == 0)
    {
        impl.SetLastErrorText("dlssnr-amd directory missing beside executable");
        impl.LogInfo("! [NNR] dlssnr-amd directory missing beside executable");
        return false;
    }

    HMODULE mod = LoadLibraryExW(dllPath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod)
    {
        char msg[128]{};
        std::snprintf(msg, sizeof(msg), "! [NNR] LoadLibraryExW failed (win32=%lu)", GetLastError());
        impl.SetLastErrorText(msg);
        impl.LogInfo(msg);
        return false;
    }

    const auto getApi = reinterpret_cast<PfnLmxxfNrGetApi>(GetProcAddress(mod, "LmxxfNrGetApi"));
    if (!getApi)
    {
        impl.SetLastErrorText("LmxxfNrGetApi export missing");
        impl.LogInfo("! [NNR] LmxxfNrGetApi export missing");
        FreeLibrary(mod);
        return false;
    }

    LmxxfNrApi api{};
    api.struct_size = sizeof(api);
    const int32_t rc = getApi(LMXXF_NR_ABI_VERSION, &api);
    if (rc != LMXXF_NR_OK)
    {
        char msg[128]{};
        std::snprintf(msg, sizeof(msg), "! [NNR] LmxxfNrGetApi(1) failed (%d)", rc);
        impl.SetLastErrorText(msg);
        impl.LogInfo(msg);
        FreeLibrary(mod);
        return false;
    }

    if (!api.Create || !api.Destroy || !api.PrepareSession || !api.PrepareFrame ||
        !api.RecordInputs || !api.EnqueueHip || !api.RecordOutputs ||
        !api.CancelUnsubmitted || !api.Retire || !api.ResetHistory || !api.Drain)
    {
        impl.SetLastErrorText("MochizukiNrRuntime.dll missing required API functions");
        impl.LogInfo("! [NNR] MochizukiNrRuntime.dll missing required API functions");
        FreeLibrary(mod);
        return false;
    }

    const auto setControls = reinterpret_cast<PfnMochizukiNrSetControls>(GetProcAddress(mod, "MochizukiNrSetControls"));
    const auto getDefaults = reinterpret_cast<PfnMochizukiNrGetControlDefaults>(GetProcAddress(mod, "MochizukiNrGetControlDefaults"));
    const auto getInfo = reinterpret_cast<PfnMochizukiNrGetInfo>(GetProcAddress(mod, "MochizukiNrGetInfo"));
    const auto setExposure = reinterpret_cast<PfnMochizukiNrSetExposure>(GetProcAddress(mod, "MochizukiNrSetExposure"));
    const auto getFeatures = reinterpret_cast<PfnMochizukiNrGetFeatures>(GetProcAddress(mod, "MochizukiNrGetFeatures"));
    const uint32_t features = getFeatures ? getFeatures() : 0u;

    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        impl.module = mod;
        impl.pinModule = false;
        impl.assetsDir = std::move(assetsDir);
        impl.api = api;
        impl.setControls = setControls;
        impl.getControlDefaults = getDefaults;
        impl.getInfo = getInfo;
        impl.setExposure = setExposure;
        impl.getFeatures = getFeatures;
        impl.features = features;
        impl.lastError[0] = '\0';
    }

    char logBuf[256]{};
    std::snprintf(logBuf, sizeof(logBuf),
        "[NNR] Loaded MochizukiNrRuntime.dll (features=0x%x, anyQueue=%d, controls=%d, defaults=%d, info=%d, exposure=%d)",
        features, (features & MOCHIZUKI_NR_FEATURE_ANY_QUEUE) ? 1 : 0,
        setControls ? 1 : 0, getDefaults ? 1 : 0, getInfo ? 1 : 0, setExposure ? 1 : 0);
    impl.LogInfo(logBuf);
    return true;
}

bool MochizukiNrBridge::IsLoaded() const
{
    if (!m_impl)
        return false;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->module != nullptr;
}

bool MochizukiNrBridge::IsSessionActive() const
{
    if (!m_impl)
        return false;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->ctx != nullptr;
}

bool MochizukiNrBridge::EnsureSession(ID3D12Device* device, ID3D12CommandQueue* queue)
{
    if (!m_impl || !m_impl->module || !device || !queue)
        return false;

    Impl& impl = *m_impl;
    const bool wantAco = (ps_r_nnr_aco != 0);

    if (impl.ctx)
    {
        if (wantAco != impl.acoAtCreate)
        {
            bool shouldLog = false;
            {
                std::lock_guard<std::mutex> lock(impl.mutex);
                impl.acoMismatch = true;
                if (!impl.acoMismatchLogged)
                {
                    impl.acoMismatchLogged = true;
                    shouldLog = true;
                }
            }
            if (shouldLog)
                impl.LogInfo("[NNR] r_nnr_aco changed after session creation; restart required to switch ACO mode");
        }
        return true;
    }

    LmxxfNrCreateInfo ci{};
    ci.struct_size = sizeof(ci);
    ci.device = device;
    ci.queue = queue;
    ci.assets_directory = impl.assetsDir.c_str();
    ci.flags = LMXXF_NR_CREATE_FLAG_ZERO_OUTPUT_FALLBACK | (wantAco ? LMXXF_NR_CREATE_FLAG_ACO : 0u);

    void* newCtx = nullptr;
    const int32_t createRc = impl.api.Create(&ci, &newCtx);
    if (createRc != LMXXF_NR_OK || !newCtx)
    {
        impl.LogErrorThrottled("Create", createRc);
        return false;
    }

    const int32_t prepRc = impl.api.PrepareSession(newCtx);
    if (prepRc != LMXXF_NR_OK)
    {
        impl.LogErrorThrottled("PrepareSession", prepRc);
        const int32_t destroyRc = impl.api.Destroy(newCtx);
        if (destroyRc != LMXXF_NR_OK)
        {
            {
                std::lock_guard<std::mutex> lock(impl.mutex);
                impl.pinModule = true;
            }
            impl.LogErrorThrottled("Destroy(after PrepareSession fail)", destroyRc);
        }
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        impl.ctx = newCtx;
        impl.acoAtCreate = wantAco;
        impl.acoMismatch = false;
        impl.acoMismatchLogged = false;
        ++impl.sessionId;
        impl.frameId = 0;
        impl.listGeneration = 0;
        impl.activeJob = {};
        impl.hasLastControls = false;
        impl.lastError[0] = '\0';
    }

    LmxxfNrCapabilities caps{};
    caps.struct_size = sizeof(caps);
    if (impl.api.QueryCapabilities && impl.api.QueryCapabilities(&caps) == LMXXF_NR_OK)
    {
        char logBuf[192]{};
        std::snprintf(logBuf, sizeof(logBuf),
            "[NNR] Session %llu ready (aco=%d, max=%ux%u, history=%u, gfx1201=%u)",
            static_cast<unsigned long long>(impl.sessionId), wantAco ? 1 : 0,
            caps.max_input_width, caps.max_input_height, caps.history_supported, caps.gfx1201_target);
        impl.LogInfo(logBuf);
    }
    else
    {
        char logBuf[128]{};
        std::snprintf(logBuf, sizeof(logBuf),
            "[NNR] Session %llu ready (aco=%d)",
            static_cast<unsigned long long>(impl.sessionId), wantAco ? 1 : 0);
        impl.LogInfo(logBuf);
    }
    return true;
}

bool MochizukiNrBridge::PrepareFrame(const NnrFrameParams& params, ID3D12GraphicsCommandList* producerCmd, ID3D12Resource*& outColor)
{
    outColor = nullptr;
    if (!m_impl || !m_impl->module || !m_impl->ctx || !params.color || !producerCmd ||
        params.width == 0 || params.height == 0)
        return false;

    Impl& impl = *m_impl;
    if (impl.activeJob.handle)
        impl.CancelActiveJob();

    const uint32_t passes = static_cast<uint32_t>(ClampInt(ps_r_nnr_passes, 1, 30));

    MochizukiNrControls ctrl{};
    ctrl.struct_size = sizeof(ctrl);
    if (impl.getControlDefaults)
    {
        if (impl.getControlDefaults(&ctrl) != LMXXF_NR_OK)
            ctrl = {};
    }
    ctrl.struct_size = sizeof(ctrl);
    ctrl.flags = 0u;
    ctrl.intensity = ClampFinite(ps_r_nnr_intensity, 0.0f, 2.0f, 1.0f);
    ctrl.style = static_cast<uint32_t>(ClampInt(ps_r_nnr_style, 0, 2));
    ctrl.local_tone = ClampFinite(ps_r_nnr_local_tone, 0.0f, 2.0f, 1.0f);
    ctrl.local_structure = ClampFinite(ps_r_nnr_local_structure, 0.0f, 2.0f, 1.0f);
    ctrl.skin_structure = ClampFinite(ps_r_nnr_skin_structure, -1.0f, 2.0f, -1.0f);
    ctrl.automatic_mask = ps_r_nnr_auto_mask ? 1u : 0u;
    ctrl.max_ratio = ClampFinite(ps_r_nnr_max_ratio, 1.0f, 8.0f, 2.0f);
    ctrl.history_strength = ClampFinite(ps_r_nnr_history_strength, 0.0f, 1.0f, 1.0f);
    ctrl.white_point = ClampFinite(ps_r_nnr_white_point, 0.01f, 100.0f, 1.0f);
    ctrl.apply_model = 1u;
    const int linearMode = ClampInt(ps_r_nnr_linear_input, 0, 2);
    // In Auto (0), tell Mochizuki the true color space from the bridge (!m_upNonLinearDispatch),
    // because SlopRay passes SDR perceptual color in FP16 textures which Auto would misclassify as linear HDR.
    ctrl.linear_input = (linearMode == 0) ? (params.linearInput ? 1u : 2u) : static_cast<uint32_t>(linearMode);
    ctrl.max_passes = passes;
    ctrl.preprocess = ps_r_nnr_preprocess ? 1u : 0u;
    ctrl.preprocess_exposure = static_cast<uint32_t>(ClampInt(ps_r_nnr_preprocess_exposure, 0, 2));
    ctrl.preprocess_bias_ev = ClampFinite(ps_r_nnr_preprocess_bias_ev, -8.0f, 8.0f, 0.0f);
    ctrl.preprocess_curve = static_cast<uint32_t>(ClampInt(ps_r_nnr_preprocess_curve, 0, 6));
    ctrl.preprocess_contrast = ClampFinite(ps_r_nnr_preprocess_contrast, 0.5f, 2.0f, 1.0f);
    ctrl.preprocess_saturation = ClampFinite(ps_r_nnr_preprocess_saturation, 0.05f, 2.0f, 1.0f);
    ctrl.anti_halo_margin = ClampFinite(ps_r_nnr_anti_halo_margin, 0.0f, 0.5f, 0.05f);
    ctrl.enlarge_mode = static_cast<uint32_t>(ClampInt(ps_r_nnr_enlarge_mode, 0, 2));
    ctrl.classic_scaler = static_cast<uint32_t>(ClampInt(ps_r_nnr_classic_scaler, 0, 3));
    ctrl.renodx = 0u; // Direct network mode (RenoDX stage bypassed).
    ctrl.style_grade = ps_r_nnr_style_grade ? 1u : 0u;
    ctrl.history_precision = ps_r_nnr_history_precision ? 32u : 16u;
    ctrl.preprocess_inverse = 1u;

    if (impl.setControls && (!impl.hasLastControls || std::memcmp(&ctrl, &impl.lastControls, sizeof(ctrl)) != 0))
    {
        const int32_t ctrlRc = impl.setControls(impl.ctx, &ctrl);
        if (ctrlRc == LMXXF_NR_OK)
        {
            impl.lastControls = ctrl;
            impl.hasLastControls = true;
        }
        else
        {
            impl.LogErrorThrottled("SetControls", ctrlRc);
        }
    }

    if (impl.setExposure)
    {
        const float expVal = (std::isfinite(params.exposure) && params.exposure > 0.0f) ? params.exposure : 0.0f;
        impl.setExposure(impl.ctx, expVal);
    }

    uint32_t flags = LMXXF_NR_FRAME_FLAG_STRENGTH | LMXXF_NR_FRAME_FLAG_STYLE;
    if (ps_r_nnr_temporal && params.motion)
        flags |= LMXXF_NR_FRAME_FLAG_TEMPORAL;
    if (ps_r_nnr_smooth_residual)
        flags |= LMXXF_NR_FRAME_FLAG_SMOOTH_RESIDUAL;
    if (ps_r_nnr_cascade_detail)
        flags |= LMXXF_NR_FRAME_FLAG_CASCADE_DETAIL;
    if (ps_r_nnr_anti_halo)
        flags |= LMXXF_NR_FRAME_FLAG_ANTI_HALO;

    if (ps_r_nnr_model == 1)
        flags |= LMXXF_NR_FRAME_FLAG_ORIGINAL_MODEL;
    else if (ps_r_nnr_model == 2)
        flags |= LMXXF_NR_FRAME_FLAG_EXPERIMENTAL;
    else if (ps_r_nnr_model == 3)
        flags |= LMXXF_NR_FRAME_FLAG_INT4;

    LmxxfNrFrameInfo fi{};
    fi.struct_size = sizeof(fi);
    fi.session_id = impl.sessionId;
    fi.frame_id = impl.frameId + 1;
    fi.list_generation = impl.listGeneration + 1;
    fi.command_list = producerCmd;
    fi.color_width = params.width;
    fi.color_height = params.height;
    fi.color = params.color;
    fi.color_state = static_cast<uint32_t>(params.colorState);
    fi.flags = flags;
    fi.transfer_strength = ClampFinite(ps_r_nnr_detail_strength, 0.0f, 2.0f, 1.0f);
    fi.color_strength = ClampFinite(ps_r_nnr_color_strength, 0.0f, 4.0f, 1.0f);
    fi.debug_view = 0;
    fi.model_scale = ClampFinite(ps_r_nnr_scale, 0.25f, 1.0f, 1.0f);
    fi.passes = passes;
    fi.motion = params.motion;
    fi.motion_state = static_cast<uint32_t>(params.motionState);
    fi.motion_width = params.width;
    fi.motion_height = params.height;
    fi.motion_scale_x = params.motionScaleX;
    fi.motion_scale_y = params.motionScaleY;
    fi.reset = params.reset ? 1u : 0u;
    fi.smooth_threshold = ClampFinite(ps_r_nnr_smooth_threshold, 0.0f, 1.0f, 0.0f);
    fi.smooth_strength = ClampFinite(ps_r_nnr_smooth_strength, 0.0f, 1.0f, 0.0f);
    fi.style = ctrl.style;
    fi.depth = ps_r_nnr_use_depth ? params.depth : nullptr;
    fi.depth_state = static_cast<uint32_t>(params.depthState);
    fi.depth_inverted = params.depthInverted ? 1u : 0u;

    LmxxfNrJob job{};
    job.struct_size = sizeof(job);
    const int32_t rc = impl.api.PrepareFrame(impl.ctx, &fi, &job);
    if (rc != LMXXF_NR_OK || !job.handle || !job.private_output)
    {
        if (job.handle && impl.api.CancelUnsubmitted)
            impl.api.CancelUnsubmitted(impl.ctx, job.handle);
        impl.LogErrorThrottled("PrepareFrame", rc);
        return false;
    }

    ++impl.frameId;
    ++impl.listGeneration;
    impl.activeJob = job;
    outColor = static_cast<ID3D12Resource*>(job.private_output);
    return true;
}

bool MochizukiNrBridge::RecordInputs(ID3D12GraphicsCommandList* producerCmd)
{
    if (!m_impl || !m_impl->ctx || !m_impl->activeJob.handle || !producerCmd || !m_impl->api.RecordInputs)
        return false;
    const int32_t rc = m_impl->api.RecordInputs(m_impl->ctx, m_impl->activeJob.handle, producerCmd);
    if (rc != LMXXF_NR_OK)
    {
        m_impl->LogErrorThrottled("RecordInputs", rc);
        return false;
    }
    return true;
}

bool MochizukiNrBridge::Enqueue(ID3D12CommandQueue* queue)
{
    if (!m_impl || !m_impl->ctx || !m_impl->activeJob.handle || !queue || !m_impl->api.EnqueueHip)
        return false;
    const int32_t rc = m_impl->api.EnqueueHip(m_impl->ctx, m_impl->activeJob.handle, queue);
    if (rc != LMXXF_NR_OK)
    {
        m_impl->LogErrorThrottled("EnqueueHip", rc);
        return false;
    }
    return true;
}

bool MochizukiNrBridge::RecordOutputs(ID3D12GraphicsCommandList* consumerCmd)
{
    if (!m_impl || !m_impl->ctx || !m_impl->activeJob.handle || !consumerCmd || !m_impl->api.RecordOutputs)
        return false;
    const int32_t rc = m_impl->api.RecordOutputs(m_impl->ctx, m_impl->activeJob.handle, consumerCmd);
    if (rc != LMXXF_NR_OK)
    {
        m_impl->LogErrorThrottled("RecordOutputs", rc);
        return false;
    }
    return true;
}

void MochizukiNrBridge::Retire()
{
    if (!m_impl)
        return;
    Impl& impl = *m_impl;
    if (impl.ctx && impl.activeJob.handle && impl.api.Retire)
    {
        const int32_t rc = impl.api.Retire(impl.ctx, impl.activeJob.handle);
        if (rc != LMXXF_NR_OK)
            impl.LogErrorThrottled("Retire", rc);
    }
    impl.activeJob = {};
}

void MochizukiNrBridge::CancelUnsubmitted()
{
    if (!m_impl)
        return;
    m_impl->CancelActiveJob();
}

void MochizukiNrBridge::ResetHistory()
{
    if (!m_impl || !m_impl->ctx || !m_impl->api.ResetHistory)
        return;
    const int32_t rc = m_impl->api.ResetHistory(m_impl->ctx);
    if (rc != LMXXF_NR_OK)
        m_impl->LogErrorThrottled("ResetHistory", rc);
}

void MochizukiNrBridge::Drain()
{
    if (!m_impl || !m_impl->ctx || !m_impl->api.Drain)
        return;
    const int32_t rc = m_impl->api.Drain(m_impl->ctx);
    if (rc != LMXXF_NR_OK)
        m_impl->LogErrorThrottled("Drain", rc);
}

void MochizukiNrBridge::ReleaseSession()
{
    if (!m_impl)
        return;
    m_impl->ReleaseSessionLockedOrUnlocked();
}

void MochizukiNrBridge::Shutdown()
{
    if (!m_impl)
        return;
    Impl& impl = *m_impl;
    impl.ReleaseSessionLockedOrUnlocked();

    HMODULE mod = nullptr;
    bool pin = false;
    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        mod = impl.module;
        pin = impl.pinModule;
        impl.module = nullptr;
        impl.api = {};
        impl.setControls = nullptr;
        impl.getControlDefaults = nullptr;
        impl.getInfo = nullptr;
        impl.setExposure = nullptr;
        impl.getFeatures = nullptr;
        impl.features = 0;
        impl.assetsDir.clear();
    }

    if (mod)
    {
        if (!pin)
            FreeLibrary(mod);
        else
            impl.LogInfo("! [NNR] Leaving MochizukiNrRuntime.dll pinned because Destroy returned non-OK");
    }
}

void MochizukiNrBridge::GetTelemetry(NnrTelemetry& out) const
{
    out = {};
    if (!m_impl)
        return;

    const Impl& impl = *m_impl;
    std::lock_guard<std::mutex> lock(impl.mutex);
    out.dllLoaded = (impl.module != nullptr);
    out.sessionActive = (impl.ctx != nullptr);

    if (impl.ctx && impl.getInfo)
    {
        MochizukiNrInfo info{};
        info.struct_size = sizeof(info);
        if (impl.getInfo(impl.ctx, &info) == LMXXF_NR_OK)
        {
            out.building = (info.building != 0);
            out.failed = (info.failed != 0);
            out.frameW = info.frame_w;
            out.frameH = info.frame_h;
            out.modelW = info.model_w;
            out.modelH = info.model_h;
            out.maxPasses = info.max_passes;
            out.networkKind = info.network;
            out.experimental = info.experimental;
            out.buildStage = info.build_stage;
            out.buildDone = info.build_done;
            out.buildTotal = info.build_total;
            out.historyConsumedPct = info.history_consumed_pct;
            out.dispatches = info.network_dispatches;
            out.frames = info.frames;
            out.gpuMsMedian = info.gpu_ms_median;
            out.gpuMsP95 = info.gpu_ms_p95;
            out.buildSeconds = info.build_seconds;
            CopyCString(out.lastError, sizeof(out.lastError), info.last_error, sizeof(info.last_error));
        }
    }

    if (out.lastError[0] == '\0' && impl.lastError[0] != '\0')
        CopyCString(out.lastError, sizeof(out.lastError), impl.lastError, sizeof(impl.lastError));

    if (impl.ctx && impl.api.GetStatus)
    {
        impl.api.GetStatus(impl.ctx, out.status, static_cast<uint32_t>(sizeof(out.status)));
        out.status[sizeof(out.status) - 1] = '\0';
    }

    if (impl.acoMismatch)
    {
        constexpr const char* suffix = " [ACO restart required]";
        const size_t len = std::strlen(out.status);
        const size_t slen = std::strlen(suffix);
        if (len + slen + 1 <= sizeof(out.status))
            std::memcpy(out.status + len, suffix, slen + 1);
    }
}
