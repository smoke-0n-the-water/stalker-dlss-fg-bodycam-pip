#include "stdafx.h"
#include "probe_tracer.h"

#ifdef XR_RT

#include <d3d11_4.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#ifdef XR_DX12_BRIDGE
#include "../../xrRenderDX10/D3D12PresentBridge.h"
#endif
#include "shaders/fog_trace_cs.h"
#include "shaders/probe_trace_cs.h"
#include "shaders/reflect_trace_cs.h"
#include "shaders/skin_cs.h"
#include "shaders/streak_trace_cs.h"
#include "shaders/detail_blur_cs.h"
#include "shaders/detail_trace_cs.h"
#include "shaders/lamp_blur_cs.h"
#include "shaders/lamp_trace_cs.h"
#include "shaders/sun_blur_cs.h"
#include "shaders/sun_trace_cs.h"
#include "shaders/sun_wide_cs.h"
#include "shaders/torch_points_cs.h"
#include "shaders/torch_probes_cs.h"
#include "shaders/tree_wind_cs.h"

using Microsoft::WRL::ComPtr;

extern ECORE_API int ps_r_rt_debug;

namespace
{
// the layout in shaders/probe_common.hlsli
constexpr int kCount[ProbeTracer::kGrids][3] = {{24, 12, 24}, {36, 12, 36}};
constexpr int kFirst[ProbeTracer::kGrids + 1] = {0, 24 * 12 * 24, 24 * 12 * 24 + 36 * 12 * 36}; // each grid's part of the lists
constexpr int kProbes = kFirst[ProbeTracer::kGrids];
constexpr UINT kAtlasW = 3456, kAtlasH = 480;
constexpr float kSpacing[ProbeTracer::kGrids] = {1.25f, 5.f};

constexpr u32 kTracedPerFrame = 1728; // half of it for each grid: 1/8 of the near one, 1/18 of the far one
constexpr UINT kTorchW = 2304, kTorchH = 192; // the near grid's part of the atlas
// a slot's upload buffer: constants, lamps, door instances, flashlight, update list
constexpr UINT64 kLampOffset = 256;
constexpr UINT64 kDoorOffset = 2048;
constexpr UINT64 kTorchOffset = kDoorOffset + ProbeTracer::kMaxDoors * sizeof(D3D12_RAYTRACING_INSTANCE_DESC); // 64 bytes each
constexpr UINT64 kFogOffset = kTorchOffset + 768;
constexpr UINT64 kListOffset = kFogOffset + 256;
constexpr UINT kFogW = 1280, kFogH = 450, kFogColumns = 160, kFogRows = 90; // fog_common.hlsli
constexpr float kFogMargin = 1.1f; // wider than the view: a result is a frame or two old
static_assert(kTorchOffset % 256 == 0 && sizeof(ProbeTracer::Torch) == 80 + ProbeTracer::kTorchPoints * 8 && sizeof(ProbeTracer::Torch) <= 768, "the flashlight does not fit");
static_assert(kLampOffset + ProbeTracer::kMaxLamps * sizeof(ProbeTracer::Lamp) <= kDoorOffset, "lamps overlap the doors");
constexpr float kKeep = 0.92f, kKeepChanged = 0.7f, kKeepTorch = 0.5f;
constexpr DWORD kStallMs = 2000;

enum : u8 { kNotTraced = 0 }; // probe age: traces so far, capped at 15

struct Constants
{
	float grid[ProbeTracer::kGrids][4];
	float prevGrid[ProbeTracer::kGrids][4];
	float sunDir[4];
	float sunColor[4];
	float skyColor[4];
	float rotation[3][4];
	UINT hasPrevious;
	UINT lampCount;
	float maxKeep;
	float bounce;
};
static_assert(sizeof(Constants) <= kLampOffset, "constants overlap the lamps");

struct FogConstants // Fog in fog_trace.hlsl
{
	float eye[4], right[4], up[4], forward[4];
	float oldEye[4], oldRight[4], oldUp[4], oldForward[4];
	UINT frame;
	float lamps;
	UINT smoke, pad;
	ProbeTracer::Lamp torch;
};
static_assert(sizeof(FogConstants) <= 256, "the haze's constants overlap the list");

struct StreakList // at the end of ReflectView in reflect_trace.hlsl and of Streaks in streak_trace.hlsl
{
	float tail[ProbeTracer::kMaxStreaks][4], head[ProbeTracer::kMaxStreaks][4], power[ProbeTracer::kMaxStreaks][4];
};

// a reflection slot's upload buffer: Constants, lamps, then this
constexpr UINT64 kViewOffset = kDoorOffset;
struct ViewConstants // ReflectView in reflect_trace.hlsl
{
	float invView[4][4];
	float tangent[2];
	UINT size[2];
	UINT seed;
	UINT movingCount;
	UINT doorMesh;
	UINT resting;
	UINT treeMask;
	UINT streakCount;
	UINT pad[2];
	StreakList streaks;
};
constexpr UINT64 kPictureOfOffset = 4096; // u32 for each picture
constexpr UINT64 kBodyInstanceOffset = kPictureOfOffset + ProbeTracer::kMaxPictures * sizeof(u32);
constexpr UINT64 kBonesOffset = kBodyInstanceOffset + ProbeTracer::kMaxBodies * sizeof(D3D12_RAYTRACING_INSTANCE_DESC);
constexpr UINT64 kZeroOffset = kBonesOffset + UINT64(ProbeTracer::kMaxBodies) * ProbeTracer::kMaxBones * 48; // 16 bytes that stay 0
struct TreeWind // Wind in tree_wind.hlsl
{
	float direction[2], speed, sqrtSpeed, anim[3], branchSpeed, trunkSpeed, bend, pad[2];
};
struct SwayTree // Tree in tree_wind.hlsl
{
	float row[3][4], back[3][4];
	UINT first, to, instance, branches;
	D3D12_GPU_VIRTUAL_ADDRESS structure;
	float share, lean[2], pad[3];
};
static_assert(sizeof(SwayTree) == 144, "tree_wind.hlsl reads 144 bytes");
constexpr u32 kSwayTrees = 384; // most that bend vertex by vertex, trunk and leaves count one each
constexpr float kSwayReach = 60.f;
constexpr u32 kSwayVertices = 400000, kSwayTriangles = 120000; // most in one frame, the near trees first
constexpr UINT64 kSwayBlas = 32u << 20, kSwayScratch = 8u << 20;
constexpr UINT64 kSwayUpload = 256 + kSwayTrees * sizeof(SwayTree); // TreeWind, then the trees
constexpr UINT64 kReflectUpload = kZeroOffset + 16;
static_assert(kViewOffset + sizeof(ViewConstants) <= kPictureOfOffset, "the view overlaps the picture table");
struct DetailConstants // Detail in detail_common.hlsli; at kViewOffset of an upload buffer laid out as for reflections
{
	float invView[4][4], oldInvView[4][4];
	float tangent[2], oldTangent[2], jitter[2], oldJitter[2];
	UINT size[2], half[2];
	UINT frame, hasOld, movingCount, pad;
};
static_assert(kViewOffset + sizeof(DetailConstants) <= kPictureOfOffset, "the view overlaps the picture table");
struct StreakConstants // Streaks in streak_trace.hlsl; at kViewOffset as well
{
	float invView[4][4];
	float tangent[2], jitter[2];
	UINT size[2], half[2];
	UINT count, movingCount, pad[2];
	StreakList streaks;
};
static_assert(kViewOffset + sizeof(StreakConstants) <= kPictureOfOffset, "the view overlaps the picture table");
constexpr UINT64 kSunView = 256; // in a sun trace's upload buffer: SunConstants for each light
constexpr UINT64 kSunPictures = kSunView * ProbeTracer::kLampLayers; // in a sun trace's upload buffer: u32 for each picture
constexpr UINT64 kSunBodies = kSunPictures + ProbeTracer::kMaxPictures * sizeof(u32); // then instances and bones as from kBodyInstanceOffset
constexpr UINT64 kSunUpload = kSunBodies + kZeroOffset - kBodyInstanceOffset;
static_assert(kSunBodies % 16 == 0, "D3D12 wants instances at multiples of 16");
constexpr UINT kPlayerRays = 0x02; // PLAYER in sun_trace.hlsl
constexpr UINT64 kBodyScratch = 16u << 20; // shared by the builds of a frame
constexpr UINT64 kBodyBytes = 96u << 20; // most video memory for models and bodies
constexpr u32 kBodyRefits = 240; // a moving thing keeps its structure this often and only has it moved to the new pose, then it is built again: one build takes as long as moving 20
constexpr u32 kBodyTriangles = 150000; // most triangles built from scratch in one frame, the rest wait
constexpr int kShadeSteps = 10; // see TraceShade
constexpr u32 kBodyMoves = 1000000; // most triangles only moved to their new pose: cheap, and a shadow that skips frames looks like a slide show
constexpr u32 kNotLoaded = u32(-1);
static_assert(sizeof(ProbeTracer::BodyVertex) == 28, "skin.hlsl and reflect_trace.hlsl read 28 bytes");
constexpr UINT kReflectDescriptors = ProbeTracer::kSlots * 4; // after the probe slots: input SRV, colour UAV for each slot
constexpr UINT kPictureDescriptors = kReflectDescriptors + ProbeTracer::kReflectSlots * 2;
constexpr UINT kModelDescriptors = kPictureDescriptors + ProbeTracer::kMaxPictures; // the order of the table in reflect_trace.hlsl
constexpr UINT kPosedDescriptors = kModelDescriptors + ProbeTracer::kMaxModels;
constexpr UINT kTorchDescriptors = kPosedDescriptors + ProbeTracer::kMaxBodies; // for each pair of probe slots: SRV of the one read, UAV of the one written
constexpr UINT kFogDescriptors = kTorchDescriptors + ProbeTracer::kSlots * ProbeTracer::kSlots * 2; // twice three SRVs (the last grid), then kFogUavs for each slot and each of the two
constexpr UINT kFogUavs = 6;
constexpr UINT kSunDescriptors = kFogDescriptors + 6 + ProbeTracer::kSlots * 2 * kFogUavs; // see MakeSun
constexpr UINT kShadeDescriptors = 15; // for each light
constexpr UINT kDetailDescriptors = kSunDescriptors + kShadeDescriptors; // see MakeDetail
constexpr UINT kLampDescriptors = kDetailDescriptors + 22; // as for the sun, the first one unused
constexpr UINT kStreakDescriptors = kLampDescriptors + kShadeDescriptors * ProbeTracer::kLampLayers; // the result to write
constexpr UINT kDescriptors = kStreakDescriptors + 1;
constexpr int kSunFrames = 6; // that may be on their way at once
constexpr UINT kReflectQueries = (ProbeTracer::kSlots + 1) * 2;
constexpr UINT kFogQueries = kReflectQueries + ProbeTracer::kReflectSlots * 2;
constexpr UINT kSunQueries = kFogQueries + ProbeTracer::kSlots * 2;
constexpr UINT kTreeQueries = kSunQueries + kSunFrames * 4;
constexpr int kTreeFrames = 6;
constexpr UINT kDetailQueries = kTreeQueries + kTreeFrames * 2;
constexpr UINT kLampQueries = kDetailQueries + kSunFrames * 3;
constexpr UINT kStreakQueries = kLampQueries + kSunFrames * 4;

// One thread for what can take the driver milliseconds: making and freeing video memory. Runs the tasks in order.
class Worker
{
public:
	~Worker()
	{
		if (!m_thread.joinable()) return;
		{
			std::lock_guard<std::mutex> lock(m_lock);
			m_stop = true;
		}
		m_wake.notify_all();
		m_thread.join(); // does what is left first
	}
	void Add(std::function<void()> task)
	{
		if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
		{
			std::lock_guard<std::mutex> lock(m_lock);
			m_tasks.push_back(std::move(task));
		}
		m_wake.notify_one();
	}
	void Finish() // waits until all of them have run
	{
		std::unique_lock<std::mutex> lock(m_lock);
		m_idle.wait(lock, [this] { return m_tasks.empty() && !m_busy; });
	}

private:
	void Run()
	{
		std::unique_lock<std::mutex> lock(m_lock);
		for (;;)
		{
			m_wake.wait(lock, [this] { return m_stop || !m_tasks.empty(); });
			if (m_tasks.empty()) return;
			m_busy = true;
			{
				const std::function<void()> task = std::move(m_tasks.front());
				m_tasks.pop_front();
				lock.unlock();
				task();
			} // what it holds is freed here, without the lock
			lock.lock();
			m_busy = false;
			if (m_tasks.empty()) m_idle.notify_all();
		}
	}
	std::mutex m_lock;
	std::condition_variable m_wake, m_idle;
	std::deque<std::function<void()>> m_tasks;
	bool m_stop = false, m_busy = false;
	std::thread m_thread;
};

int Wrap(int v, int n) { return ((v % n) + n) % n; }

ComPtr<ID3D12Resource> MakeBuffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags,
                                  D3D12_RESOURCE_STATES state)
{
	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = type;
	heap.CreationNodeMask = heap.VisibleNodeMask = 1;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = size ? size : 1;
	desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	desc.Flags = flags;
	ComPtr<ID3D12Resource> buffer;
	if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer))))
		return nullptr;
	return buffer;
}

ComPtr<ID3D12Resource> MakeUpload(ID3D12Device* device, const void* data, UINT64 size)
{
	ComPtr<ID3D12Resource> buffer = MakeBuffer(device, size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
	if (!buffer) return nullptr;
	void* mapped = nullptr;
	const D3D12_RANGE none{0, 0};
	if (FAILED(buffer->Map(0, &none, &mapped))) return nullptr;
	std::memcpy(mapped, data, size_t(size));
	buffer->Unmap(0, nullptr);
	return buffer;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
	D3D12_RESOURCE_BARRIER b{};
	b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	b.Transition.pResource = r;
	b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	b.Transition.StateBefore = before;
	b.Transition.StateAfter = after;
	return b;
}

D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* r)
{
	D3D12_RESOURCE_BARRIER b{};
	b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	b.UAV.pResource = r;
	return b;
}

void Set3(float* d, const Fvector& v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; }

UINT64 Align(UINT64 v) { return (v + D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT - 1) & ~UINT64(D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT - 1); }

UINT64 Align64K(UINT64 v) { return (v + 65535) & ~UINT64(65535); }

// Octahedral normal of a triangle, two 16 bit parts (UnpackNormal in probe_trace.hlsl)
u32 PackNormal(const float* a, const float* b, const float* c)
{
	const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	const float x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2], z = u[0] * v[1] - u[1] * v[0];
	const float sum = std::fabs(x) + std::fabs(y) + std::fabs(z);
	float p = 0.f, q = 0.f;
	if (sum > 0.f)
	{
		p = x / sum;
		q = z / sum;
		if (y < 0.f)
		{
			const float s = (1.f - std::fabs(q)) * (p >= 0.f ? 1.f : -1.f);
			q = (1.f - std::fabs(p)) * (q >= 0.f ? 1.f : -1.f);
			p = s;
		}
	}
	return u32((p * 0.5f + 0.5f) * 65535.f + 0.5f) | u32((q * 0.5f + 0.5f) * 65535.f + 0.5f) << 16;
}

// Drops them, or leaves them to the driver when the graphics card may still use them.
template <class T> void Drop(ComPtr<T>& p, bool idle)
{
	if (!idle && p) p.Get()->AddRef();
	p.Reset();
}
} // namespace

struct ProbeTracer::Impl
{
	ComPtr<ID3D12Device5> dev;
	ComPtr<ID3D11Device5> dev11;
	ComPtr<ID3D11DeviceContext4> ctx11;
	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12GraphicsCommandList4> cmd;
	ComPtr<ID3D12Fence> done12, read12; // done: a trace finished; read: DX11 no longer reads a slot
	ComPtr<ID3D11Fence> read11;
	UINT64 doneValue = 0, readValue = 0;
	bool readWanted = false; // a slot waits for the next signal
	bool reflectClosed = false; // a reflection trace is recorded in cmd, to be sent with the next signal
	HANDLE event = nullptr;
	ComPtr<ID3D12RootSignature> rootSig;
	ComPtr<ID3D12PipelineState> pso;
	ComPtr<ID3D12RootSignature> torchSig;
	ComPtr<ID3D12PipelineState> torchPoints, torchProbes;
	ComPtr<ID3D12Resource> torchBuffer; // what the flashlight shines on
	ComPtr<ID3D12DescriptorHeap> heap; // per slot: light SRV, distance SRV, light UAV, distance UAV
	UINT descSize = 0;
	ComPtr<ID3D12QueryHeap> queries; // start and end of each slot's trace, then of the scene build
	ComPtr<ID3D12Resource> queryResults;
	const UINT64* ticks = nullptr;
	double msPerTick = 0.0;

	ComPtr<ID3D12Resource> blas, tlas, triangles, geomInfo;
	ComPtr<ID3D12Resource> instances, topScratch; // kept for the doors: the top level is built again when one moves
	u32 fixedInstances = 0, doorMesh = 0;
	D3D12_GPU_VIRTUAL_ADDRESS doorBlas = 0; // 0 = no doors in this scene
	std::vector<Door> doors; // in the top level now

	// trees in the wind
	struct SwayModel // a tree that can be bent vertex by vertex
	{
		u32 first = 0, count = 0; // in treeVertices
		u32 triangles = 0;
		std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms; // vertex addresses count from its first vertex
		UINT64 blasBytes = 0, scratchBytes = 0, refitBytes = 0; // refitBytes: scratch for moving it
	};
	struct SwayInstance
	{
		u32 instance;
		int model; // -1 = only leans: the few whole triangles that light rays meet
		bool branches;
		float lean[2];
		float transform[3][4];
	};
	std::vector<SwayModel> swayModels;
	std::vector<SwayInstance> swaying;
	std::vector<std::pair<float, u32>> swayNear; // distance squared, index in swaying
	std::vector<SwayTree> swayBuild; // this frame's near trees
	// Where a tree that was near has its vertices and its structure. It keeps them when it is out of reach: the structure is built once and
	// from then on only moved, as leaves stay about where they grow. When the memory is full all start again.
	struct SwayPlace
	{
		u32 vertex;
		UINT64 blas;
	};
	std::unordered_map<u32, SwayPlace> swayPlaces; // by index in swaying
	u32 swayVertex = 0; // the first free ones
	UINT64 swayBlas = 0;
	std::unordered_map<u32, SwayPlace> swayKept; // only if this list had to start over
	u32 swayKeptVertex = 0;
	UINT64 swayKeptBlas = 0;
	void ForgetPlaces()
	{
		swayPlaces.clear();
		swayVertex = 0;
		swayBlas = 0;
	}
	ComPtr<ID3D12RootSignature> swaySig;
	ComPtr<ID3D12PipelineState> swayPso;
	ComPtr<ID3D12Resource> swayRest, swayLeans, treeVertices, treeIndices, waves, treePosed, treeBlas, treeScratch;
	struct TreeFrame
	{
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12Resource> upload; // kSwayUpload
		u8* mapped = nullptr;
		UINT64 done = 0;
		bool timed = true;
	};
	TreeFrame treeFrames[kTreeFrames];
	ComPtr<ID3D12GraphicsCommandList4> treeCmd;
	int treePick = -1; // being written or waiting to be sent, -1 = none
	bool treeBroken = false, treeSways = false;
	double treeMs = 0.0, treeMax = 0.0;
	float treeCpu = 0.f, treeWait = 0.f; // on its thread; the longest anybody waited for it
	u32 treeMoves = 0, treeLists = 0;
	bool swayed = false; // not at rest in the top level
	u32 swayBent = 0, swayTriangles = 0; // of the last frame
	float swayReach = 0.f;
	bool PrepareSway(const Scene& scene, const std::vector<D3D12_RAYTRACING_INSTANCE_DESC>& placed, std::vector<ComPtr<ID3D12Resource>>& uploads);
	void SwayTrees(ID3D12GraphicsCommandList4* cmd, u8* mapped, D3D12_GPU_VIRTUAL_ADDRESS upload, const Wind& wind, const Fvector& eye);
	void DropTrees();
	void SendTrees();

	struct Slot
	{
		ComPtr<ID3D12Resource> light12, dist12, torch12;
		ComPtr<ID3D11Texture2D> light11, dist11, torch11;
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12Resource> upload;
		u8* mapped = nullptr;
		UINT64 done = 0, read = 0; // fence values that free it
		DWORD submitted = 0;
		bool used = false, timed = false, torch = false, fog = false;
		int origin[kGrids][3]{};
		ComPtr<ID3D12Resource> fog12, room12, smoke12;
		ComPtr<ID3D11Texture2D> fog11, room11, smoke11;
		FogConstants fogView{};
	};
	Slot slots[kSlots];
	int last = -1;    // newest submitted: the next trace starts from it
	int current = -1; // what DX11 reads

	// light beams and haze
	ComPtr<ID3D12RootSignature> fogSig;
	ComPtr<ID3D12PipelineState> fogPso;
	ComPtr<ID3D12Resource> fogLamps[2];
	ComPtr<ID3D12Resource> fogLight[2], fogClosed[2]; // this grid and the last one; only the compute queue uses them
	bool fogMade = false, fogFailed = false, fogSmoke = false;
	int fogLast = -1; // which of the two holds the last grid, -1 = none
	FogConstants fogView{}; // of the last grid
	u32 fogFrame = 0;
	double fogMs = 0.0, fogMax = 0.0;
	u32 fogTraces = 0;
	bool CreateFog();
	void ReleaseFog();
	void TraceFog(const Fvector& camera, const Fog& fog, Slot& s, UINT pick, UINT from);

	// sun shadows, and the flashlight's
	struct SunConstants // Sun in sun_common.hlsli
	{
		float invView[4][4];
		float tangent[2];
		UINT size[2];
		Fvector toSun;
		float spread;
		Fvector toSunView;
		UINT mask;
		float jitter[2];
		UINT movingCount, movingMask;
		Fvector lamp;
		float lampRange;
		Fvector lampDirection;
		float lampCone;
		UINT full[2], place[2];
		UINT heldToo;
		float lampNear;
	};
	static_assert(sizeof(SunConstants) <= kSunView, "a view overlaps the next one");
	struct SunFrame
	{
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12Resource> upload; // SunConstants, then the picture table
		u8* mapped = nullptr;
		UINT64 done = 0;
		bool timed = true;
	};
	struct ShadeLayer // one light's
	{
		ComPtr<ID3D12Resource> distance, tiles, wide, half;
	};
	struct Shade // the shadows of the sun, or of the lamps, in this frame
	{
		const char* name;
		UINT descriptors, queries;
		SunFrame frames[kSunFrames];
		ComPtr<ID3D12PipelineState> pso, blurPso;
		ShadeLayer layers[kLampLayers]; // made when they are needed; the sun has one
		ComPtr<ID3D12Resource> shadow12;
		ComPtr<ID3D11Texture2D> shadow11;
		UINT64 wait = 0; // 0 = DX11 has nothing to wait for
		double ms = 0.0, bodyMs = 0.0, max = 0.0;
		float cpu = 0.f, cpuMax = 0.f, worst[kShadeSteps] = {}; // worst: the steps of the slowest one
		u32 traces = 0, missed = 0, sent = 0, lights = 0; // lights: of all that were sent
		bool copied = false; // SunInput was called for the next trace
		bool failed = false;
	};
	Shade sun{"sun shadows", kSunDescriptors, kSunQueries}, lamp{"lamp shadows", kLampDescriptors, kLampQueries};
	ComPtr<ID3D12GraphicsCommandList4> sunCmd; // for both
	ComPtr<ID3D12RootSignature> sunSig, sunBlurSig;
	ComPtr<ID3D12PipelineState> sunWidePso; // for both
	ComPtr<ID3D12Fence> sun12, drawn12; // sun12 counts with done12, DX11 waits for it. drawn12: DX11 is done with the G-buffer
	ComPtr<ID3D11Fence> sun11, drawn11;
	UINT64 drawnValue = 0;
	ComPtr<ID3D12Resource> sunFrom12;
	ComPtr<ID3D11Texture2D> sunFrom11;
	ComPtr<ID3D11RenderTargetView> sunFromView;
	u32 sunWidth = 0, sunHeight = 0; // 0 = there is none
	u32 askedWidth = 0, askedHeight = 0; // of the last SunInput
	bool viewFailed = false; // no memory for it: not again before the size or a setting changes
	bool MakeView(u32 width, u32 height, const char*& what); // what sun shadows and detailed room light share
	// lamps make do with half the width and height
	u32 Width(const Shade& s) const { return &s == &lamp ? (sunWidth + 1) / 2 : sunWidth; }
	u32 Height(const Shade& s) const { return &s == &lamp ? (sunHeight + 1) / 2 : sunHeight; }
	bool MakeShade(Shade& s, const char*& what);
	bool MakeLayer(Shade& s, u32 i);
	void ReleaseShade(Shade& s);
	bool TraceShade(Shade& s, const SunView* views, u32 viewCount, const Body* list, u32 count);
	void WaitFor(UINT64& value) // the graphics card waits, not we
	{
		if (value) ctx11->Wait(sun11.Get(), value);
		value = 0;
	}
	bool Texture(ComPtr<ID3D12Resource>& t, DXGI_FORMAT format, u32 width, u32 height);
	void ReadView(UINT descriptor, ID3D12Resource* r);
	void WriteView(UINT descriptor, ID3D12Resource* r);
	void WaitForDrawn();
	void DropView(bool idle) // once nobody uses it
	{
		if (sun.shadow12 || lamp.shadow12 || detailLight12 || streakLight12) return;
		Drop(sunFrom12, idle);
		Drop(sunFromView, idle);
		Drop(sunFrom11, idle);
		sunWidth = sunHeight = 0;
		viewFailed = false;
	}

