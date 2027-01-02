#include "stdafx.h"
#include "probe_light.h"
#include "neural_guard.h"
#include "../Dlss/DlssIntegration.h"

#ifdef XR_RT

#include <memory>
#include "probe_movers.h"
#include "probe_objects.h"
#include "probe_pictures.h"
#include "probe_scene.h"
#include "probe_shaders.h"
#include "probe_tracer.h"
#include "../r4_shader_warmup.h"
#include "../svp_alias.h"
extern ENGINE_API u32 g_rt_prepare_frame, g_rt_prepare_percent, g_rt_neural_frame; // xrEngine/Stats.cpp
#include "../../../xrEngine/IGame_Persistent.h"
#include "../../../xrEngine/Environment.h"
#include "../../xrRender/dxEnvironmentRender.h"
#include "../../xrRender/light.h"
#include "../../xrRender/rt_streaks.h"
#include "../../xrRender/FBasicVisual.h"
#include "../../xrRender/ResourceManager.h"
#include "../../xrRender/dxRenderDeviceRender.h"

extern ECORE_API int ps_r_rt;
extern ECORE_API float ps_r_rt_gi_strength;
extern ECORE_API float ps_r_rt_bounce;
extern ECORE_API int ps_r_rt_reflections;
extern ECORE_API float ps_r_rt_flashlight;
extern ECORE_API int ps_r_rt_gun;
extern ECORE_API float ps_r_rt_gun_shine;
extern ECORE_API float ps_r_rt_wet;
extern ECORE_API float ps_r_rt_puddle_ripples;
extern ECORE_API int ps_r_rt_tree_leaves;
extern ECORE_API int ps_r_rt_fog;
extern ECORE_API float ps_r_rt_fog_density;
extern ECORE_API int ps_r_rt_fog_weather;
extern ECORE_API float ps_r_rt_fog_lamps;
extern ECORE_API float ps_r_rt_fog_flashlight;
extern ECORE_API int ps_r_rt_particles;
extern ECORE_API int ps_r_rt_sun;
extern ECORE_API int ps_r_rt_detail;
extern ECORE_API int ps_r_rt_tracers;
extern ECORE_API float ps_r_rt_tracers_light;
extern ECORE_API float ps_r_rt_tracers_haze;
extern ECORE_API int ps_r_rt_lamps;
extern ECORE_API int ps_r_rt_lamp_shadows, ps_r_rt_lamp_shadows_all;
extern ECORE_API int ps_r_rt_tree_sway;
extern ECORE_API Fvector4 ps_ssfx_wind_trees;
static void MoveTrees(ProbeTracer& tracer);
extern ECORE_API Flags32 ps_actor_shadow_flags;
extern ECORE_API float ps_r_rt_sun_soft;
extern ECORE_API float ps_r_rt_sun_maps;
extern ECORE_API float ps_r_rt_particles_min;
extern ECORE_API float ps_r_rt_particles_lift;
extern Fvector4 ps_dev_param_8;
Fvector4 ssfx_jitter_now(); // Blender_Recorder_StandartBinding.cpp
void create_reference_capture_shader(ref_shader& shader); // svp_optics.cpp

namespace
{
const char kAtlas[] = "$user$probe_atlas", kAtlasDist[] = "$user$probe_dist", kAtlasTorch[] = "$user$probe_torch"; // the result slot in use
const char kLight[] = "$user$probe_light", kCover[] = "$user$probe_cover";    // the resolved view in use
const char kReflect[] = "$user$rt_refl", kReflectFrom[] = "$user$rt_refl_from"; // the traced reflections in use
const char kLamp[] = "$user$rt_lamp"; // the same of the flashlight's and the lamps'
const char kSun[] = "$user$rt_sun"; // this frame's traced sun shadows
const char kGunMark[] = "$user$rt_gun_mark"; // 1 = the held gun
const char kCookie[] = "$user$probe_cookie_from"; // the flashlight's texture
const char kFog[] = "$user$rt_fog", kFogRoom[] = "$user$rt_fog_room", kFogPicture[] = "$user$rt_fog_from"; // the traced grid, the light for the weather's fog, and a copy of the picture it is laid over
const char kDetail[] = "$user$rt_detail", kDetailAo[] = "$user$rt_detail_ao";
const char kStreaks[] = "$user$rt_streaks"; // the light of tracer rounds
const char kEnv0[] = "$user$probe_env0", kEnv1[] = "$user$probe_env1";

class ResolveBlender final : public IBlender
{
public:
	LPCSTR getComment() override { return "INTERNAL: Probe Light"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		static const LPCSTR passes[] = {"probe_resolve@probe", "probe_sky@probe", "probe_cookie@probe", "gun_mark@probe", "fog_combine@probe", "held_mark@probe"};
		if (C.iElement >= std::size(passes)) return;
		C.r_Pass("stub_screen_space", passes[C.iElement], FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_position", r2_RT_P);
		C.r_dx10Texture("s_probe_atlas", kAtlas);
		C.r_dx10Texture("s_probe_dist", kAtlasDist);
		C.r_dx10Texture("s_probe_torch", kAtlasTorch);
		C.r_dx10Texture("s_probe_cookie", kCookie);
		C.r_dx10Texture("s_rt_detail", kDetail);
		C.r_dx10Texture("s_rt_detail_ao", kDetailAo);
		C.r_dx10Texture("s_rt_streaks", kStreaks);
		C.r_dx10Texture("s_fog", kFog);
		C.r_dx10Texture("s_fog_picture", kFogPicture);
		C.r_dx10Texture("s_tonemap", r2_RT_luminance_cur);
		C.r_dx10Texture("env_s0", kEnv0);
		C.r_dx10Texture("env_s1", kEnv1);
		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
	}
};

// The surfaces that reflect, for the trace: element 0 the puddles and shiny surfaces, 1 the water.
class ReflectInputBlender final : public IBlender
{
public:
	LPCSTR getComment() override { return "INTERNAL: RT Reflections input"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		if (C.iElement > 1) return;
		if (C.iElement)
			C.r_Pass("water_regular", "reflect_water@probe", FALSE, FALSE, FALSE);
		else
			C.r_Pass("stub_screen_space", "reflect_input@probe", FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_position", r2_RT_P);
		C.r_dx10Texture("s_gloss_data", r2_RT_ssfx_temp3);
		C.r_dx10Texture("s_motion_vectors", r2_RT_ssfx_motion_vectors);
		C.r_dx10Texture("s_gun_held", kGunMark);
		C.r_dx10Sampler("smp_nofilter");
		C.r_End();
	}
};

// The installed ssfx_water_ssr.s, with the traced reflections bound as well.
class ReflectWaterBlender final : public IBlender
{
public:
	LPCSTR getComment() override { return "INTERNAL: RT Reflections water"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		if (C.iElement) return;
		C.r_Pass("water_regular", "ssfx_water_ssr", TRUE, TRUE, FALSE);
		C.r_dx10Texture("ssr_image", r2_RT_ssfx_water);
		C.r_dx10Texture("sky_s0", r2_T_sky0);
		C.r_dx10Texture("sky_s1", r2_T_sky1);
		C.r_dx10Texture("s_position", r2_RT_P);
		C.r_dx10Texture("s_rimage", "$user$generic_temp");
		C.r_dx10Texture("s_bluenoise", "fx\\blue_noise");
		C.r_dx10Texture("s_tonemap", r2_RT_luminance_cur);
		C.r_dx10Texture("s_rt_refl", kReflect);
		C.r_dx10Texture("s_rt_refl_from", kReflectFrom);
		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_linear");
		C.r_dx10Sampler("smp_nofilter");
		C.r_End();
	}
};

struct View
{
	ref_rt light, cover;
};

struct State
{
	ProbeTracer tracer;
	ProbeObjects objects;
	ProbeTracer::Result result{};
	int boundSlot = -1;
	u32 frame = u32(-1); // frame the result belongs to; other frames use the stock shaders
	ref_shader resolve, combine, capture, sun;
	ref_texture atlas, atlasDist, atlasTorch, light, cover, env0, env1;
	View views[2]; // main, PiP Scope

	// light beams and haze
	ref_texture fog, fogRoom, fogPicture;
	ref_rt fogPictureRt[3]; // main view, PiP Scope, its picture from before tone mapping
	ProbeTracer::Fog fogView{};
	// smoke
	struct SmokeConstants // rt_smoke in patches.py
	{
		Fvector eye; float pink;
		Fvector4 right, up;
		Fvector forward; float least;
		ProbeTracer::Lamp torch;
	};
	bool smokeOn = false, smokeFailed = false, torchLit = false;
	ref_vs smokeShader;
	ref_vs gunSmokeShader;
	ref_texture smoke, tonemap;
	ID3D11Buffer* smokeBuffer = nullptr;
	SmokeConstants smokeConstants{};
	u32 smokeDraws[7]{}, smokeSince = 0; // all, lit, glowing, other shaders; of the lit: adding light, gun smoke, in the scope
	bool smokeInScope = false;
	const ::light* torchBeam = nullptr; // the flashlight when its beam is traced this frame; only compared

	// sun shadows
	enum class Sun { Off, On, Unusable, NoTextures };
	Sun sunState = Sun::Off;
	ref_texture sunShadow;
	ID3D11Texture2D* sunBound = nullptr; // what sunShadow shows, only compared
	u32 sunFrame = 0; // the frame it belongs to

	// the flashlight's, lamps' and fires'
	enum class LampRays { Off, On, Unusable, NoTextures };
	LampRays lampState = LampRays::Off;
	ref_texture lampShadow;
	ID3D11Texture2D* lampBound = nullptr;
	u32 lampFrame = 0;
	struct { const ::light* L; float share; } lampOf[ProbeTracer::kLampLayers]{}; // whose they are, only compared; the first is the flashlight
	ref_shader lampPoint; // the installed shaders, patched: for lamps that shine all around,
	std::vector<std::pair<shared_str, ref_shader>> lampSpots; // and for each texture of the others
	std::vector<shared_str> lampWanted; // textures that need one
	ProbeShadowLamps shadowLamps;
	struct { u32 frames, mapped, maps, unshadowed; float ms, worst; } lampCount{};
	u32 lampCountSince = 0;
	u32 moversFrame = 0;

