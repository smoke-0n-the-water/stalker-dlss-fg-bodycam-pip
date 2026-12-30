#pragma once

#ifdef XR_RT

#include <memory>
#include <vector>
struct ID3D11Texture2D;
struct ID3D11RenderTargetView;

// Probe Light, D3D12 side (docs/probe_light): the level's ray tracing scene, the compute queue that updates the
// probes, and the four result slots DX11 reads. Built on the device the DX12 Present Bridge owns.
// Exists only while r_rt is 1. DX11 never waits for this queue: a slot is read once the CPU has seen its trace
// finish, and a frame without a free slot skips its trace.
class ProbeTracer
{
public:
	static const int kSlots = 4;
	static const int kGrids = 2;

	struct Mesh
	{
		u32 firstVertex, vertexCount;
		u32 firstIndex, indexCount; // whole triangles; firstIndex is a multiple of 3
		bool cutout; // rays pass through its triangles by their opacity
	};
	struct Model // meshes that are placed together; model 0 is the level itself
	{
		u32 firstMesh, meshCount;
	};
	// A tree with leaves is there twice: as few whole triangles for light and shadows, and with every leaf for mirror rays.
	// Sun rays meet every leaf as well, but no doors: those stand inside their box, and the shadow maps draw them.
	static const u32 kAllRays = 0xFF, kLightRays = 0xF9, kLeafRays = 0x06, kDoorRays = 0xFB; // of an instance
	static const u32 kMirrorRays = 0x02, kSunRays = 0x04; // of a ray
	enum class Sway : u32 { None, Trunk, Branches }; // which of the game's two ways to move a tree in the wind
	struct Instance
	{
		u32 model;
		float transform[3][4];
		u32 rays = kAllRays; // which ones meet it
		Sway sway = Sway::None;
		float lean[2] = {}; // of a tree, see LeanOf
	};
	struct Scene
	{
		std::vector<float> positions; // xyz
		std::vector<u16> indices;
		std::vector<u32> colours; // per triangle, see TriangleColour
		std::vector<Mesh> meshes;
		// for reflections only, see SetDetail: four numbers per triangle (Detail), one per mesh
		std::vector<u32> details, meshTextures;
		std::vector<float> loose; // per vertex, 1 - v of its texture coordinate: how far the wind moves a leaf; empty = no trees sway
		std::vector<u32> waves; // the wind's flow map, 256 x 256 RGBA8; empty = no trees sway
		std::vector<Model> models;
		std::vector<Instance> instances;
		u32 doorModel = 0; // the box a door leaf is drawn with, see Light::doors; 0 = none
	};
	// The straight line a + b h closest to how a trunk bends between these heights above its root, for Instance::lean.
	static void LeanOf(float low, float high, float lean[2]);
	// colour in gamma space; opacity = the share of the triangle that is solid; two-sided = its back is no wall's inside
	static u32 TriangleColour(u8 r, u8 g, u8 b, u8 opacity, bool twoSided)
	{
		return u32(r) | u32(g) << 8 | u32(b) << 16 | u32(opacity >> 1) << 24 | (twoSided ? 0x80000000u : 0u);
	}
	// texture coordinates of the corners as half floats, near 0, then texture lengths per metre
	static void Detail(const float* a, const float* b, const float* c, const float uv[6], u32 out[4]);
	static const u32 kNoTexture = 0x7FFFFFFF, kBlended = 0x80000000; // in Scene::meshTextures: index into the pictures, flag
	struct Picture // a texture small enough for reflections; mips 0 = not usable
	{
		u32 format = 0; // DXGI_FORMAT
		u32 width = 0, height = 0, mips = 0;
		std::vector<u8> data; // rows without gaps, largest mip first
	};
	static const u32 kMaxPictures = 4096;
	static const u32 kMaxLamps = 32, kMaxDoors = 64;
	struct Lamp // as the trace shader reads it
	{
		Fvector position;
		float invRangeSq;
		Fvector color; // linear
		float brightness;
		Fvector direction;
		float cosHalfCone; // -2 = shines everywhere
	};
	struct Door // places Scene::doorModel
	{
		float transform[3][4];
	};
	static const u32 kTorchPoints = 64;
	struct Torch // the player's flashlight, as the shaders read it (torch_common.hlsli)
	{
		Fvector position;
		float invRangeSq;
		Fvector color; // linear
		float power;
		Fvector direction;
		float tangent; // of half the cone
		Fvector right;
		float patch;
		Fvector up;
		float keep; // set by the tracer
		float aim[kTorchPoints][2];
	};
	struct Fog // light beams and haze: the view the grid is made for, a unit vector for each axis
	{
		Fvector right, up, forward;
		float tangent[2]; // half the view's width and height at depth 1
		float density;
		float lamps = 0.f; // strength of the beams of Light::lamps, 0 = none
		const Torch* torch = nullptr; // the player's flashlight, null = no beam
		float torchStrength = 0.f;
		bool particles = false; // also Result::smoke
	};
	// Where the points go, from the light's texture (size x size, linear brightness). Fills power, patch and aim; needs tangent.
	static Lamp TorchLamp(const Torch& torch); // as one lamp; after AimTorch
	static bool AimTorch(const float* brightness, u32 size, Torch& torch);
	struct Light
	{
		Fvector sunDir; // towards the sun
		Fvector sunColor, skyColor; // linear
		bool sun;
		const Lamp* lamps;
		u32 lampCount; // at most kMaxLamps
		const Door* doors;
		u32 doorCount; // at most kMaxDoors
		bool changed; // a lamp or a door just changed: let go of the old light faster
		const Torch* torch = nullptr; // lit by the player
		float torchStrength = 1.f; // of its bounced light; what it shines on in reflections stays the same
		float bounce = 0.f; // r_rt_bounce: how much purer the colours of the surfaces get in the light they give back
		const Fog* fog = nullptr; // null = off; its memory goes with the first frame without it
	};
	struct Result
	{
		int slot;
		ID3D11Texture2D* light;
		ID3D11Texture2D* distance;
		ID3D11Texture2D* torch; // the flashlight's light on the near grid; null = off
		Fvector4 grid[kGrids]; // first cell, spacing
		ID3D11Texture2D* fog; // null = none (yet)
		ID3D11Texture2D* fogRoom; // with it: the light for the weather's fog, OutRoom in fog_trace.hlsl
		ID3D11Texture2D* smoke; // with it and Fog::particles: OutSmoke in fog_trace.hlsl
		Fvector fogEye;
		Fvector4 fogRight, fogUp, fogForward; // its view as fog_combine.hlsl wants it
	};