	// detailed room light
	SunFrame detailFrames[kSunFrames];
	ComPtr<ID3D12GraphicsCommandList4> detailCmd;
	ComPtr<ID3D12RootSignature> detailSig, detailBlurSig;
	ComPtr<ID3D12PipelineState> detailPso, detailBlurPso;
	struct { ComPtr<ID3D12Resource> light, ao, geo; } detailMix[2]; // this frame's and the one before
	ComPtr<ID3D12Resource> detailHalf, detailHalfAo, detailLight12, detailAo12;
	ComPtr<ID3D11Texture2D> detailLight11, detailAo11;
	UINT64 detailWait = 0;
	int detailNow = 0;
	u32 detailFrame = 0, detailSeen = 0; // detailSeen: the Frame that traced last
	DetailConstants detailOld{};
	bool detailFailed = false;
	double detailMs = 0.0, detailBlurMs = 0.0, detailMax = 0.0;
	float detailCpu = 0.f;
	u32 detailTraces = 0;
	bool MakeDetail(const char*& what);

	// tracer rounds
	SunFrame streakFrames[kSunFrames];
	ComPtr<ID3D12GraphicsCommandList4> streakCmd;
	ComPtr<ID3D12RootSignature> streakSig;
	ComPtr<ID3D12PipelineState> streakPso;
	ComPtr<ID3D12Resource> streakLight12;
	ComPtr<ID3D11Texture2D> streakLight11;
	StreakList streaks{};
	u32 streakCount = 0;
	UINT64 streakWait = 0;
	bool streakFailed = false, streakCopied = false; // streakCopied: SunInput was called for the next TraceStreaks
	double streakMs = 0.0, streakMax = 0.0;
	float streakCpu = 0.f;
	u32 streakTraces = 0;
	bool MakeStreaks(const char*& what);

	// reflections
	struct ReflectSlot
	{
		ComPtr<ID3D12Resource> from12, color12;
		ComPtr<ID3D11Texture2D> from11, color11;
		ComPtr<ID3D11RenderTargetView> target;
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12Resource> upload;
		u8* mapped = nullptr;
		UINT64 done = 0, read = 0;
		bool used = false, timed = false;
		u32 frame = 0;
		ReflectView view{};
	};
	ComPtr<ID3D12RootSignature> reflectSig;
	ComPtr<ID3D12PipelineState> reflectPso;
	ReflectSlot reflect[kReflectSlots];
	u32 reflectWidth = 0, reflectHeight = 0;
	ComPtr<ID3D12Resource> details, meshTextures;
	struct PictureSlot
	{
		ComPtr<ID3D12Resource> texture;
		u32 descriptor = kNotLoaded;
		u32 serial = 0; // counts what was cleared: an upload under way is for what was here then
	};
	std::vector<PictureSlot> pictures; // by texture index
	std::vector<u32> pictureOf; // the descriptor of each, for the shader
	std::vector<u32> freeDescriptors;
	struct ReadyPicture // filled by the worker, to be copied with the next trace
	{
		u32 index = 0, serial = 0;
		ComPtr<ID3D12Resource> texture, upload;
		std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> foot;
	};
	struct ReadyBody
	{
		u32 slot = 0, serial = 0;
		ComPtr<ID3D12Resource> posed, blas;
	};
	std::mutex readyLock;
	std::deque<ReadyPicture> readyPictures;
	std::vector<ReadyBody> readyBodies;
	struct Trash // freed once the queue is past it
	{
		UINT64 done;
		ComPtr<IUnknown> object;
		u32 descriptor;
	};
	std::vector<Trash> trash;

	// moving things
	struct ModelSlot
	{
		bool used = false;
		ComPtr<ID3D12Resource> data, upload; // upload: until the next trace copies it
		std::vector<BodyMesh> meshes;
		std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms; // vertex addresses count from the body's posed vertices
		u32 vertexOffset = 0, vertexCount = 0, triangles = 0;
		UINT64 freeAt = 0; // traces up to here may still read its descriptor
		UINT64 bytes = 0, blasBytes = 0, scratchBytes = 0, refitBytes = 0; // refitBytes: scratch for moving it
	};
	struct BodySlot
	{
		int model = -1;
		ComPtr<ID3D12Resource> posed, blas;
		bool asked = false; // the worker is making its memory
		u32 serial = 0; // counts how often it was freed
		bool built = false;
		u32 builtFrame = 0, refits = 0; // refits left until it is built again
		std::vector<float> bones; // of the pose it was built with
		UINT64 freeAt = 0;
	};
	ModelSlot models[kMaxModels];
	BodySlot bodies[kMaxBodies];
	ComPtr<ID3D12RootSignature> skinSig;
	ComPtr<ID3D12PipelineState> skinPso;
	ComPtr<ID3D12Resource> bodyScratch, bodyTop, bodyTopScratch;
	ComPtr<ID3D12Resource> litCount, litRead; // pixels that reflect
	const u32* lit = nullptr;
	u32 lastLit = 0;
	bool resting = true; // too little reflects for rays
	u32 reflectRested = 0;
	UINT64 reflectWet = 0; // the part of reflectLit that is water and puddles
	UINT64 reflectGround = 0; // wet ground and roads
	UINT64 reflectGun = 0; // not in reflectLit: smooth pixels of the held gun
	u32 reflectWetMax = 0;
	UINT64 litDone = 0;
	float reflectCpu = 0.f, reflectCpuMax = 0.f; // r_rt_debug
	float reflectPart[4]{}; // worst of textures, things, DX11 flush, start
	std::vector<float> frameMs; // from one Frame to the next
	CTimer frameTimer;
	bool frameTimed = false;
	u32 reflectSent = 0, reflectAge = 0, reflectSeen = 0;
	UINT64 bodyBytes = 0; // in use
	bool bodyFull = false; // said so
	u32 reflectFrame = 0, buildFrame = 0;
	bool detailCopied = false; // SunInput was called for the next TraceDetail
	bool drawnTold = false; // and the queue waits for that copy already
	u32 frameCount = 0;
	bool bodiesReady = false; // built by the first of this frame's traces
	u32 bodyCount = 0, bodyTriangles = 0, bodyBuilt = 0; // r_rt_debug

	void Throw(IUnknown* object, u32 descriptor = kNotLoaded)
	{
		Trash t;
		t.done = doneValue;
		t.object = object;
		t.descriptor = descriptor;
		trash.push_back(std::move(t));
	}
	template <class T> void Bin(ComPtr<T> object) // the graphics card is past it: freed by the worker
	{
		if (object) worker.Add([object = std::move(object)]() mutable { object.Reset(); });
	}
	void EmptyTrash(bool all = false)
	{
		const UINT64 completed = done12->GetCompletedValue();
		size_t kept = 0;
		for (size_t i = 0; i < trash.size(); ++i)
		{
			if (all || trash[i].done <= completed)
			{
				if (trash[i].descriptor != kNotLoaded) freeDescriptors.push_back(trash[i].descriptor);
				Bin(std::move(trash[i].object));
			}
			else
			{
				if (kept != i) trash[kept] = std::move(trash[i]);
				++kept;
			}
		}
		trash.resize(kept);
	}
	void RawView(ID3D12Resource* buffer, UINT64 bytes, UINT descriptor)
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Format = DXGI_FORMAT_R32_TYPELESS;
		srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Buffer.NumElements = UINT(bytes / 4);
		srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
		dev->CreateShaderResourceView(buffer, &srv, Cpu(descriptor));
	}
	bool CreateBodies();
	void MakePicture(u32 index, u32 serial, const Picture& p);
	void UploadPictures();
	void TakeBodies();
	u32 BuildBodies(ID3D12GraphicsCommandList4* cmd, u8* mapped, D3D12_GPU_VIRTUAL_ADDRESS upload, const Body* list, u32 count);
	int reflectInput = -1, reflectCurrent = -1;
	ComPtr<ID3D12Fence> mirror12; // DX11 waits here for the newest reflection
	ComPtr<ID3D11Fence> mirror11;
	int reflectSlots = 0; // made so far
	int reflectRoom = kReflectSlots; // for this many
	u32 reflectShort = 0; // frames without a free one since then
	HRESULT MakeReflectSlot(int i, const char*& what);
	std::vector<ComPtr<IUnknown>> building; // what a level build that did not finish in time still uses, until Destroy
	std::vector<u8> lightUpload; // constants and lamps of the newest probe trace

	// probe bookkeeping, indexed by the wrapped cell
	bool placed = false;
	int origin[kGrids][3]{};
	std::vector<u8> age;
	std::vector<u8> fresh;    // has just entered the grid: its texels still belong to another place
	std::vector<u32> waiting; // not traced since it entered
	u32 cursor[kGrids]{};
	u32 seed = 0x9E3779B9u;

	// r_rt_debug
	double statMs = 0.0, statMax = 0.0;
	u32 statTraces = 0, statSkipped = 0, statBuilds = 0, statTorch = 0;
	DWORD statSince = 0;
	double reflectMs = 0.0, reflectMax = 0.0;
	u32 reflectTraces = 0, reflectSkipped = 0;
	UINT64 reflectLit = 0; // pixels that reflect, of all traces
	u32 reflectLitMax = 0, reflectLitTraces = 0;

	D3D12_CPU_DESCRIPTOR_HANDLE Cpu(UINT i) const
	{
		D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
		h.ptr += SIZE_T(i) * descSize;
		return h;
	}
	D3D12_GPU_DESCRIPTOR_HANDLE Gpu(UINT i) const
	{
		D3D12_GPU_DESCRIPTOR_HANDLE h = heap->GetGPUDescriptorHandleForHeapStart();
		h.ptr += UINT64(i) * descSize;
		return h;
	}

	bool WaitCpu(UINT64 value, DWORD ms) { return WaitCpu(done12.Get(), value, ms); }
	bool WaitCpu(ID3D12Fence* fence, UINT64 value, DWORD ms)
	{
		ctx11->Flush(); // the queue may be waiting for a signal that is not on its way yet
		// The event may still be set by an earlier wait that gave up, so only the fence itself counts.
		const ULONGLONG start = GetTickCount64();
		while (fence->GetCompletedValue() < value)
		{
			const ULONGLONG passed = GetTickCount64() - start;
			if (passed >= ms || FAILED(fence->SetEventOnCompletion(value, event))) return false;
			WaitForSingleObject(event, DWORD(ms - passed));
		}
		return true;
	}
	// A signal from DX11 makes the driver take over everything drawn so far, so one a frame has to do. Sending the trace
	// at the start of the next frame instead was no smoother and showed the picture a frame later (STEP4.md).
	void SignalDrawn()
	{
		if (!readWanted && !reflectClosed) return;
		ctx11->Signal(read11.Get(), ++readValue);
		readWanted = false;
		if (!reflectClosed) return;
		reflectClosed = false;
		// Submit the DX11 signal before D3D12 waits for it (required for D3D11/D3D12 shared-fence interop,
		// preventing cross-queue stalls/deadlocks under DX11-on-12 bridges such as OptiScaler dlss_12 / DLSS-G).
		ctx11->Flush();
		// this queue waits until DX11 has drawn the input, never the other way round
		queue->Wait(read12.Get(), readValue);
		ID3D12CommandList* lists[]{cmd.Get()};
		queue->ExecuteCommandLists(1, lists);
		queue->Signal(done12.Get(), doneValue); // counted when it was recorded
		queue->Signal(mirror12.Get(), doneValue);
	}
	UINT64 Submit()
	{
		if (FAILED(cmd->Close())) return 0;
		ID3D12CommandList* lists[]{cmd.Get()};
		queue->ExecuteCommandLists(1, lists);
		queue->Signal(done12.Get(), ++doneValue);
		return doneValue;
	}

	// a D3D12 texture DX11 can open (the Present Bridge's recipe)
	bool Shared(ComPtr<ID3D12Resource>& t12, ComPtr<ID3D11Texture2D>& t11, DXGI_FORMAT format, UINT width = kAtlasW, UINT height = kAtlasH)
	{
		D3D12_HEAP_PROPERTIES hp{};
		hp.Type = D3D12_HEAP_TYPE_DEFAULT;
		hp.CreationNodeMask = hp.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = width;
		desc.Height = height;
		desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Format = format;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS |
		             D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&t12))))
			return false;
		HANDLE handle = nullptr;
		if (FAILED(dev->CreateSharedHandle(t12.Get(), nullptr, GENERIC_ALL, nullptr, &handle))) return false;
		const HRESULT hr = dev11->OpenSharedResource1(handle, IID_PPV_ARGS(&t11));
		CloseHandle(handle);
		return SUCCEEDED(hr);
	}

	// a fence both sides can use
	HRESULT SharedFence(ComPtr<ID3D12Fence>& f12, ComPtr<ID3D11Fence>& f11)
	{
		HANDLE handle = nullptr;
		HRESULT hr = dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f12));
		if (SUCCEEDED(hr)) hr = dev->CreateSharedHandle(f12.Get(), nullptr, GENERIC_ALL, nullptr, &handle);
		if (FAILED(hr)) return hr;
		hr = dev11->OpenSharedFence(handle, IID_PPV_ARGS(&f11));
		CloseHandle(handle);
		return hr;
	}

	// DX11 frames still in flight read the shared textures and signal the shared fences. Freeing those under them
	// locks up DX11 for good (tests/run.ps1 release), so it has to be past them first.
	bool WaitIdle()
	{
		readWanted = true;
		SignalDrawn();
		ctx11->Flush();
		return WaitCpu(doneValue, 1000) && WaitCpu(read12.Get(), readValue, 2000);
	}

	// GPU buffer filled through an upload buffer that must live until the copy has run
	ComPtr<ID3D12Resource> GpuBuffer(const void* data, UINT64 bytes, std::vector<ComPtr<ID3D12Resource>>& uploads, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
	{
		ComPtr<ID3D12Resource> up = MakeUpload(dev.Get(), data, bytes);
		ComPtr<ID3D12Resource> gpu = MakeBuffer(dev.Get(), bytes, D3D12_HEAP_TYPE_DEFAULT, flags, D3D12_RESOURCE_STATE_COMMON);
		if (!up || !gpu) return nullptr;
		cmd->CopyBufferRegion(gpu.Get(), 0, up.Get(), 0, bytes);
		const D3D12_RESOURCE_BARRIER b = Transition(gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		cmd->ResourceBarrier(1, &b);
		uploads.push_back(up);
		return gpu;
	}

	u32 Random()
	{
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return seed;
	}
	float Random01() { return float(Random() >> 8) / 16777216.f; }

	void RandomRotation(float m[3][4])
	{
		// a uniformly random unit quaternion
		const float u = Random01(), v = Random01() * PI_MUL_2, w = Random01() * PI_MUL_2;
		const float a = std::sqrt(1.f - u), b = std::sqrt(u);
		const float x = a * std::sin(v), y = a * std::cos(v), z = b * std::sin(w), q = b * std::cos(w);
		const float r[3][3] = {
			{1.f - 2.f * (y * y + z * z), 2.f * (x * y - z * q), 2.f * (x * z + y * q)},
			{2.f * (x * y + z * q), 1.f - 2.f * (x * x + z * z), 2.f * (y * z - x * q)},
			{2.f * (x * z - y * q), 2.f * (y * z + x * q), 1.f - 2.f * (x * x + y * y)}};
		for (int i = 0; i < 3; ++i)
			for (int j = 0; j < 3; ++j)
				m[i][j] = r[i][j];
	}

	// The top level over every instance, doors last. Empty places are legal, but Windows' own renderer (WARP) crashes on them.
	// refit: only the places have changed since the last build, as when trees sway: much cheaper than sorting all of them again.
	void BuildTop(ID3D12GraphicsCommandList4* list, bool refit = false)
	{
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC top{};
		top.Inputs = TopInputs(u32(doors.size()));
		top.DestAccelerationStructureData = tlas->GetGPUVirtualAddress();
		top.ScratchAccelerationStructureData = topScratch->GetGPUVirtualAddress();
		if (refit)
		{
			top.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
			top.SourceAccelerationStructureData = top.DestAccelerationStructureData;
		}
		list->BuildRaytracingAccelerationStructure(&top, 0, nullptr);
	}
	static D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS SwayInputs(const std::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& geoms)
	{
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
		in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
		in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		in.NumDescs = UINT(geoms.size());
		in.pGeometryDescs = geoms.data();
		return in;
	}
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS TopInputs(u32 doorCount) const
	{
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
		in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
		in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
		if (!swaying.empty()) in.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
		in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		in.NumDescs = fixedInstances + doorCount;
		in.InstanceDescs = instances->GetGPUVirtualAddress();
		return in;
	}

	// Rebuilds the top level in this trace's list if a door moved, appeared or left.
	void PlaceDoors(const Light& light, Slot& s)
	{
		const u32 count = _min(light.doorCount, kMaxDoors);
		if (!doorBlas || (count == doors.size() && (!count || !std::memcmp(light.doors, doors.data(), count * sizeof(Door))))) return;
		doors.assign(light.doors, light.doors + count);
		auto* desc = reinterpret_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(s.mapped + kDoorOffset);
		std::memset(desc, 0, kMaxDoors * sizeof(*desc));
		for (u32 i = 0; i < count; ++i)
		{
			std::memcpy(desc[i].Transform, doors[i].transform, sizeof(doors[i].transform));
			desc[i].InstanceID = doorMesh;
			desc[i].InstanceMask = kDoorRays;
			desc[i].AccelerationStructure = doorBlas;
		}
		const auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, copy = D3D12_RESOURCE_STATE_COPY_DEST;
		// the buffer is COMMON again when a list begins: it decays after each one, so this barrier has to say COMMON
		const D3D12_RESOURCE_BARRIER open = Transition(instances.Get(), D3D12_RESOURCE_STATE_COMMON, copy);
		cmd->ResourceBarrier(1, &open);
		cmd->CopyBufferRegion(instances.Get(), fixedInstances * sizeof(*desc), s.upload.Get(), kDoorOffset, kMaxDoors * sizeof(*desc));
		// the trace before this one may still read the top level
		const D3D12_RESOURCE_BARRIER ready[2] = {Transition(instances.Get(), copy, read), UavBarrier(tlas.Get())};
		cmd->ResourceBarrier(2, ready);
		BuildTop(cmd.Get());
		++statBuilds;
		const D3D12_RESOURCE_BARRIER built[2] = {UavBarrier(tlas.Get()), UavBarrier(topScratch.Get())};
		cmd->ResourceBarrier(2, built);
	}

	static u32 Index(int grid, int x, int y, int z) { return u32(kFirst[grid] + (z * kCount[grid][1] + y) * kCount[grid][0] + x); }
	static u32 Pack(u32 probe, bool clear, u32 age)
	{
		const u32 grid = probe >= u32(kFirst[1]) ? 1 : 0, p = probe - kFirst[grid];
		const int* n = kCount[grid];
		const u32 x = p % n[0], y = p / n[0] % n[1], z = p / (n[0] * n[1]);
		return x | y << 6 | z << 10 | grid << 16 | (clear ? 1u : 0u) << 17 | age << 18;
	}

	// Moves the grids with the camera; every probe that enters is queued for its first trace.
	void Place(const Fvector& camera)
	{
		const float cam[3] = {camera.x, camera.y, camera.z};
		for (int g = 0; g < kGrids; ++g)
		{
			int now[3];
			const int* n = kCount[g];
			for (int a = 0; a < 3; ++a)
				now[a] = int(std::floor(cam[a] / kSpacing[g])) - n[a] / 2 + 1;
			if (placed && !std::memcmp(now, origin[g], sizeof(now)))
				continue;
			for (int z = now[2]; z < now[2] + n[2]; ++z)
				for (int y = now[1]; y < now[1] + n[1]; ++y)
					for (int x = now[0]; x < now[0] + n[0]; ++x)
					{
						const int* o = origin[g];
						if (placed && x >= o[0] && x < o[0] + n[0] && y >= o[1] && y < o[1] + n[1] &&
						    z >= o[2] && z < o[2] + n[2])
							continue;
						const u32 i = Index(g, Wrap(x, n[0]), Wrap(y, n[1]), Wrap(z, n[2]));
						if (age[i] != kNotTraced || !placed)
							waiting.push_back(i);
						age[i] = kNotTraced;
						fresh[i] = 1;
					}
			std::memcpy(origin[g], now, sizeof(now));
		}
		placed = true;
	}

	// This trace's probes: the ones waiting for their first trace, then the rest in turn.
	u32 FillList(u32* list)
	{
		u32 count = 0, traced = 0;
		size_t taken = 0;
		for (; taken < waiting.size() && traced < kTracedPerFrame; ++taken, ++traced)
		{
			const u32 i = waiting[taken];
			list[count++] = Pack(i, false, 0);
			age[i] = 1;
			fresh[i] = 0;
		}
		waiting.erase(waiting.begin(), waiting.begin() + taken);
		for (const u32 i : waiting)
			if (fresh[i])
			{
				list[count++] = Pack(i, true, 0);
				fresh[i] = 0;
			}
		if (waiting.empty())
			for (int g = 0; g < kGrids; ++g)
				for (u32 share = (kTracedPerFrame - traced) / (kGrids - g); share; --share, ++traced)
				{
					const u32 i = kFirst[g] + cursor[g];
					cursor[g] = (cursor[g] + 1) % (kFirst[g + 1] - kFirst[g]);
					list[count++] = Pack(i, false, age[i]);
					if (age[i] < 15) ++age[i];
				}
		return count;
	}
	Worker worker, treeWorker; // the last members: they stop before what they use goes
};

// The D3D12 device the rays run on: the Present Bridge's or, in the DX11 exe, one of our own on the game's graphics card.
static HRESULT RayDevice(ComPtr<ID3D12Device>& device)
{
#ifdef XR_DX12_BRIDGE
	D3D12PresentBridge* bridge = HW.PresentationBridge();
	if (!bridge || !bridge->GetDevice()) return E_NOINTERFACE;
	device = bridge->GetDevice();
	return S_OK;
#else
	// loaded here, so the exe still starts on a Windows without D3D12
	static const HMODULE runtime = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto create = runtime ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(runtime, "D3D12CreateDevice")) : nullptr;
	if (!create || !HW.pDevice) return E_NOINTERFACE;
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	HRESULT hr = HW.pDevice->QueryInterface(IID_PPV_ARGS(&dxgi));
	if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
	return FAILED(hr) ? hr : create(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
#endif
}

bool ProbeTracer::Supported(const char** why)
{
	const auto no = [&](const char* text) {
		if (why) *why = text;
		return false;
	};
	ComPtr<ID3D12Device> dev;
	if (FAILED(RayDevice(dev))) return no("no D3D12 device");
	D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
	if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))) || options5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
		return no("Probe Light needs a GPU and driver with DXR 1.1 (RTX 20, RX 6000, Arc or newer)");
	D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
	if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) || model.HighestShaderModel < D3D_SHADER_MODEL_6_5)
		return no("the graphics driver does not support shader model 6.5");
	return true;
}

