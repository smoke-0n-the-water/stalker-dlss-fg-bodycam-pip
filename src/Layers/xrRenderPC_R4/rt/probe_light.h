#pragma once

class CRenderTarget;
class light;
struct SPass;

// Probe Light (docs/probe_light, STEP1.md): ray traced indirect light from the sun and the sky, r_rt 1.
// Off (r_rt 0, the default) nothing exists: no scene, no video memory, and the stock shaders run.
// While it is on, one view at a time turns the probes into a screen texture (Resolve), and patched copies of the
// combine and sun shaders use it in place of the installed shaders' ambient light and sun bounce.
namespace probe_light
{
#ifdef XR_RT
bool Supported(); // the card, the driver and the installed shaders can run it; for the options menu
bool ReflectionsSupported(); // the same for RT Reflections
void OnFrame();  // at the start of the frame, before any view is drawn
bool Running(); // the scene is in video memory
bool NeuralBlocks(); // AMD's neural rendering is on: ray tracing waits, see neural_guard.h
void Release();  // level unload, device reset, exit
// true when this view uses the patched shaders this frame
bool Active(const CRenderTarget* target);
// before the combine: draws the view's probe light texture
void Resolve(CRenderTarget* target);
// constants of the patched combine, for the element that is set
void SetCombineConstants(const CRenderTarget* target);
const ref_shader& CombineShader();
const ref_shader& CaptureShader();
const ref_shader& SunShader();

// RT Reflections (docs/rt_reflections/STEP1.md), r_rt_reflections 1: water and puddles of the main view reflect the
// level outside the screen. true when this view's reflection shaders are the patched ones this frame
bool Reflecting(const CRenderTarget* target);
// The held gun, r_rt_gun 2: a stencil bit marks the gun and its sight, not the hands or the lens.
extern bool g_markGun; // true while the weapon HUD draws
void BeginGunMark(const CRenderTarget* target);
void MarkHudItem(u8 role); // before each HUD model
void StopGunMark(); // what draws from here on takes the mark away where it covers the gun
void DrawGunMark(CRenderTarget* target); // at the end of the G-buffer: turns the marks into a texture
const ref_shader& PuddleShader(); // the installed ssfx_ssr, its E[0] with the traced reflections
const ref_shader& WaterShader();  // the same for ssfx_water_ssr
void SetReflectionConstants();
void SetGlossConstants(); // for the gloss pass of PuddleShader
// after the puddle reflections, before the water is drawn: starts the trace a later frame shows
void TraceReflections(CRenderTarget* target, bool puddles);

// Light beams and haze (docs/rt_fog), r_rt_fog 1. true when this view gets them this frame, in place of the
// installed sun shafts
bool Fog(const CRenderTarget* target);
// Sun shadows (docs/rt_sun), r_rt_sun 1, needs the reflections' textures
void TraceView(CRenderTarget* target); // at the end of the G-buffer: this frame's rays start, for the sun and for r_rt_detail
// Detailed room light (docs/rt_detail/PLAN.md), r_rt_detail 1. true when this view has it this frame
bool Detail(const CRenderTarget* target);
bool SunRaysAlone(); // nobody needs the shadow maps of this frame, but for the grass
void SetSunConstants(const CRenderTarget* target); // for SunShader
// The player's flashlight (docs/rt_lamps/PLAN.md), r_rt_lamps 1, and the most important lamps and fires (STEP2.md), r_rt_lamp_shadows 1.
// Both need the reflections' textures. true when this light, or one of a lamp's six parts, takes its shadow in this view from the rays of
// this frame
bool LampRays(const CRenderTarget* target, const light* L);
const ref_shader& LampShader(const light* L);
void SetLampConstants(const light* L); // for LampShader
bool LampRaysAlone(const light* L); // nobody needs its shadow map of this frame, but for the grass
extern bool g_countLamps; // r_rt_debug: render_lights says what it drew
void CountLamps(u32 mapped, u32 maps, u32 unshadowed, float ms); // lamps with a shadow map, their maps, lamps without a shadow; CPU time of the maps
bool HasBeam(const CRenderTarget* target, const light* L); // and this lamp's beam is one of them, in place of the installed one
// Smoke, dust and debris (docs/rt_particles), r_rt_particles 1: around a list of sorted things. While it is on,
// CParticleEffect::Render asks for the lit vertex shader before each draw
bool BeginParticles(const CRenderTarget* target);
extern const SPass* g_particlePass; // of the thing that draws
void LightParticles(const shared_str& effect, const shared_str& texture, u8& glow);
void EndParticles();
void DrawFog(CRenderTarget* target); // over the finished picture, before the upscaler; also over the scope's
#else
inline bool Supported() { return false; }
inline bool ReflectionsSupported() { return false; }
inline void OnFrame() {}
inline bool Running() { return false; }
inline bool NeuralBlocks() { return false; }
inline void Release() {}
inline bool Active(const CRenderTarget*) { return false; }
inline void Resolve(CRenderTarget*) {}
inline void SetCombineConstants(const CRenderTarget*) {}
inline const ref_shader& CombineShader() { static const ref_shader none; return none; }
inline const ref_shader& CaptureShader() { return CombineShader(); }
inline const ref_shader& SunShader() { return CombineShader(); }
inline bool Reflecting(const CRenderTarget*) { return false; }
constexpr bool g_markGun = false;
inline void BeginGunMark(const CRenderTarget*) {}
inline void MarkHudItem(u8) {}
inline void StopGunMark() {}
inline void DrawGunMark(CRenderTarget*) {}
inline const ref_shader& PuddleShader() { return CombineShader(); }
inline const ref_shader& WaterShader() { return CombineShader(); }
inline void SetReflectionConstants() {}
inline void SetGlossConstants() {}
inline void TraceReflections(CRenderTarget*, bool) {}
inline bool Fog(const CRenderTarget*) { return false; }
inline void TraceView(CRenderTarget*) {}
inline bool Detail(const CRenderTarget*) { return false; }
inline bool SunRaysAlone() { return false; }
inline void SetSunConstants(const CRenderTarget*) {}
inline bool LampRays(const CRenderTarget*, const light*) { return false; }
inline const ref_shader& LampShader(const light*) { return CombineShader(); }
inline void SetLampConstants(const light*) {}
inline bool LampRaysAlone(const light*) { return false; }
constexpr bool g_countLamps = false;
inline void CountLamps(u32, u32, u32, float) {}
inline bool HasBeam(const CRenderTarget*, const light*) { return false; }
inline bool BeginParticles(const CRenderTarget*) { return false; }
static const SPass* g_particlePass = nullptr;
inline void LightParticles(const shared_str&, const shared_str&, u8&) {}
inline void EndParticles() {}
inline void DrawFog(CRenderTarget*) {}
#endif
} // namespace probe_light