	ProbeTracer() = default;
	~ProbeTracer() { Destroy(); }
	ProbeTracer(const ProbeTracer&) = delete;
	ProbeTracer& operator=(const ProbeTracer&) = delete;

	// DXR 1.1 and shader model 6.5; why = what is missing
	static bool Supported(const char** why = nullptr);
	bool Create();
	void Destroy();
	bool BuildScene(const Scene& scene);

	// Once per frame, before anything reads Current: takes the newest finished result, then starts a new trace.
	// false = the queue is stuck and must not be used any more.
	bool Frame(const Fvector& camera, const Light& light);
	bool Current(Result& out) const;

	// The wind as the game's tree shaders have it. MoveTrees comes after Frame, once per frame: it moves the near trees exactly as
	// they are drawn and leans the others, for the rays of TraceSun and Reflect. Another thread writes the list, and the
	// graphics card runs it while DX11 still draws. Not called = they stay as they are; off = they stand still.
	struct Wind
	{
		bool on = false;
		float direction[2];
		float speed, sqrtSpeed;
		float anim[3];
		float branchSpeed, trunkSpeed, bend;
	};
	void MoveTrees(const Wind& wind, const Fvector& eye);

	// RT Reflections, on the same scene, lamps and probes. DX11 draws the surfaces that reflect (reflect_trace.hlsl)
	// into Input, Reflect traces them, and the next frame reads the result.
	// Starts with kReflectSlotsFirst pictures. A CPU that runs several frames ahead of the graphics card needs more of them.
	static const int kReflectSlots = 8, kReflectSlotsFirst = 4;
	struct ReflectView
	{
		float viewProj[4][4]; // for the shaders that read the result
		float invView[4][4];
		float tangent[2]; // half the view's width and height at depth 1
		bool leaves = true; // trees with every leaf, see kMirrorRays
	};
	struct Reflection
	{
		int slot; // changes with every new result
		u32 width, height;
		ID3D11Texture2D* color;
		ID3D11Texture2D* from; // the input it was traced from
		ReflectView view;
	};
	// What the rays see on the surfaces they hit. Has to come before the first Reflect.
	bool SetDetail(const std::vector<u32>& details, const std::vector<u32>& meshTextures);
	// The picture of a texture index below kMaxPictures, from the next Reflect on. Without one it has a flat colour.
	void SetPicture(u32 index, Picture&& picture);
	void ClearPicture(u32 index);