bool ProbeTracer::Create()
{
	Destroy();
	ComPtr<ID3D12Device> device; // d.dev keeps it until Destroy
	if (FAILED(RayDevice(device)))
	{
		Msg("! [RT] no D3D12 device");
		return false;
	}
	m_impl = xr_new<Impl>();
	Impl& d = *m_impl;
	const auto fail = [](const char* what, HRESULT hr) {
		Msg("! [RT] %s failed (0x%08X)", what, unsigned(hr));
		return false;
	};

	HRESULT hr = device.As(&d.dev);
	if (FAILED(hr)) return fail("ID3D12Device5", hr);
	const char* why = nullptr;
	if (!Supported(&why))
	{
		Msg("! [RT] %s", why);
		return false;
	}
	if (FAILED(hr = HW.pDevice->QueryInterface(IID_PPV_ARGS(&d.dev11)))) return fail("ID3D11Device5", hr);
	if (FAILED(hr = HW.pContext->QueryInterface(IID_PPV_ARGS(&d.ctx11)))) return fail("ID3D11DeviceContext4", hr);

	const D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
	D3D12_COMMAND_QUEUE_DESC qd{};
	qd.Type = type;
	if (FAILED(hr = d.dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&d.queue)))) return fail("compute queue", hr);
	d.queue->SetName(L"Probe Light compute queue");
	UINT64 frequency = 0;
	if (SUCCEEDED(d.queue->GetTimestampFrequency(&frequency)) && frequency) d.msPerTick = 1000.0 / double(frequency);

	if (FAILED(hr = d.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&d.done12)))) return fail("fence", hr);
	if (FAILED(hr = d.SharedFence(d.read12, d.read11))) return fail("shared fence", hr);
	d.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!d.event) return fail("event", E_FAIL);

	if (FAILED(hr = d.dev->CreateRootSignature(0, g_probe_trace_cs, sizeof(g_probe_trace_cs), IID_PPV_ARGS(&d.rootSig)))) return fail("root signature", hr);
	D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
	pd.pRootSignature = d.rootSig.Get();
	pd.CS = {g_probe_trace_cs, sizeof(g_probe_trace_cs)};
	if (FAILED(hr = d.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&d.pso)))) return fail("trace pipeline", hr);
	if (FAILED(hr = d.dev->CreateRootSignature(0, g_torch_points_cs, sizeof(g_torch_points_cs), IID_PPV_ARGS(&d.torchSig)))) return fail("flashlight root signature", hr);
	pd.pRootSignature = d.torchSig.Get();
	pd.CS = {g_torch_points_cs, sizeof(g_torch_points_cs)};
	if (FAILED(hr = d.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&d.torchPoints)))) return fail("flashlight pipeline", hr);
	pd.CS = {g_torch_probes_cs, sizeof(g_torch_probes_cs)};
	if (FAILED(hr = d.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&d.torchProbes)))) return fail("flashlight pipeline", hr);
	d.torchBuffer = MakeBuffer(d.dev.Get(), kTorchPoints * 48, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
	if (!d.torchBuffer) return fail("flashlight buffer", E_FAIL);

	D3D12_DESCRIPTOR_HEAP_DESC hd{};
	hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	hd.NumDescriptors = kDescriptors;
	hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	if (FAILED(hr = d.dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&d.heap)))) return fail("descriptor heap", hr);
	d.descSize = d.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	D3D12_QUERY_HEAP_DESC th{};
	th.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
	th.Count = kStreakQueries + kSunFrames * 2;
	if (FAILED(hr = d.dev->CreateQueryHeap(&th, IID_PPV_ARGS(&d.queries)))) return fail("timestamp heap", hr);
	d.queryResults = MakeBuffer(d.dev.Get(), th.Count * sizeof(UINT64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
	void* ticks = nullptr;
	if (!d.queryResults || FAILED(hr = d.queryResults->Map(0, nullptr, &ticks))) return fail("timestamp readback", hr);
	d.ticks = static_cast<const UINT64*>(ticks);

	for (int i = 0; i < kSlots; ++i)
	{
		Impl::Slot& s = d.slots[i];
		if (FAILED(hr = d.dev->CreateCommandAllocator(type, IID_PPV_ARGS(&s.alloc)))) return fail("command allocator", hr);
		if (!d.Shared(s.light12, s.light11, DXGI_FORMAT_R16G16B16A16_FLOAT) || !d.Shared(s.dist12, s.dist11, DXGI_FORMAT_R16G16_FLOAT) ||
		    !d.Shared(s.torch12, s.torch11, DXGI_FORMAT_R11G11B10_FLOAT, kTorchW, kTorchH))
			return fail("shared probe texture", E_FAIL);
		s.upload = MakeBuffer(d.dev.Get(), kListOffset + UINT64(kProbes) * sizeof(u32), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
		                      D3D12_RESOURCE_STATE_GENERIC_READ);
		void* mapped = nullptr;
		const D3D12_RANGE none{0, 0};
		if (!s.upload || FAILED(hr = s.upload->Map(0, &none, &mapped))) return fail("upload buffer", hr);
		s.mapped = static_cast<u8*>(mapped);

		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Texture2D.MipLevels = 1;
		D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
		uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		srv.Format = uav.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		d.dev->CreateShaderResourceView(s.light12.Get(), &srv, d.Cpu(i * 4 + 0));
		d.dev->CreateUnorderedAccessView(s.light12.Get(), nullptr, &uav, d.Cpu(i * 4 + 2));
		srv.Format = uav.Format = DXGI_FORMAT_R16G16_FLOAT;
		d.dev->CreateShaderResourceView(s.dist12.Get(), &srv, d.Cpu(i * 4 + 1));
		d.dev->CreateUnorderedAccessView(s.dist12.Get(), nullptr, &uav, d.Cpu(i * 4 + 3));
		srv.Format = uav.Format = DXGI_FORMAT_R11G11B10_FLOAT;
		for (int j = 0; j < kSlots; ++j)
		{
			d.dev->CreateShaderResourceView(s.torch12.Get(), &srv, d.Cpu(kTorchDescriptors + (i * kSlots + j) * 2));
			d.dev->CreateUnorderedAccessView(s.torch12.Get(), nullptr, &uav, d.Cpu(kTorchDescriptors + (j * kSlots + i) * 2 + 1));
		}
	}
	if (FAILED(hr = d.dev->CreateCommandList(0, type, d.slots[0].alloc.Get(), nullptr, IID_PPV_ARGS(&d.cmd)))) return fail("command list", hr);
	d.cmd->Close();

	d.age.assign(kProbes, kNotTraced);
	d.fresh.assign(kProbes, 0);
	d.waiting.reserve(kProbes);
	d.statSince = GetTickCount();
	return true;
}

void ProbeTracer::Destroy()
{
	if (!m_impl) return;
	Impl& d = *m_impl;
	if (d.event)
	{
		if (!d.WaitIdle())
		{
			// The GPU may still use these objects: leaking them is safe, freeing them is not.
			Msg("! [RT] the GPU did not finish in time; the ray tracing memory is left to the driver");
			m_impl = nullptr;
			return;
		}
		CloseHandle(d.event);
	}
	xr_delete(m_impl);
}

bool ProbeTracer::BuildScene(const Scene& scene)
{
	const u32 modelCount = u32(scene.models.size());
	if (!m_impl || scene.meshes.empty() || !modelCount || scene.instances.empty()) return false;
	if (scene.colours.size() * 3 != scene.indices.size()) return false;
	Impl& d = *m_impl;
	CTimer timer;
	timer.Start();

	// What a ray needs to know about the triangle it hits. The corners themselves are only needed for the build.
	std::vector<u32> records(scene.colours.size() * 2);
	std::vector<u32> info; // first triangle of each mesh
	info.reserve(scene.meshes.size());
	for (const Mesh& m : scene.meshes)
	{
		info.push_back(m.firstIndex / 3);
		const float* v = &scene.positions[size_t(m.firstVertex) * 3];
		for (u32 i = m.firstIndex; i < m.firstIndex + m.indexCount; i += 3)
		{
			records[i / 3 * 2] = scene.colours[i / 3];
			records[i / 3 * 2 + 1] = PackNormal(v + scene.indices[i] * 3, v + scene.indices[i + 1] * 3, v + scene.indices[i + 2] * 3);
		}
	}

	ComPtr<ID3D12CommandAllocator> alloc;
	if (FAILED(d.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&alloc))) || FAILED(d.cmd->Reset(alloc.Get(), nullptr)))
		return false;
	const auto abandon = [&](const char* what) {
		d.cmd->Close();
		Msg("! [RT] level scene: %s failed", what);
		return false;
	};
	std::vector<ComPtr<ID3D12Resource>> uploads;
	ComPtr<ID3D12Resource> verts = d.GpuBuffer(scene.positions.data(), scene.positions.size() * sizeof(float), uploads);
	ComPtr<ID3D12Resource> indices = d.GpuBuffer(scene.indices.data(), scene.indices.size() * sizeof(u16), uploads);
	d.triangles = d.GpuBuffer(records.data(), records.size() * sizeof(u32), uploads);
	d.geomInfo = d.GpuBuffer(info.data(), info.size() * sizeof(u32), uploads);
	if (!verts || !indices || !d.triangles || !d.geomInfo) return abandon("buffer allocation");

	std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms;
	geoms.reserve(scene.meshes.size());
	for (const Mesh& m : scene.meshes)
	{
		D3D12_RAYTRACING_GEOMETRY_DESC g{};
		g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
		g.Flags = m.cutout ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
		g.Triangles.VertexBuffer.StartAddress = verts->GetGPUVirtualAddress() + UINT64(m.firstVertex) * 12;
		g.Triangles.VertexBuffer.StrideInBytes = 12;
		g.Triangles.VertexCount = m.vertexCount;
		g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
		g.Triangles.IndexBuffer = indices->GetGPUVirtualAddress() + UINT64(m.firstIndex) * 2;
		g.Triangles.IndexCount = m.indexCount;
		g.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
		geoms.push_back(g);
	}

	// first list: every model's structure, all in one loose buffer
	const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	const auto asState = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
	std::vector<D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC> builds(modelCount);
	UINT64 looseBytes = 0, scratchBytes = 0;
	for (u32 i = 0; i < modelCount; ++i)
	{
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC& b = builds[i];
		b.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		b.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
		                 D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
		b.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		b.Inputs.NumDescs = scene.models[i].meshCount;
		b.Inputs.pGeometryDescs = geoms.data() + scene.models[i].firstMesh;
		D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO size{};
		d.dev->GetRaytracingAccelerationStructurePrebuildInfo(&b.Inputs, &size);
		b.DestAccelerationStructureData = looseBytes; // offsets for now
		b.ScratchAccelerationStructureData = scratchBytes;
		looseBytes += Align(size.ResultDataMaxSizeInBytes);
		scratchBytes += Align(size.ScratchDataSizeInBytes);
	}
	const UINT64 sizeBytes = UINT64(modelCount) * sizeof(UINT64);
	ComPtr<ID3D12Resource> scratch = MakeBuffer(d.dev.Get(), scratchBytes, D3D12_HEAP_TYPE_DEFAULT, uav, D3D12_RESOURCE_STATE_COMMON);
	ComPtr<ID3D12Resource> loose = MakeBuffer(d.dev.Get(), looseBytes, D3D12_HEAP_TYPE_DEFAULT, uav, asState);
	ComPtr<ID3D12Resource> packed = MakeBuffer(d.dev.Get(), sizeBytes, D3D12_HEAP_TYPE_DEFAULT, uav, D3D12_RESOURCE_STATE_COMMON);
	ComPtr<ID3D12Resource> packedRead = MakeBuffer(d.dev.Get(), sizeBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!scratch || !loose || !packed || !packedRead) return abandon("acceleration structure allocation");
	const D3D12_RESOURCE_BARRIER toUav = Transition(packed.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	d.cmd->ResourceBarrier(1, &toUav);
	const UINT q = kSlots * 2;
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	for (u32 i = 0; i < modelCount; ++i)
	{
		builds[i].DestAccelerationStructureData += loose->GetGPUVirtualAddress();
		builds[i].ScratchAccelerationStructureData += scratch->GetGPUVirtualAddress();
		const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC post{packed->GetGPUVirtualAddress() + i * sizeof(UINT64),
			D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE};
		d.cmd->BuildRaytracingAccelerationStructure(&builds[i], 1, &post);
	}
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
	d.cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, d.queryResults.Get(), q * sizeof(UINT64));
	const D3D12_RESOURCE_BARRIER toCopy = Transition(packed.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
	d.cmd->ResourceBarrier(1, &toCopy);
	d.cmd->CopyBufferRegion(packedRead.Get(), 0, packed.Get(), 0, sizeBytes);
	const auto keep = [&] { // the graphics card may still be at it
		for (const auto& u : uploads) d.building.push_back(u);
		for (const auto& r : {verts, indices, scratch, loose, packed, packedRead}) d.building.push_back(r);
		d.building.push_back(alloc);
	};
	UINT64 done = d.Submit();
	if (!done || !d.WaitCpu(done, 10000))
	{
		keep();
		Msg("! [RT] level scene build did not finish");
		return false;
	}
	uploads.clear();
	const double buildMs = double(d.ticks[q + 1] - d.ticks[q]) * d.msPerTick;
	std::vector<UINT64> offsets(modelCount);
	UINT64 blasBytes = 0;
	void* mapped = nullptr;
	if (FAILED(packedRead->Map(0, nullptr, &mapped))) return false;
	for (u32 i = 0; i < modelCount; ++i)
	{
		offsets[i] = blasBytes;
		blasBytes += Align(static_cast<const UINT64*>(mapped)[i]);
	}
	packedRead->Unmap(0, nullptr);

	// second list: the compacted copies, and the top level that places them
	if (FAILED(alloc->Reset()) || FAILED(d.cmd->Reset(alloc.Get(), nullptr))) return false;
	d.blas = MakeBuffer(d.dev.Get(), blasBytes, D3D12_HEAP_TYPE_DEFAULT, uav, asState);
	if (!d.blas) return abandon("compacted structure allocation");
	for (u32 i = 0; i < modelCount; ++i)
		d.cmd->CopyRaytracingAccelerationStructure(d.blas->GetGPUVirtualAddress() + offsets[i], builds[i].DestAccelerationStructureData,
		                                           D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
	const D3D12_RESOURCE_BARRIER copied = UavBarrier(d.blas.Get());
	d.cmd->ResourceBarrier(1, &copied);
	d.fixedInstances = u32(scene.instances.size());
	d.doors.clear();
	d.doorBlas = scene.doorModel ? d.blas->GetGPUVirtualAddress() + offsets[scene.doorModel] : 0;
	d.doorMesh = scene.doorModel ? scene.models[scene.doorModel].firstMesh : 0;
	std::vector<D3D12_RAYTRACING_INSTANCE_DESC> placed(scene.instances.size() + (d.doorBlas ? kMaxDoors : 0)); // no doors yet
	for (size_t i = 0; i < scene.instances.size(); ++i)
	{
		const Instance& from = scene.instances[i];
		std::memcpy(placed[i].Transform, from.transform, sizeof(from.transform));
		placed[i].InstanceID = scene.models[from.model].firstMesh;
		placed[i].InstanceMask = from.rays;
		placed[i].InstanceContributionToHitGroupIndex = from.rays == kLeafRays; // the shader's sign for leaves
		placed[i].AccelerationStructure = d.blas->GetGPUVirtualAddress() + offsets[from.model];
	}
	d.instances = d.GpuBuffer(placed.data(), placed.size() * sizeof(placed[0]), uploads, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
	if (!d.instances) return abandon("instance buffer");
	if (!d.PrepareSway(scene, placed, uploads))
	{
		d.swaying.clear();
		Msg("! [RT] no memory or shader for trees in the wind, they stand still for the rays");
	}
	const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS top = d.TopInputs(d.doorBlas ? kMaxDoors : 0); // memory for all doors
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO topSize{};
	d.dev->GetRaytracingAccelerationStructurePrebuildInfo(&top, &topSize);
	d.tlas = MakeBuffer(d.dev.Get(), topSize.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, uav, asState);
	d.topScratch = MakeBuffer(d.dev.Get(), _max(topSize.ScratchDataSizeInBytes, topSize.UpdateScratchDataSizeInBytes), D3D12_HEAP_TYPE_DEFAULT, uav, D3D12_RESOURCE_STATE_COMMON);
	if (!d.tlas || !d.topScratch) return abandon("top level allocation");
	d.BuildTop(d.cmd.Get());
	done = d.Submit();
	if (!done || !d.WaitCpu(done, 10000))
	{
		keep();
		Msg("! [RT] level scene copy did not finish");
		return false;
	}
	const auto mb = [](UINT64 bytes) { return double(bytes) / 1048576.0; };
	Msg("* [RT] level scene: %u meshes, %u triangles, %u models placed %u times; %.1f MB acceleration structure (%.1f MB before compaction), %.1f MB triangles, %.1f MB probes, %.1f MB more while building; built in %.0f ms (GPU %.1f ms)",
	    u32(geoms.size()), u32(scene.colours.size()), modelCount, d.fixedInstances, mb(blasBytes + topSize.ResultDataMaxSizeInBytes),
	    mb(looseBytes + topSize.ResultDataMaxSizeInBytes), mb((records.size() + info.size()) * sizeof(u32)),
	    mb(UINT64(kAtlasW) * kAtlasH * 12 * kSlots),
	    mb(scratchBytes + looseBytes + scene.positions.size() * sizeof(float) + scene.indices.size() * sizeof(u16)), timer.GetElapsed_ms_f(), buildMs);
	return true;
}

// For reflections and beams the flashlight is a lamp like the others: the same brightness on average, in a round cone.
static ProbeTracer::Lamp AsLamp(const ProbeTracer::Torch& t)
{
	float edge = 0.f;
	for (const auto& a : t.aim) edge = _max(edge, a[0] * a[0] + a[1] * a[1]);
	const float mean = t.power / t.patch;
	ProbeTracer::Lamp lamp{t.position, t.invRangeSq, {t.color.x * mean, t.color.y * mean, t.color.z * mean}, 0.f, t.direction, 1.f / std::sqrt(1.f + edge * t.tangent * t.tangent)};
	lamp.brightness = lamp.color.x * 0.2126f + lamp.color.y * 0.7152f + lamp.color.z * 0.0722f;
	return lamp;
}

ProbeTracer::Lamp ProbeTracer::TorchLamp(const Torch& torch) { return AsLamp(torch); }

bool ProbeTracer::Frame(const Fvector& camera, const Light& light)
{
	if (!m_impl || !m_impl->tlas) return false;
	Impl& d = *m_impl;
	const DWORD now = GetTickCount();
	const UINT64 completed = d.done12->GetCompletedValue();
	if (completed == UINT64_MAX)
	{
		Msg("! [RT] the DX12 device was removed (0x%08X)", unsigned(d.dev->GetDeviceRemovedReason()));
		return false;
	}

	d.DropTrees();
	d.SignalDrawn();
	if (ps_r_rt_debug)
	{
		if (!d.frameMs.empty() || d.frameTimed) d.frameMs.push_back(d.frameTimer.GetElapsed_ms_f());
		d.frameTimed = true;
		d.frameTimer.Start();
	}

	int newest = -1;
	for (int i = 0; i < kSlots; ++i)
	{
		Impl::Slot& s = d.slots[i];
		if (!s.used) continue;
		if (s.done > completed)
		{
			if (now - s.submitted > kStallMs)
			{
				Msg("! [RT] a trace did not finish in %u ms (fence %llu, completed %llu)", kStallMs, s.done, completed);
				return false;
			}
			continue;
		}
		if (!s.timed)
		{
			s.timed = true;
			const double ms = double(d.ticks[i * 2 + 1] - d.ticks[i * 2]) * d.msPerTick;
			d.statMs += ms;
			d.statMax = _max(d.statMax, ms);
			++d.statTraces;
			d.statTorch += s.torch;
			if (s.fog)
			{
				const double fog = double(d.ticks[kFogQueries + i * 2 + 1] - d.ticks[kFogQueries + i * 2]) * d.msPerTick;
				d.fogMs += fog;
				d.fogMax = _max(d.fogMax, fog);
				++d.fogTraces;
			}
		}
		if (newest < 0 || s.done > d.slots[newest].done) newest = i;
	}
	if (newest >= 0 && newest != d.current)
	{
		if (d.current >= 0)
		{
			// everything DX11 drew with the old result is already in its command stream
			d.slots[d.current].read = d.readValue + 1;
			d.readWanted = true;
		}
		d.current = newest;
	}

	if (now - d.statSince > 5000)
	{
		if (ps_r_rt_debug && d.statTraces)
			Msg("* [RT] trace GPU %.3f ms average, %.3f ms worst, %u traces and %u skipped frames in %.1f s, %u probes waiting; %u lamps, %u doors (scene updated %u times), flashlight in %u traces",
			    d.statMs / d.statTraces, d.statMax, d.statTraces, d.statSkipped, double(now - d.statSince) / 1000.0, u32(d.waiting.size()),
			    light.lampCount, u32(d.doors.size()), d.statBuilds, d.statTorch);
		if (ps_r_rt_debug && d.fogTraces)
			Msg("* [RT] light beams GPU %.3f ms average, %.3f ms worst (part of the trace above), %u traces", d.fogMs / d.fogTraces, d.fogMax, d.fogTraces);
		d.fogMs = d.fogMax = 0.0;
		d.fogTraces = 0;
		if (ps_r_rt_debug && d.reflectTraces)
			Msg("* [RT] reflections GPU %.3f ms average, %.3f ms worst, CPU %.3f ms average, %.3f ms worst, %u traces at %u x %u, %u skipped frames",
			    d.reflectMs / d.reflectTraces, d.reflectMax, d.reflectCpu / _max(d.reflectSent, 1u), d.reflectCpuMax, d.reflectTraces, d.reflectWidth, d.reflectHeight, d.reflectSkipped);
		if (ps_r_rt_debug && d.reflectLitTraces && d.reflectWidth)
		{
			const double all = double(d.reflectWidth) * d.reflectHeight / 100.0;
			Msg("* [RT] reflections: %.0f %% of the picture reflects on average, %.0f %% at most; %u of %u frames without rays, too little reflects; water and puddles %u pixels on average, %u at most, wet ground %u, the held gun %u", double(d.reflectLit) / d.reflectLitTraces / all, d.reflectLitMax / all, d.reflectRested, d.reflectSent, u32(d.reflectWet / d.reflectLitTraces), d.reflectWetMax, u32(d.reflectGround / d.reflectLitTraces), u32(d.reflectGun / d.reflectLitTraces));
		}
		if (ps_r_rt_debug && d.reflectTraces)
			Msg("* [RT] reflections CPU worst: textures %.3f, things %.3f, DX11 signal %.3f, closing %.3f ms; a picture is %.2f frames old, %u of %u seen, %d pictures in turn", d.reflectPart[0], d.reflectPart[1], d.reflectPart[2], d.reflectPart[3],
			    double(d.reflectAge) / _max(d.reflectSeen, 1u), d.reflectSeen, d.reflectSent, d.reflectSlots);
		for (Impl::Shade* s : {&d.sun, &d.lamp})
		{
			if (ps_r_rt_debug && s->traces)
				Msg("* [RT] %s GPU %.3f ms average, %.3f ms worst; made ready before: people and things %.3f ms; CPU %.3f ms average, %.3f ms worst, %u traces of %.1f lights at %u x %u, %u frames without", s->name, s->ms / s->traces, s->max, s->bodyMs / s->traces,
				    s->cpu / s->traces, s->cpuMax, s->traces, double(s->lights) / _max(s->sent, 1u), d.Width(*s), d.Height(*s), s->missed);
			if (ps_r_rt_debug && s->cpuMax > 3.f)
			{
				const float* w = s->worst;
				Msg("* [RT] %s: the slowest CPU %.1f ms: reflections sent %.1f, trees sent %.1f, list reset %.1f, trash %.1f, people taken %.1f, people written %.1f, people sent %.1f, rays written %.1f, DX11 signal %.1f, rays sent %.1f", s->name, s->cpuMax,
				    w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9]);
			}
			s->ms = s->bodyMs = s->max = 0.0;
			s->cpu = s->cpuMax = 0.f;
			s->traces = s->missed = s->sent = s->lights = 0;
		}
		if (ps_r_rt_debug && d.detailTraces)
			Msg("* [RT] detailed room light GPU %.3f ms average (rays %.3f, cleaning %.3f), %.3f ms worst; CPU %.3f ms average, %u traces at %u x %u", d.detailMs / d.detailTraces, (d.detailMs - d.detailBlurMs) / d.detailTraces,
			    d.detailBlurMs / d.detailTraces, d.detailMax, d.detailCpu / d.detailTraces, d.detailTraces, (d.sunWidth + 1) / 2, (d.sunHeight + 1) / 2);
		d.detailMs = d.detailBlurMs = d.detailMax = 0.0;
		d.detailCpu = 0.f;
		if (ps_r_rt_debug && d.streakTraces)
			Msg("* [RT] tracer rounds GPU %.3f ms average, %.3f ms worst; CPU %.3f ms average, %u traces at %u x %u", d.streakMs / d.streakTraces, d.streakMax, d.streakCpu / d.streakTraces, d.streakTraces,
			    (d.sunWidth + 1) / 2, (d.sunHeight + 1) / 2);
		d.streakMs = d.streakMax = 0.0;
		d.streakCpu = 0.f;
		d.streakTraces = 0;
		d.detailTraces = 0;
		if (ps_r_rt_debug && d.treeMoves)
			Msg("* [RT] trees in the wind GPU %.3f ms average, %.3f ms worst, %u times; the last time %u bent leaf by leaf with %u triangles, up to %.0f m, %u lean; CPU %.3f ms on its own thread, waited for %.3f ms at most", d.treeMs / d.treeMoves, d.treeMax, d.treeMoves,
			    d.swayBent, d.swayTriangles, d.swayReach, u32(d.swaying.size()), d.treeCpu / _max(d.treeLists, 1u), d.treeWait);
		d.treeMs = d.treeMax = 0.0;
		d.treeCpu = d.treeWait = 0.f;
		d.treeMoves = d.treeLists = 0;
		if (ps_r_rt_debug && d.reflectTraces && d.frameMs.size() > 100)
		{
			float sum = 0.f;
			for (float ms : d.frameMs) sum += ms;
			std::sort(d.frameMs.begin(), d.frameMs.end());
			Msg("* [RT] frames: %.2f ms average, 99%% under %.2f, %.2f worst", sum / float(d.frameMs.size()), d.frameMs[d.frameMs.size() * 99 / 100], d.frameMs.back());
		}
		d.frameMs.clear();
		if (ps_r_rt_debug && d.reflectTraces && d.bodyCount)
			Msg("* [RT] moving things: %u with %u triangles, %u triangles posed again per trace, %.1f MB", d.bodyCount, d.bodyTriangles,
			    d.bodyBuilt / d.reflectTraces, double(d.bodyBytes) / 1048576.0);
		d.bodyBuilt = 0;
		d.reflectCpu = d.reflectCpuMax = 0.f;
		for (float& p : d.reflectPart) p = 0.f;
		d.reflectSent = d.reflectAge = d.reflectSeen = 0;
		d.reflectMs = d.reflectMax = 0.0;
		d.reflectTraces = d.reflectSkipped = 0;
		d.reflectLit = d.reflectLitMax = d.reflectLitTraces = d.reflectRested = 0;
		d.reflectWet = d.reflectWetMax = 0;
		d.reflectGun = d.reflectGround = 0;
		d.statMs = d.statMax = 0.0;
		d.statTraces = d.statSkipped = d.statBuilds = d.statTorch = 0;
		d.statSince = now;
	}

	if (!light.fog || light.fog->particles != d.fogSmoke)
	{
		if (d.fogMade) d.ReleaseFog();
		d.fogFailed = false;
		d.fogSmoke = light.fog && light.fog->particles;
	}
	++d.frameCount;
	const UINT64 readDone = d.read12->GetCompletedValue();
	int pick = -1;
	for (int i = 0; i < kSlots && pick < 0; ++i)
	{
		const Impl::Slot& s = d.slots[i];
		if (i != d.current && i != d.last && (!s.used || s.done <= completed) && s.read <= readDone) pick = i;
	}
	if (pick < 0)
	{
		++d.statSkipped;
		return true;
	}
	Impl::Slot& s = d.slots[pick];
	if (FAILED(s.alloc->Reset()) || FAILED(d.cmd->Reset(s.alloc.Get(), d.pso.Get())))
	{
		Msg("! [RT] command list reset failed");
		return false;
	}

	if (light.fog && !d.fogMade && !d.fogFailed && !d.CreateFog())
	{
		d.fogFailed = true;
		Msg("! [RT] light beams stay off: out of video memory");
	}
	d.Place(camera);
	const u32 count = d.FillList(reinterpret_cast<u32*>(s.mapped + kListOffset));
	const bool previous = d.last >= 0;
	Constants c{};
	for (int g = 0; g < kGrids; ++g)
	{
		for (int a = 0; a < 3; ++a)
		{
			c.grid[g][a] = float(d.origin[g][a]);
			c.prevGrid[g][a] = previous ? float(d.slots[d.last].origin[g][a]) : 0.f;
		}
		c.grid[g][3] = c.prevGrid[g][3] = kSpacing[g];
	}
	Set3(c.sunDir, light.sunDir);
	c.sunDir[3] = light.sun ? 1.f : 0.f;
	Set3(c.sunColor, light.sunColor);
	Set3(c.skyColor, light.skyColor);
	d.RandomRotation(c.rotation);
	c.hasPrevious = previous ? 1 : 0;
	c.lampCount = _min(light.lampCount, kMaxLamps);
	c.maxKeep = light.changed ? kKeepChanged : kKeep;
	c.bounce = light.bounce;
	if (c.lampCount) std::memcpy(s.mapped + kLampOffset, light.lamps, c.lampCount * sizeof(Lamp));
	std::memcpy(s.mapped, &c, sizeof(c));
	// reflections read this trace's result, so its grids are their previous ones
	c.hasPrevious = 1;
	std::memcpy(c.prevGrid, c.grid, sizeof(c.grid));
	d.lightUpload.resize(kLampOffset + c.lampCount * sizeof(Lamp));
	std::memcpy(d.lightUpload.data(), &c, sizeof(c));
	if (c.lampCount) std::memcpy(d.lightUpload.data() + kLampOffset, light.lamps, c.lampCount * sizeof(Lamp));

	if (light.torch)
	{
		const Lamp lamp = AsLamp(*light.torch);
		c.lampCount = _min(c.lampCount + 1, kMaxLamps); // the last one is the weakest
		d.lightUpload.resize(kLampOffset + c.lampCount * sizeof(Lamp));
		std::memcpy(d.lightUpload.data(), &c, sizeof(c));
		std::memcpy(d.lightUpload.data() + kLampOffset + (c.lampCount - 1) * sizeof(Lamp), &lamp, sizeof(lamp));
	}

	const UINT q = UINT(pick) * 2;
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	d.PlaceDoors(light, s);
	// The slots are simultaneous-access textures: they start each list in COMMON, promote on first use and decay after.
	const D3D12_RESOURCE_STATES before = previous ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON;
	const int from = previous ? d.last : (pick + 1) % kSlots;
	if (previous)
	{
		d.cmd->CopyResource(s.light12.Get(), d.slots[from].light12.Get());
		d.cmd->CopyResource(s.dist12.Get(), d.slots[from].dist12.Get());
	}
	const D3D12_RESOURCE_BARRIER open[2] = {
		Transition(s.light12.Get(), before, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
		Transition(s.dist12.Get(), before, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
	d.cmd->ResourceBarrier(2, open);

	ID3D12DescriptorHeap* heaps[]{d.heap.Get()};
	d.cmd->SetDescriptorHeaps(1, heaps);
	d.cmd->SetComputeRootSignature(d.rootSig.Get());
	d.cmd->SetComputeRootConstantBufferView(0, s.upload->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(1, d.tlas->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(2, d.triangles->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(3, d.geomInfo->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(4, s.upload->GetGPUVirtualAddress() + kListOffset);
	d.cmd->SetComputeRootShaderResourceView(5, s.upload->GetGPUVirtualAddress() + kLampOffset);
	d.cmd->SetComputeRootDescriptorTable(6, d.Gpu(from * 4));
	d.cmd->SetComputeRootDescriptorTable(7, d.Gpu(pick * 4 + 2));
	d.cmd->Dispatch(count, 1, 1);
	s.torch = light.torch != nullptr;
	if (light.torch)
	{
		// reads nothing this trace writes, so the card may run both at once
		Torch torch = *light.torch;
		torch.power *= light.torchStrength;
		torch.keep = previous && d.slots[from].torch ? kKeepTorch : 0.f; // at once when it was off
		std::memcpy(s.mapped + kTorchOffset, &torch, sizeof(torch));
		d.cmd->SetComputeRootSignature(d.torchSig.Get());
		d.cmd->SetComputeRootConstantBufferView(0, s.upload->GetGPUVirtualAddress());
		d.cmd->SetComputeRootConstantBufferView(1, s.upload->GetGPUVirtualAddress() + kTorchOffset);
		d.cmd->SetComputeRootShaderResourceView(2, d.tlas->GetGPUVirtualAddress());
		d.cmd->SetComputeRootShaderResourceView(3, d.triangles->GetGPUVirtualAddress());
		d.cmd->SetComputeRootShaderResourceView(4, d.geomInfo->GetGPUVirtualAddress());
		d.cmd->SetComputeRootUnorderedAccessView(5, d.torchBuffer->GetGPUVirtualAddress());
		d.cmd->SetComputeRootDescriptorTable(6, d.Gpu(from * 4));
		d.cmd->SetComputeRootDescriptorTable(7, d.Gpu(kTorchDescriptors + (from * kSlots + pick) * 2));
		d.cmd->SetPipelineState(d.torchPoints.Get());
		d.cmd->Dispatch(1, 1, 1);
		const D3D12_RESOURCE_BARRIER written = UavBarrier(d.torchBuffer.Get());
		d.cmd->ResourceBarrier(1, &written);
		d.cmd->SetPipelineState(d.torchProbes.Get());
		d.cmd->Dispatch(kFirst[1], 1, 1);
	}
	s.fog = light.fog && d.fogMade && previous; // it reads the last result of the probes
	if (s.fog) d.TraceFog(camera, *light.fog, s, UINT(pick), UINT(from));
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
	d.cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, d.queryResults.Get(), q * sizeof(UINT64));
	const UINT64 done = d.Submit();
	if (!done)
	{
		Msg("! [RT] the trace command list is invalid");
		return false;
	}
	s.done = done;
	s.submitted = now;
	s.used = true;
	s.timed = false;
	std::memcpy(s.origin, d.origin, sizeof(s.origin));
	d.last = pick;
	return true;
}

bool ProbeTracer::Current(Result& out) const
{
	if (!m_impl || m_impl->current < 0) return false;
	const Impl::Slot& s = m_impl->slots[m_impl->current];
	out.slot = m_impl->current;
	out.light = s.light11.Get();
	out.distance = s.dist11.Get();
	out.torch = s.torch ? s.torch11.Get() : nullptr;
	for (int g = 0; g < kGrids; ++g)
		out.grid[g].set(float(s.origin[g][0]), float(s.origin[g][1]), float(s.origin[g][2]), kSpacing[g]);
	out.fog = s.fog ? s.fog11.Get() : nullptr;
	out.fogRoom = s.fog ? s.room11.Get() : nullptr;
	out.smoke = s.fog ? s.smoke11.Get() : nullptr;
	const FogConstants& f = s.fogView; // kept as the next trace reads it: right and up divided by the half size
	out.fogEye = {f.oldEye[0], f.oldEye[1], f.oldEye[2]};
	out.fogRight.set(f.oldRight[0], f.oldRight[1], f.oldRight[2], 0.f);
	out.fogUp.set(f.oldUp[0], f.oldUp[1], f.oldUp[2], 0.f);
	out.fogForward.set(f.oldForward[0], f.oldForward[1], f.oldForward[2], 0.f);
	return true;
}

bool ProbeTracer::Impl::CreateFog()
{
	if (!fogPso)
	{
		if (FAILED(dev->CreateRootSignature(0, g_fog_trace_cs, sizeof(g_fog_trace_cs), IID_PPV_ARGS(&fogSig)))) return false;
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		pd.pRootSignature = fogSig.Get();
		pd.CS = {g_fog_trace_cs, sizeof(g_fog_trace_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&fogPso)))) return false;
	}
	D3D12_HEAP_PROPERTIES hp{};
	hp.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Width = kFogW;
	desc.Height = kFogH;
	desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2D.MipLevels = 1;
	D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
	uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
	for (int h = 0; h < 2; ++h)
		for (int part = 0; part < 3; ++part)
		{
			ComPtr<ID3D12Resource>& t = part == 0 ? fogLight[h] : part == 1 ? fogClosed[h] : fogLamps[h];
			desc.Format = srv.Format = uav.Format = part == 0 ? DXGI_FORMAT_R16G16B16A16_FLOAT : part == 1 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R11G11B10_FLOAT;
			if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&t))))
				return false;
			dev->CreateShaderResourceView(t.Get(), &srv, Cpu(kFogDescriptors + h * 3 + part));
			for (int i = 0; i < kSlots; ++i)
				dev->CreateUnorderedAccessView(t.Get(), nullptr, &uav, Cpu(kFogDescriptors + 6 + (i * 2 + h) * kFogUavs + 1 + part));
		}
	uav.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	for (int i = 0; i < kSlots; ++i)
	{
		if (!Shared(slots[i].fog12, slots[i].fog11, uav.Format, kFogW, kFogH) || !Shared(slots[i].room12, slots[i].room11, uav.Format, kFogW, kFogH)) return false;
		if (fogSmoke && !Shared(slots[i].smoke12, slots[i].smoke11, DXGI_FORMAT_R11G11B10_FLOAT, kFogW, kFogH)) return false;
		for (int h = 0; h < 2; ++h)
		{
			const UINT first = kFogDescriptors + 6 + (i * 2 + h) * kFogUavs;
			dev->CreateUnorderedAccessView(slots[i].fog12.Get(), nullptr, &uav, Cpu(first));
			dev->CreateUnorderedAccessView(slots[i].room12.Get(), nullptr, &uav, Cpu(first + 4));
			D3D12_UNORDERED_ACCESS_VIEW_DESC smoke = uav;
			smoke.Format = DXGI_FORMAT_R11G11B10_FLOAT;
			dev->CreateUnorderedAccessView(slots[i].smoke12.Get(), nullptr, &smoke, Cpu(first + 5)); // none = a null view
		}
	}
	fogMade = true;
	fogLast = -1;
	Msg("* [RT] light beams on, %.1f MB", double(kFogW) * kFogH * ((fogSmoke ? 20 : 16) * kSlots + 13 * 2) / 1048576.0);
	return true;
}

void ProbeTracer::Impl::ReleaseFog()
{
	const bool idle = WaitIdle();
	if (!idle) Msg("! [RT] the GPU did not finish in time; the memory of the light beams is left to the driver");
	for (Slot& s : slots)
	{
		Drop(s.fog12, idle);
		Drop(s.fog11, idle);
		Drop(s.room12, idle);
		Drop(s.room11, idle);
		Drop(s.smoke12, idle);
		Drop(s.smoke11, idle);
		s.fog = false;
	}
	for (int h = 0; h < 2; ++h)
	{
		Drop(fogLight[h], idle);
		Drop(fogClosed[h], idle);
		Drop(fogLamps[h], idle);
	}
	fogMade = false;
	fogLast = -1;
	Msg("* [RT] light beams off");
}

void ProbeTracer::Impl::TraceFog(const Fvector& camera, const Fog& fog, Slot& s, UINT pick, UINT from)
{
	FogConstants c = fogView; // the last grid's view
	// A grid made without sun rays cannot lend its visibility to the first frame with haze.
	c.oldEye[3] = fogLast >= 0 && (fogSmoke || fog.density <= 0.f || fogView.eye[3] > 0.f) ? 1.f : 0.f;
	fogView.eye[3] = fog.density;
	const float tx = fog.tangent[0] * kFogMargin, ty = fog.tangent[1] * kFogMargin;
	const Fvector* axis[2]{&fog.right, &fog.up};
	const float size[2]{tx, ty};
	float* now[2]{c.right, c.up};
	float* next[2]{fogView.oldRight, fogView.oldUp};
	for (int a = 0; a < 2; ++a)
	{
		const Fvector& v = *axis[a];
		Set3(now[a], {v.x * size[a], v.y * size[a], v.z * size[a]});
		Set3(next[a], {v.x / size[a], v.y / size[a], v.z / size[a]});
	}
	Set3(c.eye, camera);
	Set3(fogView.oldEye, camera);
	Set3(c.forward, fog.forward);
	Set3(fogView.oldForward, fog.forward);
	c.eye[3] = fog.density;
	c.frame = fogFrame++;
	c.lamps = fog.lamps;
	c.smoke = fogSmoke;
	c.torch = Lamp{};
	if (fog.torch && fog.torchStrength > 0.f)
	{
		c.torch = AsLamp(*fog.torch);
		c.torch.color.x *= fog.torchStrength;
		c.torch.color.y *= fog.torchStrength;
		c.torch.color.z *= fog.torchStrength;
	}
	std::memcpy(s.mapped + kFogOffset, &c, sizeof(c));
	s.fogView = fogView;

	const int old = fogLast < 0 ? 0 : fogLast, fresh = 1 - old;
	fogLast = fresh;
	const auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	const D3D12_RESOURCE_BARRIER open[6] = {Transition(fogLight[fresh].Get(), read, write), Transition(fogClosed[fresh].Get(), read, write), Transition(fogLamps[fresh].Get(), read, write),
	                                        Transition(s.fog12.Get(), D3D12_RESOURCE_STATE_COMMON, write), Transition(s.room12.Get(), D3D12_RESOURCE_STATE_COMMON, write),
	                                        fogSmoke ? Transition(s.smoke12.Get(), D3D12_RESOURCE_STATE_COMMON, write) : D3D12_RESOURCE_BARRIER{}};
	const UINT q = kFogQueries + pick * 2;
	cmd->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	cmd->ResourceBarrier(fogSmoke ? 6 : 5, open);
	cmd->SetPipelineState(fogPso.Get());
	cmd->SetComputeRootSignature(fogSig.Get());
	cmd->SetComputeRootConstantBufferView(0, s.upload->GetGPUVirtualAddress());
	cmd->SetComputeRootConstantBufferView(1, s.upload->GetGPUVirtualAddress() + kFogOffset);
	cmd->SetComputeRootShaderResourceView(2, tlas->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(3, triangles->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(4, geomInfo->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(5, s.upload->GetGPUVirtualAddress() + kLampOffset);
	cmd->SetComputeRootDescriptorTable(6, Gpu(from * 4));
	cmd->SetComputeRootDescriptorTable(7, Gpu(kFogDescriptors + old * 3));
	cmd->SetComputeRootDescriptorTable(8, Gpu(kFogDescriptors + 6 + (pick * 2 + fresh) * kFogUavs));
	cmd->Dispatch((kFogColumns + 7) / 8, (kFogRows + 7) / 8, 1);
	const D3D12_RESOURCE_BARRIER close[3] = {Transition(fogLight[fresh].Get(), write, read), Transition(fogClosed[fresh].Get(), write, read), Transition(fogLamps[fresh].Get(), write, read)};
	cmd->ResourceBarrier(3, close);
	cmd->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
	cmd->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, queryResults.Get(), q * sizeof(UINT64));
}

namespace
{
u32 Half(float v)
{
	u32 bits;
	std::memcpy(&bits, &v, 4);
	const int e = int(bits >> 23 & 255) - 112;
	const u32 sign = bits >> 16 & 0x8000;
	if (e <= 0) return sign;
	if (e >= 31) return sign | 0x7BFF;
	return _min((sign | u32(e) << 10 | (bits >> 13 & 1023)) + (bits >> 12 & 1), sign | 0x7BFF);
}
} // namespace

bool ProbeTracer::AimTorch(const float* brightness, u32 size, Torch& torch)
{
	// each point gets the same share of the light: its texture's brightness times the solid angle of a texel
	std::vector<float> row(size), column(size_t(size) * size);
	float total = 0.f, weighted = 0.f;
	for (u32 y = 0; y < size; ++y)
	{
		float sum = 0.f;
		for (u32 x = 0; x < size; ++x)
		{
			const float u = (float(x) + 0.5f) / float(size) * 2.f - 1.f, v = 1.f - (float(y) + 0.5f) / float(size) * 2.f;
			const float r = 1.f + torch.tangent * torch.tangent * (u * u + v * v);
			const float b = _max(brightness[size_t(y) * size + x], 0.f);
			const float light = b * 4.f * torch.tangent * torch.tangent / (float(size) * float(size) * r * std::sqrt(r));
			sum += light;
			weighted += light * b;
			column[size_t(y) * size + x] = sum;
		}
		row[y] = total += sum;
	}
	if (!(total > 0.f) || total > 100.f) return false;
	torch.power = total / (float(kTorchPoints) * PI);
	torch.patch = total * total / weighted / (float(kTorchPoints) * PI);
	struct Aim
	{
		float u, v;
	};
	std::vector<Aim> aims(kTorchPoints);
	for (u32 i = 0; i < kTorchPoints; ++i)
	{
		const float a = (float(i) + 0.5f) / float(kTorchPoints) * total;
		const u32 y = _min(u32(std::lower_bound(row.begin(), row.end(), a) - row.begin()), size - 1);
		const float above = y ? row[y - 1] : 0.f, inRow = (a - above) / _max(row[y] - above, 1e-12f);
		const float golden = (float(i) + 0.5f) * 0.6180339887f, b = (golden - std::floor(golden)) * column[size_t(y) * size + size - 1];
		const auto begin = column.begin() + size_t(y) * size;
		const u32 x = _min(u32(std::lower_bound(begin, begin + size, b) - begin), size - 1);
		const float left = x ? begin[x - 1] : 0.f, inTexel = (b - left) / _max(begin[x] - left, 1e-12f);
		aims[i].u = (float(x) + _min(inTexel, 1.f)) / float(size) * 2.f - 1.f;
		aims[i].v = 1.f - (float(y) + _min(inRow, 1.f)) / float(size) * 2.f;
	}
	// neighbours next to each other in the list, because they share a shadow ray: four rows of sixteen, each from left to right
	std::sort(aims.begin(), aims.end(), [](const Aim& a, const Aim& b) { return a.v > b.v; });
	for (u32 i = 0; i < kTorchPoints; i += 16)
		std::sort(aims.begin() + i, aims.begin() + i + 16, [](const Aim& a, const Aim& b) { return a.u < b.u; });
	for (u32 i = 0; i < kTorchPoints; ++i)
	{
		torch.aim[i][0] = aims[i].u;
		torch.aim[i][1] = aims[i].v;
	}
	return true;
}

void ProbeTracer::Detail(const float* a, const float* b, const float* c, const float uv[6], u32 out[4])
{
	const float u0 = std::floor(uv[0]), v0 = std::floor(uv[1]); // whole repeats change nothing but the precision
	for (int i = 0; i < 3; ++i) out[i] = Half(uv[i * 2] - u0) | Half(uv[i * 2 + 1] - v0) << 16;
	const float p[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, q[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	const float x = p[1] * q[2] - p[2] * q[1], y = p[2] * q[0] - p[0] * q[2], z = p[0] * q[1] - p[1] * q[0];
	const float area = std::sqrt(x * x + y * y + z * z);
	const float uvArea = std::fabs((uv[2] - uv[0]) * (uv[5] - uv[1]) - (uv[3] - uv[1]) * (uv[4] - uv[0]));
	const float perMetre = area > 1e-9f ? std::sqrt(uvArea / area) : 0.f;
	std::memcpy(&out[3], &perMetre, 4);
}

u32 ProbeTracer::PackUv(float u, float v) { return Half(u) | Half(v) << 16; }

bool ProbeTracer::SetDetail(const std::vector<u32>& details, const std::vector<u32>& meshTextures)
{
	if (!m_impl || !m_impl->tlas || details.empty() || meshTextures.empty()) return false;
	Impl& d = *m_impl;
	ReleaseReflections();
	const auto fail = [](const char* what) {
		Msg("! [RT] reflections: %s failed", what);
		return false;
	};
	if (!d.CreateBodies()) return fail("memory or shader for moving things");
	d.pictures.assign(kMaxPictures, {});
	d.pictureOf.assign(kMaxPictures, kNotLoaded);
	d.freeDescriptors.clear();
	for (u32 i = kMaxPictures; i--;) d.freeDescriptors.push_back(i);

	ComPtr<ID3D12CommandAllocator> alloc;
	if (FAILED(d.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&alloc))) || FAILED(d.cmd->Reset(alloc.Get(), nullptr)))
		return fail("command list");
	std::vector<ComPtr<ID3D12Resource>> uploads;
	d.details = d.GpuBuffer(details.data(), details.size() * sizeof(u32), uploads);
	d.meshTextures = d.GpuBuffer(meshTextures.data(), meshTextures.size() * sizeof(u32), uploads);
	if (!d.details || !d.meshTextures)
	{
		d.cmd->Close();
		return fail("detail memory");
	}
	const UINT64 done = d.Submit();
	if (!done || !d.WaitCpu(done, 10000))
	{
		for (ComPtr<ID3D12Resource>& u : uploads) Drop(u, false); // still in use: leave them to the driver
		Drop(alloc, false);
		return fail("upload");
	}
	Msg("* [RT] reflections: %.1f MB texture coordinates in video memory", double((details.size() + meshTextures.size()) * sizeof(u32)) / 1048576.0);
	return true;
}

void ProbeTracer::SetPicture(u32 index, Picture&& picture)
{
	if (!m_impl || index >= m_impl->pictures.size() || !picture.mips) return;
	Impl* d = m_impl;
	const u32 serial = d->pictures[index].serial;
	d->worker.Add([d, index, serial, p = std::move(picture)] { d->MakePicture(index, serial, p); });
}

void ProbeTracer::ClearPicture(u32 index)
{
	if (!m_impl || index >= m_impl->pictures.size()) return;
	Impl& d = *m_impl;
	Impl::PictureSlot& s = d.pictures[index];
	if (s.texture) d.Throw(s.texture.Get(), s.descriptor);
	const u32 serial = s.serial + 1;
	s = {};
	s.serial = serial;
	d.pictureOf[index] = kNotLoaded;
}

// The slow half of a texture's way to video memory, on the worker.
void ProbeTracer::Impl::MakePicture(u32 index, u32 serial, const Picture& p)
{
	D3D12_RESOURCE_DESC t{};
	t.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	t.Width = p.width;
	t.Height = p.height;
	t.DepthOrArraySize = 1;
	t.MipLevels = UINT16(p.mips);
	t.Format = DXGI_FORMAT(p.format);
	t.SampleDesc.Count = 1;
	D3D12_HEAP_PROPERTIES hp{};
	hp.Type = D3D12_HEAP_TYPE_DEFAULT;
	hp.CreationNodeMask = hp.VisibleNodeMask = 1;
	ReadyPicture r;
	r.index = index;
	r.serial = serial;
	r.foot.resize(p.mips);
	std::vector<UINT> rows(p.mips);
	std::vector<UINT64> rowBytes(p.mips);
	UINT64 bytes = 0, need = 0;
	dev->GetCopyableFootprints(&t, 0, p.mips, 0, r.foot.data(), rows.data(), rowBytes.data(), &bytes);
	for (u32 m = 0; m < p.mips; ++m) need += rowBytes[m] * rows[m];
	if (bytes == UINT64_MAX || need > p.data.size()) return; // it keeps its flat colour
	r.upload = MakeBuffer(dev.Get(), bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
	void* mapped = nullptr;
	const D3D12_RANGE none{0, 0};
	if (!r.upload || FAILED(r.upload->Map(0, &none, &mapped))) return;
	if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &t, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&r.texture)))) return;
	const u8* from = p.data.data();
	for (u32 m = 0; m < p.mips; ++m)
		for (UINT y = 0; y < rows[m]; ++y, from += size_t(rowBytes[m]))
			std::memcpy(static_cast<u8*>(mapped) + r.foot[m].Offset + UINT64(y) * r.foot[m].Footprint.RowPitch, from, size_t(rowBytes[m]));
	std::lock_guard<std::mutex> lock(readyLock);
	readyPictures.push_back(std::move(r));
}