	// detailed room light
	bool detailOn = false;
	ref_texture detail, detailAo;
	ID3D11Texture2D* detailBound = nullptr; // what detail shows, only compared
	u32 detailFrame = 0;

	// tracer rounds
	bool streaksOn = false;
	ref_texture streakLight;
	ID3D11Texture2D* streakBound = nullptr;
	u32 streakFrame = 0;
	ProbeTracer::Streak streaks[ProbeTracer::kMaxStreaks]{};
	u32 streakCount = 0;

	// RT Reflections
	bool reflectOn = false, reflectGaveUp = false;
	ref_shader puddles, water, reflectInput;
	ref_texture reflect, reflectFrom, gunMark;
	ref_rt gunMarkRt;
	u32 gunMarkFrame = 0; // the frame it belongs to
	bool gunMarked = false; // the stencil holds marks
	bool gunAny = false; // at least one gun/optic HUD mesh was marked this frame
	ProbeTracer::Reflection reflection{}; // width 0 = none this frame
	int reflectSlot = -1;
	std::vector<u32> details, meshTextures; // of the scene, in main memory until reflections are turned on
	std::vector<ref_texture> textures;
	ProbePictures pictures; // of textures
	ProbeMovers movers;

	// what a surface under open sky receives, read back from the shaders' own ambient a few frames late
	static const u32 kSkyReads = 3;
	ref_rt sky;
	ID3D11Texture2D* skyRead[kSkyReads]{};
	bool skyPending[kSkyReads]{};
	u32 skyNext = 0;
	Fvector skyColor{0.f, 0.f, 0.f};

	// the flashlight's texture, shrunk by the graphics card and read back once for each texture
	static const u32 kCookieSize = 32;
	enum class Cookie { None, Wanted, Pending, Ready, Unusable };
	Cookie cookie = Cookie::None;
	shared_str cookieName;
	ref_texture cookieSource, cookieFrom;
	ref_rt cookieRt;
	ID3D11Texture2D* cookieRead = nullptr;
	std::vector<float> cookieLight; // brightness, linear
	Fvector cookieTint{1.f, 1.f, 1.f};
	ProbeTracer::Torch torch{};

