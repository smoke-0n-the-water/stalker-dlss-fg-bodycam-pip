#pragma once

// Pixel shaders of Probe Light and RT Reflections, and the vertex shader of smoke. A shader named "<name>@probe" is a second copy of the installed
// <name>.ps, compiled with a few installed files edited in memory (shaders/patches.py); "probe_resolve@probe",
// "probe_sky@probe", "reflect_input@probe" and "reflect_water@probe" come from the engine. The files on disk and the stock copies are never touched.
namespace probe_shaders
{
#ifdef XR_RT
bool IsVariant(LPCSTR name);
// the engine's own source for a variant, or null when it is an installed file
LPCSTR BuiltIn(LPCSTR name);
// the name a blender's pixel shader gets while variants are being created (CreateScope), else the name itself
LPCSTR Rename(LPCSTR name, string_path& buffer);
// edits a shader file of a variant; false = this file is not one of ours, use the installed text
bool PatchFile(LPCSTR file, const char* data, u32 size, xr_string& out);
// true when the installed headers still have every place the edits need; says in the log what is missing
bool Supported(bool quiet = false);
bool ReflectionsSupported(bool quiet = false); // the same for RT Reflections
bool FogSupported(); // the weather's fog of the light beams; says why not
bool ParticlesSupported(); // smoke; says why not
bool SunSupported(); // ray traced sun shadows; says why not
bool LampSupported(); // ray traced shadows of the flashlight and of lamps; says why not
bool LampOpenSupported(); // of lamps without a shadow map; says why not
bool GunSmokeSupported(); // false as well when it is not installed
u32 Version();         // changes with the edits, part of the cache check
void CompileFailed();  // a variant did not compile: Probe Light stays off
bool AnyFailed();
void ClearFailed();

struct CreateScope
{
	CreateScope();
	~CreateScope();
};
#else
inline bool IsVariant(LPCSTR) { return false; }
inline LPCSTR BuiltIn(LPCSTR) { return nullptr; }
inline LPCSTR Rename(LPCSTR name, string_path&) { return name; }
inline bool PatchFile(LPCSTR, const char*, u32, xr_string&) { return false; }
inline u32 Version() { return 0; }
inline void CompileFailed() {}
#endif
} // namespace probe_shaders