// Into the open list. A new version of a texture gets a new descriptor: traces under way still read the old one.
void ProbeTracer::Impl::UploadPictures()
{
	for (u32 count = 0; count < 8 && !freeDescriptors.empty(); ++count) // the rest next time
	{
		ReadyPicture r;
		{
			std::lock_guard<std::mutex> lock(readyLock);
			if (readyPictures.empty()) return;
			r = std::move(readyPictures.front());
			readyPictures.pop_front();
		}
		PictureSlot& s = pictures[r.index];
		if (s.serial != r.serial) // cleared meanwhile
		{
			Bin(std::move(r.texture));
			Bin(std::move(r.upload));
			continue;
		}
		for (u32 m = 0; m < r.foot.size(); ++m)
		{
			D3D12_TEXTURE_COPY_LOCATION to{}, src{};
			to.pResource = r.texture.Get();
			to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			to.SubresourceIndex = m;
			src.pResource = r.upload.Get();
			src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			src.PlacedFootprint = r.foot[m];
			cmd->CopyTextureRegion(&to, 0, 0, 0, &src, nullptr);
		}
		const D3D12_RESOURCE_BARRIER ready = Transition(r.texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		cmd->ResourceBarrier(1, &ready);
		if (s.texture) Throw(s.texture.Get(), s.descriptor); // this list no longer reads it
		s.texture = r.texture;
		s.descriptor = freeDescriptors.back();
		freeDescriptors.pop_back();
		// Pack max(width, height) in the high 16 bits so HLSL avoids a divergent bindless GetDimensions() waterfall.
		const u32 maxDim = _max(r.foot[0].Footprint.Width, r.foot[0].Footprint.Height);
		pictureOf[r.index] = (maxDim << 16) | (s.descriptor & 0xFFFFu);
		dev->CreateShaderResourceView(s.texture.Get(), nullptr, Cpu(kPictureDescriptors + s.descriptor));
		++doneValue; // the upload is read by the list that is being written
		Throw(r.upload.Get());
		--doneValue;
	}
}

// Bodies whose memory the worker has made since the last trace.
void ProbeTracer::Impl::TakeBodies()
{
	std::vector<ReadyBody> ready;
	{
		std::lock_guard<std::mutex> lock(readyLock);
		ready.swap(readyBodies);
	}
	for (ReadyBody& r : ready)
	{
		BodySlot& b = bodies[r.slot];
		if (b.serial != r.serial) // freed meanwhile
		{
			Bin(std::move(r.posed));
			Bin(std::move(r.blas));
			continue;
		}
		b.asked = false;
		const UINT64 posedBytes = UINT64(models[b.model].vertexCount) * 12;
		if (!r.posed || !r.blas)
		{
			bodyBytes -= posedBytes + models[b.model].blasBytes;
			b.model = -1;
			continue;
		}
		b.posed = std::move(r.posed);
		b.blas = std::move(r.blas);
		RawView(b.posed.Get(), posedBytes, kPosedDescriptors + r.slot);
	}
}

bool ProbeTracer::Impl::CreateBodies()
{
	const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	const auto common = D3D12_RESOURCE_STATE_COMMON;
	if (!skinPso)
	{
		if (FAILED(dev->CreateRootSignature(0, g_skin_cs, sizeof(g_skin_cs), IID_PPV_ARGS(&skinSig)))) return false;
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		pd.pRootSignature = skinSig.Get();
		pd.CS = {g_skin_cs, sizeof(g_skin_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&skinPso)))) return false;
	}
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS top{};
	top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
	top.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
	top.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	top.NumDescs = kMaxBodies;
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO size{};
	dev->GetRaytracingAccelerationStructurePrebuildInfo(&top, &size);
	bodyTop = MakeBuffer(dev.Get(), size.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, uav, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
	bodyTopScratch = MakeBuffer(dev.Get(), size.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, uav, common);
	bodyScratch = MakeBuffer(dev.Get(), kBodyScratch, D3D12_HEAP_TYPE_DEFAULT, uav, common);
	litCount = MakeBuffer(dev.Get(), 16, D3D12_HEAP_TYPE_DEFAULT, uav, common);
	litRead = MakeBuffer(dev.Get(), kReflectSlots * 4 * sizeof(u32), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
	void* mapped = nullptr;
	if (!bodyTop || !bodyTopScratch || !bodyScratch || !litCount || !litRead || FAILED(litRead->Map(0, nullptr, &mapped))) return false;
	lit = static_cast<const u32*>(mapped);
	lastLit = 0;
	return true;
}

struct ProbeTracer::Prepared
{
	Impl::ModelSlot slot;
};

std::shared_ptr<ProbeTracer::Prepared> ProbeTracer::PrepareModel(const BodyModel& from) const
{
	if (!m_impl || from.meshes.empty() || from.vertices.empty() || from.indices.empty()) return nullptr;
	const Impl& d = *m_impl;
	auto out = std::make_shared<Prepared>();
	Impl::ModelSlot& m = out->slot;
	const u32 vertexOffset = u32(from.meshes.size() * 16), indexOffset = vertexOffset + u32(from.vertices.size() * sizeof(BodyVertex));
	m.bytes = (UINT64(indexOffset) + from.indices.size() * 2 + 4 + 3) & ~UINT64(3); // 4 more: the shader reads whole pairs of words
	m.vertexOffset = vertexOffset;
	m.vertexCount = u32(from.vertices.size());
	m.triangles = u32(from.indices.size() / 3);
	m.meshes = from.meshes;
	m.data = MakeBuffer(d.dev.Get(), m.bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
	m.upload = MakeBuffer(d.dev.Get(), m.bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
	void* mapped = nullptr;
	const D3D12_RANGE none{0, 0};
	if (!m.data || !m.upload || FAILED(m.upload->Map(0, &none, &mapped))) return nullptr;
	u8* to = static_cast<u8*>(mapped);
	for (size_t i = 0; i < from.meshes.size(); ++i)
	{
		const BodyMesh& b = from.meshes[i];
		const u32 entry[4] = {indexOffset + b.firstIndex * 2, vertexOffset + b.firstVertex * u32(sizeof(BodyVertex)), b.firstVertex * 12, b.texture};
		std::memcpy(to + i * 16, entry, sizeof(entry));
		D3D12_RAYTRACING_GEOMETRY_DESC g{};
		g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
		g.Flags = b.cutout ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
		g.Triangles.VertexBuffer.StartAddress = UINT64(b.firstVertex) * 12;
		g.Triangles.VertexBuffer.StrideInBytes = 12;
		g.Triangles.VertexCount = b.vertexCount;
		g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
		g.Triangles.IndexBuffer = m.data->GetGPUVirtualAddress() + entry[0];
		g.Triangles.IndexCount = b.indexCount;
		g.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
		m.geoms.push_back(g);
	}
	std::memcpy(to + vertexOffset, from.vertices.data(), from.vertices.size() * sizeof(BodyVertex));
	std::memcpy(to + indexOffset, from.indices.data(), from.indices.size() * 2);
	std::memset(to + indexOffset + from.indices.size() * 2, 0, size_t(m.bytes - indexOffset - from.indices.size() * 2));

	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
	in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
	in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
	in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	in.NumDescs = UINT(m.geoms.size());
	in.pGeometryDescs = m.geoms.data();
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO size{};
	d.dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &size);
	m.blasBytes = Align(size.ResultDataMaxSizeInBytes);
	m.scratchBytes = Align(size.ScratchDataSizeInBytes);
	m.refitBytes = Align(size.UpdateScratchDataSizeInBytes);
	if (!m.blasBytes || _max(m.scratchBytes, m.refitBytes) > kBodyScratch) return nullptr;
	return out;
}

int ProbeTracer::AddModel(const std::shared_ptr<Prepared>& model)
{
	if (!m_impl || !m_impl->bodyTop || !model) return -1;
	Impl& d = *m_impl;
	Impl::ModelSlot& m = model->slot;
	int pick = -1;
	for (int i = 0; i < int(kMaxModels) && pick < 0; ++i)
		if (!d.models[i].used && d.models[i].freeAt <= d.done12->GetCompletedValue()) pick = i;
	if (pick < 0 || !m.data || d.bodyBytes + m.bytes > kBodyBytes) return -1;
	m.used = true;
	d.bodyBytes += m.bytes;
	d.RawView(m.data.Get(), m.bytes, kModelDescriptors + pick);
	d.models[pick] = std::move(m);
	return pick;
}

void ProbeTracer::RemoveModel(int model)
{
	if (!m_impl || model < 0 || model >= int(kMaxModels) || !m_impl->models[model].used) return;
	Impl& d = *m_impl;
	for (u32 i = 0; i < kMaxBodies; ++i)
		if (d.bodies[i].model == model) FreeBody(i);
	Impl::ModelSlot& m = d.models[model];
	d.bodyBytes -= m.bytes;
	d.Throw(m.data.Get());
	m = {};
	m.freeAt = d.doneValue;
}

void ProbeTracer::FreeBody(u32 slot)
{
	if (!m_impl || slot >= kMaxBodies) return;
	Impl& d = *m_impl;
	Impl::BodySlot& b = d.bodies[slot];
	if (b.posed || b.asked)
	{
		const Impl::ModelSlot& m = d.models[b.model];
		d.bodyBytes -= m.blasBytes + UINT64(m.vertexCount) * 12;
		if (b.posed)
		{
			d.Throw(b.posed.Get());
			d.Throw(b.blas.Get());
		}
		const u32 serial = b.serial + 1;
		b = {};
		b.serial = serial;
		b.freeAt = d.doneValue;
	}
}

bool ProbeTracer::SeesReflections() const { return m_impl && !m_impl->resting; }

void ProbeTracer::MoveTrees(const Wind& wind, const Fvector& eye)
{
	if (!m_impl) return;
	Impl& d = *m_impl;
	d.DropTrees();
	if (d.swaying.empty() || (!wind.on && !d.swayed)) return;
	const UINT64 completed = d.done12->GetCompletedValue();
	int pick = -1;
	for (int i = 0; i < kTreeFrames; ++i)
	{
		Impl::TreeFrame& f = d.treeFrames[i];
		if (f.done > completed) continue;
		if (!f.timed)
		{
			f.timed = true;
			const double ms = double(d.ticks[kTreeQueries + i * 2 + 1] - d.ticks[kTreeQueries + i * 2]) * d.msPerTick;
			d.treeMs += ms;
			d.treeMax = _max(d.treeMax, ms);
			++d.treeMoves;
		}
		pick = i;
	}
	if (pick < 0) return; // the graphics card is far behind: they stay where they are for a frame
	d.treePick = pick;
	d.treeSways = wind.on;
	d.treeWorker.Add([&d, pick, wind, eye] {
		d.swayKept.clear();
		d.swayKeptVertex = d.swayVertex;
		d.swayKeptBlas = d.swayBlas;
		CTimer timer;
		timer.Start();
		Impl::TreeFrame& f = d.treeFrames[pick];
		ID3D12GraphicsCommandList4* cmd = d.treeCmd.Get();
		const UINT q = kTreeQueries + UINT(pick) * 2;
		d.treeBroken = FAILED(f.alloc->Reset()) || FAILED(cmd->Reset(f.alloc.Get(), nullptr));
		if (d.treeBroken) return;
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
		d.SwayTrees(cmd, f.mapped, f.upload->GetGPUVirtualAddress(), wind, eye);
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
		cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, d.queryResults.Get(), q * sizeof(UINT64));
		d.treeBroken = FAILED(cmd->Close());
		d.treeCpu += timer.GetElapsed_ms_f();
		++d.treeLists;
	});
}

// A list nobody sent counts the doors of an older frame.
void ProbeTracer::Impl::DropTrees()
{
	if (treePick < 0) return;
	treeWorker.Finish();
	treePick = -1;
	// Only places appended by the unsent list are missing on the card.
	if (!swayKept.empty()) swayPlaces.swap(swayKept);
	for (auto i = swayPlaces.begin(); i != swayPlaces.end(); )
		if (i->second.vertex >= swayKeptVertex) i = swayPlaces.erase(i);
		else ++i;
	swayVertex = swayKeptVertex;
	swayBlas = swayKeptBlas;
}

// Before a list whose rays want this frame's trees.
void ProbeTracer::Impl::SendTrees()
{
	if (treePick < 0) return;
	CTimer timer;
	timer.Start();
	treeWorker.Finish();
	treeWait = _max(treeWait, timer.GetElapsed_ms_f());
	TreeFrame& f = treeFrames[treePick];
	treePick = -1;
	if (treeBroken)
	{
		Msg("! [RT] trees in the wind: the command list is invalid, they stand still from here on");
		swaying.clear();
		return;
	}
	if (reflectClosed) SignalDrawn(); // that list was counted first, so it goes first
	ID3D12CommandList* lists[]{treeCmd.Get()};
	queue->ExecuteCommandLists(1, lists);
	f.done = ++doneValue;
	f.timed = false;
	queue->Signal(done12.Get(), f.done);
	swayed = treeSways;
}

void ProbeTracer::LeanOf(float low, float high, float lean[2])
{
	const auto bend = [](float h) { return h * h * _min(_max(1.f - h * 0.005f, 0.f), 1.f); };
	low = _max(low, 0.f);
	high = _max(high, low + 0.01f);
	if (low < 1.f) // it stands on the ground and has to stay there
	{
		lean[0] = 0.f;
		lean[1] = 0.828f * bend(high) / high;
		return;
	}
	lean[1] = (bend(high) - bend(low)) / (high - low);
	const float middle = (low + high) * 0.5f; // the line through both ends is above the bend, most in the middle: go half way down
	lean[0] = (bend(low) - lean[1] * low + bend(middle) - lean[1] * middle) * 0.5f;
}

// What the trees need to move: all of it stays in video memory, and nothing if the scene has none that sway.
bool ProbeTracer::Impl::PrepareSway(const Scene& scene, const std::vector<D3D12_RAYTRACING_INSTANCE_DESC>& placed, std::vector<ComPtr<ID3D12Resource>>& uploads)
{
	swaying.clear();
	swayModels.clear();
	ForgetPlaces();
	swayed = false;
	if (scene.waves.size() != 256 * 256 || scene.loose.size() * 3 != scene.positions.size()) return true;
	const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	const auto common = D3D12_RESOURCE_STATE_COMMON;
	struct Lean { UINT instance; float lean[2]; };
	std::vector<Lean> leans;
	std::vector<int> modelOf(scene.models.size(), -1);
	std::vector<float> vertices; // xyz, loose
	std::vector<u16> indices;
	for (size_t i = 0; i < scene.instances.size(); ++i)
	{
		const Instance& from = scene.instances[i];
		if (from.sway == Sway::None) continue;
		SwayInstance s{u32(i), -1, from.sway == Sway::Branches, {from.lean[0], from.lean[1]}};
		std::memcpy(s.transform, from.transform, sizeof(s.transform));
		leans.push_back({s.instance, {s.lean[0], s.lean[1]}});
		if (from.rays & (kMirrorRays | kSunRays))
		{
			int& known = modelOf[from.model];
			if (known < 0)
			{
				known = int(swayModels.size());
				SwayModel m;
				const Model& model = scene.models[from.model];
				u32 first = u32(-1), end = 0;
				for (u32 k = model.firstMesh; k < model.firstMesh + model.meshCount; ++k)
				{
					first = _min(first, scene.meshes[k].firstVertex);
					end = _max(end, scene.meshes[k].firstVertex + scene.meshes[k].vertexCount);
				}
				m.first = u32(vertices.size() / 4);
				m.count = end - first;
				for (u32 v = first; v < end; ++v)
				{
					vertices.insert(vertices.end(), &scene.positions[size_t(v) * 3], &scene.positions[size_t(v) * 3] + 3);
					vertices.push_back(scene.loose[v]);
				}
				for (u32 k = model.firstMesh; k < model.firstMesh + model.meshCount; ++k)
				{
					const Mesh& mesh = scene.meshes[k];
					D3D12_RAYTRACING_GEOMETRY_DESC g{};
					g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
					g.Flags = mesh.cutout ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
					g.Triangles.VertexBuffer.StartAddress = UINT64(mesh.firstVertex - first) * 12;
					g.Triangles.VertexBuffer.StrideInBytes = 12;
					g.Triangles.VertexCount = mesh.vertexCount;
					g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
					g.Triangles.IndexBuffer = UINT64(indices.size()) * 2; // from the start of treeIndices for now
					g.Triangles.IndexCount = mesh.indexCount;
					g.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
					m.geoms.push_back(g);
					m.triangles += mesh.indexCount / 3;
					indices.insert(indices.end(), scene.indices.begin() + mesh.firstIndex, scene.indices.begin() + mesh.firstIndex + mesh.indexCount);
				}
				swayModels.push_back(std::move(m));
			}
			s.model = known;
		}
		swaying.push_back(s);
	}
	if (swaying.empty()) return true;
	if (!swayPso)
	{
		if (FAILED(dev->CreateRootSignature(0, g_tree_wind_cs, sizeof(g_tree_wind_cs), IID_PPV_ARGS(&swaySig)))) return false;
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		pd.pRootSignature = swaySig.Get();
		pd.CS = {g_tree_wind_cs, sizeof(g_tree_wind_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&swayPso)))) return false;
	}
	for (TreeFrame& f : treeFrames)
	{
		void* mapped = nullptr;
		const D3D12_RANGE none{0, 0};
		f.upload = MakeBuffer(dev.Get(), kSwayUpload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!f.upload || FAILED(f.upload->Map(0, &none, &mapped)) || FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&f.alloc)))) return false;
		f.mapped = static_cast<u8*>(mapped);
	}
	if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, treeFrames[0].alloc.Get(), nullptr, IID_PPV_ARGS(&treeCmd)))) return false;
	treeCmd->Close();
	swayRest = GpuBuffer(placed.data(), scene.instances.size() * sizeof(placed[0]), uploads);
	swayLeans = GpuBuffer(leans.data(), leans.size() * sizeof(leans[0]), uploads);
	waves = GpuBuffer(scene.waves.data(), scene.waves.size() * sizeof(u32), uploads);
	treeBlas = MakeBuffer(dev.Get(), kSwayBlas, D3D12_HEAP_TYPE_DEFAULT, uav, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
	treeScratch = MakeBuffer(dev.Get(), kSwayScratch, D3D12_HEAP_TYPE_DEFAULT, uav, common);
	treePosed = MakeBuffer(dev.Get(), UINT64(kSwayVertices) * 12, D3D12_HEAP_TYPE_DEFAULT, uav, common);
	if (!swayRest || !swayLeans || !waves || !treeBlas || !treeScratch || !treePosed) return false;
	if (!swayModels.empty())
	{
		treeVertices = GpuBuffer(vertices.data(), vertices.size() * sizeof(float), uploads);
		treeIndices = GpuBuffer(indices.data(), indices.size() * sizeof(u16), uploads);
		if (!treeVertices || !treeIndices) return false;
	}
	for (SwayModel& m : swayModels)
	{
		for (D3D12_RAYTRACING_GEOMETRY_DESC& g : m.geoms) g.Triangles.IndexBuffer += treeIndices->GetGPUVirtualAddress();
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = SwayInputs(m.geoms);
		D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO size{};
		dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &size);
		m.blasBytes = Align(size.ResultDataMaxSizeInBytes);
		m.scratchBytes = Align(size.ScratchDataSizeInBytes);
		m.refitBytes = Align(size.UpdateScratchDataSizeInBytes);
	}
	const double mb = double(vertices.size() * 4 + indices.size() * 2 + scene.waves.size() * 4 + scene.instances.size() * 64 + leans.size() * 12 + kSwayBlas + kSwayScratch + UINT64(kSwayVertices) * 12) / 1048576.0;
	Msg("* [RT] %u trees sway in the wind, %u shapes; %.1f MB", u32(swaying.size()), u32(swayModels.size()), mb);
	return true;
}