	~State()
	{
		for (ID3D11Texture2D*& t : skyRead) _RELEASE(t);
		_RELEASE(cookieRead);
		_RELEASE(smokeBuffer);
		for (ref_texture* t : {&atlas, &atlasDist, &atlasTorch, &cookieFrom, &light, &cover, &env0, &env1, &reflect, &reflectFrom, &gunMark, &fog, &fogRoom, &fogPicture, &smoke, &sunShadow, &lampShadow, &detail, &detailAo, &streakLight})
			if (*t) (*t)->surface_set(nullptr);
	}
};
std::unique_ptr<State> s_state;
u32 s_neuralSince = 0; // when neural rendering began to keep ray tracing off, 0 = it does not
bool s_gaveUp = false; // failed since r_rt was turned on: do not try again every frame

float Linear(float c) { return c <= 0.04045f ? _max(c, 0.f) / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

// Drops every texture binding, so a target drawn in one pass can be read by the next.
constexpr u32 kGunBit = 0x80;

void Unbind()
{
	static ID3D11ShaderResourceView* const empty[24] = {};
	HW.pContext->PSSetShaderResources(0, 24, empty);
	RCache.Invalidate();
}

void GiveUp(const char* why)
{
	Msg("! [RT] Probe Light stays off: %s. Set r_rt 0 and 1 again to retry", why);
	probe_light::Release();
	s_gaveUp = true;
}

// true when the pass runs a patched shader; the stock one would silently show no Probe Light at all
bool Patched(const ref_shader& shader, u32 element)
{
	if (!shader || !shader->E[element] || shader->E[element]->passes.empty()) return false;
	const ref_pass& pass = shader->E[element]->passes[0];
	if (pass->ps && probe_shaders::IsVariant(*pass->ps->cName)) return true;
	Msg("! [RT] shader '%s' runs without the Probe Light edits", pass->ps ? *pass->ps->cName : "none");
	return false;
}

bool CreateShaders(State& s)
{
	probe_shaders::ClearFailed();
	const probe_shaders::CreateScope scope;
	CRenderTarget& main = *RImplementation.TargetMain;
	ResolveBlender blender;
	s.resolve.create(&blender, "probe_light");
	s.combine.create(main.b_combine, "r2\\combine");
	s.sun.create(main.b_accum_direct, "r3\\accum_direct");
	if (scope_svp_enabled) create_reference_capture_shader(s.capture);
	if (probe_shaders::AnyFailed() || !s.resolve || (scope_svp_enabled && !Patched(s.capture, 0))) return false;
	return Patched(s.combine, 0) && Patched(s.sun, SE_SUN_NEAR) && Patched(s.sun, SE_SUN_NEAR_MINMAX);
}

void UpdateSmoke(State& s)
{
	const bool wanted = ps_r_rt_particles && ps_r_rt_fog;
	if (!wanted) s.smokeFailed = false;
	if (wanted && !s.smokeFailed && !s.smokeShader)
	{
		if (probe_shaders::ParticlesSupported())
		{
			s.smokeShader = DEV->_CreateVS("particle@probe");
			probe_shaders::ClearFailed(); // Probe Light itself is fine
			CD3D11_BUFFER_DESC desc(sizeof(State::SmokeConstants), D3D11_BIND_CONSTANT_BUFFER);
			if (!s.smokeShader->vs)
				Msg("! [RT] smoke stays as it is: the patched particle.vs did not compile");
			else if (!s.smokeBuffer && SUCCEEDED(HW.pDevice->CreateBuffer(&desc, nullptr, &s.smokeBuffer)))
			{
				if (probe_shaders::GunSmokeSupported()) s.gunSmokeShader = DEV->_CreateVS("bodycam_gun_smoke@probe");
				probe_shaders::ClearFailed();
				if (s.gunSmokeShader && !s.gunSmokeShader->vs) s.gunSmokeShader = nullptr;
				Msg("* [RT] smoke takes the light around it, %s", s.gunSmokeShader ? "gun smoke too" : "gun smoke does not: its shader is not installed or not one we know");
			}
		}
		s.smokeFailed = !s.smokeBuffer;
		if (s.smokeFailed) s.smokeShader = s.gunSmokeShader = nullptr;
	}
	const bool on = wanted && !s.smokeFailed;
	if (on == s.smokeOn) return;
	s.smokeOn = on; // the grid starts afresh, with or without the light for the smoke: its old textures are about to be freed
	s.result.fog = s.result.fogRoom = s.result.smoke = nullptr;
	for (ref_texture* t : {&s.fog, &s.fogRoom, &s.smoke}) (*t)->surface_set(nullptr);
	s.boundSlot = -1;
	Unbind();
}

bool Start()
{
	if (RImplementation.o.dx10_msaa)
	{
		GiveUp("MSAA is on (r3_msaa)");
		return false;
	}
	if (!probe_shaders::Supported())
	{
		GiveUp("the installed shaders are not supported");
		return false;
	}
	CTimer timer;
	timer.Start();
	s_state = std::make_unique<State>();
	State& s = *s_state;
	if (!s.tracer.Create())
	{
		GiveUp("ray tracing could not start");
		return false;
	}
	{
		ProbeTracer::Scene scene;
		if (!CollectProbeScene(scene, s.textures) || !s.tracer.BuildScene(scene))
		{
			GiveUp("the level scene could not be built");
			return false;
		}
		s.details.swap(scene.details);
		s.meshTextures.swap(scene.meshTextures);
	}
	if (!CreateShaders(s))
	{
		GiveUp("a patched shader did not compile or is not in use");
		return false;
	}
	s.atlas.create(kAtlas);
	s.atlasDist.create(kAtlasDist);
	s.atlasTorch.create(kAtlasTorch);
	s.cookieFrom.create(kCookie);
	s.cookieRt.create("$user$probe_cookie", State::kCookieSize, State::kCookieSize, D3DFMT_A16B16G16R16F);
	s.light.create(kLight);
	s.cover.create(kCover);
	s.gunMark.create(kGunMark);
	s.fog.create(kFog);
	s.fogRoom.create(kFogRoom);
	s.fogPicture.create(kFogPicture);
	s.smoke.create("$user$rt_smoke_light");
	s.sunShadow.create(kSun);
	s.lampShadow.create(kLamp);
	s.detail.create(kDetail);
	s.streakLight.create(kStreaks);
	s.detailAo.create(kDetailAo);
	s.tonemap.create(r2_RT_luminance_cur);
	s.env0.create(kEnv0);
	s.env1.create(kEnv1);
	s.sky.create("$user$probe_sky", 1, 1, D3DFMT_A16B16G16R16F);
	D3D11_TEXTURE2D_DESC td{};
	td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_STAGING;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	for (ID3D11Texture2D*& t : s.skyRead)
		if (FAILED(HW.pDevice->CreateTexture2D(&td, nullptr, &t)))
		{
			GiveUp("out of video memory");
			return false;
		}
	td.Width = td.Height = State::kCookieSize;
	if (FAILED(HW.pDevice->CreateTexture2D(&td, nullptr, &s.cookieRead)))
	{
		GiveUp("out of video memory");
		return false;
	}
	Msg("* [RT] Probe Light on, started in %.0f ms", timer.GetElapsed_ms_f());
	return true;
}

enum class StencilMode { Off, GunOnly, SceneOnly };

void FullScreen(CRenderTarget* target, float width, float height, StencilMode stencil = StencilMode::Off, float depth = EPS_S)
{
	const float w = float(RenderScreenWidth()), h = float(RenderScreenHeight());
	target->set_viewport_size(HW.pContext, width, height);
	RCache.set_CullMode(CULL_NONE);
	if (stencil == StencilMode::GunOnly) // and take the bit away again: the lights use it
		RCache.set_Stencil(TRUE, D3DCMP_EQUAL, kGunBit, kGunBit, kGunBit, D3DSTENCILOP_KEEP, D3DSTENCILOP_ZERO, D3DSTENCILOP_KEEP);
	else if (stencil == StencilMode::SceneOnly) // skip sky pixels (stencil == 0) in probe_resolve
		RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
	else
		RCache.set_Stencil(FALSE);
	u32 offset = 0;
	ref_geom& quad = target->bus_quad();
	FVF::TL* v = static_cast<FVF::TL*>(RCache.Vertex.Lock(4, quad->vb_stride, offset));
	const u32 white = color_rgba(255, 255, 255, 255);
	v++->set(0.f, h, depth, 1.f, white, 0.f, 1.f);
	v++->set(0.f, 0.f, depth, 1.f, white, 0.f, 0.f);
	v++->set(w, h, depth, 1.f, white, 1.f, 1.f);
	v++->set(w, 0.f, depth, 1.f, white, 1.f, 0.f);
	RCache.Vertex.Unlock(4, quad->vb_stride);
	RCache.set_Geometry(quad);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

float HalfToFloat(u16 h)
{
	const int e = h >> 10 & 31;
	const float m = float(h & 1023) / 1024.f;
	const float v = e ? ldexpf(1.f + m, e - 15) : ldexpf(m, -14);
	return h & 0x8000 ? -v : v;
}

void StopReflections(State& s)
{
	if (!s.reflectOn) return;
	s.reflectOn = false;
	s.reflection = {};
	s.reflectSlot = -1;
	s.reflect->surface_set(nullptr);
	s.reflectFrom->surface_set(nullptr);
	Unbind();
	s.movers.Stop();
	s.pictures.Stop();
	s.tracer.ReleaseReflections();
	Msg("* [RT] reflections off");
}

bool ReflectionShadersFit(bool quiet)
{
	return RImplementation.o.ssfx_ssr && RImplementation.o.ssfx_water && !RImplementation.o.ssfx_ice && probe_shaders::ReflectionsSupported(quiet);
}

void GiveUpReflections(State& s, const char* why)
{
	Msg("! [RT] reflections stay off: %s. Set r_rt_reflections 0 and 1 again to retry", why);
	StopReflections(s);
	s.reflectGaveUp = true;
}

void UpdateReflections(State& s)
{
	if (!ps_r_rt_reflections)
	{
		StopReflections(s);
		s.reflectGaveUp = false;
		return;
	}
	if (s.reflectGaveUp) return;
	if (!s.reflectOn)
	{
		if (!ReflectionShadersFit(false))
		{
			GiveUpReflections(s, "the installed shaders are not supported");
			return;
		}
		s.reflect.create(kReflect);
		s.reflectFrom.create(kReflectFrom);
		s.reflectOn = true;
		if (!s.water) // the shaders stay for the next time it is turned on
		{
			const probe_shaders::CreateScope scope;
			ReflectInputBlender input;
			ReflectWaterBlender water;
			s.reflectInput.create(&input, "rt_reflect_input");
			s.water.create(&water, "rt_reflect_water");
			s.puddles.create(RImplementation.TargetMain->b_ssfx_ssr, "ssfx_ssr");
		}
		if (probe_shaders::AnyFailed() || !Patched(s.puddles, 0) || !Patched(s.puddles, 5) || !Patched(s.water, 0) || !Patched(s.reflectInput, 0) || !Patched(s.reflectInput, 1))
		{
			probe_shaders::ClearFailed(); // Probe Light itself is fine
			GiveUpReflections(s, "a patched shader did not compile or is not in use");
			return;
		}
		if (!s.tracer.SetDetail(s.details, s.meshTextures))
		{
			GiveUpReflections(s, "out of video memory");
			return;
		}
		s.pictures.Start(s.textures);
		RCache.Invalidate();
		Msg("* [RT] reflections on");
	}
	if (!s.tracer.CurrentReflection(s.reflection))
	{
		s.reflection = {};
		return;
	}
	if (s.reflection.slot != s.reflectSlot)
	{
		s.reflect->surface_set(s.reflection.color);
		s.reflectFrom->surface_set(s.reflection.from);
		s.reflectSlot = s.reflection.slot;
	}
}

void ReadSky(State& s)
{
	for (u32 i = 0; i < State::kSkyReads; ++i)
	{
		if (!s.skyPending[i]) continue;
		D3D11_MAPPED_SUBRESOURCE map{};
		if (HW.pContext->Map(s.skyRead[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map) != S_OK) continue;
		const u16* p = static_cast<const u16*>(map.pData);
		const Fvector c = {HalfToFloat(p[0]), HalfToFloat(p[1]), HalfToFloat(p[2])};
		HW.pContext->Unmap(s.skyRead[i], 0);
		s.skyPending[i] = false;
		if (_valid(c)) s.skyColor.set(clampr(c.x, 0.f, 100.f), clampr(c.y, 0.f, 100.f), clampr(c.z, 0.f, 100.f));
	}
}

// r_rt_lamps 3 and r_rt_lamp_shadows 3: which of the two shadows costs more, both in the same place. They take turns, 2 seconds each; the first half second
// of a turn is not counted. A pair of turns gives one difference. Frame generation has to be off, a frame cap hides the difference.
struct LampCompare
{
	static constexpr float kTurn = 2.f, kSettle = .5f;
	CTimer clock;
	bool running = false, maps = false, half = false; // half: the pair's first turn is done
	float turn = 0.f, sum = 0.f, first = 0.f;
	u32 frames = 0, pairs = 0;
	double rays = 0, map = 0, diff = 0, diff2 = 0;

	// Once a frame. true = this frame takes the shadow map.
	bool Next(bool lit, const char* what)
	{
		const float ms = running ? clock.GetElapsed_ms_f() : 0.f;
		clock.Start();
		if (!lit || ms > 100.f || !running) // the light is off, or a menu or a hitch: this pair is worth nothing
		{
			running = lit;
			maps = half = false;
			turn = sum = 0.f;
			frames = 0;
			return false;
		}
		turn += ms * .001f;
		if (turn > kSettle)
		{
			sum += ms;
			++frames;
		}
		if (turn < kTurn || !frames) return maps;
		const float average = sum / frames;
		if (half)
		{
			// rays, map, map, rays, ... so that a slow change of the scene counts for neither
			const double r = maps ? first : average, m = maps ? average : first, d = r - m;
			++pairs;
			rays += r;
			map += m;
			diff += d;
			diff2 += d * d;
			const double mean = diff / pairs, error = pairs > 1 ? sqrt(_max(0., diff2 / pairs - mean * mean) / (pairs - 1)) : 0.;
			Msg("* [RT] %s compared, %u turns each: rays %.2f ms a frame, shadow map %.2f ms; the rays take %+.2f ms (+- %.2f)", what, pairs, rays / pairs, map / pairs, mean, error);
		}
		else
		{
			first = average;
			maps = !maps;
		}
		half = !half;
		turn = sum = 0.f;
		frames = 0;
		return maps;
	}
} g_lampCompare, g_roomCompare;

shared_str TorchTexture(const ::light* L) { return L->s_spot_texture.size() ? L->s_spot_texture : shared_str("lights\\lights_spot01"); } // as s_accum_spot

const ref_shader* SpotShader(const State& s, const shared_str& texture)
{
	for (const auto& i : s.lampSpots)
		if (i.first == texture) return i.second ? &i.second : nullptr;
	return nullptr;
}

// Whether a lamp has its shader; if not, UpdateLamp makes it with the next frame.
bool LampReady(const ::light* L)
{
	State& s = *s_state;
	if (L->flags.type == IRender_Light::POINT) return !!s.lampPoint;
	const shared_str texture = TorchTexture(L);
	for (const auto& i : s.lampSpots)
		if (i.first == texture) return !!i.second;
	if (std::find(s.lampWanted.begin(), s.lampWanted.end(), texture) == s.lampWanted.end()) s.lampWanted.push_back(texture);
	return false;
}

int LampLayer(const State& s, const ::light* L)
{
	for (int i = 0; i < int(ProbeTracer::kLampLayers); ++i)
		if (s.lampOf[i].L && (s.lampOf[i].L == L || s.lampOf[i].L == L->m_parent)) return i;
	return -1;
}

// Turns the traced shadows of flashlight and lamps on and off, and makes the shaders.
void UpdateLamp(State& s)
{
	using Lamp = State::LampRays;
	const auto stop = [&s](Lamp state) {
		if (s.lampState == Lamp::On)
		{
			s.lampShadow->surface_set(nullptr);
			s.lampBound = nullptr;
			for (auto& i : s.lampOf) i = {};
			s.shadowLamps.Clear();
			Unbind();
			s.tracer.ReleaseLamp();
			s.lampPoint.destroy();
			s.lampSpots.clear();
			s.lampWanted.clear();
			Msg("* [RT] lamp shadows off");
		}
		s.lampState = state;
	};
	if (!ps_r_rt_lamps && !ps_r_rt_lamp_shadows) return stop(Lamp::Off);
	if (s.lampState == Lamp::Unusable) return;
	if (!s.reflectOn)
	{
		if (s.lampState != Lamp::NoTextures) Msg("! [RT] lamp shadows wait: they need r_rt_reflections 1 for the holes in leaves and fences");
		return stop(Lamp::NoTextures);
	}
	if (s.lampState != Lamp::On)
	{
		if (RImplementation.o.dx10_msaa || !probe_shaders::LampSupported())
		{
			s.lampState = Lamp::Unusable;
			return;
		}
		s.lampState = Lamp::On;
		Msg("* [RT] lamp shadows on");
		if (!ps_r_rt_fog || ps_r_rt_fog_flashlight <= 0.f) Msg("! [RT] without the traced beam of the flashlight (r_rt_fog 1, r_rt_fog_flashlight) its installed beam may need the full shadow map");
	}
	if (const ::light* L = ps_r_rt_lamps ? s.objects.Flashlight() : nullptr) LampReady(L);
	const bool point = ps_r_rt_lamp_shadows && !s.lampPoint;
	if (!point && s.lampWanted.empty()) return;
	const auto make = [](ref_shader& shader, IBlender* blender, LPCSTR name, LPCSTR texture) {
		{
			const probe_shaders::CreateScope scope;
			shader.create(blender, name, texture);
		}
		bool ok = !probe_shaders::AnyFailed();
		probe_shaders::ClearFailed(); // Probe Light itself is fine
		for (u32 e : {SE_L_UNSHADOWED, SE_L_NORMAL, SE_L_FULLSIZE, SE_L_TRANSLUENT}) ok = ok && Patched(shader, e);
		if (!ok) shader.destroy();
		return ok;
	};
	bool ok = !point || make(s.lampPoint, RImplementation.TargetMain->b_accum_point, "r2\\accum_point_s", nullptr);
	for (const shared_str& texture : s.lampWanted)
	{
		string256 path;
		s.lampSpots.emplace_back(texture, ref_shader());
		ok = ok && make(s.lampSpots.back().second, RImplementation.TargetMain->b_accum_spot, strconcat(sizeof(path), path, "r2\\accum_spot_", texture.c_str()), texture.c_str());
	}
	s.lampWanted.clear();
	if (ok) return;
	Msg("! [RT] lamps keep their shadow maps: a patched lamp shader did not compile or is not in use");
	stop(Lamp::Unusable);
}

// Where the flashlight stands and what it sends out this frame. false = not lit, or its texture is not here yet.
bool Flashlight(State& s)
{
	s.torchBeam = nullptr;
	const ::light* L = ps_r_rt_flashlight > 0.f || (ps_r_rt_fog && (ps_r_rt_fog_flashlight > 0.f || ps_r_rt_particles)) ? s.objects.Flashlight() : nullptr;
	if (!L) return false;
	const shared_str name = TorchTexture(L);
	if (s.cookie == State::Cookie::Pending)
	{
		D3D11_MAPPED_SUBRESOURCE map{};
		if (HW.pContext->Map(s.cookieRead, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map) != S_OK) return false;
		s.cookieLight.resize(State::kCookieSize * State::kCookieSize);
		Fvector sum{0.f, 0.f, 0.f};
		for (u32 y = 0; y < State::kCookieSize; ++y)
		{
			const u16* p = reinterpret_cast<const u16*>(static_cast<const u8*>(map.pData) + size_t(y) * map.RowPitch);
			for (u32 x = 0; x < State::kCookieSize; ++x, p += 4)
			{
				const Fvector c{HalfToFloat(p[0]), HalfToFloat(p[1]), HalfToFloat(p[2])};
				s.cookieLight[size_t(y) * State::kCookieSize + x] = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
				sum.add(c);
			}
		}
		HW.pContext->Unmap(s.cookieRead, 0);
		const float light = sum.x * 0.2126f + sum.y * 0.7152f + sum.z * 0.0722f;
		s.cookie = light > 0.f ? State::Cookie::Ready : State::Cookie::Unusable;
		if (light > 0.f) s.cookieTint.mul(sum, 1.f / light);
		s.torch.tangent = 0.f;
		if (light > 0.f)
			Msg("* [RT] flashlight: texture %s, %.0f degrees, %.0f m", s.cookieName.c_str(), rad2deg(L->cone), L->range);
		else
			Msg("! [RT] flashlight: its texture %s is black, no bounced light from it", s.cookieName.c_str());
	}
	if (name != s.cookieName)
	{
		s.cookieName = name;
		s.cookieSource.create(name.c_str());
		s.cookie = State::Cookie::Wanted; // DrawCookie
	}
	if (s.cookie != State::Cookie::Ready) return false;

	ProbeTracer::Torch& t = s.torch;
	const float tangent = tanf((L->cone + 0.0610865f) * 0.5f); // the projection of light::xform_calc, 3.5 degrees wider
	if (!(tangent > 0.f) || !_valid(L->position) || !_valid(L->direction) || !_valid(L->right)) return false;
	if (_abs(tangent - t.tangent) > 1e-4f)
	{
		t.tangent = tangent;
		if (!ProbeTracer::AimTorch(s.cookieLight.data(), State::kCookieSize, t))
		{
			t.tangent = 0.f;
			return false;
		}
	}
	const float range = L->range * 0.95f; // as in accum_spot
	t.position = L->position;
	t.invRangeSq = 1.f / (range * range);
	t.color.set(Linear(L->color.r) * s.cookieTint.x, Linear(L->color.g) * s.cookieTint.y, Linear(L->color.b) * s.cookieTint.z);
	t.direction.normalize(L->direction);
	t.up.crossproduct(t.direction, L->right);
	if (t.up.square_magnitude() < EPS) return false;
	t.up.normalize();
	t.right.crossproduct(t.up, t.direction);
	return _valid(t.color) != 0;
}

void DrawCookie(State& s, CRenderTarget* target)
{
	if (s.cookie != State::Cookie::Wanted) return;
	ID3DBaseTexture* surface = s.cookieSource->surface_get();
	if (!surface) return; // not loaded yet
	s.cookieFrom->surface_set(surface);
	_RELEASE(surface);
	target->u_setrt(s.cookieRt, 0, 0, 0);
	RCache.set_Element(s.resolve->E[2]);
	FullScreen(target, float(State::kCookieSize), float(State::kCookieSize));
	HW.pContext->CopyResource(s.cookieRead, s.cookieRt->pSurface);
	s.cookie = State::Cookie::Pending;
}

void DrawSky(State& s, CRenderTarget* target)
{
	if (s.skyPending[s.skyNext]) return; // the CPU has not read it yet
	const auto& env = *reinterpret_cast<dxEnvDescriptorMixerRender*>(&*g_pGamePersistent->Environment().CurrentEnv->m_pDescriptorMixer);
	for (int i = 0; i < 2; ++i)
	{
		if (!env.sky_r_textures_env[i].second) return;
		ID3DBaseTexture* surface = env.sky_r_textures_env[i].second->surface_get();
		ref_texture& slot = i ? s.env1 : s.env0;
		if (!slot->surface_is(surface)) slot->surface_set(surface);
		_RELEASE(surface);
	}
	target->u_setrt(s.sky, 0, 0, 0);
	RCache.set_Element(s.resolve->E[1]);
	target->combine_constants();
	FullScreen(target, 1.f, 1.f);
	HW.pContext->CopyResource(s.skyRead[s.skyNext], s.sky->pSurface);
	s.skyPending[s.skyNext] = true;
	s.skyNext = (s.skyNext + 1) % State::kSkyReads;
}
} // namespace

bool probe_light::Supported()
{
	static ID3D11Device* asked = nullptr; // the answer stays the same until the renderer starts again
	static bool answer = false;
	if (HW.pDevice && asked != HW.pDevice)
	{
		asked = HW.pDevice;
		answer = ProbeTracer::Supported() && probe_shaders::Supported(true);
	}
	return answer;
}

bool probe_light::Running() { return s_state != nullptr; }

bool probe_light::NeuralBlocks()
{
	bool usable, wanted, alive;
	dlss::NeuralRendering(usable, wanted, alive);
	return neural_guard::RayTracingWaits(usable, wanted, alive);
}

bool probe_light::ReflectionsSupported()
{
	static ID3D11Device* asked = nullptr;
	static bool answer = false;
	if (HW.pDevice && asked != HW.pDevice)
	{
		asked = HW.pDevice;
		answer = Supported() && ReflectionShadersFit(true);
	}
	return answer;
}

void probe_light::Release()
{
	g_rt_streaks_on = false;
	if (!s_state) return;
	s_state.reset();
	Unbind();
	Msg("* [RT] Probe Light off, scene released");
}

// Tracer rounds: those that give this view the most light. Also turns them on and off.
static void UpdateStreaks(State& s)
{
	const bool on = ps_r_rt_tracers != 0;
	g_rt_streaks_on = on;
	if (s.streaksOn != on)
	{
		s.streaksOn = on;
		if (!on)
		{
			s.streakLight->surface_set(nullptr);
			s.streakBound = nullptr;
			Unbind();
			s.tracer.ReleaseStreaks();
		}
		Msg("* [RT] tracer rounds %s", on ? "on" : "off");
	}
	s.streakCount = 0;
	struct Near { const RtStreak* s; float d; } near_[ProbeTracer::kMaxStreaks];
	if (on)
		for (const RtStreak& r : g_rt_streaks)
		{
			if (!_valid(r.tail) || !_valid(r.head)) continue;
			// from the eye to the closest spot of it
			const Fvector along = Fvector().sub(r.head, r.tail), to = Fvector().sub(Device.vCameraPosition, r.tail);
			const float at = clampr(to.dotproduct(along) / _max(along.square_magnitude(), 1e-6f), 0.f, 1.f);
			const float d = Device.vCameraPosition.distance_to(Fvector().mad(r.tail, along, at));
			if (d > 150.f) continue;
			u32 i = s.streakCount < ProbeTracer::kMaxStreaks ? s.streakCount++ : ProbeTracer::kMaxStreaks;
			while (i && near_[i - 1].d > d)
			{
				if (i < ProbeTracer::kMaxStreaks) near_[i] = near_[i - 1];
				--i;
			}
			if (i < ProbeTracer::kMaxStreaks) near_[i] = {&r, d};
		}
	for (u32 i = 0; i < s.streakCount; ++i)
	{
		const RtStreak& r = *near_[i].s;
		ProbeTracer::Streak& to = s.streaks[i];
		// The same light however long a frame takes: the shorter its way in it, the brighter each metre.
		const float power = 3.f * ps_r_rt_tracers_light * r.level / _max(r.tail.distance_to(r.head), 0.5f);
		to = {{r.tail.x, r.tail.y, r.tail.z}, 0.f, {r.head.x, r.head.y, r.head.z}, 0.f,
		      {Linear(color_get_R(r.color) / 255.f) * power, Linear(color_get_G(r.color) / 255.f) * power, Linear(color_get_B(r.color) / 255.f) * power}, 0.f};
	}
	s.tracer.SetStreaks(s.streaks, s.streakCount);
}

void probe_light::OnFrame()
{
	g_countLamps = ps_r_rt && ps_r_rt_debug;
	if (!ps_r_rt)
	{
		if (s_state) Release();
		s_gaveUp = false;
		s_neuralSince = 0;
		return;
	}
	if (NeuralBlocks())
	{
		if (s_state) Release();
		if (!s_neuralSince)
		{
			s_neuralSince = _max(Device.dwTimeGlobal, 1u);
			Msg("! [RT] ray tracing stays off while Neural Rendering is on (AMD). Turn Neural Rendering off to use it");
		}
		if (Device.dwTimeGlobal - s_neuralSince < 10000) g_rt_neural_frame = Device.dwFrame; // says so on the screen
		return;
	}
	s_neuralSince = 0;
	if (s_gaveUp || !RImplementation.b_loaded || !RImplementation.TargetMain) return;
	if (s_state && s_state->frame == Device.dwFrame) return; // a second view of this frame
	if (!s_state && !RImplementation.o.dx10_msaa && Supported())
	{
		u32 percent = 0;
		if (!shader_warmup_ray_tracing(percent)) // the game goes on without ray tracing until they are ready
		{
			g_rt_prepare_percent = percent;
			g_rt_prepare_frame = Device.dwFrame;
			return;
		}
	}
	if (!s_state && !Start()) return;

	if (probe_shaders::AnyFailed())
	{
		GiveUp("a patched shader did not compile");
		return;
	}
	State& s = *s_state;
	ReadSky(s);
	ProbeTracer::Light light{};
	light.sunDir.set(0.f, 1.f, 0.f);
	light.skyColor = s.skyColor;
	light.bounce = ps_r_rt_bounce;
	if (const auto* sun = static_cast<const ::light*>(RImplementation.Lights.sun_adapted._get()))
	{
		light.sunColor.set(Linear(sun->color.r), Linear(sun->color.g), Linear(sun->color.b));
		light.sunDir.invert(sun->direction);
		light.sun = ps_r2_ls_flags.test(R2FLAG_SUN) && light.sunDir.square_magnitude() > EPS && light.sunColor.magnitude() > EPS;
		if (light.sun) light.sunDir.normalize();
	}
	s.objects.Update(light);
	UpdateSmoke(s);
	const bool torch = Flashlight(s);
	s.torchLit = torch;
	if (torch && ps_r_rt_flashlight > 0.f) light.torch = &s.torch;
	light.torchStrength = ps_r_rt_flashlight;
	if (ps_r_rt_fog)
	{
		ProbeTracer::Fog& f = s.fogView;
		const auto& now = Device.matrices[0];
		Fmatrix eye;
		eye.invert(now.mView);
		f.right = eye.i;
		f.up = eye.j;
		f.forward = eye.k;
		f.tangent[0] = 1.f / now.mProject._11;
		f.tangent[1] = 1.f / now.mProject._22;
		f.density = ps_r_rt_fog_density;
		f.lamps = ps_r_rt_fog_lamps;
		f.torch = torch ? &s.torch : nullptr;
		f.torchStrength = ps_r_rt_fog_flashlight;
		f.particles = s.smokeOn;
		if (torch && ps_r_rt_fog_flashlight > 0.f) s.torchBeam = s.objects.Flashlight();
		if (_valid(f.tangent[0]) && _valid(f.tangent[1]) && f.tangent[0] > 0.f && f.tangent[1] > 0.f) light.fog = &f;
	}
	else if (s.result.fog) // about to be freed
	{
		s.result.fog = s.result.fogRoom = s.result.smoke = nullptr;
		s.fog->surface_set(nullptr);
		s.fogRoom->surface_set(nullptr);
		Unbind();
	}
	if (!s.tracer.Frame(Device.vCameraPosition, light))
	{
		GiveUp("the ray tracing queue stopped working");
		return;
	}
	UpdateStreaks(s);
	UpdateReflections(s);
	UpdateLamp(s);
	if (s.sunState == State::Sun::On || s.lampState == State::LampRays::On || s.detailOn || s.streakCount || (s.reflectOn && s.tracer.SeesReflections())) MoveTrees(s.tracer);
	if (!s.tracer.Current(s.result)) return; // nothing traced yet: this frame is stock
	if (s.result.slot != s.boundSlot)
	{
		s.atlas->surface_set(s.result.light);
		s.atlasDist->surface_set(s.result.distance);
		s.atlasTorch->surface_set(s.result.torch);
		s.fog->surface_set(s.result.fog);
		s.fogRoom->surface_set(s.result.fogRoom);
		s.smoke->surface_set(s.result.smoke);
		s.boundSlot = s.result.slot;
	}
	s.frame = Device.dwFrame;
}

bool probe_light::Active(const CRenderTarget* target)
{
	return s_state && s_state->frame == Device.dwFrame && target && (target == RImplementation.TargetMain || target == RImplementation.TargetSVP);
}

void probe_light::Resolve(CRenderTarget* target)
{
	if (!Active(target)) return;
	PIX_EVENT(probe_light_resolve);
	State& s = *s_state;
	const bool main = target == RImplementation.TargetMain;
	View& view = s.views[main ? 0 : 1];
	const u32 w = target->rt_Position->dwWidth, h = target->rt_Position->dwHeight;
	if (view.light && (view.light->dwWidth != w || view.light->dwHeight != h))
	{
		view.light.destroy();
		view.cover.destroy();
	}
	if (!view.light)
	{
		view.light.create(main ? "$user$probe_view_light" : "$user$probe_view_light$svp", w, h, D3DFMT_A16B16G16R16F);
		view.cover.create(main ? "$user$probe_view_cover" : "$user$probe_view_cover$svp", w, h, D3DFMT_A8R8G8B8);
	}

	Unbind();
	if (main)
	{
		DrawSky(s, target);
		DrawCookie(s, target);
	}
	const bool cullSky = !RImplementation.o.dx10_msaa && target->u_SceneDepth() != nullptr;
	if (cullSky)
	{
		// Match probe_resolve.hlsl's default sky output so stencil-skipped sky pixels hold identical values.
		const float skyLight[4] = {0.f, 0.f, 0.f, 1.f};
		const float skyCover[4] = {0.f, 0.f, 1.f, 1.f};
		HW.pContext->ClearRenderTargetView(view.light->pRT, skyLight);
		HW.pContext->ClearRenderTargetView(view.cover->pRT, skyCover);
	}
	target->u_setrt(view.light, view.cover, ref_rt(), cullSky ? target->u_SceneDepth() : nullptr);
	RCache.set_Element(s.resolve->E[0]);
	RCache.set_c("probe_grid0", s.result.grid[0]);
	RCache.set_c("probe_grid1", s.result.grid[1]);
	const bool detail = Detail(target);
	if (detail) s.tracer.DetailWait(); // the graphics card waits, not we
	RCache.set_c("probe_detail", detail ? 1.f : 0.f, s.skyColor.x, s.skyColor.y, s.skyColor.z);
	const bool streaks = main && s.streakFrame == Device.dwFrame && ps_r_rt_gi_strength > 0.01f;
	if (streaks) s.tracer.StreakWait();
	RCache.set_c("probe_streaks", streaks ? 1.f / ps_r_rt_gi_strength : 0.f, 0.f, 0.f, 0.f);
	RCache.set_c("probe_torch", s.result.torch ? 1.f : 0.f, ps_r_rt_gun ? 1.f : 0.f, 0.f, 0.f);
	FullScreen(target, float(w), float(h), cullSky ? StencilMode::SceneOnly : StencilMode::Off);
	if (cullSky) RCache.set_Stencil(FALSE);

	svp_alias_to_target(s.light, view.light);
	svp_alias_to_target(s.cover, view.cover);
}

void probe_light::SetCombineConstants(const CRenderTarget* target)
{
	RCache.set_c("probe_light_params", ps_r_rt_gi_strength, ps_r_rt_gun ? 1.f : 0.f, Detail(target) ? float(ps_r_rt_detail) : 0.f, 0.f);
	const ProbeTracer::Reflection& r = s_state->reflection;
	const bool rays = ps_r_rt_gun > 1 && r.width && Reflecting(target) && s_state->gunMarkFrame == Device.dwFrame;
	RCache.set_c("gun_refl_params", rays ? float(r.width) : 0.f, float(r.height), ps_r_rt_reflections > 1 ? 1.f : 0.f, ps_r_rt_gun_shine);
	const ProbeTracer::Result& t = s_state->result;
	bool room = ps_r_rt_fog_weather && Fog(target);
	if (room)
	{
		static const bool fits = probe_shaders::FogSupported(); // else the installed fog stays
		room = fits;
	}
	RCache.set_c("fog_room_right", t.fogRight.x, t.fogRight.y, t.fogRight.z, room ? 1.f : 0.f);
	RCache.set_c("fog_room_up", t.fogUp);
	RCache.set_c("fog_room_forward", t.fogForward);
}

bool probe_light::Fog(const CRenderTarget* target)
{
	return ps_r_rt_fog && s_state && s_state->frame == Device.dwFrame && s_state->result.fog && ps_dev_param_8.x < 1.f &&
	       (target == RImplementation.TargetMain ? !Device.m_SecondViewport.IsSVPFrame() : Device.true_pip_on && target == RImplementation.TargetSVP); // night vision keeps other things in the picture's colours
}

// The wind as ssfx_wind_setup in screenspace_wind.h works it out from the engine's constants, so rays and picture agree.
static void MoveTrees(ProbeTracer& tracer)
{
	ProbeTracer::Wind w;
	w.on = ps_r_rt_tree_sway != 0;
	const CEnvironment& env = g_pGamePersistent->Environment();
	const float angle = PI_DIV_2 - env.CurrentEnv->wind_direction;
	w.direction[0] = _cos(angle);
	w.direction[1] = _sin(angle);
	w.speed = _max(ps_ssfx_wind_trees.w, clampr(env.CurrentEnv->wind_velocity * 0.001f, 0.f, 1.f));
	w.sqrtSpeed = clampr(_sqrt(w.speed * 1.66f), 0.f, 1.f);
	w.anim[0] = env.wind_anim.x;
	w.anim[1] = env.wind_anim.y;
	w.anim[2] = env.wind_anim.z;
	w.branchSpeed = ps_ssfx_wind_trees.x;
	w.trunkSpeed = ps_ssfx_wind_trees.y;
	w.bend = ps_ssfx_wind_trees.z;
	tracer.MoveTrees(w, Device.vCameraPosition);
}

bool probe_light::Detail(const CRenderTarget* target)
{
	return s_state && s_state->detailOn && s_state->detailFrame == Device.dwFrame && target == RImplementation.TargetMain;
}

static bool DetailWanted(State& s)
{
	if (s.detailOn == (ps_r_rt_detail != 0)) return s.detailOn;
	s.detailOn = ps_r_rt_detail != 0;
	if (!s.detailOn)
	{
		s.detail->surface_set(nullptr);
		s.detailAo->surface_set(nullptr);
		s.detailBound = nullptr;
		Unbind();
		s.tracer.ReleaseDetail();
		RImplementation.rmNormal();
		Msg("* [RT] detailed room light off");
		return false;
	}
	Msg("* [RT] detailed room light on");
	return true;
}

// Also turns them on and off. false = no rays for the sun this frame.
static bool SunWanted(State& s, const ::light* sun)
{
	const auto stop = [&s](State::Sun state) {
		if (s.sunState == State::Sun::On)
		{
			s.sunShadow->surface_set(nullptr);
			s.sunBound = nullptr;
			Unbind();
			s.tracer.ReleaseSun();
			RImplementation.rmNormal();
			Msg("* [RT] sun shadows off");
		}
		s.sunState = state;
	};
	if (!ps_r_rt_sun)
	{
		stop(State::Sun::Off);
		return false;
	}
	if (s.sunState == State::Sun::Unusable) return false;
	if (!s.reflectOn)
	{
		if (s.sunState != State::Sun::NoTextures) Msg("! [RT] sun shadows wait: they need r_rt_reflections 1 for the holes in leaves and fences");
		stop(State::Sun::NoTextures);
		return false;
	}
	if (s.sunState != State::Sun::On)
	{
		if (!probe_shaders::SunSupported() || !Patched(s.sun, SE_SUN_FAR))
		{
			s.sunState = State::Sun::Unusable;
			return false;
		}
		s.sunState = State::Sun::On;
		Msg("* [RT] sun shadows on");
		if (!ps_r_rt_fog) Msg("! [RT] with r_rt_fog 0 the installed sun shafts need the full shadow maps, so sun shadows save nothing");
	}
	return sun && ps_r2_ls_flags.test(R2FLAG_SUN) && sun->direction.square_magnitude() >= EPS && _max(sun->color.r, _max(sun->color.g, sun->color.b)) > EPS;
}

void probe_light::TraceView(CRenderTarget* target)
{
	if (!s_state || target != RImplementation.TargetMain) return;
	State& s = *s_state;
	const auto* sun = static_cast<const ::light*>(RImplementation.Lights.sun_adapted._get());
	const bool shadows = SunWanted(s, sun), detail = DetailWanted(s);
	const bool lamps = s.lampState == State::LampRays::On, main = Active(target) && !Device.m_SecondViewport.IsSVPFrame();
	const ::light* lamp = lamps && ps_r_rt_lamps ? s.objects.Flashlight() : nullptr;
	if (lamp && (!SpotShader(s, TorchTexture(lamp)) || !_valid(lamp->position) || !_valid(lamp->direction))) lamp = nullptr;
	if (ps_r_rt_lamps != 3) g_lampCompare = {};
	else if (g_lampCompare.Next(lamp != nullptr, "flashlight")) lamp = nullptr;
	bool room = lamps && ps_r_rt_lamp_shadows && main;
	if (ps_r_rt_lamp_shadows != 3) g_roomCompare = {};
	else if (g_roomCompare.Next(room, "lamps and fires")) room = false;
	if (room)
	{
		static const bool open = probe_shaders::LampOpenSupported();
		s.shadowLamps.Update(ps_r_rt_lamp_shadows_all && open, LampReady);
	}
	else
		s.shadowLamps.Clear();
	bool any = lamp != nullptr;
	for (u32 i = 0; i < ProbeShadowLamps::kMost; ++i) any |= s.shadowLamps.Slots()[i].L != nullptr;
	const bool streaks = s.streaksOn && (s.streakCount || !s.tracer.StreaksReady()); // made before the first shot
	if ((!shadows && !detail && !any && !streaks) || !main) return;
	PIX_EVENT(rt_view_rays);
	ProbeTracer::SunView view{};
	Fmatrix eye;
	eye.invert(Device.mView);
	CopyMemory(view.invView, &eye, sizeof(eye));
	view.tangent[0] = 1.f / Device.mProject._11;
	view.tangent[1] = 1.f / Device.mProject._22;
	const float w = float(target->rt_Position->dwWidth), h = float(target->rt_Position->dwHeight);
	const Fvector4 jitter = ssfx_jitter_now();
	view.jitter[0] = jitter.x * w * .5f;
	view.jitter[1] = -jitter.y * h * .5f;
	if (shadows)
	{
		view.toSun.invert(sun->direction);
		view.toSun.normalize();
		Device.mView.transform_dir(view.toSunView, view.toSun);
	}
	view.spread = 0.00465f * ps_r_rt_sun_soft; // the sun is 0.53 degrees wide
	view.playerShadow = ps_actor_shadow_flags.test(1);
	static const std::vector<ProbeTracer::Body> none; // people need the reflections' textures
	if (s.reflectOn)
	{
		s.movers.Update(s.tracer, s.pictures, shadows || any || streaks);
		s.moversFrame = Device.dwFrame;
	}
	const auto& bodies = s.reflectOn ? s.movers.Bodies() : none;
	ID3D11RenderTargetView* input = s.tracer.SunInput(static_cast<ID3D11Texture2D*>(target->rt_Position->pSurface));
	if (input && !RImplementation.o.dx10_msaa)
	{
		// rmNear keeps hands and gun nearer than 0.02 in the depth buffer, and nothing else gets there
		Unbind();
		target->u_setrt(u32(w), u32(h), input, nullptr, nullptr, target->u_SceneDepth());
		RCache.set_Element(s.resolve->E[5]);
		RCache.set_Z(TRUE);
		RCache.set_ZFunc(D3DCMP_GREATER);
		FullScreen(target, w, h, StencilMode::Off, 0.02f);
		Unbind();
		target->phase_scene_begin();
		RImplementation.rmNormal();
	}
	if (shadows && s.tracer.TraceSun(view, bodies.data(), u32(bodies.size())))
	{
		if (s.sunBound != s.tracer.SunShadow())
		{
			s.sunBound = s.tracer.SunShadow();
			s.sunShadow->surface_set(s.sunBound); // keeps the old one alive until here, so a new one is never at its address
		}
		s.sunFrame = Device.dwFrame;
	}
	if (any)
	{
		static_assert(ProbeShadowLamps::kMost + 1 == ProbeTracer::kLampLayers, "the flashlight's place and one for each lamp");
		ProbeTracer::SunView views[ProbeTracer::kLampLayers];
		for (u32 i = 0; i < ProbeTracer::kLampLayers; ++i)
		{
			const auto* slot = i ? &s.shadowLamps.Slots()[i - 1] : nullptr;
			const ::light* L = slot ? slot->L : lamp;
			ProbeTracer::SunView& from = views[i];
			from = view;
			from.lampRange = 0.f;
			s.lampOf[i] = {L, slot ? slot->share : 1.f};
			if (!L) continue;
			const bool spot = L->flags.type == IRender_Light::SPOT;
			Device.mView.transform_tiny(from.lamp, L->position);
			from.lampRange = L->range * 0.95f; // as in accum_spot and accum_point
			if (spot)
			{
				Device.mView.transform_dir(from.lampDirection, L->direction);
				from.lampDirection.normalize();
				const float half = tanf((L->cone + 0.0610865f) * 0.5f) * 1.4142f; // to the corners of its picture, see Flashlight
				from.lampCone = 1.f / _sqrt(1.f + half * half);
			}
			else
			{
				from.lampDirection.set(0.f, 0.f, 0.f);
				from.lampCone = -2.f;
			}
			if (slot)
			{
				from.spread = spot ? 0.04f : 0.05f; // a bulb or a small flame
				from.lampNear = 1.f;
				from.held = true;
			}
			else
			{
				from.spread = 0.015f; // the glass of a flashlight is about 3 cm wide
				from.playerShadow = false; // it is on him
			}
		}
		if (s.tracer.TraceLamps(views, ProbeTracer::kLampLayers, bodies.data(), u32(bodies.size())))
		{
			if (s.lampBound != s.tracer.LampShadow())
			{
				s.lampBound = s.tracer.LampShadow();
				s.lampShadow->surface_set(s.lampBound);
			}
			s.lampFrame = Device.dwFrame;
		}
	}
	if (detail && s.tracer.TraceDetail(view, bodies.data(), u32(bodies.size())))
	{
		if (s.detailBound != s.tracer.DetailLight())
		{
			s.detailBound = s.tracer.DetailLight();
			s.detail->surface_set(s.detailBound);
			s.detailAo->surface_set(s.tracer.DetailAo());
		}
		s.detailFrame = Device.dwFrame;
	}
	if (streaks && s.tracer.TraceStreaks(view, bodies.data(), u32(bodies.size())))
	{
		if (s.streakBound != s.tracer.StreakLight())
		{
			s.streakBound = s.tracer.StreakLight();
			s.streakLight->surface_set(s.streakBound);
		}
		s.streakFrame = Device.dwFrame;
	}
}

bool probe_light::SunRaysAlone()
{
	// the installed sun shafts and the PiP Scope still look walls up in the maps
	return s_state && s_state->sunState == State::Sun::On && s_state->sunFrame == Device.dwFrame && Fog(RImplementation.TargetMain) &&
	       !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive());
}

void probe_light::SetSunConstants(const CRenderTarget* target)
{
	State& s = *s_state;
	const bool rays = s.sunState == State::Sun::On && s.sunFrame == Device.dwFrame && target == RImplementation.TargetMain;
	if (rays) s.tracer.SunWait(); // the graphics card waits, not we
	// the maps then have nothing the rays do not have, but for the grass
	const bool noMaps = rays && !psDeviceFlags2.test(rsGrassShadow);
	RCache.set_c("rt_sun_params", rays ? 1.f : 0.f, rays ? ps_r_rt_sun_maps : 1.f, rays && ps_r_rt_sun > 1 ? 1.f : 0.f, noMaps ? 1.f : 0.f);
}

bool probe_light::LampRays(const CRenderTarget* target, const ::light* L)
{
	return s_state && s_state->lampState == State::LampRays::On && s_state->lampFrame == Device.dwFrame && target == RImplementation.TargetMain && LampLayer(*s_state, L) >= 0;
}

const ref_shader& probe_light::LampShader(const ::light* L)
{
	return L->flags.type == IRender_Light::SPOT ? *SpotShader(*s_state, TorchTexture(L)) : s_state->lampPoint; // LampReady, or there are no rays
}

void probe_light::SetLampConstants(const ::light* L)
{
	s_state->tracer.LampWait(); // the graphics card waits, not we
	const auto& picture = RImplementation.TargetMain->rt_Position;
	const u32 w = (picture->dwWidth + 1) / 2, h = (picture->dwHeight + 1) / 2;
	const int layer = LampLayer(*s_state, L);
	RCache.set_c("rt_lamp_params", s_state->lampOf[layer].share, (layer ? ps_r_rt_lamp_shadows : ps_r_rt_lamps) == 2 ? 1.f : 0.f, float(w - 1), float(h - 1)); // zw its last pixel
	RCache.set_c("rt_lamp_place", float((layer & 1) * w), float((layer >> 1) * h), 0.f, 0.f);
}

bool probe_light::LampRaysAlone(const ::light* L)
{
	// the installed beam and the PiP Scope still look things up in the map
	return LampRays(RImplementation.TargetMain, L) && s_state->lampOf[LampLayer(*s_state, L)].share >= 1.f && (!L->flags.bVolumetric || HasBeam(RImplementation.TargetMain, L)) &&
	       !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive());
}

bool probe_light::g_countLamps = false;

void probe_light::CountLamps(u32 mapped, u32 maps, u32 unshadowed, float ms)
{
	if (!s_state) return;
	auto& c = s_state->lampCount;
	static u32 last = 0;
	static float sum = 0.f; // render_lights runs twice a frame
	if (last != Device.dwFrame)
	{
		c.worst = _max(c.worst, sum);
		sum = 0.f;
		++c.frames;
		last = Device.dwFrame;
	}
	sum += ms;
	c.mapped += mapped;
	c.maps += maps;
	c.unshadowed += unshadowed;
	c.ms += ms;
	if (Device.dwTimeGlobal - s_state->lampCountSince < 5000) return;
	s_state->lampCountSince = Device.dwTimeGlobal;
	const float n = float(c.frames);
	Msg("* [RT] lamps in view: %.1f with shadow maps (%.1f maps), %.1f without a shadow; drawing the maps CPU %.3f ms average, %.3f ms worst", c.mapped / n, c.maps / n, c.unshadowed / n, c.ms / n, c.worst);
	c = {};
}

bool probe_light::HasBeam(const CRenderTarget* target, const ::light* L)
{
	// The six parts of a lamp that shines all around have always kept their installed beams as well. Those need the whole shadow map.
	if (L->m_parent && ps_r_rt_lamp_shadows) L = L->m_parent;
	return Fog(target) && (L == s_state->torchBeam || (ps_r_rt_fog_lamps > 0.f && s_state->objects.Uses(L)));
}

const SPass* probe_light::g_particlePass = nullptr;

bool probe_light::BeginParticles(const CRenderTarget* target)
{
	if (!ps_r_rt_particles || !Fog(target)) return false;
	State& s = *s_state;
	if (!s.smokeOn || !s.result.smoke || !s.tonemap->get_SRView()) return false;
	if (ps_r_rt_debug && Device.dwTimeGlobal - s.smokeSince >= 5000)
	{
		const u32* n = s.smokeDraws;
		Msg("* [RT] smoke: %u draws, %u take the light, %u glow by their name, %u cover with a shader of their own, the rest add light or distort; of the lit %u add light, %u are gun smoke, %u are in the scope", n[0], n[1], n[2], n[3], n[4], n[5], n[6]);
		std::memset(s.smokeDraws, 0, sizeof(s.smokeDraws));
		s.smokeSince = Device.dwTimeGlobal;
	}
	s.smokeInScope = target != RImplementation.TargetMain;
	State::SmokeConstants c{};
	c.eye = s.result.fogEye;
	c.pink = float(ps_r_rt_particles - 1); // 0 = off, 1 = pink, 2 = the light alone
	c.right = s.result.fogRight;
	c.up = s.result.fogUp;
	c.up.w = ps_r_rt_particles_lift;
	c.forward.set(s.result.fogForward.x, s.result.fogForward.y, s.result.fogForward.z);
	c.least = ps_r_rt_particles_min;
	if (s.torchLit) c.torch = ProbeTracer::TorchLamp(s.torch);
	if (std::memcmp(&c, &s.smokeConstants, sizeof(c)))
	{
		s.smokeConstants = c;
		HW.pContext->UpdateSubresource(s.smokeBuffer, 0, nullptr, &c, 0, 0);
	}
	// Bind VS SRVs (slots 100-101) and CB (slot 13) once for the entire particle pass instead of per draw call.
	ID3D11ShaderResourceView* const views[2] = {s.smoke->get_SRView(), s.tonemap->get_SRView()};
	HW.pContext->VSSetShaderResources(100, 2, views);
	HW.pContext->VSSetConstantBuffers(13, 1, &s.smokeBuffer);
	return true;
}

// Most of what is drawn over its background is smoke, dust, leaves or blood. Some of it is fire or light all the same.
static bool Glows(LPCSTR effect, LPCSTR texture)
{
	const auto leaf = [](LPCSTR path) { LPCSTR cut = strrchr(path, '\\'); return cut ? cut + 1 : path; };
	const auto any = [](LPCSTR name, std::initializer_list<LPCSTR> parts) {
		for (LPCSTR part : parts)
			if (strstr(name, part)) return true;
		return false;
	};
	string_path name;
	xr_strcpy(name, leaf(texture));
	xr_strlwr(name);
	if (any(name, {"tracer", "explosion_flash", "flash_", "fire", "flame", "spark", "candle", "flare", "anomaly", "teleport", "star"})) return true;
	if (!any(name, {"smoke"}) && any(name, {"boom", "expl"})) return true;
	xr_strcpy(name, leaf(effect));
	xr_strlwr(name);
	return !any(name, {"dust", "smoke", "dirt"}) && any(name, {"spark", "flame", "glow"});
}

// Of what adds light only plain smoke takes it: anomalies, artefacts and the like glow with the same textures.
static bool PlainSmoke(LPCSTR effect, LPCSTR texture)
{
	string_path path, name;
	xr_strcpy(path, effect);
	xr_strlwr(path);
	LPCSTR cut = strrchr(texture, '\\');
	xr_strcpy(name, cut ? cut + 1 : texture);
	xr_strlwr(name);
	bool smoke = false;
	for (LPCSTR part : {"smoke", "dust", "steam", "fog_"}) smoke |= strstr(name, part) != nullptr;
	for (LPCSTR part : {"anomal", "semitone", "artefact", "zones", "generator", "monster", "psi_", "blowout", "crommcruac", "glow", "light", "spark", "flash", "fire", "flame", "electr", "plasma"})
		if (strstr(path, part) || strstr(name, part)) return false;
	return smoke;
}

void probe_light::LightParticles(const shared_str& effect, const shared_str& texture, u8& glow)
{
	const SPass& pass = *g_particlePass;
	State& s = *s_state;
	++s.smokeDraws[0];
	const bool adds = pass.state->bus_add_source == SState::bus_add_alpha;
	if ((!adds && !pass.state->bus_alpha_blend) || !pass.ps || !pass.vs || strstr(*pass.ps->cName, "distort")) return; // a pure glow, or shifts the picture
	const bool gun = !adds && s.gunSmokeShader && !xr_strcmp(pass.vs->source, "bodycam_gun_smoke");
	if (!gun && xr_strcmp(pass.vs->source, "particle")) // its cName ends in the skinning mode of whatever was loaded before
	{
		if (!adds) ++s.smokeDraws[3];
		return;
	}
	if (!glow) glow = gun || (effect.size() && texture.size() && (adds ? PlainSmoke(*effect, *texture) : !Glows(*effect, *texture))) ? 1 : 2;
	if (!adds || glow == 1) ++s.smokeDraws[glow];
	if (glow > 1) return;
	s.smokeDraws[4] += adds;
	s.smokeDraws[5] += gun;
	s.smokeDraws[6] += s.smokeInScope;
	RCache.set_VS(gun ? s.gunSmokeShader : s.smokeShader); // the next thing sets its own again
}

void probe_light::EndParticles()
{
	g_particlePass = nullptr;
	ID3D11ShaderResourceView* const none[2] = {};
	HW.pContext->VSSetShaderResources(100, 2, none);
}

void probe_light::DrawFog(CRenderTarget* target)
{
	if (!Fog(target)) return;
	PIX_EVENT(rt_light_beams);
	State& s = *s_state;
	const auto draw = [&](ref_rt& picture, ref_rt& copy, LPCSTR name, float raw) {
		D3D11_TEXTURE2D_DESC d{};
		static_cast<ID3D11Texture2D*>(picture->pSurface)->GetDesc(&d);
		if (copy && (copy->dwWidth != d.Width || copy->dwHeight != d.Height || copy->fmt != picture->fmt)) copy.destroy();
		if (!copy) copy.create(name, d.Width, d.Height, picture->fmt);
		Unbind();
		HW.pContext->CopyResource(copy->pSurface, picture->pSurface);
		svp_alias_to_target(s.fogPicture, copy);
		target->u_setrt(picture, 0, 0, nullptr);
		RCache.set_Element(s.resolve->E[4]);
		RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
		RCache.set_c("fog_right", s.result.fogRight);
		RCache.set_c("fog_up", s.result.fogUp);
		const Fvector4& f = s.result.fogForward;
		RCache.set_c("fog_forward", f.x, f.y, f.z, ps_r_rt_fog > 1 ? 1.f : 0.f);
		RCache.set_c("fog_raw", raw, 0.f, 0.f, 0.f);
		RCache.set_c("fog_streaks", ps_r_rt_tracers_haze > 0.f ? float(s.streakCount) : 0.f, 0.01f * ps_r_rt_tracers_haze, 0.f, 0.f);
		for (u32 i = 0; i < s.streakCount; ++i)
		{
			const ProbeTracer::Streak& r = s.streaks[i];
			RCache.set_ca("fog_streak_tail", i, r.tail[0], r.tail[1], r.tail[2], 0.f);
			RCache.set_ca("fog_streak_head", i, r.head[0], r.head[1], r.head[2], 0.f);
			RCache.set_ca("fog_streak_power", i, r.power[0], r.power[1], r.power[2], 0.f);
		}
		FullScreen(target, float(d.Width), float(d.Height));
		RCache.set_ColorWriteEnable();
		Unbind();
	};
	const bool main = target == RImplementation.TargetMain;
	draw(target->rt_Generic_0, s.fogPictureRt[main ? 0 : 1], main ? "$user$rt_fog_picture" : "$user$rt_fog_picture$svp", 0.f);
	if (!main && target->scope_reference_capture_begin()) // what the lens shows with the scope effects on
	{
		draw(target->rt_scope_reference_raw, s.fogPictureRt[2], "$user$rt_fog_picture_raw", RImplementation.TargetMain->scope_reference_packet.toneMapInputGamma);
		target->SetActive(true);
	}
	target->u_setrt(target->rt_Generic_0, 0, 0, target->u_SceneDepth());
}

const ref_shader& probe_light::CombineShader() { return s_state->combine; }
const ref_shader& probe_light::SunShader() { return s_state->sun; }

const ref_shader& probe_light::CaptureShader()
{
	State& s = *s_state;
	if (!s.capture)
	{
		// the scope was turned on after Probe Light
		const probe_shaders::CreateScope scope;
		create_reference_capture_shader(s.capture);
	}
	return s.capture;
}

bool probe_light::Reflecting(const CRenderTarget* target)
{
	return s_state && s_state->reflectOn && s_state->frame == Device.dwFrame && target == RImplementation.TargetMain && !Device.m_SecondViewport.IsSVPFrame();
}

const ref_shader& probe_light::PuddleShader() { return s_state->puddles; }
const ref_shader& probe_light::WaterShader() { return s_state->water; }

void probe_light::SetReflectionConstants()
{
	const ProbeTracer::Reflection& r = s_state->reflection;
	Fmatrix viewProj;
	CopyMemory(&viewProj, r.view.viewProj, sizeof(viewProj));
	RCache.set_c("rt_refl_vp", viewProj);
	RCache.set_c("rt_refl_params", float(r.width), float(r.height), ps_r_rt_reflections > 1 ? 1.f : 0.f, ps_r_rt_puddle_ripples);
}

void probe_light::SetGlossConstants()
{
	RCache.set_c("rt_wet_params", ps_r_rt_wet, ps_r_rt_reflections > 1 ? 0.6f : 0.f, ps_r_rt_puddle_ripples, 0.f);
	if (ps_r_rt_debug > 1)
		g_pGamePersistent->Environment().wetness_factor = 1.f;
	static u32 next = 0;
	if (ps_r_rt_debug && Device.dwTimeGlobal >= next)
	{
		next = Device.dwTimeGlobal + 5000;
		const auto& env = g_pGamePersistent->Environment();
		Msg("* [RT] weather: ground %.0f %% wet, rain %.2f%s, r_rt_wet %.2f", env.wetness_factor * 100.f, env.CurrentEnv->rain_density, env.m_paused ? " (held by the weather editor)" : "", ps_r_rt_wet);
	}
}

bool probe_light::g_markGun = false;

void probe_light::BeginGunMark(const CRenderTarget* target)
{
	g_markGun = ps_r_rt_gun > 1 && Reflecting(target) && !RImplementation.o.dx10_msaa;
	if (s_state) s_state->gunAny = false;
}

void probe_light::MarkHudItem(u8 role)
{
	// hands in front of the gun take the mark away again
	const bool gun = role == IDSGraphManager::hud_primary_item || role == IDSGraphManager::hud_optic;
	if (gun && s_state) s_state->gunAny = true;
	RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, gun ? kGunBit | 1 : 1, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
}

void probe_light::StopGunMark()
{
	if (!g_markGun) return;
	MarkHudItem(IDSGraphManager::hud_unknown);
	g_markGun = false;
	s_state->gunMarked = s_state->gunAny;
}

void probe_light::DrawGunMark(CRenderTarget* target)
{
	if (!s_state || !s_state->gunMarked || target != RImplementation.TargetMain) return;
	PIX_EVENT(rt_gun_mark);
	State& s = *s_state;
	s.gunMarked = false;
	const u32 w = target->rt_Position->dwWidth, h = target->rt_Position->dwHeight;
	if (s.gunMarkRt && (s.gunMarkRt->dwWidth != w || s.gunMarkRt->dwHeight != h)) s.gunMarkRt.destroy();
	if (!s.gunMarkRt) s.gunMarkRt.create("$user$rt_gun_mark_view", w, h, D3DFMT_L8);
	Unbind();
	const FLOAT nothing[4] = {};
	HW.pContext->ClearRenderTargetView(s.gunMarkRt->pRT, nothing);
	target->u_setrt(s.gunMarkRt, ref_rt(), ref_rt(), target->u_SceneDepth());
	RCache.set_Element(s.resolve->E[3]);
	FullScreen(target, float(w), float(h), StencilMode::GunOnly);
	svp_alias_to_target(s.gunMark, s.gunMarkRt);
	s.gunMarkFrame = Device.dwFrame;
	target->phase_scene_begin();
	RImplementation.rmNormal();
}

void probe_light::TraceReflections(CRenderTarget* target, bool puddles)
{
	if (!Reflecting(target)) return;
	auto& waters = RImplementation.GMBase.RGraph.mapWater;
	if (!puddles && waters.empty()) return;
	PIX_EVENT(rt_reflections_input);
	State& s = *s_state;
	const float w = float(target->rt_Position->dwWidth), h = float(target->rt_Position->dwHeight);
	// half the render size, but never more rays than 1280 x 720
	const float scale = _max(2.f, _sqrt(w * h / (1280.f * 720.f)));
	const u32 width = _max(u32(w / scale), 1u), height = _max(u32(h / scale), 1u);
	ID3D11RenderTargetView* input = nullptr;
	if (width != s.reflection.width || height != s.reflection.height)
	{
		if (s.reflectSlot >= 0) // the old size is about to be freed
		{
			s.reflect->surface_set(nullptr);
			s.reflectFrom->surface_set(nullptr);
			s.reflection = {};
			s.reflectSlot = -1;
		}
		Unbind();
	}
	if (!s.tracer.ReflectInput(width, height, input))
	{
		GiveUpReflections(s, "the reflection pictures could not be made");
		return;
	}
	if (!input) return;

	Unbind();
	const FLOAT nothing[4] = {};
	HW.pContext->ClearRenderTargetView(input, nothing);
	target->u_setrt(width, height, input, nullptr, nullptr, nullptr);
	const float texel = w / float(width);
	if (puddles)
	{
		RCache.set_Element(s.reflectInput->E[0]);
		RCache.set_c("reflect_input", texel, s.gunMarkFrame == Device.dwFrame ? 1.f : 0.f, ps_r_rt_puddle_ripples, 0.f);
		FullScreen(target, float(width), float(height));
	}
	if (!waters.empty())
	{
		target->set_viewport_size(HW.pContext, float(width), float(height));
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);
		for (auto& item : waters)
		{
			RCache.set_Element(s.reflectInput->E[1]);
			RCache.set_xform_world(*item.pMatrix);
			RCache.set_c("reflect_input", texel, 0.f, 0.f, 0.f);
			item.pVisual->Render(1.f);
		}
		RCache.set_xform_world(Fidentity);
	}
	target->u_setrt(target->rt_Generic_0, 0, 0, nullptr); // the input is no target any more
	target->set_viewport_size(HW.pContext, float(RenderScreenWidth()), float(RenderScreenHeight()));

	const auto& now = Device.matrices[0];
	ProbeTracer::ReflectView view;
	Fmatrix viewProj, invView;
	viewProj.mul(now.mProject, now.mView);
	invView.invert(now.mView);
	CopyMemory(view.viewProj, &viewProj, sizeof(view.viewProj));
	CopyMemory(view.invView, &invView, sizeof(view.invView));
	view.tangent[0] = 1.f / now.mProject._11;
	view.tangent[1] = 1.f / now.mProject._22;
	view.leaves = ps_r_rt_tree_leaves != 0;
	s.pictures.Update(s.tracer);
	if (s.moversFrame != Device.dwFrame) s.movers.Update(s.tracer, s.pictures, false); // else the sun shadows had them already
	s.moversFrame = Device.dwFrame;
	const auto& bodies = s.movers.Bodies();
	if (!s.tracer.Reflect(view, bodies.data(), u32(bodies.size()))) GiveUpReflections(s, "the trace could not start");
}

#endif
