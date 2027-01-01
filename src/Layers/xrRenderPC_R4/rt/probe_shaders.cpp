#include "stdafx.h"
#include "probe_shaders.h"

#ifdef XR_RT

namespace
{
struct ShaderEdit
{
	const char* anchor; // must occur exactly once
	bool before;
	const char* text;
};
#include "shaders/probe_d3d11_hlsl.h"

const char kSuffix[] = "@probe";
int s_creating = 0;
bool s_failed = false;

// null when every edit was made, else the anchor that is missing or not unique
const char* Apply(xr_string& text, const ShaderEdit* edits, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		const ShaderEdit& e = edits[i];
		const size_t at = text.find(e.anchor);
		if (at == xr_string::npos || text.find(e.anchor, at + 1) != xr_string::npos)
			return e.anchor;
		text.insert(e.before ? at : at + xr_strlen(e.anchor), e.text);
	}
	return nullptr;
}

struct FileEdits
{
	const char* file;
	const ShaderEdit* edits;
	size_t count;
	const ShaderEdit* other = nullptr; // for a version of the file the first ones do not fit
	size_t otherCount = 0;
};
// null when all edits of one of the two were made, else what is missing for the first
const char* Apply(xr_string& text, const FileEdits& f)
{
	const xr_string installed = text;
	const char* missing = Apply(text, f.edits, f.count);
	if (!missing || !f.other) return missing;
	text = installed;
	return Apply(text, f.other, f.otherCount) ? missing : nullptr;
}
const FileEdits kFiles[] = {
	{"hmodel.h", g_hmodel_hf2_edits, std::size(g_hmodel_hf2_edits), g_hmodel_edits, std::size(g_hmodel_edits)},
	{"atmos_sun_bounce.h", g_sun_bounce_edits, std::size(g_sun_bounce_edits)},
	{"screenspace_reflections.h", g_puddles_edits, std::size(g_puddles_edits)}, // from here on RT Reflections
	{"ssfx_water_ssr.ps", g_water_edits, std::size(g_water_edits), g_water_hf1_edits, std::size(g_water_hf1_edits)},
	{"ssfx_ssr_gloss.ps", g_gloss_edits, std::size(g_gloss_edits)},
	{"combine_1.ps", g_combine_calm_edits, std::size(g_combine_calm_edits), g_combine_edits, std::size(g_combine_edits)}, // light beams, and no moving light in dark places
	{"particle.vs", g_particle_edits, std::size(g_particle_edits)}, // smoke
	{"bodycam_gun_smoke.vs", g_gun_smoke_edits, std::size(g_gun_smoke_edits)}, // the gun's own, from the Bodycam patch
	{"accum_sun_near.ps", g_sun_near_hf2_edits, std::size(g_sun_near_hf2_edits), g_sun_near_edits, std::size(g_sun_near_edits)}, // sun shadows
	{"accum_sun_far.ps", g_sun_far_hf2_edits, std::size(g_sun_far_hf2_edits), g_sun_far_edits, std::size(g_sun_far_edits)},
	{"shadow.h", g_sun_map_edits, std::size(g_sun_map_edits), g_sun_map_hf1_edits, std::size(g_sun_map_hf1_edits)},
	{"accum_base.ps", g_lamp_edits, std::size(g_lamp_edits)}, // shadows of the flashlight, lamps and fires
	{"accum_omni_unshadowed.ps", g_lamp_open_edits, std::size(g_lamp_open_edits)}, // the same for lamps without a map
};

bool Fits(const FileEdits& f, LPCSTR feature, bool quiet)
{
	string_path path;
	xr_strconcat(path, ::Render->getShaderPath(), f.file);
	IReader* file = FS.r_open("$game_shaders$", path);
	if (!file)
	{
		if (!quiet) Msg("! [RT] %s is not installed. %s needs Atmospherics 2.69 for Screen Space Shaders 24", f.file, feature);
		return false;
	}
	xr_string text(static_cast<const char*>(file->pointer()), file->length());
	FS.r_close(file);
	const char* missing = Apply(text, f);
	if (missing && !quiet)
		Msg("! [RT] the installed %s is not one %s knows (no single \"%s\"). It needs Atmospherics 2.69 for Screen Space Shaders 24", f.file, feature, missing);
	return !missing;
}
} // namespace

bool probe_shaders::IsVariant(LPCSTR name) { return name && strstr(name, kSuffix); }