// Writes the list that moves the trees in the top level to where this frame's wind has them. Runs on treeWorker.
// mapped, upload: kSwayUpload bytes. The shapes, their structures and the instances are written again from the start every
// time, or moved in place, so there is only one of each: this queue's later lists are the only readers.
void ProbeTracer::Impl::SwayTrees(ID3D12GraphicsCommandList4* cmd, u8* mapped, D3D12_GPU_VIRTUAL_ADDRESS upload, const Wind& wind, const Fvector& eye)
{
	swayTriangles = 0;
	const auto unordered = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	TreeWind w{};
	std::vector<const SwayModel*> bent;
	std::vector<bool> fresh; // no structure there yet
	swayBuild.clear();
	if (wind.on)
	{
		std::memcpy(w.direction, wind.direction, sizeof(w.direction));
		std::memcpy(w.anim, wind.anim, sizeof(w.anim));
		w.speed = wind.speed;
		w.sqrtSpeed = wind.sqrtSpeed;
		w.branchSpeed = wind.branchSpeed;
		w.trunkSpeed = wind.trunkSpeed;
		w.bend = wind.bend;
		swayNear.clear();
		for (u32 i = 0; i < u32(swaying.size()); ++i)
		{
			const SwayInstance& s = swaying[i];
			if (s.model < 0) continue;
			const float x = s.transform[0][3] - eye.x, z = s.transform[2][3] - eye.z, square = x * x + z * z;
			if (square < kSwayReach * kSwayReach) swayNear.push_back({square, i});
		}
		std::sort(swayNear.begin(), swayNear.end());
		swayReach = kSwayReach;
		UINT64 blas = 0;
		u32 vertex = 0;
		for (const auto& n : swayNear)
		{
			const SwayInstance& s = swaying[n.second];
			const SwayModel& m = swayModels[s.model];
			if (bent.size() >= kSwayTrees || (swayTriangles && swayTriangles + m.triangles > kSwayTriangles) || vertex + m.count > kSwayVertices || blas + m.blasBytes > kSwayBlas || m.scratchBytes > kSwayScratch)
			{
				swayReach = std::sqrt(n.first); // the farther ones only lean
				break;
			}
			SwayTree t{};
			std::memcpy(t.row, s.transform, sizeof(t.row));
			const auto& r = s.transform;
			const auto minor = [&](int a, int b, int c, int e) { return r[a][c] * r[b][e] - r[a][e] * r[b][c]; };
			const float det = r[0][0] * minor(1, 2, 1, 2) - r[0][1] * minor(1, 2, 0, 2) + r[0][2] * minor(1, 2, 0, 1);
			const float over = std::fabs(det) > 1e-12f ? 1.f / det : 0.f;
			const float back[3][3] = {{minor(1, 2, 1, 2), -minor(0, 2, 1, 2), minor(0, 1, 1, 2)},
				{-minor(1, 2, 0, 2), minor(0, 2, 0, 2), -minor(0, 1, 0, 2)}, {minor(1, 2, 0, 1), -minor(0, 2, 0, 1), minor(0, 1, 0, 1)}};
			for (int i = 0; i < 3; ++i)
				for (int j = 0; j < 3; ++j) t.back[i][j] = back[i][j] * over;
			t.first = m.first;
			t.instance = s.instance;
			t.branches = s.branches;
			t.lean[0] = s.lean[0];
			t.lean[1] = s.lean[1];
			swayBuild.push_back(t);
			bent.push_back(&m);
			blas += m.blasBytes;
			vertex += m.count;
			swayTriangles += m.triangles;
		}
		for (int again = 0; again < 2; ++again)
		{
			bool full = false;
			fresh.assign(bent.size(), false);
			for (size_t i = 0; i < bent.size() && !full; ++i)
			{
				auto at = swayPlaces.find(swayNear[i].second);
				if (at == swayPlaces.end())
				{
					full = swayVertex + bent[i]->count > kSwayVertices || swayBlas + bent[i]->blasBytes > kSwayBlas;
					if (full) break;
					at = swayPlaces.emplace(swayNear[i].second, SwayPlace{swayVertex, swayBlas}).first;
					swayVertex += bent[i]->count;
					swayBlas += bent[i]->blasBytes;
					fresh[i] = true;
				}
				swayBuild[i].to = at->second.vertex;
				swayBuild[i].structure = treeBlas->GetGPUVirtualAddress() + at->second.blas;
			}
			if (!full) break;
			if (!again) swayPlaces.swap(swayKept);
			ForgetPlaces(); // the trees of this frame alone fit, see above
		}
		for (size_t i = 0; i < bent.size(); ++i)
			swayBuild[i].share = _min(_max((swayReach - std::sqrt(swayNear[i].first)) / (0.25f * swayReach + 0.01f), 0.f), 1.f);
		std::memcpy(mapped + 256, swayBuild.data(), swayBuild.size() * sizeof(SwayTree));
	}
	std::memcpy(mapped, &w, sizeof(w));
	swayBent = u32(bent.size());

	const D3D12_RESOURCE_BARRIER before = UavBarrier(nullptr); // lists before this one may still read all of it
	cmd->ResourceBarrier(1, &before);
	cmd->SetComputeRootSignature(swaySig.Get());
	cmd->SetPipelineState(swayPso.Get());
	cmd->SetComputeRootConstantBufferView(1, upload);
	cmd->SetComputeRootShaderResourceView(2, swayRest->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(3, swayLeans->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(4, (treeVertices ? treeVertices : swayRest)->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(5, upload + 256);
	cmd->SetComputeRootShaderResourceView(6, waves->GetGPUVirtualAddress());
	cmd->SetComputeRootUnorderedAccessView(7, instances->GetGPUVirtualAddress());
	cmd->SetComputeRootUnorderedAccessView(8, treePosed->GetGPUVirtualAddress());
	const auto run = [&](UINT pass, UINT count, UINT index) {
		const UINT constants[3] = {pass, count, index};
		cmd->SetComputeRoot32BitConstants(0, 3, constants, 0);
		cmd->Dispatch((count + 63) / 64, 1, 1);
	};
	run(0, UINT(swaying.size()), 0);
	for (UINT i = 0; i < swayBent; ++i) run(1, bent[i]->count, i);
	if (swayBent)
	{
		const D3D12_RESOURCE_BARRIER leaned = UavBarrier(instances.Get());
		cmd->ResourceBarrier(1, &leaned);
		run(2, swayBent, 0);
		const D3D12_RESOURCE_BARRIER posed = Transition(treePosed.Get(), unordered, read);
		cmd->ResourceBarrier(1, &posed);
		UINT64 scratch = 0;
		std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms;
		for (UINT i = 0; i < swayBent; ++i)
		{
			const SwayModel& m = *bent[i];
			geoms = m.geoms;
			for (D3D12_RAYTRACING_GEOMETRY_DESC& g : geoms) g.Triangles.VertexBuffer.StartAddress += treePosed->GetGPUVirtualAddress() + UINT64(swayBuild[i].to) * 12;
			const UINT64 need = fresh[i] ? m.scratchBytes : m.refitBytes;
			if (scratch + need > kSwayScratch)
			{
				const D3D12_RESOURCE_BARRIER again = UavBarrier(treeScratch.Get());
				cmd->ResourceBarrier(1, &again);
				scratch = 0;
			}
			D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
			desc.Inputs = SwayInputs(geoms);
			desc.DestAccelerationStructureData = swayBuild[i].structure;
			if (!fresh[i])
			{
				desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
				desc.SourceAccelerationStructureData = swayBuild[i].structure;
			}
			desc.ScratchAccelerationStructureData = treeScratch->GetGPUVirtualAddress() + scratch;
			cmd->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
			scratch += need;
		}
	}
	const D3D12_RESOURCE_BARRIER ready[2] = {Transition(instances.Get(), unordered, read), UavBarrier(nullptr)};
	cmd->ResourceBarrier(2, ready);
	BuildTop(cmd, true);
	const D3D12_RESOURCE_BARRIER built = UavBarrier(nullptr);
	cmd->ResourceBarrier(1, &built);
}

// Poses and builds the bodies whose pose changed, the longest waiting first, and the top level over all of them.
// Returns how many are in it.
// mapped, upload: room for the instances, then the bones (kBodyInstanceOffset, kBonesOffset).
u32 ProbeTracer::Impl::BuildBodies(ID3D12GraphicsCommandList4* cmd, u8* mapped, D3D12_GPU_VIRTUAL_ADDRESS upload, const Body* list, u32 count)
{
	++buildFrame;
	bodyCount = bodyTriangles = 0;
	TakeBodies();
	const auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	std::vector<D3D12_RESOURCE_BARRIER> barriers;
	for (ModelSlot& m : models)
		if (m.upload)
		{
			cmd->CopyBufferRegion(m.data.Get(), 0, m.upload.Get(), 0, m.bytes);
			barriers.push_back(Transition(m.data.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read));
			++doneValue; // read by the list that is being written
			Throw(m.upload.Get());
			--doneValue;
			m.upload.Reset();
		}
	if (!barriers.empty()) cmd->ResourceBarrier(UINT(barriers.size()), barriers.data());
	barriers.clear();

	std::vector<const Body*> build;
	for (u32 i = 0; i < count; ++i)
	{
		const Body& from = list[i];
		if (from.slot >= kMaxBodies || from.model < 0 || from.model >= int(kMaxModels) || !models[from.model].used || !from.boneCount || from.boneCount > kMaxBones) continue;
		BodySlot& b = bodies[from.slot];
		const ModelSlot& m = models[from.model];
		if (b.model != from.model || !b.posed) // the caller frees a slot before it gets another model
		{
			if (b.asked || b.freeAt > done12->GetCompletedValue()) continue;
			const UINT64 posedBytes = UINT64(m.vertexCount) * 12, blasBytes = m.blasBytes;
			if (b.posed || bodyBytes + posedBytes + blasBytes > kBodyBytes)
			{
				if (!bodyFull) Msg("* [RT] reflections: no room for more moving things, the farther ones are left out");
				bodyFull = true;
				continue;
			}
			b.model = from.model;
			b.asked = true;
			b.built = false;
			b.builtFrame = 0;
			bodyBytes += posedBytes + blasBytes;
			const u32 slot = from.slot, serial = b.serial;
			worker.Add([this, slot, serial, posedBytes, blasBytes] {
				ReadyBody r;
				r.slot = slot;
				r.serial = serial;
				r.posed = MakeBuffer(dev.Get(), posedBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
				r.blas = MakeBuffer(dev.Get(), blasBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
				std::lock_guard<std::mutex> lock(readyLock);
				readyBodies.push_back(std::move(r));
			});
			continue; // it appears a few frames later
		}
		const float* bones = &from.bones[0][0][0];
		bool moved = !b.built || b.bones.size() != size_t(from.boneCount) * 12;
		for (size_t k = 0; !moved && k < b.bones.size(); ++k) moved = std::fabs(bones[k] - b.bones[k]) > 0.0005f;
		if (moved) build.push_back(&from);
	}
	// Not all of a crowd fits in a frame. The near ones (the caller's order) go first, the longer one of the others waits the sooner.
	const auto wait = [&](const Body* b) { return float(buildFrame - bodies[b->slot].builtFrame) / float(8 + (b - list)); };
	std::sort(build.begin(), build.end(), [&](const Body* a, const Body* b) {
		const float wa = wait(a), wb = wait(b);
		return wa != wb ? wa > wb : a < b;
	});
	u32 fresh = 0, moves = 0;
	size_t take = 0;
	for (const Body* from : build)
	{
		BodySlot& b = bodies[from->slot];
		const u32 more = models[from->model].triangles;
		bool whole = !b.built || !b.refits;
		if (whole && fresh && fresh + more > kBodyTriangles)
		{
			if (!b.built) continue;
			b.refits = 1; // it can be built another time, but not stand still
			whole = false;
		}
		u32& sum = whole ? fresh : moves;
		if (!whole && moves + more > kBodyMoves) continue;
		sum += more;
		build[take++] = from;
	}
	build.resize(take);
	const u32 triangles = fresh + moves;

	if (!build.empty())
	{
		cmd->SetComputeRootSignature(skinSig.Get());
		cmd->SetPipelineState(skinPso.Get());
		for (const Body* from : build)
		{
			BodySlot& b = bodies[from->slot];
			const ModelSlot& m = models[from->model];
			const float* bones = &from->bones[0][0][0];
			const UINT64 at = kBonesOffset - kBodyInstanceOffset + UINT64(from->slot) * kMaxBones * 48;
			std::memset(mapped + at, 0, kMaxBones * 48); // a vertex may name a bone the skeleton does not have
			std::memcpy(mapped + at, bones, size_t(from->boneCount) * 48);
			b.bones.assign(bones, bones + size_t(from->boneCount) * 12);
			if (!b.built) b.refits = 0;
			b.built = true;
			b.builtFrame = buildFrame;
			const UINT constants[2] = {m.vertexCount, m.vertexOffset};
			cmd->SetComputeRoot32BitConstants(0, 2, constants, 0);
			cmd->SetComputeRootShaderResourceView(1, m.data->GetGPUVirtualAddress());
			cmd->SetComputeRootShaderResourceView(2, upload + at);
			cmd->SetComputeRootUnorderedAccessView(3, b.posed->GetGPUVirtualAddress());
			cmd->Dispatch((m.vertexCount + 63) / 64, 1, 1);
			barriers.push_back(Transition(b.posed.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read));
		}
		cmd->ResourceBarrier(UINT(barriers.size()), barriers.data());
		UINT64 scratch = 0;
		for (const Body* from : build)
		{
			BodySlot& b = bodies[from->slot];
			const ModelSlot& m = models[from->model];
			std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms(m.geoms);
			for (D3D12_RAYTRACING_GEOMETRY_DESC& g : geoms) g.Triangles.VertexBuffer.StartAddress += b.posed->GetGPUVirtualAddress();
			const bool refit = b.refits != 0;
			const UINT64 need = refit ? m.refitBytes : m.scratchBytes;
			if (scratch + need > kBodyScratch)
			{
				const D3D12_RESOURCE_BARRIER again = UavBarrier(bodyScratch.Get());
				cmd->ResourceBarrier(1, &again);
				scratch = 0;
			}
			D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
			desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
			desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
			if (refit)
			{
				desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
				desc.SourceAccelerationStructureData = b.blas->GetGPUVirtualAddress();
				--b.refits;
			}
			else
				b.refits = kBodyRefits + from->slot % 8 * 30; // not all of a crowd in the same frame
			desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
			desc.Inputs.NumDescs = UINT(geoms.size());
			desc.Inputs.pGeometryDescs = geoms.data();
			desc.DestAccelerationStructureData = b.blas->GetGPUVirtualAddress();
			desc.ScratchAccelerationStructureData = bodyScratch->GetGPUVirtualAddress() + scratch;
			cmd->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
			scratch += need;
		}
		const D3D12_RESOURCE_BARRIER built = UavBarrier(nullptr);
		cmd->ResourceBarrier(1, &built);
		bodyBuilt += triangles;
	}

	auto* desc = reinterpret_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(mapped);
	u32 placed = 0;
	for (u32 i = 0; i < count && placed < kMaxBodies; ++i)
	{
		if (list[i].slot >= kMaxBodies) continue;
		const BodySlot& b = bodies[list[i].slot];
		if (!b.built || b.model != list[i].model) continue;
		D3D12_RAYTRACING_INSTANCE_DESC in{};
		in.Transform[0][0] = in.Transform[1][1] = in.Transform[2][2] = 1.f;
		in.InstanceID = list[i].slot;
		in.InstanceMask = list[i].player ? kPlayerRays : ~kPlayerRays & 0xFFu;
		in.InstanceContributionToHitGroupIndex = UINT(b.model);
		in.AccelerationStructure = b.blas->GetGPUVirtualAddress();
		desc[placed++] = in;
		bodyTriangles += models[b.model].triangles;
	}
	if (!placed) return 0;
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC top{};
	top.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
	top.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
	top.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	top.Inputs.NumDescs = placed;
	top.Inputs.InstanceDescs = upload;
	top.DestAccelerationStructureData = bodyTop->GetGPUVirtualAddress();
	top.ScratchAccelerationStructureData = bodyTopScratch->GetGPUVirtualAddress();
	cmd->BuildRaytracingAccelerationStructure(&top, 0, nullptr);
	const D3D12_RESOURCE_BARRIER ready = UavBarrier(bodyTop.Get());
	cmd->ResourceBarrier(1, &ready);
	bodyCount = placed;
	return placed;
}

void ProbeTracer::ReleaseReflections()
{
	if (!m_impl) return;
	Impl& d = *m_impl;
	if (!d.reflectWidth && !d.details && !d.meshTextures && !d.bodyTop) return;
	ReleaseReflectSlots();
	const bool idle = d.WaitIdle();
	Drop(d.details, idle);
	Drop(d.meshTextures, idle);
	for (Impl::PictureSlot& p : d.pictures) Drop(p.texture, idle);
	d.pictures.clear();
	d.pictureOf.clear();
	d.worker.Finish();
	d.readyPictures.clear(); // the graphics card has not seen these
	d.readyBodies.clear();
	for (Impl::ModelSlot& m : d.models)
	{
		Drop(m.data, idle);
		m = {};
	}
	for (Impl::BodySlot& b : d.bodies)
	{
		Drop(b.posed, idle);
		Drop(b.blas, idle);
		b = {};
	}
	for (Impl::Trash& t : d.trash) Drop(t.object, idle);
	d.trash.clear();
	d.freeDescriptors.clear();
	Drop(d.bodyScratch, idle);
	Drop(d.bodyTop, idle);
	Drop(d.bodyTopScratch, idle);
	Drop(d.litCount, idle);
	Drop(d.litRead, idle);
	d.lit = nullptr;
	d.lastLit = 0;
	d.resting = true;
	d.bodyBytes = 0;
	d.bodyFull = false;
}

// Descriptors from s.descriptors, kShadeDescriptors for each light: 1 and 2 what the trace writes (distances, tiles), 3 to 5 the same two and the half done blur to
// read (4: the tiles with those around them), 6 and 7 what the two passes of the blur write; 8 to 10 the distances and twice the tiles as the
// trace wrote them, 11 to write 4; 12 to 14 the same two for the first pass of the blur, which writes half and so may not have it bound.
// kSunDescriptors itself: the position both read.
bool ProbeTracer::Impl::MakeShade(Shade& s, const char*& what)
{
	if (!s.pso || !s.blurPso)
	{
		what = "pipeline";
		const bool isLamp = &s == &lamp;
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		if ((!sunSig && FAILED(dev->CreateRootSignature(0, g_sun_trace_cs, sizeof(g_sun_trace_cs), IID_PPV_ARGS(&sunSig)))) ||
		    (!sunBlurSig && FAILED(dev->CreateRootSignature(0, g_sun_blur_cs, sizeof(g_sun_blur_cs), IID_PPV_ARGS(&sunBlurSig))))) return false;
		pd.pRootSignature = sunSig.Get();
		pd.CS = {isLamp ? g_lamp_trace_cs : g_sun_trace_cs, isLamp ? sizeof(g_lamp_trace_cs) : sizeof(g_sun_trace_cs)};
		if (!s.pso && FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&s.pso)))) return false;
		pd.pRootSignature = sunBlurSig.Get();
		pd.CS = {isLamp ? g_lamp_blur_cs : g_sun_blur_cs, isLamp ? sizeof(g_lamp_blur_cs) : sizeof(g_sun_blur_cs)};
		if (!s.blurPso && FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&s.blurPso)))) return false;
		pd.CS = {g_sun_wide_cs, sizeof(g_sun_wide_cs)};
		if (!sunWidePso && FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&sunWidePso)))) return false;
	}
	for (SunFrame& f : s.frames)
	{
		if (f.mapped) continue;
		what = "upload buffer";
		void* mapped = nullptr;
		const D3D12_RANGE none{0, 0};
		if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&f.alloc)))) return false;
		f.upload = MakeBuffer(dev.Get(), kSunUpload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!f.upload || FAILED(f.upload->Map(0, &none, &mapped))) return false;
		f.mapped = static_cast<u8*>(mapped);
	}
	if (!sunCmd)
	{
		what = "command list";
		if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, s.frames[0].alloc.Get(), nullptr, IID_PPV_ARGS(&sunCmd)))) return false;
		sunCmd->Close();
	}
	what = "picture";
	const u32 side = &s == &lamp ? 2 : 1;
	return Shared(s.shadow12, s.shadow11, DXGI_FORMAT_R8_UNORM, Width(s) * side, Height(s) * side);
}

