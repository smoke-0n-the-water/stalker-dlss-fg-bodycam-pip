#include "stdafx.h"
#include <process.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "../../xrCore/ShaderSourceCRC.h"
#include "../../xrCore/perf_slow_event.h"
#include "../xrRender/svp_console.h"
#include "../../xrEngine/x_ray.h"
#include "r4_shader_compile_screen.h"
#include "r4_shader_warmup.h"
#include "gp_compat_patcher.h"
#include "svp_glass_mirror_patcher.h"
#include "rt/probe_light.h"
#include "rt/probe_shaders.h"

// The loader snapshots shader sources, includes, defines and cache paths before starting
// workers. Workers compile only that snapshot; the render thread consumes their bytecode
// through shader_compile. Pixel shaders that ignore skinning share bytecode across the
// engine's skinning-specific cache names.

namespace
{
// The blenders whose shaders warm up (their .s files name them): the 3DSS sight materials, which compile when
// a weapon's HUD model first loads; with PiP, the lens glue (EnsureScopeShaders) and the Reference image passes,
// which compile on the first frame or aim. A blender that is not installed adds nothing.
const LPCSTR sight_blenders[] = { "models_scope_reticle", "models_scope_reticle_precise", "models_reflex_reticle",
	"models_reflex_reticle_3db", "models_reflex_reticle_simple", "models_reflex_reticle_simple_3db", "models_reflex_lens",
	"models_scope_glass", "models_scope_glass_deferred", "models_transparent_hud" };
const LPCSTR pip_blenders[] = { "scope_color_write", "scope_depth_write", "svp_distort_stamp", "svp_taa_stamp", "svp_lens_stencil",
	"svp_lens_stencil_glass", "scope_glass_fallback", "scope_reference_reticle", "scope_reference_reticle_deferred",
	"scope_reticle_emission", "scope_glass_fallback_emission", "scope_reference_reticle_emission",
	"scope_reference_reticle_deferred_emission", "scope_reference_capture_light", "scope_debug", "svp_nearblur", "svp_nearblur_z",
	"svp_nearblur_tile", "svp_nearblur_dilate", "scope_reference_mesh", "scope_reference_tonemap", "scope_reference_glyph",
	"scope_reference_filter", "scope_reference_sky", "scope_reference_sky_check",
	"scope_reference_fog", "scope_reference_fog_blur", "scope_reference_distortion", "scope_reference_volumetric",
	"scope_reference_particle_display", "scope_reference_particle_baseline", "scope_reference_particle_resolve",
	"scope_reference_weapon_dof", "scope_reference_weapon_dof_blur" };
// The lens glass shading (svp_optics.cpp), with or without PiP: the main render target probes all four at device
// creation and waits for them, and each takes tens of seconds, so they are the first jobs.
const LPCSTR glass_pixel_shaders[] = { "models_scope_glass_shade", "models_scope_glass_shade_nvg",
	"models_scope_glass_shade_image", "models_scope_glass_shade_edge" };
// pixel shaders of PiP passes whose blenders are built in C++: the Reference capture (svp_reference_renderer.inl),
// the Reference sky wrapper (svp_reference_sky.inl), the lens glass composition (svp_optics.cpp, v0.7.7) and the
// scope reflection capture (scope_vslr_renderer.cpp)
const LPCSTR pip_pixel_shaders[] = { "scope_reference_capture", "scope_glass_compose", "scope_glass_compose_nvg",
	"scope_vslr_resolve", "scope_vslr_sphere", "scope_vslr_mirror", "scope_vslr_light", "scope_vslr_sky2",
	"scope_reference_sky2" };
// The ray tracing copies probe_shaders::Rename and BuiltIn make, the slowest first. The Reference capture only with PiP.
const LPCSTR ray_tracing_pixel_shaders[] = { "combine_1_nomsaa@probe", "accum_sun_near_nomsaa_nominmax@probe",
	"accum_sun_near_nomsaa_minmax@probe", "accum_sun_far_nomsaa@probe", "accum_spot_normal_nomsaa@probe",
	"accum_spot_fullsize_nomsaa@probe", "accum_spot_unshadowed_nomsaa@probe", "accum_omni_normal_nomsaa@probe",
	"accum_omni_transluent_nomsaa@probe", "accum_omni_unshadowed_nomsaa@probe", "ssfx_water_ssr@probe", "ssfx_ssr@probe",
	"reflect_input@probe", "ssfx_ssr_gloss@probe", "fog_combine@probe", "probe_resolve@probe", "probe_sky@probe",
	"probe_cookie@probe", "gun_mark@probe", "held_mark@probe", "reflect_water@probe" };

// what _CreatePS and _CreateVS pass to shader_compile
constexpr DWORD warmup_flags = D3D10_SHADER_PACK_MATRIX_ROW_MAJOR;
constexpr LPCSTR warmup_entry = "main";
// The shaders the last boot asked for: written to appdata at the first frame after boot, read back at the next device
// creation; without one the copy shipped with the shaders serves (a fresh install). One per line: type (ps, vs, gs,
// cs), skinning mode, name. It names files only, so a mod's changed source still compiles fresh, a missing file is
// skipped and a shader the boot newly needs compiles as before and joins the next list.
constexpr LPCSTR boot_list_file = "shader_boot_list.ltx";

struct WarmupJob
{
	xr_string name;
	xr_string type; // ps, vs, gs or cs: the file extension and the cache folder's
	xr_string entry = warmup_entry; // _CreateVS picks main_vs_2_0 / main_vs_1_1 when the source has one (v0.7.7)
	xr_vector<char> source;
	u32 source_crc = 0;
	LPCSTR target = nullptr;
	CRender::ShaderCompileOptions options; // the defines point into it, so a job never moves
	xr_vector<xr_string> cache_files; // the source ignores the skinning mode: one name for each
	ID3DBlob* blob = nullptr;
	bool ray_tracing = false; // its includes are the edited ones, where there are any
	bool compile = true; // false: the bytecode came from the cache under another name
	bool reported = false;
	HANDLE done = nullptr;
	~WarmupJob()
	{
		_RELEASE(blob);
		if (done)
			CloseHandle(done);
	}
};

struct ShaderWarmup
{
	std::vector<std::unique_ptr<WarmupJob>> jobs; // fixed while the workers run
	xr_map<xr_string, xr_vector<char>> includes; // by the lower-case name a source includes it with
	xr_map<xr_string, xr_string> edited_includes; // the ones the ray tracing copies see instead
	std::atomic<u32> next{ 0 };
	xr_vector<HANDLE> workers;
	// start, stop and every take hold it whole, so a take never sees jobs being built or deleted; the workers
	// never take it
	std::mutex lock;
	// the jobs were chosen for svp and options; finish frees them, and the cache files then hold their bytecode
	bool running = false;
	bool background = false; // ray tracing was turned on in play: the workers run beside the game, nothing waits for them
	std::atomic<u32> finished{ 0 }; // jobs done, for the compile screen
	struct BootShader
	{
		xr_string type, name;
		int skinning;
		bool operator==(const BootShader& other) const { return type == other.type && name == other.name && skinning == other.skinning; }
	};
	xr_vector<BootShader> boot_requests; // what this boot asked shader_compile for, in order
	bool boot_list_saved = false;
	int svp = 0; // scope_svp_enabled the jobs were chosen for
	xr_string options; // the compile options' cache name the jobs were named with
} warmup;

// whether a text names a skinning define of shader_compile_options: SKIN_NONE, SKIN_0 to SKIN_4. Others are not about
// the skinning mode: SKIN_COLOR, or the SKIN_TINT_G of a header about human skin (pbr_skin.h)
bool names_skinning(const xr_vector<char>& text)
{
	static const char define[] = "SKIN_";
	for (auto at = text.begin(); (at = std::search(at, text.end(), define, define + 5)) != text.end();)
	{
		at += 5;
		if (at != text.end() && ((*at >= '0' && *at <= '4') || (text.end() - at >= 4 && !strncmp(&*at, "NONE", 4))))
			return true;
	}
	return false;
}

// The files a source may include, as the engine's includer finds them; conditional includes too, so the set covers
// every branch. skinned: some file of the closure mentions the skinning defines.
void gather_includes(const char* data, size_t size, xr_set<xr_string>& closure, bool& skinned)
{
	const char* cursor = data;
	const char* const end = data + size;
	while (cursor < end)
	{
		const char* line = cursor;
		while (cursor < end && *cursor != '\n' && *cursor != '\r')
			++cursor;
		const xr_string text(line, u32(cursor - line));
		while (cursor < end && (*cursor == '\n' || *cursor == '\r'))
			++cursor;
		const size_t hash = text.find_first_not_of(" \t");
		if (hash == xr_string::npos || text[hash] != '#' || text.find("#include", hash) == xr_string::npos)
			continue;
		const size_t open = text.find('"', hash);
		const size_t close = open == xr_string::npos ? open : text.find('"', open + 1);
		if (close == xr_string::npos)
			continue;
		string_path name;
		xr_strcpy(name, text.substr(open + 1, close - open - 1).c_str());
		xr_strlwr(name);
		if (!closure.insert(name).second)
			continue;
		auto known = warmup.includes.find(name);
		if (known == warmup.includes.end())
		{
			string_path path;
			strconcat(sizeof(path), path, RImplementation.getShaderPath(), name);
			IReader* file = FS.r_open("$game_shaders$", path);
			if (!file)
				file = FS.r_open("$game_shaders$", name);
			LPCSTR const built_in = file ? nullptr : atmos_compat_virtual_include(name);
			if (!file && !built_in)
				continue;
			std::string text = file ? std::string(static_cast<const char*>(file->pointer()), file->length()) : std::string(built_in);
			if (file)
			{
				FS.r_close(file);
				atmos_compat_patch_header(name, text); // as the includer in r4.cpp does
				if (!xr_strcmp(name, "scope_glass_shading.h"))
					svp_classic_mirror_patch_header(text);
			}
			known = warmup.includes.emplace(name, xr_vector<char>()).first;
			known->second.assign(text.begin(), text.end());
		}
		const xr_vector<char>& include = known->second;
		skinned = skinned || names_skinning(include);
		gather_includes(include.data(), include.size(), closure, skinned);
	}
}

// the cache file shader_compile reads and writes for this shader, as it builds the name
void cache_file_name(string_path& file_name, LPCSTR name, LPCSTR type, LPCSTR sh_name)
{
	string_path file;
	strconcat(sizeof(file), file, "shaders_cache\\r4\\", name, ".", type, "\\", sh_name);
	FS.update_path(file_name, "$app_data_root$", file);
}

// whether a cache file is for this source (its first word); shader_compile checks the rest when it reads it
bool cache_holds(LPCSTR file_name, u32 source_crc)
{
	IReader* file = FS.exist(file_name) ? FS.r_open(file_name) : nullptr;
	const bool holds = file && file->length() > 8 && file->r_u32() == source_crc;
	if (file)
		FS.r_close(file);
	return holds;
}

// the bytecode of a cache file shader_compile would accept for this source, or null
ID3DBlob* cached_bytecode(LPCSTR file_name, u32 source_crc)
{
	if (!FS.exist(file_name))
		return nullptr;
	IReader* file = FS.r_open(file_name);
	ID3DBlob* blob = nullptr;
	if (file && file->length() > 8 && file->r_u32() == source_crc)
	{
		const u32 crc = file->r_u32();
		if (crc32(file->pointer(), file->elapsed()) == crc && SUCCEEDED(D3DCreateBlob(file->elapsed(), &blob)))
			CopyMemory(blob->GetBufferPointer(), file->pointer(), file->elapsed());
	}
	if (file)
		FS.r_close(file);
	return blob;
}

// a shader of type ps, vs, gs or cs as shader_compile builds it, with this skinning mode when its source reads it
void add_shader(LPCSTR name, LPCSTR type = "ps", int source_skinning = -1)
{
	// code-built names with defines in parentheses and the "null" stage are not plain sources
	if (!name || !name[0] || strchr(name, '(') || !xr_strcmp(name, "null"))
		return;
	for (const auto& job : warmup.jobs)
		if (job->name == name && job->type == type)
			return;
	auto job = std::make_unique<WarmupJob>();
	job->name = name;
	job->type = type;
	job->ray_tracing = probe_shaders::IsVariant(name);
	if (LPCSTR text = job->ray_tracing ? probe_shaders::BuiltIn(name) : nullptr)
		job->source.assign(text, text + xr_strlen(text));
	else
	{
		// a ray tracing copy is the installed "<name>" of "<name>@probe" with our edits, as compile_ps reads it
		const xr_string installed = job->name.substr(0, job->name.find('@')) + "." + type;
		string_path path;
		strconcat(sizeof(path), path, RImplementation.getShaderPath(), installed.c_str());
		IReader* file = FS.r_open("$game_shaders$", path);
		if (!file)
			return;
		const char* bytes = static_cast<const char*>(file->pointer());
		xr_string edited;
		if (job->ray_tracing && probe_shaders::PatchFile(installed.c_str(), bytes, file->length(), edited))
			job->source.assign(edited.begin(), edited.end());
		else
			job->source.assign(bytes, bytes + file->length());
		FS.r_close(file);
	}
	job->source_crc = getShaderSourceCrc32(job->source.data(), u32(job->source.size()), RImplementation.getShaderPath());
	if (job->ray_tracing)
		job->source_crc ^= probe_shaders::Version();
	else
	{
		// shader_compile makes this edit after the checksum of the file
		std::string text(job->source.begin(), job->source.end());
		if (atmos_compat_patch_source((job->name + "." + type).c_str(), text))
			job->source.assign(text.begin(), text.end());
	}
	job->source_crc ^= atmos_compat_crc();
	if (type[0] == 'p' && strstr(name, "models_scope_glass_shade"))
		job->source_crc ^= kSvpClassicMirrorShaderCrcSalt;

	xr_set<xr_string> closure;
	bool skinned = false;
	gather_includes(job->source.data(), job->source.size(), closure, skinned);
	if (job->ray_tracing)
		for (const xr_string& include : closure)
		{
			const auto stock = warmup.includes.find(include);
			xr_string edited;
			if (stock != warmup.includes.end() && !warmup.edited_includes.count(include) &&
				probe_shaders::PatchFile(include.c_str(), stock->second.data(), u32(stock->second.size()), edited))
				warmup.edited_includes.emplace(include, edited);
		}
	skinned = skinned || names_skinning(job->source);
	const bool vertex = !xr_strcmp(type, "vs");
	// a skinned vertex shader from a blender list is made under the skinning mode of the model that draws it, unknown here
	if (vertex && skinned && source_skinning < 0)
		return;
	string16 profile; // shader_compile_target reads the type's letter
	xr_sprintf(profile, "%s_2_0", type);
	if (vertex) // as _CreateVS chooses them (v0.7.7)
	{
		const auto has = [&](const char* text) {
			return std::search(job->source.begin(), job->source.end(), text, text + xr_strlen(text)) != job->source.end();
		};
		if (has("main_vs_1_1"))
			xr_strcpy(profile, "vs_1_1"), job->entry = "main_vs_1_1";
		if (has("main_vs_2_0"))
			xr_strcpy(profile, "vs_2_0"), job->entry = "main_vs_2_0";
	}

	// the skinning mode only names the cache file, unless the source reads it: then only the mode it is asked for
	// is known. A cache file under one name serves the others without a compile.
	const int first = skinned ? source_skinning : -1, last = skinned ? source_skinning : 4;
	int cached = -1; // the first cache file that holds this source
	bool all_cached = true;
	for (int skinning = first; skinning <= last; ++skinning)
	{
		CRender::ShaderCompileOptions options;
		RImplementation.shader_compile_options(options, skinning);
		// _CreateVS names a vertex shader made under skinning mode N "<name>_N"
		string_path cache_name;
		if (vertex && skinning >= 0)
			xr_sprintf(cache_name, "%s_%d", name, skinning);
		else
			xr_strcpy(cache_name, name);
		string_path file_name;
		cache_file_name(file_name, cache_name, type, options.sh_name);
		job->cache_files.push_back(file_name);
		if (!cache_holds(file_name, job->source_crc))
			all_cached = false;
		else if (cached < 0)
			cached = int(job->cache_files.size()) - 1;
	}
	if (all_cached)
		return;
	if (cached >= 0)
		job->blob = cached_bytecode(job->cache_files[cached].c_str(), job->source_crc);
	job->compile = !job->blob;
	RImplementation.shader_compile_options(job->options, first);
	job->target = RImplementation.shader_compile_target(job->entry.c_str(), profile);
	job->done = CreateEvent(nullptr, TRUE, !job->compile, nullptr);
	if (!job->done)
	{
		Msg("! [SHADER-WARMUP] event creation failed for %s: %lu", name, GetLastError());
		return;
	}
	if (!job->compile)
		++warmup.finished;
	warmup.jobs.push_back(std::move(job));
}

// the pixel shaders a blender's .s file begins its passes with
void add_blender(LPCSTR blender)
{
	string_path path;
	strconcat(sizeof(path), path, RImplementation.getShaderPath(), blender, ".s");
	IReader* file = FS.r_open("$game_shaders$", path);
	if (!file)
		return;
	const xr_string text(static_cast<const char*>(file->pointer()), u32(file->length()));
	FS.r_close(file);
	for (size_t at = text.find("begin"); at != xr_string::npos; at = text.find("begin", at + 1))
	{
		// begin("vertex shader", "pixel shader")
		const size_t vs = text.find('"', at);
		const size_t vs_end = vs == xr_string::npos ? vs : text.find('"', vs + 1);
		const size_t ps = vs_end == xr_string::npos ? vs_end : text.find('"', vs_end + 1);
		const size_t ps_end = ps == xr_string::npos ? ps : text.find('"', ps + 1);
		if (ps_end == xr_string::npos || text.find(')', at) < ps_end)
			continue;
		add_shader(text.substr(vs + 1, vs_end - vs - 1).c_str(), "vs");
		add_shader(text.substr(ps + 1, ps_end - ps - 1).c_str());
	}
}

class WarmupIncluder : public ID3DInclude
{
public:
	bool ray_tracing = false;
	HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR file, LPCVOID, LPCVOID* data, UINT* bytes) override
	{
		string_path name;
		xr_strcpy(name, file);
		xr_strlwr(name);
		if (ray_tracing)
		{
			const auto edited = warmup.edited_includes.find(name);
			if (edited != warmup.edited_includes.end())
			{
				*data = edited->second.data();
				*bytes = UINT(edited->second.size());
				return S_OK;
			}
		}
		const auto include = warmup.includes.find(name);
		if (include == warmup.includes.end())
			return E_FAIL;
		*data = include->second.data();
		*bytes = UINT(include->second.size());
		return S_OK;
	}
	HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

unsigned __stdcall warmup_worker(void*)
{
	WarmupIncluder includer;
	for (u32 index = warmup.next++; index < warmup.jobs.size(); index = warmup.next++)
	{
		WarmupJob& job = *warmup.jobs[index];
		if (!job.compile)
			continue;
		PERF_SCOPE("shader_warmup_compile", job.name.c_str()); // per worker compile, with -perf_trace
		includer.ray_tracing = job.ray_tracing;
		ID3DBlob* errors = nullptr;
		if (FAILED(D3DCompile(job.source.data(), job.source.size(), "", job.options.defines, &includer, job.entry.c_str(), job.target,
				warmup_flags, 0, &job.blob, &errors)))
			_RELEASE(job.blob);
		_RELEASE(errors);
		++warmup.finished;
		SetEvent(job.done);
	}
	return 0;
}

void join_workers()
{
	if (!warmup.workers.empty())
	{
		warmup.next = u32(warmup.jobs.size()); // the workers finish the shader they are on
		WaitForMultipleObjects(DWORD(warmup.workers.size()), warmup.workers.data(), TRUE, INFINITE);
		for (HANDLE thread : warmup.workers)
			CloseHandle(thread);
		warmup.workers.clear();
	}
}

// joins the workers and frees the jobs
void release_jobs()
{
	join_workers();
	warmup.jobs.clear();
	warmup.includes.clear();
	warmup.edited_includes.clear();
	warmup.next = 0;
	warmup.finished = 0;
}

void write_cache_files();

void stop_workers()
{
	if (warmup.background)
	{
		join_workers();
		write_cache_files(); // what is ready is not compiled again
	}
	warmup.running = warmup.background = false;
	release_jobs();
}

void add_ray_tracing()
{
	if (scope_svp_enabled)
		add_shader("scope_reference_capture@probe");
	for (LPCSTR shader : ray_tracing_pixel_shaders)
		add_shader(shader);
}

void start_workers(u32 count, int priority = THREAD_PRIORITY_NORMAL)
{
	for (u32 i = 0; i < count; ++i)
	{
		// a deep stack for the compiler's recursion on the large lens shaders
		const uintptr_t thread = _beginthreadex(nullptr, 16 << 20, warmup_worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
		if (!thread)
			continue;
		SetThreadPriority(reinterpret_cast<HANDLE>(thread), priority);
		warmup.workers.push_back(reinterpret_cast<HANDLE>(thread));
	}
}

u32 compile_count()
{
	return u32(std::count_if(warmup.jobs.begin(), warmup.jobs.end(), [](const auto& job) { return job->compile; }));
}

// at a level load and in play half the cores are left to the game
u32 shared_worker_count(u32 compiles) { return _min(_max(std::thread::hardware_concurrency() / 2, 1u), _min(4u, compiles)); }

// the last boot's shaders (appdata), else the list shipped with the shaders
void add_boot_list()
{
	IReader* file = FS.exist("$app_data_root$", boot_list_file) ? FS.r_open("$app_data_root$", boot_list_file) : nullptr;
	if (!file)
	{
		string_path shipped;
		strconcat(sizeof(shipped), shipped, RImplementation.getShaderPath(), boot_list_file);
		file = FS.r_open("$game_shaders$", shipped);
	}
	if (!file)
		return;
	string256 line;
	while (!file->eof())
	{
		file->r_string(line, sizeof(line));
		char type[4]{}, name[200]{};
		int skinning = -1;
		if (sscanf_s(line, "%3s %d %199s", type, u32(sizeof(type)), &skinning, name, u32(sizeof(name))) != 3)
			continue;
		if (!xr_strcmp(type, "ps") || !xr_strcmp(type, "vs") || !xr_strcmp(type, "gs") ||
			(!xr_strcmp(type, "cs") && HW.FeatureLevel >= D3D_FEATURE_LEVEL_11_0))
			add_shader(name, type, skinning);
	}
	FS.r_close(file);
}

// each job's bytecode into every cache file it serves that does not hold it yet, as shader_compile writes them
void write_cache_files()
{
	for (const auto& job : warmup.jobs)
	{
		if (!job->blob)
			continue;
		const u32 crc = crc32(job->blob->GetBufferPointer(), u32(job->blob->GetBufferSize()));
		for (const xr_string& file_name : job->cache_files)
		{
			if (cache_holds(file_name.c_str(), job->source_crc))
				continue;
			IWriter* file = FS.w_open(file_name.c_str());
			if (!file)
				continue;
			file->w_u32(job->source_crc);
			file->w_u32(crc);
			file->w(job->blob->GetBufferPointer(), u32(job->blob->GetBufferSize()));
			FS.w_close(file);
		}
	}
}
} // namespace

extern void svp_require_framework();

void shader_warmup_start()
{
	svp_require_framework(); // before the scope shaders are chosen
	std::lock_guard<std::mutex> guard(warmup.lock);
	CRender::ShaderCompileOptions current;
	RImplementation.shader_compile_options(current, -1);
	// started at device creation and still running at the first level load: its bytecode serves the level too, unless
	// the compile options changed since, which renames every cache file
	const bool same = warmup.running && !warmup.background && warmup.svp == scope_svp_enabled && warmup.options == current.sh_name;
	// A level loads with ray tracing on: its shaders too, behind the loading screen. Turned on later, or when the
	// renderer restarts in a level, shader_warmup_ray_tracing makes them.
	const bool ray_tracing = ps_r_rt && g_pGameLevel && !RImplementation.b_loaded && !RImplementation.o.dx10_msaa && probe_light::Supported() && !probe_light::NeuralBlocks();
	// finish leaves running set with no jobs: then only the ray tracing shaders are missing
	if (same && (!ray_tracing || !warmup.jobs.empty()))
		return;
	if (warmup.running && !warmup.background && !same)
		Msg("* [SHADER-WARMUP] restarting: PiP %d -> %d, options %s -> %s", warmup.svp, scope_svp_enabled, warmup.options.c_str(),
			current.sh_name);
	if (!same)
		stop_workers();
	if (r__shader_debug)
		return;
	warmup.svp = scope_svp_enabled;
	warmup.options = current.sh_name;
	if (!same)
	{
		for (LPCSTR shader : glass_pixel_shaders)
			add_shader(shader);
		// the lens glue next: the level's first frame needs it
		if (scope_svp_enabled)
		{
			for (LPCSTR blender : pip_blenders)
				add_blender(blender);
			for (LPCSTR shader : pip_pixel_shaders)
				add_shader(shader);
		}
		for (LPCSTR blender : sight_blenders)
			add_blender(blender);
	}
	if (ray_tracing)
		add_ray_tracing();
	// At device creation (before the application exists), last, the shaders the boot asks for, in its order: the
	// scope shaders above hold the longest compiles (scope_vslr_light alone takes half a minute), so they start first
	// and the many short boot shaders fill the other workers around them.
	const bool boot = !pApp;
	if (boot)
		add_boot_list();
	const u32 compiles = compile_count();
	// D3DCompile runs single-threaded per call. At boot the main thread mostly waits for the workers, so all but two
	// cores compile (at most 8, each compile holding its own memory); at a level load half leave the loader its share.
	const u32 cores = std::thread::hardware_concurrency();
	start_workers(boot ? _min(_max(cores, 3u) - 2, _min(8u, compiles)) : shared_worker_count(compiles));
	if (warmup.jobs.empty())
		return;
	Msg("* [SHADER-WARMUP] %u shaders, %u to compile on %u threads", u32(warmup.jobs.size()), compiles, u32(warmup.workers.size()));
	if (compiles && warmup.workers.empty())
		stop_workers();
	else
		warmup.running = true;
}

ID3DBlob* shader_warmup_take(LPCSTR cache_file, u32 source_crc, LPCSTR entry, DWORD flags)
{
	std::lock_guard<std::mutex> guard(warmup.lock);
	if (!warmup.running)
		return nullptr;
	for (const auto& job : warmup.jobs)
	{
		if (job->source_crc != source_crc)
			continue;
		const bool same_compile = flags == warmup_flags && !xr_strcmp(entry, job->entry.c_str());
		for (const xr_string& file : job->cache_files)
		{
			if (_stricmp(file.c_str(), cache_file))
				continue;
			if (!same_compile)
			{
				if (!job->reported)
					Msg("! [SHADER-WARMUP] %s: _CreatePS now compiles with other flags or entry than warmup_flags/warmup_entry; "
						"compiling here", job->name.c_str());
				job->reported = true;
				return nullptr;
			}
			string256 label;
			std::snprintf(label, sizeof(label), "%s.%s", job->name.c_str(), job->type.c_str());
			shader_compile_screen_wait(job->done, label);
			if (!job->blob && !job->reported)
				Msg("! [SHADER-WARMUP] %s failed, compiling here", job->name.c_str());
			job->reported = true;
			if (job->blob)
				job->blob->AddRef(); // the caller's reference; the job keeps its own for other cache names
			return job->blob;
		}
	}
	// the hand-kept blender lists missed a pixel shader that first compiles once the level plays: a hitch
	if (!warmup.background && flags == warmup_flags && !xr_strcmp(entry, warmup_entry) && strstr(cache_file, ".ps\\") && g_pGameLevel && !load_screen_renderer.IsActive() && !Device.dwPrecacheFrame)
		Msg("~ [SHADER-WARMUP] %s compiled on the render thread while the level plays; add its blender to the warm-up lists",
			cache_file);
	return nullptr;
}

void shader_warmup_stop(bool level_unload)
{
	std::lock_guard<std::mutex> guard(warmup.lock);
	if (level_unload && warmup.background)
		return; // it needs nothing of the level, and waiting for its workers would hold up the unload
	stop_workers();
}

bool shader_warmup_ray_tracing(u32& percent)
{
	std::lock_guard<std::mutex> guard(warmup.lock);
	CRender::ShaderCompileOptions current;
	RImplementation.shader_compile_options(current, -1);
	if (warmup.running && !warmup.background && !warmup.jobs.empty())
		return true; // a level load has them
	if (warmup.background)
	{
		const u32 done = warmup.finished, total = u32(warmup.jobs.size());
		percent = done * 100 / total;
		if (done < total)
			return false;
		const bool same = warmup.svp == scope_svp_enabled && warmup.options == current.sh_name;
		stop_workers();
		Msg("* [SHADER-WARMUP] %u ray tracing shaders ready", total);
		if (same)
			return true; // one that failed is tried once more by shader_compile, which logs why
	}
	if (r__shader_debug)
		return true;
	warmup.svp = scope_svp_enabled;
	warmup.options = current.sh_name;
	add_ray_tracing();
	const u32 compiles = compile_count();
	start_workers(shared_worker_count(compiles), THREAD_PRIORITY_BELOW_NORMAL);
	if (warmup.workers.empty())
	{
		write_cache_files(); // cached under the name of another skinning mode
		stop_workers();
		return true;
	}
	warmup.running = warmup.background = true;
	percent = 0;
	Msg("* [SHADER-WARMUP] ray tracing: %u shaders to compile on %u threads while the game runs", compiles, u32(warmup.workers.size()));
	return false;
}

void shader_warmup_record(LPCSTR name, LPCSTR type, int skinning, LPCSTR entry, DWORD flags)
{
	if (pApp || flags != warmup_flags || xr_strcmp(entry, warmup_entry))
		return;
	// _CreateVS names a skinned-mode vertex shader "<source>_N": the list keeps the source (v0.7.7)
	string_path source;
	xr_strcpy(source, name);
	if (!xr_strcmp(type, "vs") && skinning >= 0)
	{
		string16 suffix;
		xr_sprintf(suffix, "_%d", skinning);
		const size_t length = xr_strlen(source), tail = xr_strlen(suffix);
		if (length > tail && !xr_strcmp(source + length - tail, suffix))
			source[length - tail] = 0;
	}
	const ShaderWarmup::BootShader shader{ type, source, skinning };
	if (std::find(warmup.boot_requests.begin(), warmup.boot_requests.end(), shader) == warmup.boot_requests.end())
		warmup.boot_requests.push_back(shader);
}

void shader_warmup_finish()
{
	std::lock_guard<std::mutex> guard(warmup.lock);
	if (!warmup.running || warmup.jobs.empty())
		return;
	for (const auto& job : warmup.jobs)
	{
		string256 label;
		std::snprintf(label, sizeof(label), "%s.%s", job->name.c_str(), job->type.c_str());
		shader_compile_screen_wait(job->done, label);
	}
	write_cache_files();
	Msg("* [SHADER-WARMUP] %u shaders ready before %s", u32(warmup.jobs.size()), pApp ? "play" : "the menu");
	release_jobs();
}

void shader_warmup_save_boot_list()
{
	if (warmup.boot_list_saved || !pApp)
		return;
	warmup.boot_list_saved = true;
	if (warmup.boot_requests.empty())
		return;
	IWriter* file = FS.w_open("$app_data_root$", boot_list_file);
	if (!file)
		return;
	for (const auto& shader : warmup.boot_requests)
	{
		string256 line;
		xr_sprintf(line, "%s %d %s", shader.type.c_str(), shader.skinning, shader.name.c_str());
		file->w_string(line);
	}
	FS.w_close(file);
	warmup.boot_requests.clear();
}

bool shader_warmup_progress(u32& done, u32& total)
{
	// the main thread calls it while waiting inside a take, which holds the lock: it reads without
	total = u32(warmup.jobs.size());
	done = warmup.finished;
	return warmup.running && total;
}