LPCSTR probe_shaders::BuiltIn(LPCSTR name)
{
	if (!xr_strcmp(name, "probe_resolve@probe")) return g_probe_resolve_hlsl;
	if (!xr_strcmp(name, "probe_sky@probe")) return g_probe_sky_hlsl;
	if (!xr_strcmp(name, "probe_cookie@probe")) return g_probe_cookie_hlsl;
	if (!xr_strcmp(name, "gun_mark@probe")) return g_gun_mark_hlsl;
	if (!xr_strcmp(name, "held_mark@probe")) return g_held_mark_hlsl;
	if (!xr_strcmp(name, "reflect_input@probe")) return g_reflect_input_hlsl;
	if (!xr_strcmp(name, "reflect_water@probe")) return g_reflect_water_hlsl;
	if (!xr_strcmp(name, "fog_combine@probe")) return g_fog_combine_hlsl;
	return nullptr;
}

LPCSTR probe_shaders::Rename(LPCSTR name, string_path& buffer)
{
	if (!s_creating || (xr_strcmp(name, "combine_1_nomsaa") && xr_strcmp(name, "scope_reference_capture") && !strstr(name, "accum_sun_near_nomsaa") && xr_strcmp(name, "accum_sun_far_nomsaa") &&
	                    xr_strcmp(name, "accum_spot_normal_nomsaa") && xr_strcmp(name, "accum_spot_fullsize_nomsaa") && xr_strcmp(name, "accum_spot_unshadowed_nomsaa") &&
	                    xr_strcmp(name, "accum_omni_normal_nomsaa") && xr_strcmp(name, "accum_omni_transluent_nomsaa") && xr_strcmp(name, "accum_omni_unshadowed_nomsaa") &&
	                    xr_strcmp(name, "ssfx_ssr") && xr_strcmp(name, "ssfx_ssr_gloss") && xr_strcmp(name, "ssfx_water_ssr")))
		return name;
	xr_strconcat(buffer, name, kSuffix);
	return buffer;
}

bool probe_shaders::PatchFile(LPCSTR file, const char* data, u32 size, xr_string& out)
{
	for (const FileEdits& f : kFiles)
	{
		if (_stricmp(file, f.file)) continue;
		out.assign(data, size);
		return !Apply(out, f); // Supported() has said why not before any variant is made
	}
	return false;
}

bool probe_shaders::Supported(bool quiet) { return Fits(kFiles[0], "Probe Light", quiet) && Fits(kFiles[1], "Probe Light", quiet); }
bool probe_shaders::ReflectionsSupported(bool quiet) { return Fits(kFiles[2], "RT Reflections", quiet) && Fits(kFiles[3], "RT Reflections", quiet) && Fits(kFiles[4], "RT Reflections", quiet); }

bool probe_shaders::FogSupported() { return Fits(kFiles[5], "The lit fog (r_rt_fog_weather)", false); }

bool probe_shaders::ParticlesSupported() { return Fits(kFiles[6], "Smoke lit by the room (r_rt_particles)", false); }
bool probe_shaders::SunSupported()
{
	const char what[] = "RT sun shadows (r_rt_sun)";
	return Fits(kFiles[8], what, false) && Fits(kFiles[9], what, false) && Fits(kFiles[10], what, false);
}
bool probe_shaders::LampSupported() { return Fits(kFiles[11], "RT lamp shadows (r_rt_lamps, r_rt_lamp_shadows)", false); }
bool probe_shaders::LampOpenSupported() { return Fits(kFiles[12], "RT shadows for lamps without one (r_rt_lamp_shadows_all)", false); }
bool probe_shaders::GunSmokeSupported() { return Fits(kFiles[7], "", true); }

u32 probe_shaders::Version()
{
	static const u32 version = [] {
		u32 crc = 0;
		for (const FileEdits& f : kFiles)
		{
			for (size_t i = 0; i < f.count; ++i) crc = crc32(f.edits[i].text, xr_strlen(f.edits[i].text), crc);
			for (size_t i = 0; i < f.otherCount; ++i) crc = crc32(f.other[i].text, xr_strlen(f.other[i].text), crc);
		}
		return crc;
	}();
	return version;
}

void probe_shaders::CompileFailed() { s_failed = true; }
bool probe_shaders::AnyFailed() { return s_failed; }
void probe_shaders::ClearFailed() { s_failed = false; }

probe_shaders::CreateScope::CreateScope() { ++s_creating; }
probe_shaders::CreateScope::~CreateScope() { --s_creating; }

#endif