bool ProbeTracer::Impl::MakeLayer(Shade& s, u32 i)
{
	ShadeLayer& l = s.layers[i];
	if (l.half) return true;
	const u32 w = Width(s), h = Height(s), tw = (w + 7) / 8, th = (h + 7) / 8;
	const UINT at = s.descriptors + i * kShadeDescriptors;
	if (!Texture(l.distance, DXGI_FORMAT_R32_UINT, w, h) || !Texture(l.tiles, DXGI_FORMAT_R16G16B16A16_FLOAT, tw, th) || !Texture(l.wide, DXGI_FORMAT_R16G16B16A16_FLOAT, tw, th) ||
	    !Texture(l.half, DXGI_FORMAT_R8_UNORM, w, h)) return false;
	WriteView(at + 1, l.distance.Get());
	WriteView(at + 2, l.tiles.Get());
	ReadView(at + 3, l.distance.Get());
	ReadView(at + 4, l.wide.Get());
	ReadView(at + 5, l.half.Get());
	WriteView(at + 6, l.half.Get());
	WriteView(at + 7, s.shadow12.Get());
	ReadView(at + 8, l.distance.Get());
	ReadView(at + 9, l.tiles.Get());
	ReadView(at + 10, l.tiles.Get());
	WriteView(at + 11, l.wide.Get());
	// the first pass of the blur reads 12 to 14 instead: it writes half in the same dispatch
	ReadView(at + 12, l.distance.Get());
	ReadView(at + 13, l.wide.Get());
	ReadView(at + 14, l.wide.Get());
	Msg("* [RT] %s: light %u, %u x %u, %.1f MB", s.name, i + 1, w, h, double(w) * h * 14 / 1048576.0);
	return true;
}