	// People, mutants and objects. A model is what several of them can share, a body is one of them with its pose.
	struct BodyVertex // as skin.hlsl reads it
	{
		float position[3];
		u16 bones[4];
		u8 weights[4]; // of the first three, the last bone gets the rest
		u32 uv; // PackUv
	};
	struct BodyMesh
	{
		u32 firstVertex, vertexCount;
		u32 firstIndex, indexCount; // indices count from firstVertex
		u32 texture; // kNoTexture = flat colour
		bool cutout;
	};
	struct BodyModel
	{
		std::vector<BodyVertex> vertices;
		std::vector<u16> indices;
		std::vector<BodyMesh> meshes;
	};
	struct Body
	{
		u32 slot; // below kMaxBodies, the caller's choice; the same thing keeps its slot
		int model;
		const float (*bones)[3][4]; // bind pose to world
		u32 boneCount; // at most kMaxBones
		bool player = false; // his body and what he holds: they do not shade his own hands and gun
	};
	static const u32 kMaxModels = 128, kMaxBodies = 128, kMaxBones = 64;
	static u32 PackUv(float u, float v);
	struct Prepared;
	// The slow half of adding a model; the only call that may run on another thread, while the tracer lives.
	std::shared_ptr<Prepared> PrepareModel(const BodyModel& model) const; // null = failed
	int AddModel(const std::shared_ptr<Prepared>& model); // -1 = no room
	void RemoveModel(int model); // no body may use it any more
	void FreeBody(u32 slot);
	bool SeesReflections() const; // the newest finished trace had something to do
	// Where to draw this frame's surfaces. False = failed; target null = every slot is busy, skip this frame.
	bool ReflectInput(u32 width, u32 height, ID3D11RenderTargetView*& target);
	bool Reflect(const ReflectView& view, const Body* bodies = nullptr, u32 bodyCount = 0); // after drawing them; false = failed
	bool CurrentReflection(Reflection& out); // once per frame, the newest one; DX11 then waits for it
	void ReleaseReflections();

	// Ray traced sun shadows (docs/rt_sun). Unlike the rest they belong to the frame they are used in: the rays run
	// while DX11 draws the shadow maps, and its graphics queue waits for them before the sun is lit (SunWait).
	struct SunView
	{
		float invView[4][4];
		float tangent[2];
		float jitter[2]; // in pixels
		Fvector toSun, toSunView; // in the world, and seen from the eye
		float spread; // half the sun's width at distance 1
		bool playerShadow = true;
		// for TraceLamp, where spread is half the lamp's width in metres; place and direction seen from the eye
		Fvector lamp{0, 0, 0}, lampDirection{0, 0, 1};
		float lampRange = 0.f;
		float lampCone = -1.f; // cosine of half its angle; -2 = it shines all around
		float lampNear = 0.f; // metres: things this close to it shade only with their front, see LampNear in sun_common.hlsli
		bool held = false; // it shades hands and gun
	};
	// bodies: as for Reflect, which then finds them ready and takes no list of its own.
	// First SunInput copies the G-buffer's positions (RGBA16F) to where the rays read them, and returns that copy: the caller turns
	// z below zero there for hands and gun. nullptr = failed. TraceSun needs SetDetail. False = none this frame, the shadow maps
	// have to do it all.
	ID3D11RenderTargetView* SunInput(ID3D11Texture2D* position);
	bool TraceSun(const SunView& view, const Body* bodies, u32 bodyCount);
	void SunWait();
	ID3D11Texture2D* SunShadow() const; // 1 = the sun is seen; changes with the size of the picture
	void ReleaseSun();
	// The same for lamps, fires and the player's flashlight (docs/rt_lamps/PLAN.md), all in one go. After TraceSun if there is a sun.
	// A view whose lampRange is 0 leaves its place empty.
	static const u32 kLampLayers = 4;
	bool TraceLamps(const SunView* views, u32 count, const Body* bodies, u32 bodyCount);
	void LampWait();
	ID3D11Texture2D* LampShadow() const; // two by two pictures of half the view's width and height, the first one upper left, the second to its right
	void ReleaseLamp();

	// Detailed room light (docs/rt_detail/PLAN.md): the share of the probes' light each place gets, and what comes from things close by, from one
	// short ray for every second pixel each way. Belongs to its frame like the sun shadows, and uses the same copy: SunInput, then
	// TraceSun if there is a sun, then TraceDetail. Only invView, tangent and jitter of the view count.
	bool TraceDetail(const SunView& view, const Body* bodies, u32 bodyCount);
	void DetailWait(); // before DX11 reads them
	ID3D11Texture2D* DetailLight() const; // half the picture: rgb light, a share of the probes' light
	ID3D11Texture2D* DetailAo() const;
	void ReleaseDetail();

	// Tracer rounds that give light (docs/rt_tracers/PLAN.md). SetStreaks once per frame before the first use, for TraceStreaks and Reflect.
	// TraceStreaks comes last of this frame's rays, with SunInput before them, as TraceDetail; it makes what it needs the first time.
	struct Streak // as the shaders read it, in the world
	{
		float tail[3], pad0, head[3], pad1, power[3], pad2; // power: linear light for each metre
	};
	static const u32 kMaxStreaks = 8;
	void SetStreaks(const Streak* list, u32 count);
	bool StreaksReady() const; // or failed for good
	bool TraceStreaks(const SunView& view, const Body* bodies, u32 bodyCount);
	void StreakWait();
	ID3D11Texture2D* StreakLight() const; // half the picture
	void ReleaseStreaks();

private:
	void ReleaseReflectSlots();
	struct Impl;
	Impl* m_impl = nullptr;
};

#endif