// Descriptors from kDetailDescriptors: for each of the two mixes light, ao, geo to read, then to write; the half cleaned one to read with
// the geo of either mix; the same to write; the result to write.
bool ProbeTracer::Impl::MakeDetail(const char*& what)
{
	if (!detailPso || !detailBlurPso)
	{
		what = "pipeline";
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		if (FAILED(dev->CreateRootSignature(0, g_detail_trace_cs, sizeof(g_detail_trace_cs), IID_PPV_ARGS(&detailSig))) ||
		    FAILED(dev->CreateRootSignature(0, g_detail_blur_cs, sizeof(g_detail_blur_cs), IID_PPV_ARGS(&detailBlurSig)))) return false;
		pd.pRootSignature = detailSig.Get();
		pd.CS = {g_detail_trace_cs, sizeof(g_detail_trace_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&detailPso)))) return false;
		pd.pRootSignature = detailBlurSig.Get();
		pd.CS = {g_detail_blur_cs, sizeof(g_detail_blur_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&detailBlurPso)))) return false;
	}
	for (SunFrame& f : detailFrames)
	{
		if (f.mapped) continue;
		what = "upload buffer";
		void* mapped = nullptr;
		const D3D12_RANGE none{0, 0};
		if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&f.alloc)))) return false;
		f.upload = MakeBuffer(dev.Get(), kReflectUpload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!f.upload || FAILED(f.upload->Map(0, &none, &mapped))) return false;
		f.mapped = static_cast<u8*>(mapped);
	}
	if (!detailCmd)
	{
		what = "command list";
		if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, detailFrames[0].alloc.Get(), nullptr, IID_PPV_ARGS(&detailCmd)))) return false;
		detailCmd->Close();
	}
	what = "picture";
	const u32 w = (sunWidth + 1) / 2, h = (sunHeight + 1) / 2;
	const DXGI_FORMAT four = DXGI_FORMAT_R16G16B16A16_FLOAT, one = DXGI_FORMAT_R16_FLOAT;
	const UINT at = kDetailDescriptors;
	for (UINT i = 0; i < 2; ++i)
	{
		auto& m = detailMix[i];
		if (!Texture(m.light, four, w, h) || !Texture(m.ao, one, w, h) || !Texture(m.geo, four, w, h)) return false;
		UINT k = 0;
		for (ID3D12Resource* r : {m.light.Get(), m.ao.Get(), m.geo.Get()})
		{
			ReadView(at + i * 6 + k, r);
			WriteView(at + i * 6 + 3 + k++, r);
		}
	}
	if (!Texture(detailHalf, four, w, h) || !Texture(detailHalfAo, one, w, h) || !Shared(detailLight12, detailLight11, four, w, h) || !Shared(detailAo12, detailAo11, one, w, h)) return false;
	for (UINT i = 0; i < 2; ++i)
	{
		ReadView(at + 12 + i * 3, detailHalf.Get());
		ReadView(at + 13 + i * 3, detailHalfAo.Get());
		ReadView(at + 14 + i * 3, detailMix[i].geo.Get());
	}
	WriteView(at + 18, detailHalf.Get());
	WriteView(at + 19, detailHalfAo.Get());
	WriteView(at + 20, detailLight12.Get());
	WriteView(at + 21, detailAo12.Get());
	detailSeen = 0;
	Msg("* [RT] detailed room light: %u x %u, %.1f MB", w, h, double(w) * h * 56 / 1048576.0);
	return true;
}

bool ProbeTracer::Impl::MakeView(u32 width, u32 height, const char*& what)
{
	if (!sun12)
	{
		what = "shared fence";
		if (FAILED(SharedFence(drawn12, drawn11)) || FAILED(SharedFence(sun12, sun11))) return false;
	}
	what = "picture";
	if (!Shared(sunFrom12, sunFrom11, DXGI_FORMAT_R16G16B16A16_FLOAT, width, height) || FAILED(dev11->CreateRenderTargetView(sunFrom11.Get(), nullptr, &sunFromView))) return false;
	ReadView(kSunDescriptors, sunFrom12.Get());
	sunWidth = width;
	sunHeight = height;
	return true;
}

bool ProbeTracer::Impl::Texture(ComPtr<ID3D12Resource>& t, DXGI_FORMAT format, u32 width, u32 height)
{
	D3D12_HEAP_PROPERTIES hp{};
	hp.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Width = width;
	desc.Height = height;
	desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Format = format;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&t)));
}

void ProbeTracer::Impl::ReadView(UINT descriptor, ID3D12Resource* r)
{
	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = r->GetDesc().Format;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2D.MipLevels = 1;
	dev->CreateShaderResourceView(r, &srv, Cpu(descriptor));
}

void ProbeTracer::Impl::WriteView(UINT descriptor, ID3D12Resource* r)
{
	D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
	uav.Format = r->GetDesc().Format;
	uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
	dev->CreateUnorderedAccessView(r, nullptr, &uav, Cpu(descriptor));
}

// First the old results have to be past DX11's last frame, then this frame's G-buffer has to be there: one signal tells both.
// Not read11: DX11 is still to read this frame's probes and mirror picture.
void ProbeTracer::Impl::WaitForDrawn()
{
	if (drawnTold) return;
	drawnTold = true;
	ctx11->Signal(drawn11.Get(), ++drawnValue);
	// Submit the DX11 G-buffer copy signal before D3D12 waits for it.
	ctx11->Flush();
	queue->Wait(drawn12.Get(), drawnValue);
}

void ProbeTracer::Impl::ReleaseShade(Shade& s)
{
	if (!sun12) return;
	WaitFor(s.wait); // else DX11 would be free to read what is still being written
	const bool idle = WaitIdle();
	Drop(s.shadow12, idle);
	for (ShadeLayer& l : s.layers)
	{
		Drop(l.distance, idle);
		Drop(l.tiles, idle);
		Drop(l.wide, idle);
		Drop(l.half, idle);
	}
	Drop(s.shadow11, idle);
	s.copied = s.failed = false;
	DropView(idle);
}

void ProbeTracer::ReleaseSun() { if (m_impl) m_impl->ReleaseShade(m_impl->sun); }
void ProbeTracer::ReleaseLamp() { if (m_impl) m_impl->ReleaseShade(m_impl->lamp); }

void ProbeTracer::ReleaseDetail()
{
	if (!m_impl || !m_impl->sun12) return;
	Impl& d = *m_impl;
	DetailWait();
	const bool idle = d.WaitIdle();
	for (auto& m : d.detailMix)
	{
		Drop(m.light, idle);
		Drop(m.ao, idle);
		Drop(m.geo, idle);
	}
	Drop(d.detailHalf, idle);
	Drop(d.detailHalfAo, idle);
	Drop(d.detailLight12, idle);
	Drop(d.detailAo12, idle);
	Drop(d.detailLight11, idle);
	Drop(d.detailAo11, idle);
	d.detailCopied = d.detailFailed = false;
	d.DropView(idle);
}

ID3D11RenderTargetView* ProbeTracer::SunInput(ID3D11Texture2D* position)
{
	if (!m_impl || !position) return nullptr;
	Impl& d = *m_impl;
	d.sun.copied = d.lamp.copied = d.detailCopied = d.streakCopied = d.drawnTold = d.bodiesReady = false;
	D3D11_TEXTURE2D_DESC from{};
	position->GetDesc(&from);
	if (from.Format != DXGI_FORMAT_R16G16B16A16_FLOAT && from.Format != DXGI_FORMAT_R16G16B16A16_TYPELESS) return nullptr;
	if (from.Width != d.askedWidth || from.Height != d.askedHeight)
	{
		ReleaseSun();
		ReleaseLamp();
		ReleaseDetail();
		ReleaseStreaks();
		d.askedWidth = from.Width;
		d.askedHeight = from.Height;
		d.viewFailed = false;
	}
	if (d.viewFailed) return nullptr;
	if (!d.sunWidth) // the first time, or the last one that used it was turned off or failed; what failed stays off
	{
		const char* what = nullptr;
		if (!d.MakeView(from.Width, from.Height, what))
		{
			Msg("! [RT] this frame's rays: %s failed", what);
			d.DropView(true); // nothing has used it yet
			d.viewFailed = true;
			return nullptr;
		}
	}
	d.ctx11->CopyResource(d.sunFrom11.Get(), position);
	d.sun.copied = d.lamp.copied = d.detailCopied = d.streakCopied = true;
	return d.sunFromView.Get();
}

bool ProbeTracer::Impl::TraceShade(Shade& s, const SunView* views, u32 viewCount, const Body* list, u32 count)
{
	Impl& d = *this;
	if (!d.tlas || !d.details || !s.copied || s.failed) return false;
	s.copied = false;
	u32 on[kLampLayers], lights = 0; // the lights there are
	for (u32 i = 0; i < _min(viewCount, kLampLayers); ++i)
		if (&s == &sun || views[i].lampRange > 0.f) on[lights++] = i;
	if (!lights) return false;
	{
		const char* what = "picture";
		bool made = s.shadow12 || d.MakeShade(s, what);
		for (u32 k = 0; made && k < lights; ++k) made = d.MakeLayer(s, on[k]);
		if (!made)
		{
			Msg("! [RT] %s: %s failed", s.name, what);
			ReleaseShade(s);
			s.failed = true;
			return false;
		}
	}
	CTimer timer;
	timer.Start();
	float steps[kShadeSteps] = {}, last = 0.f;
	const auto lap = [&](int step) {
		const float now = timer.GetElapsed_ms_f();
		steps[step] = now - last;
		last = now;
	};
	if (d.reflectClosed) d.SignalDrawn(); // that list was counted first, so it goes first
	lap(0);
	d.SendTrees();
	lap(1);
	const UINT64 completed = d.done12->GetCompletedValue();
	int pick = -1;
	for (int i = 0; i < kSunFrames; ++i)
	{
		Impl::SunFrame& f = s.frames[i];
		if (f.done > completed) continue;
		if (!f.timed)
		{
			f.timed = true;
			const auto* tick = d.ticks + s.queries + i * 4; // start, things built; start and end of the rays
			const double ms = double(tick[3] - tick[2]) * d.msPerTick;
			s.bodyMs += double(tick[1] - tick[0]) * d.msPerTick;
			s.ms += ms;
			s.max = _max(s.max, ms);
			++s.traces;
		}
		pick = i;
	}
	if (pick < 0)
	{
		++s.missed;
		return false;
	}
	Impl::SunFrame& f = s.frames[pick];
	ID3D12GraphicsCommandList4* cmd = d.sunCmd.Get();
	if (FAILED(f.alloc->Reset()) || FAILED(cmd->Reset(f.alloc.Get(), s.pso.Get())))
	{
		Msg("! [RT] %s: command list reset failed", s.name);
		return false;
	}
	lap(2);
	const u32 w = d.Width(s), h = d.Height(s);
	d.EmptyTrash();
	lap(3);
	std::memcpy(f.mapped + kSunPictures, d.pictureOf.data(), d.pictureOf.size() * sizeof(u32));
	if (!d.bodiesReady) d.TakeBodies();
	lap(4);

	const UINT q = s.queries + UINT(pick) * 4;
	const auto shaderRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, unordered = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	const D3D12_GPU_VIRTUAL_ADDRESS upload = f.upload->GetGPUVirtualAddress();
	f.done = ++d.doneValue;
	const auto drop = [&](const char* what) {
		Msg("! [RT] %s: %s", s.name, what);
		d.queue->Signal(d.done12.Get(), f.done);
		return false;
	};
	ID3D12CommandList* lists[]{cmd};
	UINT movingCount = d.bodyCount;
	if (!d.bodiesReady)
	{
		const D3D12_RESOURCE_BARRIER before = UavBarrier(nullptr); // the list before this one may have moved a door
		cmd->ResourceBarrier(1, &before);
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
		movingCount = d.BuildBodies(cmd, f.mapped + kSunBodies, upload + kSunBodies, list, count);
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
		lap(5);
		// None of that looks at the picture: it goes ahead while DX11 still draws the G-buffer. Only the rays have to wait for it.
		if (FAILED(cmd->Close())) return drop("the command list is invalid");
		d.queue->ExecuteCommandLists(1, lists);
		if (FAILED(cmd->Reset(f.alloc.Get(), s.pso.Get()))) return drop("command list reset failed");
	}
	else
	{
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
		cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
		lap(5);
	}
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 2);
	lap(6);
	for (u32 k = 0; k < lights; ++k)
	{
		const SunView& view = views[on[k]];
		Impl::SunConstants c{};
		std::memcpy(c.invView, view.invView, sizeof(c.invView));
		std::memcpy(c.tangent, view.tangent, sizeof(c.tangent));
		std::memcpy(c.jitter, view.jitter, sizeof(c.jitter));
		c.size[0] = w;
		c.size[1] = h;
		c.full[0] = d.sunWidth;
		c.full[1] = d.sunHeight;
		c.place[0] = (on[k] & 1) * w;
		c.place[1] = (on[k] >> 1) * h;
		c.toSun = view.toSun;
		c.toSunView = view.toSunView;
		c.spread = view.spread;
		c.mask = kSunRays;
		c.lamp = view.lamp;
		c.lampRange = view.lampRange;
		c.lampDirection = view.lampDirection;
		c.lampCone = view.lampCone;
		c.lampNear = view.lampNear;
		c.heldToo = view.held;
		c.movingCount = movingCount;
		c.movingMask = view.playerShadow ? 0xFFu : ~kPlayerRays & 0xFFu;
		std::memcpy(f.mapped + k * kSunView, &c, sizeof(c));
	}
	ID3D12DescriptorHeap* heaps[]{d.heap.Get()};
	cmd->SetDescriptorHeaps(1, heaps);
	cmd->SetPipelineState(s.pso.Get());
	cmd->SetComputeRootSignature(d.sunSig.Get());
	cmd->SetComputeRootShaderResourceView(1, d.tlas->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(2, d.triangles->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(3, d.geomInfo->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(4, d.details->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(5, d.meshTextures->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(6, upload + kSunPictures);
	cmd->SetComputeRootDescriptorTable(7, d.Gpu(kSunDescriptors));
	cmd->SetComputeRootDescriptorTable(9, d.Gpu(kPictureDescriptors));
	const UINT x = (w + 7) / 8, y = (h + 7) / 8;
	cmd->SetComputeRootShaderResourceView(10, d.bodyTop->GetGPUVirtualAddress());
	// Every step for all lights before the next one, so the graphics card works on them side by side.
	const auto each = [&](auto&& run) {
		for (u32 k = 0; k < lights; ++k)
		{
			cmd->SetComputeRootConstantBufferView(0, upload + k * kSunView);
			run(s.descriptors + on[k] * kShadeDescriptors);
		}
	};
	D3D12_RESOURCE_BARRIER turns[kLampLayers * 4];
	const auto turn = [&](std::initializer_list<ComPtr<ID3D12Resource> ShadeLayer::*> what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
		UINT n = 0;
		for (u32 k = 0; k < lights; ++k)
			for (const auto r : what) turns[n++] = Transition((s.layers[on[k]].*r).Get(), from, to);
		cmd->ResourceBarrier(n, turns);
	};
	for (UINT pass = 0; pass < 2; ++pass)
	{
		if (pass)
		{
			// Scope Pass 0 -> Pass 1 UAV barriers to the active shadow layers instead of draining every GPU queue.
			D3D12_RESOURCE_BARRIER uavs[kLampLayers * 2];
			UINT n = 0;
			for (u32 k = 0; k < lights; ++k)
			{
				uavs[n++] = UavBarrier(s.layers[on[k]].distance.Get());
				uavs[n++] = UavBarrier(s.layers[on[k]].tiles.Get());
			}
			cmd->ResourceBarrier(n, uavs);
		}
		cmd->SetComputeRoot32BitConstant(11, pass, 0);
		each([&](UINT at) {
			cmd->SetComputeRootDescriptorTable(8, d.Gpu(at + 1));
			cmd->Dispatch((w + 15) / 16, y, 1);
		});
	}
	turn({&ShadeLayer::distance, &ShadeLayer::tiles}, unordered, shaderRead);
	cmd->SetPipelineState(d.sunWidePso.Get());
	cmd->SetComputeRootSignature(d.sunBlurSig.Get());
	cmd->SetComputeRoot32BitConstant(1, 0, 0);
	cmd->SetComputeRootDescriptorTable(3, d.Gpu(kSunDescriptors));
	each([&](UINT at) {
		cmd->SetComputeRootDescriptorTable(2, d.Gpu(at + 8));
		cmd->SetComputeRootDescriptorTable(4, d.Gpu(at + 11));
		cmd->Dispatch((x + 7) / 8, (y + 7) / 8, 1);
	});
	turn({&ShadeLayer::wide}, unordered, shaderRead);
	cmd->SetPipelineState(s.blurPso.Get());
	for (UINT pass = 0; pass < 2; ++pass)
	{
		if (pass) turn({&ShadeLayer::half}, unordered, shaderRead);
		cmd->SetComputeRoot32BitConstant(1, pass, 0);
		each([&](UINT at) {
			cmd->SetComputeRootDescriptorTable(2, d.Gpu(pass ? at + 3 : at + 12));
			cmd->SetComputeRootDescriptorTable(4, d.Gpu(at + 6 + pass));
			cmd->Dispatch(x, y, 1);
		});
	}
	turn({&ShadeLayer::wide, &ShadeLayer::distance, &ShadeLayer::tiles, &ShadeLayer::half}, shaderRead, unordered);
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 3);
	cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 4, d.queryResults.Get(), q * sizeof(UINT64));
	if (FAILED(cmd->Close())) return drop("the command list is invalid");

	lap(7);
	d.WaitForDrawn();
	lap(8);
	d.queue->ExecuteCommandLists(1, lists);
	f.timed = false;
	d.queue->Signal(d.done12.Get(), f.done);
	d.queue->Signal(d.sun12.Get(), f.done);
	lap(9);
	s.wait = f.done;
	d.bodiesReady = true;
	++s.sent;
	s.lights += lights;
	const float cpu = timer.GetElapsed_ms_f();
	s.cpu += cpu;
	if (cpu > s.cpuMax)
	{
		s.cpuMax = cpu;
		std::memcpy(s.worst, steps, sizeof(steps));
	}
	return true;
}

bool ProbeTracer::TraceSun(const SunView& view, const Body* bodies, u32 bodyCount) { return m_impl && m_impl->TraceShade(m_impl->sun, &view, 1, bodies, bodyCount); }
bool ProbeTracer::TraceLamps(const SunView* views, u32 count, const Body* bodies, u32 bodyCount) { return m_impl && m_impl->TraceShade(m_impl->lamp, views, count, bodies, bodyCount); }

void ProbeTracer::SunWait() { if (m_impl) m_impl->WaitFor(m_impl->sun.wait); }
void ProbeTracer::LampWait() { if (m_impl) m_impl->WaitFor(m_impl->lamp.wait); }
void ProbeTracer::DetailWait() { if (m_impl) m_impl->WaitFor(m_impl->detailWait); }

ID3D11Texture2D* ProbeTracer::SunShadow() const { return m_impl ? m_impl->sun.shadow11.Get() : nullptr; }
ID3D11Texture2D* ProbeTracer::LampShadow() const { return m_impl ? m_impl->lamp.shadow11.Get() : nullptr; }

bool ProbeTracer::TraceDetail(const SunView& view, const Body* bodies, u32 bodyCount)
{
	if (!m_impl) return false;
	Impl& d = *m_impl;
	if (!d.tlas || !d.detailCopied || d.detailFailed || d.last < 0) return false;
	d.detailCopied = false;
	if (!d.detailAo12)
	{
		const char* what = nullptr;
		if (!d.MakeDetail(what))
		{
			Msg("! [RT] detailed room light: %s failed", what);
			ReleaseDetail();
			d.detailFailed = true;
			return false;
		}
	}
	CTimer timer;
	timer.Start();
	if (d.reflectClosed) d.SignalDrawn(); // that list was counted first, so it goes first
	d.SendTrees();
	const UINT64 completed = d.done12->GetCompletedValue();
	int pick = -1;
	for (int i = 0; i < kSunFrames; ++i)
	{
		Impl::SunFrame& f = d.detailFrames[i];
		if (f.done > completed) continue;
		if (!f.timed)
		{
			f.timed = true;
			const auto* tick = d.ticks + kDetailQueries + i * 3;
			const double ms = double(tick[2] - tick[0]) * d.msPerTick;
			d.detailMs += ms;
			d.detailBlurMs += double(tick[2] - tick[1]) * d.msPerTick;
			d.detailMax = _max(d.detailMax, ms);
			++d.detailTraces;
		}
		pick = i;
	}
	if (pick < 0) return false;
	Impl::SunFrame& f = d.detailFrames[pick];
	ID3D12GraphicsCommandList4* cmd = d.detailCmd.Get();
	if (FAILED(f.alloc->Reset()) || FAILED(cmd->Reset(f.alloc.Get(), d.detailPso.Get())))
	{
		Msg("! [RT] detailed room light: command list reset failed");
		return false;
	}
	const u32 w = (d.sunWidth + 1) / 2, h = (d.sunHeight + 1) / 2;
	DetailConstants c{};
	std::memcpy(c.invView, view.invView, sizeof(c.invView));
	std::memcpy(c.tangent, view.tangent, sizeof(c.tangent));
	std::memcpy(c.jitter, view.jitter, sizeof(c.jitter));
	std::memcpy(c.oldInvView, d.detailOld.invView, sizeof(c.oldInvView));
	std::memcpy(c.oldTangent, d.detailOld.tangent, sizeof(c.oldTangent));
	std::memcpy(c.oldJitter, d.detailOld.jitter, sizeof(c.oldJitter));
	c.size[0] = d.sunWidth;
	c.size[1] = d.sunHeight;
	c.half[0] = w;
	c.half[1] = h;
	c.frame = d.detailFrame++ % 1024; // more would leave nothing of the fraction
	c.hasOld = d.detailSeen && d.frameCount - d.detailSeen <= 4; // it may have been off, or the view elsewhere
	d.detailSeen = d.frameCount;

	const UINT q = kDetailQueries + UINT(pick) * 3;
	const auto shaderRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, unordered = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	const D3D12_GPU_VIRTUAL_ADDRESS upload = f.upload->GetGPUVirtualAddress();
	if (d.bodyTop && !d.bodiesReady)
	{
		const D3D12_RESOURCE_BARRIER before = UavBarrier(nullptr);
		cmd->ResourceBarrier(1, &before);
		d.EmptyTrash();
		d.BuildBodies(cmd, f.mapped + kBodyInstanceOffset, upload + kBodyInstanceOffset, bodies, bodyCount);
	}
	c.movingCount = d.bodyTop ? d.bodyCount : 0; // without the reflections there are none
	std::memcpy(f.mapped, d.lightUpload.data(), d.lightUpload.size());
	std::memcpy(f.mapped + kViewOffset, &c, sizeof(c));
	d.detailOld = c;

	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	const int now = d.detailNow, old = 1 - now;
	d.detailNow = old;
	auto &mix = d.detailMix[now], &last = d.detailMix[old];
	const UINT at = kDetailDescriptors;
	const D3D12_RESOURCE_BARRIER open[3] = {Transition(last.light.Get(), unordered, shaderRead), Transition(last.ao.Get(), unordered, shaderRead), Transition(last.geo.Get(), unordered, shaderRead)};
	cmd->ResourceBarrier(3, open);
	ID3D12DescriptorHeap* heaps[]{d.heap.Get()};
	cmd->SetDescriptorHeaps(1, heaps);
	cmd->SetPipelineState(d.detailPso.Get());
	cmd->SetComputeRootSignature(d.detailSig.Get());
	cmd->SetComputeRootConstantBufferView(0, upload);
	cmd->SetComputeRootConstantBufferView(1, upload + kViewOffset);
	cmd->SetComputeRootShaderResourceView(2, d.tlas->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(3, d.triangles->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(4, d.geomInfo->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(5, (d.bodyTop ? d.bodyTop : d.tlas)->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(6, upload + kLampOffset);
	cmd->SetComputeRootDescriptorTable(7, d.Gpu(d.last * 4));
	cmd->SetComputeRootDescriptorTable(8, d.Gpu(kSunDescriptors));
	cmd->SetComputeRootDescriptorTable(9, d.Gpu(at + old * 6));
	cmd->SetComputeRootDescriptorTable(10, d.Gpu(at + now * 6 + 3));
	cmd->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
	const D3D12_RESOURCE_BARRIER traced[3] = {Transition(mix.light.Get(), unordered, shaderRead), Transition(mix.ao.Get(), unordered, shaderRead), Transition(mix.geo.Get(), unordered, shaderRead)};
	cmd->ResourceBarrier(3, traced);
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);

	cmd->SetPipelineState(d.detailBlurPso.Get());
	cmd->SetComputeRootSignature(d.detailBlurSig.Get());
	cmd->SetComputeRootConstantBufferView(0, upload + kViewOffset);
	for (UINT pass = 0; pass < 2; ++pass)
	{
		if (pass)
		{
			const D3D12_RESOURCE_BARRIER half[2] = {Transition(d.detailHalf.Get(), unordered, shaderRead), Transition(d.detailHalfAo.Get(), unordered, shaderRead)};
			cmd->ResourceBarrier(2, half);
		}
		cmd->SetComputeRoot32BitConstant(1, pass ? 3 : 1, 0);
		cmd->SetComputeRootDescriptorTable(2, d.Gpu(pass ? at + 12 + now * 3 : at + now * 6));
		cmd->SetComputeRootDescriptorTable(3, d.Gpu(at + 18 + pass * 2));
		cmd->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
	}
	D3D12_RESOURCE_BARRIER back[8];
	UINT count = 0;
	for (ID3D12Resource* r : {last.light.Get(), last.ao.Get(), last.geo.Get(), mix.light.Get(), mix.ao.Get(), mix.geo.Get(), d.detailHalf.Get(), d.detailHalfAo.Get()})
		back[count++] = Transition(r, shaderRead, unordered);
	cmd->ResourceBarrier(count, back);
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 2);
	cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 3, d.queryResults.Get(), q * sizeof(UINT64));
	f.done = ++d.doneValue;
	if (FAILED(cmd->Close()))
	{
		Msg("! [RT] detailed room light: the command list is invalid");
		d.queue->Signal(d.done12.Get(), f.done);
		d.detailSeen = 0;
		return false;
	}
	d.WaitForDrawn();
	ID3D12CommandList* lists[]{cmd};
	d.queue->ExecuteCommandLists(1, lists);
	f.timed = false;
	d.queue->Signal(d.done12.Get(), f.done);
	d.queue->Signal(d.sun12.Get(), f.done);
	d.detailWait = f.done;
	d.bodiesReady = d.bodyTop != nullptr;
	d.detailCpu += timer.GetElapsed_ms_f();
	return true;
}


bool ProbeTracer::Impl::MakeStreaks(const char*& what)
{
	what = "pipeline";
	if (!streakPso)
	{
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		if (FAILED(dev->CreateRootSignature(0, g_streak_trace_cs, sizeof(g_streak_trace_cs), IID_PPV_ARGS(&streakSig)))) return false;
		pd.pRootSignature = streakSig.Get();
		pd.CS = {g_streak_trace_cs, sizeof(g_streak_trace_cs)};
		if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&streakPso)))) return false;
	}
	what = "upload buffer";
	for (SunFrame& f : streakFrames)
	{
		if (f.mapped) continue;
		void* mapped = nullptr;
		const D3D12_RANGE none{0, 0};
		if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&f.alloc)))) return false;
		f.upload = MakeBuffer(dev.Get(), kReflectUpload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!f.upload || FAILED(f.upload->Map(0, &none, &mapped))) return false;
		f.mapped = static_cast<u8*>(mapped);
	}
	if (!streakCmd)
	{
		what = "command list";
		if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, streakFrames[0].alloc.Get(), nullptr, IID_PPV_ARGS(&streakCmd)))) return false;
		streakCmd->Close();
	}
	what = "picture";
	const u32 w = (sunWidth + 1) / 2, h = (sunHeight + 1) / 2;
	if (!Shared(streakLight12, streakLight11, DXGI_FORMAT_R16G16B16A16_FLOAT, w, h)) return false;
	WriteView(kStreakDescriptors, streakLight12.Get());
	Msg("* [RT] tracer rounds: %u x %u, %.1f MB", w, h, double(w) * h * 8 / 1048576.0);
	return true;
}

void ProbeTracer::SetStreaks(const Streak* list, u32 count)
{
	if (!m_impl) return;
	Impl& d = *m_impl;
	d.streakCount = _min(count, kMaxStreaks);
	for (u32 i = 0; i < d.streakCount; ++i)
	{
		std::memcpy(d.streaks.tail[i], list[i].tail, 16);
		std::memcpy(d.streaks.head[i], list[i].head, 16);
		std::memcpy(d.streaks.power[i], list[i].power, 16);
	}
}

bool ProbeTracer::StreaksReady() const { return m_impl && (m_impl->streakLight12 || m_impl->streakFailed); }
void ProbeTracer::StreakWait() { if (m_impl) m_impl->WaitFor(m_impl->streakWait); }
ID3D11Texture2D* ProbeTracer::StreakLight() const { return m_impl ? m_impl->streakLight11.Get() : nullptr; }

void ProbeTracer::ReleaseStreaks()
{
	if (!m_impl || !m_impl->sun12) return;
	Impl& d = *m_impl;
	StreakWait();
	const bool idle = d.WaitIdle();
	Drop(d.streakLight12, idle);
	Drop(d.streakLight11, idle);
	d.streakCopied = d.streakFailed = false;
	d.DropView(idle);
}

bool ProbeTracer::TraceStreaks(const SunView& view, const Body* bodies, u32 bodyCount)
{
	if (!m_impl) return false;
	Impl& d = *m_impl;
	if (!d.tlas || !d.streakCopied || d.streakFailed) return false;
	d.streakCopied = false;
	if (!d.streakLight12)
	{
		const char* what = nullptr;
		if (!d.MakeStreaks(what))
		{
			Msg("! [RT] tracer rounds: %s failed", what);
			ReleaseStreaks();
			d.streakFailed = true;
			return false;
		}
	}
	if (!d.streakCount) return false;
	CTimer timer;
	timer.Start();
	if (d.reflectClosed) d.SignalDrawn(); // that list was counted first, so it goes first
	d.SendTrees();
	const UINT64 completed = d.done12->GetCompletedValue();
	int pick = -1;
	for (int i = 0; i < kSunFrames; ++i)
	{
		Impl::SunFrame& f = d.streakFrames[i];
		if (f.done > completed) continue;
		if (!f.timed)
		{
			f.timed = true;
			const auto* tick = d.ticks + kStreakQueries + i * 2;
			const double ms = double(tick[1] - tick[0]) * d.msPerTick;
			d.streakMs += ms;
			d.streakMax = _max(d.streakMax, ms);
			++d.streakTraces;
		}
		pick = i;
	}
	if (pick < 0) return false;
	Impl::SunFrame& f = d.streakFrames[pick];
	ID3D12GraphicsCommandList4* cmd = d.streakCmd.Get();
	if (FAILED(f.alloc->Reset()) || FAILED(cmd->Reset(f.alloc.Get(), d.streakPso.Get())))
	{
		Msg("! [RT] tracer rounds: command list reset failed");
		return false;
	}
	const u32 w = (d.sunWidth + 1) / 2, h = (d.sunHeight + 1) / 2;
	const D3D12_GPU_VIRTUAL_ADDRESS upload = f.upload->GetGPUVirtualAddress();
	if (d.bodyTop && !d.bodiesReady)
	{
		const D3D12_RESOURCE_BARRIER before = UavBarrier(nullptr);
		cmd->ResourceBarrier(1, &before);
		d.EmptyTrash();
		d.BuildBodies(cmd, f.mapped + kBodyInstanceOffset, upload + kBodyInstanceOffset, bodies, bodyCount);
	}
	StreakConstants c{};
	std::memcpy(c.invView, view.invView, sizeof(c.invView));
	std::memcpy(c.tangent, view.tangent, sizeof(c.tangent));
	std::memcpy(c.jitter, view.jitter, sizeof(c.jitter));
	c.size[0] = d.sunWidth;
	c.size[1] = d.sunHeight;
	c.half[0] = w;
	c.half[1] = h;
	c.count = d.streakCount;
	c.movingCount = d.bodyTop ? d.bodyCount : 0;
	c.streaks = d.streaks;
	std::memcpy(f.mapped + kViewOffset, &c, sizeof(c));

	const UINT q = kStreakQueries + UINT(pick) * 2;
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	ID3D12DescriptorHeap* heaps[]{d.heap.Get()};
	cmd->SetDescriptorHeaps(1, heaps);
	cmd->SetPipelineState(d.streakPso.Get());
	cmd->SetComputeRootSignature(d.streakSig.Get());
	cmd->SetComputeRootConstantBufferView(0, upload + kViewOffset);
	cmd->SetComputeRootShaderResourceView(1, d.tlas->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(2, d.triangles->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(3, d.geomInfo->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(4, (d.bodyTop ? d.bodyTop : d.tlas)->GetGPUVirtualAddress());
	cmd->SetComputeRootDescriptorTable(5, d.Gpu(kSunDescriptors));
	cmd->SetComputeRootDescriptorTable(6, d.Gpu(kStreakDescriptors));
	cmd->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
	cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
	cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, d.queryResults.Get(), q * sizeof(UINT64));
	f.done = ++d.doneValue;
	if (FAILED(cmd->Close()))
	{
		Msg("! [RT] tracer rounds: the command list is invalid");
		d.queue->Signal(d.done12.Get(), f.done);
		return false;
	}
	d.WaitForDrawn();
	ID3D12CommandList* lists[]{cmd};
	d.queue->ExecuteCommandLists(1, lists);
	f.timed = false;
	d.queue->Signal(d.done12.Get(), f.done);
	d.queue->Signal(d.sun12.Get(), f.done);
	d.streakWait = f.done;
	d.bodiesReady = d.bodyTop != nullptr;
	d.streakCpu += timer.GetElapsed_ms_f();
	return true;
}

ID3D11Texture2D* ProbeTracer::DetailLight() const { return m_impl ? m_impl->detailLight11.Get() : nullptr; }
ID3D11Texture2D* ProbeTracer::DetailAo() const { return m_impl ? m_impl->detailAo11.Get() : nullptr; }

void ProbeTracer::ReleaseReflectSlots()
{
	if (!m_impl || !m_impl->reflectWidth) return;
	Impl& d = *m_impl;
	const bool idle = d.WaitIdle();
	for (Impl::ReflectSlot& s : d.reflect)
	{
		if (!idle) // still in use somewhere: leak them, see Destroy
			for (IUnknown* p : {static_cast<IUnknown*>(s.from12.Get()), static_cast<IUnknown*>(s.color12.Get()), static_cast<IUnknown*>(s.from11.Get()),
			                    static_cast<IUnknown*>(s.color11.Get()), static_cast<IUnknown*>(s.alloc.Get()), static_cast<IUnknown*>(s.upload.Get())})
				if (p) p->AddRef();
		s = Impl::ReflectSlot();
	}
	d.reflectWidth = d.reflectHeight = 0;
	d.reflectInput = d.reflectCurrent = -1;
	d.reflectSlots = 0;
	d.reflectRoom = kReflectSlots;
	d.reflectShort = 0;
}

HRESULT ProbeTracer::Impl::MakeReflectSlot(int i, const char*& what)
{
	ReflectSlot& s = reflect[i];
	const DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	HRESULT hr = S_OK;
	what = "command allocator";
	if (FAILED(hr = dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&s.alloc)))) return hr;
	what = "shared texture";
	if (!Shared(s.from12, s.from11, format, reflectWidth, reflectHeight) || !Shared(s.color12, s.color11, format, reflectWidth, reflectHeight)) return E_FAIL;
	what = "render target";
	if (FAILED(hr = HW.pDevice->CreateRenderTargetView(s.from11.Get(), nullptr, &s.target))) return hr;
	what = "upload buffer";
	s.upload = MakeBuffer(dev.Get(), kReflectUpload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
	void* mapped = nullptr;
	const D3D12_RANGE none{0, 0};
	if (!s.upload) return E_FAIL;
	if (FAILED(hr = s.upload->Map(0, &none, &mapped))) return hr;
	s.mapped = static_cast<u8*>(mapped);
	std::memset(s.mapped + kZeroOffset, 0, 16);
	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = format;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2D.MipLevels = 1;
	D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
	uav.Format = format;
	uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
	dev->CreateShaderResourceView(s.from12.Get(), &srv, Cpu(kReflectDescriptors + i * 2));
	dev->CreateUnorderedAccessView(s.color12.Get(), nullptr, &uav, Cpu(kReflectDescriptors + i * 2 + 1));
	return S_OK;
}

bool ProbeTracer::ReflectInput(u32 width, u32 height, ID3D11RenderTargetView*& target)
{
	target = nullptr;
	if (!m_impl || !m_impl->tlas) return false;
	Impl& d = *m_impl;
	const auto fail = [](const char* what, HRESULT hr) {
		Msg("! [RT] reflections: %s failed (0x%08X)", what, unsigned(hr));
		return false;
	};
	HRESULT hr = S_OK;
	if (!d.mirror12 && FAILED(hr = d.SharedFence(d.mirror12, d.mirror11)))
	{
		d.mirror12.Reset();
		return fail("fence", hr);
	}
	if (!d.reflectPso)
	{
		if (FAILED(hr = d.dev->CreateRootSignature(0, g_reflect_trace_cs, sizeof(g_reflect_trace_cs), IID_PPV_ARGS(&d.reflectSig)))) return fail("root signature", hr);
		D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
		pd.pRootSignature = d.reflectSig.Get();
		pd.CS = {g_reflect_trace_cs, sizeof(g_reflect_trace_cs)};
		if (FAILED(hr = d.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&d.reflectPso)))) return fail("pipeline", hr);
	}
	if (!d.details) return false;
	if (width != d.reflectWidth || height != d.reflectHeight)
	{
		ReleaseReflectSlots();
		d.reflectWidth = width;
		d.reflectHeight = height;
	}
	d.reflectInput = -1;
	if (!d.reflectSlots)
	{
		for (const char* what = nullptr; d.reflectSlots < kReflectSlotsFirst; ++d.reflectSlots)
			if (FAILED(hr = d.MakeReflectSlot(d.reflectSlots, what))) return fail(what, hr);
		Msg("* [RT] reflections: %u x %u, %.1f MB", width, height, double(width) * height * 16 * d.reflectSlots / 1048576.0);
	}
	else if (d.reflectShort >= 8 && d.reflectSlots < d.reflectRoom) // a hitch alone is no reason
	{
		const char* what = nullptr;
		d.reflectShort = 0;
		if (FAILED(d.MakeReflectSlot(d.reflectSlots, what)))
		{
			d.reflect[d.reflectSlots] = Impl::ReflectSlot();
			d.reflectRoom = d.reflectSlots; // goes on with those it has
		}
		else
			++d.reflectSlots;
		Msg("* [RT] reflections: the graphics card is frames behind, %d pictures in turn, %.1f MB", d.reflectSlots, double(width) * height * 16 * d.reflectSlots / 1048576.0);
	}
	if (d.last < 0) return true; // no probe light to shade the hits with yet
	const UINT64 completed = d.done12->GetCompletedValue(), readDone = d.read12->GetCompletedValue();
	// A result newer than the current one has not been seen yet, also when it finished since CurrentReflection looked.
	const UINT64 seen = d.reflectCurrent < 0 ? 0 : d.reflect[d.reflectCurrent].done;
	for (int i = 0; i < d.reflectSlots && d.reflectInput < 0; ++i)
	{
		const Impl::ReflectSlot& s = d.reflect[i];
		if (i != d.reflectCurrent && (!s.used || (s.done <= completed && s.done < seen)) && s.read <= readDone) d.reflectInput = i;
	}
	if (d.reflectInput < 0)
	{
		++d.reflectSkipped;
		++d.reflectShort;
	}
	else
	{
		d.reflect[d.reflectInput].used = false; // its old result is about to be drawn over
		target = d.reflect[d.reflectInput].target.Get();
	}
	return true;
}

bool ProbeTracer::Reflect(const ReflectView& view, const Body* bodies, u32 bodyCount)
{
	if (!m_impl || m_impl->reflectInput < 0) return false;
	Impl& d = *m_impl;
	CTimer timer;
	timer.Start();
	float since = 0.f;
	const auto part = [&](int i) { // i < 0: belongs to none
		const float at = timer.GetElapsed_ms_f();
		if (i >= 0) d.reflectPart[i] = _max(d.reflectPart[i], at - since);
		since = at;
	};
	d.SendTrees(); // unless the sun shadows did
	const int pick = d.reflectInput;
	Impl::ReflectSlot& s = d.reflect[pick];
	d.reflectInput = -1;
	if (FAILED(s.alloc->Reset()) || FAILED(d.cmd->Reset(s.alloc.Get(), d.reflectPso.Get())))
	{
		Msg("! [RT] reflections: command list reset failed");
		return false;
	}
	s.view = view;
	s.frame = d.reflectFrame + 1;
	std::memcpy(s.mapped, d.lightUpload.data(), d.lightUpload.size());
	ViewConstants c{};
	std::memcpy(c.invView, view.invView, sizeof(c.invView));
	std::memcpy(c.tangent, view.tangent, sizeof(c.tangent));
	c.size[0] = d.reflectWidth;
	c.size[1] = d.reflectHeight;
	c.seed = d.Random();
	c.doorMesh = d.doorBlas ? d.doorMesh : UINT(-1);
	c.resting = d.resting;
	c.treeMask = view.leaves ? kMirrorRays : 1;
	c.streakCount = d.streakCount;
	c.streaks = d.streaks;
	d.reflectRested += d.resting;
	++d.reflectFrame;
	d.EmptyTrash();

	const UINT q = kReflectQueries + UINT(pick) * 2;
	const auto shaderRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, unordered = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	const D3D12_RESOURCE_BARRIER before = UavBarrier(nullptr); // the trace before this one reads what is built here
	d.cmd->ResourceBarrier(1, &before);
	part(-1);
	d.UploadPictures();
	part(0);
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q);
	c.movingCount = d.bodiesReady ? d.bodyCount : // the sun shadows of this frame needed them already
	                d.BuildBodies(d.cmd.Get(), s.mapped + kBodyInstanceOffset, s.upload->GetGPUVirtualAddress() + kBodyInstanceOffset, bodies, bodyCount);
	d.bodiesReady = false;
	part(1);
	std::memcpy(s.mapped + kViewOffset, &c, sizeof(c));
	std::memcpy(s.mapped + kPictureOfOffset, d.pictureOf.data(), d.pictureOf.size() * sizeof(u32));
	d.cmd->CopyBufferRegion(d.litCount.Get(), 0, s.upload.Get(), kZeroOffset, 4 * sizeof(u32));
	const D3D12_RESOURCE_BARRIER open[2] = {Transition(s.color12.Get(), D3D12_RESOURCE_STATE_COMMON, unordered),
		Transition(d.litCount.Get(), D3D12_RESOURCE_STATE_COPY_DEST, unordered)};
	d.cmd->ResourceBarrier(2, open);
	d.cmd->SetPipelineState(d.reflectPso.Get());
	ID3D12DescriptorHeap* heaps[]{d.heap.Get()};
	d.cmd->SetDescriptorHeaps(1, heaps);
	d.cmd->SetComputeRootSignature(d.reflectSig.Get());
	const D3D12_GPU_VIRTUAL_ADDRESS upload = s.upload->GetGPUVirtualAddress();
	d.cmd->SetComputeRootConstantBufferView(0, upload);
	d.cmd->SetComputeRootConstantBufferView(1, upload + kViewOffset);
	d.cmd->SetComputeRootShaderResourceView(2, d.tlas->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(3, d.triangles->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(4, d.geomInfo->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(5, upload + kLampOffset);
	d.cmd->SetComputeRootShaderResourceView(6, d.details->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(7, d.meshTextures->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(8, d.bodyTop->GetGPUVirtualAddress());
	d.cmd->SetComputeRootShaderResourceView(9, upload + kPictureOfOffset);
	d.cmd->SetComputeRootUnorderedAccessView(10, d.litCount->GetGPUVirtualAddress());
	d.cmd->SetComputeRootDescriptorTable(11, d.Gpu(d.last * 4));
	d.cmd->SetComputeRootDescriptorTable(12, d.Gpu(kReflectDescriptors + pick * 2));
	d.cmd->SetComputeRootDescriptorTable(13, d.Gpu(kPictureDescriptors));
	d.cmd->Dispatch((d.reflectWidth + 7) / 8, (d.reflectHeight + 7) / 8, 1);
	const D3D12_RESOURCE_BARRIER counted = Transition(d.litCount.Get(), unordered, D3D12_RESOURCE_STATE_COPY_SOURCE);
	d.cmd->ResourceBarrier(1, &counted);
	d.cmd->CopyBufferRegion(d.litRead.Get(), pick * 4 * sizeof(u32), d.litCount.Get(), 0, 4 * sizeof(u32));
	d.cmd->EndQuery(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q + 1);
	d.cmd->ResolveQueryData(d.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q, 2, d.queryResults.Get(), q * sizeof(UINT64));

	part(-1);
	const bool closed = SUCCEEDED(d.cmd->Close());
	part(3);
	if (!closed)
	{
		Msg("! [RT] reflections: the command list is invalid");
		return false;
	}
	s.done = ++d.doneValue;
	d.reflectClosed = true;
	d.SignalDrawn();
	part(2);
	s.used = true;
	s.timed = false;
	const float cpu = timer.GetElapsed_ms_f();
	d.reflectCpu += cpu;
	d.reflectCpuMax = _max(d.reflectCpuMax, cpu);
	++d.reflectSent;
	return true;
}

bool ProbeTracer::CurrentReflection(Reflection& out)
{
	if (!m_impl || !m_impl->reflectWidth) return false;
	Impl& d = *m_impl;
	const UINT64 completed = d.done12->GetCompletedValue();
	int newest = -1;
	for (int i = 0; i < kReflectSlots; ++i)
	{
		Impl::ReflectSlot& s = d.reflect[i];
		if (!s.used) continue;
		if (!s.timed && s.done <= completed)
		{
			s.timed = true;
			const UINT q = kReflectQueries + UINT(i) * 2;
			const double ms = double(d.ticks[q + 1] - d.ticks[q]) * d.msPerTick;
			d.reflectMs += ms;
			d.reflectMax = _max(d.reflectMax, ms);
			++d.reflectTraces;
			if (s.done > d.litDone && d.lit)
			{
				d.litDone = s.done;
				const u32 wet = d.lit[i * 4], shiny = d.lit[i * 4 + 1], ground = d.lit[i * 4 + 3];
				d.reflectGun += d.lit[i * 4 + 2]; // has its rays even while the rest rests
				d.lastLit = wet + shiny + ground;
				d.reflectGround += ground;
				// a far puddle or a few smooth specks are not worth the people and objects made ready for them
				const float all = float(d.reflectWidth * d.reflectHeight), more = d.resting ? 2.f : 1.f; // twice as much to start again
				d.resting = float(wet) < 0.001f * more * all && float(shiny) < 0.01f * more * all && float(ground) < 0.02f * more * all;
				d.reflectWet += wet;
				d.reflectWetMax = _max(d.reflectWetMax, wet);
				d.reflectLit += d.lastLit;
				d.reflectLitMax = _max(d.reflectLitMax, d.lastLit);
				++d.reflectLitTraces;
			}
		}
		if (newest < 0 || s.done > d.reflect[newest].done) newest = i;
	}
	if (newest < 0) return false;
	// The one of the frame before, finished or not: the graphics card waits, not we. It started long ago, so that costs nothing. Taking
	// only what the CPU knows to be finished showed people and things in the mirror as many frames late as the CPU is ahead.
	if (newest != d.reflectCurrent) d.ctx11->Wait(d.mirror11.Get(), d.reflect[newest].done);
	if (newest != d.reflectCurrent && d.reflectCurrent >= 0)
	{
		d.reflect[d.reflectCurrent].read = d.readValue + 1;
		d.readWanted = true;
	}
	if (newest != d.reflectCurrent)
	{
		d.reflectAge += d.reflectFrame - d.reflect[newest].frame + 1;
		++d.reflectSeen;
	}
	d.reflectCurrent = newest;
	const Impl::ReflectSlot& s = d.reflect[newest];
	out.slot = newest;
	out.width = d.reflectWidth;
	out.height = d.reflectHeight;
	out.color = s.color11.Get();
	out.from = s.from11.Get();
	out.view = s.view;
	return true;
}

#endif
