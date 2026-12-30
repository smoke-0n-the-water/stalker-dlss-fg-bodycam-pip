#include "stdafx.h"
#pragma hdrstop

#pragma warning(disable:4995)
#include <d3dx9.h>
#ifndef _EDITOR
#pragma comment( lib, "d3dx9.lib"		)
#include "../../xrEngine/render.h"
#endif
#pragma warning(default:4995)

#include <D3DX10Core.h>

#include "../xrRender/ResourceManager.h"
#include "../xrRenderPC_R4/rt/probe_shaders.h"

extern int ps_r__tex_holder_diag; // xrRender_console.cpp
u32 g_tex_level_gen = 0; // ++ at each R4 level_Load, stamped into CTexture::DiagLevelGen
#include "../xrRender/tss.h"
#include "../xrRender/blenders/blender.h"
#include "../xrRender/blenders/blender_recorder.h"

#include "../xrRenderDX10/dx10BufferUtils.h"
#include "../xrRenderDX10/dx10ConstantBuffer.h"

#include "../xrRender/ShaderResourceTraits.h"
#include "../../xrCore/_std_extensions.h" // timestamp() for the tex_res_dump CSV filename
#ifndef _EDITOR
#include "../../xrEngine/render.h" // RImplementation, for the Phase 1 swap worker's texture_load() call
#endif
#include "../../xrCore/ShaderSourceCRC.h"
#include "../../xrEngine/shader_bus.h"

#ifdef USE_DX11
SHS* CResourceManager::_CreateHS(LPCSTR Name)
{
	return CreateShader<SHS>(Name);
}

void CResourceManager::_DeleteHS(const SHS* HS)
{
	DestroyShader(HS);
}

SDS* CResourceManager::_CreateDS(LPCSTR Name)
{
	return CreateShader<SDS>(Name);
}

void CResourceManager::_DeleteDS(const SDS* DS)
{
	DestroyShader(DS);
}

SCS* CResourceManager::_CreateCS(LPCSTR Name)
{
	return CreateShader<SCS>(Name);
}

void CResourceManager::_DeleteCS(const SCS* CS)
{
	DestroyShader(CS);
}
#endif	//	USE_DX10

void fix_texture_name(LPSTR fn);

template <class T>
BOOL reclaim(xr_vector<T*>& vec, const T* ptr)
{
	xr_vector<T*>::iterator it = vec.begin();
	xr_vector<T*>::iterator end = vec.end();
	for (; it != end; it++)
		if (*it == ptr)
		{
			vec.erase(it);
			return TRUE;
		}
	return FALSE;
}

//--------------------------------------------------------------------------------------------------------------
SState* CResourceManager::_CreateState(SimulatorStates& state_code)
{
	xrCriticalSectionGuard guard(creationGuard);

	// Search equal state-code 
	for (u32 it = 0; it < v_states.size(); it++)
	{
		SState* C = v_states[it];;
		SimulatorStates& base = C->state_code;
		if (base.equal(state_code)) return C;
	}

	// Create New
	v_states.push_back(xr_new<SState>());
	v_states.back()->dwFlags |= xr_resource_flagged::RF_REGISTERED;
#if defined(USE_DX10) || defined(USE_DX11)
	v_states.back()->state = ID3DState::Create(state_code);
#else	//	USE_DX10
	v_states.back()->state			= state_code.record();
#endif	//	USE_DX10
	v_states.back()->state_code = state_code;
	const bool blend = state_code.get_RS(D3DRS_ALPHABLENDENABLE, FALSE) != FALSE;
	const u32 dst = state_code.get_RS(D3DRS_DESTBLEND, D3DBLEND_ZERO);
	v_states.back()->bus_additive = blend && dst == D3DBLEND_ONE;
	const u32 src = state_code.get_RS(D3DRS_SRCBLEND, D3DBLEND_ONE);
	if (v_states.back()->bus_additive && src == D3DBLEND_ONE)
		v_states.back()->bus_add_source = SState::bus_add_one;
	else if (v_states.back()->bus_additive && src == D3DBLEND_SRCALPHA)
		v_states.back()->bus_add_source = SState::bus_add_alpha;
	v_states.back()->bus_alpha_blend = blend && dst == D3DBLEND_INVSRCALPHA;
	v_states.back()->bus_zwrite = state_code.get_RS(D3DRS_ZENABLE, TRUE) != FALSE
		&& state_code.get_RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL) != D3DCMP_ALWAYS
		&& state_code.get_RS(D3DRS_ZWRITEENABLE, TRUE) != FALSE;
	return v_states.back();
}

void CResourceManager::_DeleteState(const SState* state)
{
	if (0 == (state->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_states, state)) return;
	Msg("! ERROR: Failed to find compiled stateblock");
}

bool bus_slot_fits(u32 slot);

// counts the engine bus textures a pass samples, so their targets live while the pass does
static void bus_count_pass_textures(const SPass* P, bool live)
{
	if (!P->constants._get())
		return;
	for (const ref_constant& C : P->constants->table)
		if (C->type == RC_dx10texture && 0 == strncmp(C->name.c_str(), "bus_engine_", 11) && bus_slot_fits(C->samp.index))
			ShaderBus::count_pass_texture(C->name.c_str(), live);
}

//--------------------------------------------------------------------------------------------------------------
SPass* CResourceManager::_CreatePass(const SPass& proto)
{
	xrCriticalSectionGuard guard(creationGuard);
	for (u32 it = 0; it < v_passes.size(); it++)
		if (v_passes[it]->equal(proto))
			return v_passes[it];

	SPass* P = xr_new<SPass>();
	P->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	P->state = proto.state;
	P->ps = proto.ps;
	// _aref in the pixel shader title marks a pass that clips at def_aref
	P->bus_aref = proto.ps._get() && strstr(proto.ps->cName.c_str(), "_aref");
	P->vs = proto.vs;
	P->gs = proto.gs;
#ifdef USE_DX11
	P->hs = proto.hs;
	P->ds = proto.ds;
	P->cs = proto.cs;
#endif
	P->constants = proto.constants;
	P->T = proto.T;
#ifdef _EDITOR
	P->M						=	proto.M;
#endif
	P->C = proto.C;
	bus_count_pass_textures(P, true);

	v_passes.push_back(P);
	return v_passes.back();
}

void CResourceManager::_DeletePass(const SPass* P)
{
	if (0 == (P->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_passes, P))
	{
		bus_count_pass_textures(P, false);
		return;
	}
	Msg("! ERROR: Failed to find compiled pass");
}

//--------------------------------------------------------------------------------------------------------------
// Compiles a vertex shader's source (its file, with any "(defines)") for a skinning mode into target, cached as name.
static HRESULT compile_vs(LPCSTR source, LPCSTR name, int skinning, SVS* target)
{
	string_path shName;
	{
		const char* pchr = strchr(source, '(');
		ptrdiff_t size = pchr ? pchr - source : xr_strlen(source);
		strncpy(shName, source, size);
		shName[size] = 0;
	}
	const bool variant = probe_shaders::IsVariant(source);
	if (variant) *strchr(shName, '@') = 0; // a patched copy of an installed file

	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(),/*source*/shName, ".vs");
	FS.update_path(cname, "$game_shaders$", cname);
	//		LPCSTR						target		= NULL;

	// duplicate and zero-terminate
	IReader* file = FS.r_open(cname);
	//	TODO: DX10: HACK: Implement all shaders. Remove this for PS
	if (!file)
	{
		string1024 tmp;
		xr_sprintf(tmp, "DX10: %s is missing. Replace with stub_default.vs", cname);
		Msg(tmp);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".vs");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}
	xr_string patched;
	const bool use_patched = variant && probe_shaders::PatchFile(xr_string(shName).append(".vs").c_str(), (const char*)file->pointer(), file->length(), patched);
	u32 const size = use_patched ? u32(patched.size()) : file->length();
	char* const data = (LPSTR)_alloca(size + 1);
	CopyMemory(data, use_patched ? (const void*)patched.data() : file->pointer(), size);
	data[size] = 0;
	FS.r_close(file);

	// Select target
	LPCSTR c_target = "vs_2_0";
	LPCSTR c_entry = "main";
	if (HW.Caps.geometry_major >= 2) c_target = "vs_2_0";
	else c_target = "vs_1_1";

	if (strstr(data, "main_vs_1_1"))
	{
		c_target = "vs_1_1";
		c_entry = "main_vs_1_1";
	}
	if (strstr(data, "main_vs_2_0"))
	{
		c_target = "vs_2_0";
		c_entry = "main_vs_2_0";
	}

	return ::Render->shader_compile(name, (DWORD const*)data, size, c_entry, c_target, D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning,
	                                (void*&)target);
}

// Compiles a pixel shader's source (its file, with any "(defines)") for a skinning mode into target, cached as name.
static HRESULT compile_ps(LPCSTR source, LPCSTR name, int skinning, SPS* target)
{
	string_path shName;
	const char* pchr = strchr(source, '(');
	ptrdiff_t strSize = pchr ? pchr - source : xr_strlen(source);
	strncpy(shName, source, strSize);
	shName[strSize] = 0;

	if (probe_shaders::IsVariant(source))
	{
		if (LPCSTR text = probe_shaders::BuiltIn(source))
			return ::Render->shader_compile(name, (DWORD const*)text, xr_strlen(text), "main", "ps_2_0",
			                                D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning, (void*&)target);
		*strchr(shName, '@') = 0; // a patched copy of an installed file
	}

	// Open file
	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(),/*source*/shName, ".ps");
	FS.update_path(cname, "$game_shaders$", cname);

	// duplicate and zero-terminate
	IReader* file = FS.r_open(cname);
	//	TODO: DX10: HACK: Implement all shaders. Remove this for PS
	if (!file)
	{
		string1024 tmp;
		//	TODO: HACK: Test failure
		//Memory.mem_compact();
		xr_sprintf(tmp, "DX10: %s is missing. Replace with stub_default.ps", cname);
		Msg(tmp);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".ps");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}

	R_ASSERT2(file, cname);
	xr_string patched;
	bool use_patched = false;
	if (probe_shaders::IsVariant(source))
	{
		xr_strcat(shName, ".ps");
		use_patched = probe_shaders::PatchFile(shName, (const char*)file->pointer(), file->length(), patched);
	}
	u32 const size = use_patched ? u32(patched.size()) : file->length();
	char* const data = (LPSTR)_alloca(size + 1);
	CopyMemory(data, use_patched ? (const void*)patched.data() : file->pointer(), size);
	data[size] = 0;
	FS.r_close(file);

	// Select target
	LPCSTR c_target = "ps_2_0";
	LPCSTR c_entry = "main";
	if (strstr(data, "main_ps_1_1"))
	{
		c_target = "ps_1_1";
		c_entry = "main_ps_1_1";
	}
	if (strstr(data, "main_ps_1_2"))
	{
		c_target = "ps_1_2";
		c_entry = "main_ps_1_2";
	}
	if (strstr(data, "main_ps_1_3"))
	{
		c_target = "ps_1_3";
		c_entry = "main_ps_1_3";
	}
	if (strstr(data, "main_ps_1_4"))
	{
		c_target = "ps_1_4";
		c_entry = "main_ps_1_4";
	}
	if (strstr(data, "main_ps_2_0"))
	{
		c_target = "ps_2_0";
		c_entry = "main_ps_2_0";
	}

	return ::Render->shader_compile(name, (DWORD const*)data, size, c_entry, c_target, D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning,
	                                (void*&)target);
}

SVS* CResourceManager::_CreateVS(LPCSTR _name)
{
	PROF_EVENT("CResourceManager::_CreateVS", PROF_CAT(Streaming));
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	xr_string res_name = _name;

	const int m_skinning = Engine.External.GetSkinningMode();
	// SKIN_0 has a different vertex layout from SKIN_NONE (-1).
	if (m_skinning >= 0)
	{
		res_name += "_" + xr_string::ToString(m_skinning);
	}

	LPCSTR name = res_name.c_str();
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_VS::iterator I = m_vs.find(N);
		if (I != m_vs.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_vs = [this](SVS* vs)
	{
		xrCriticalSectionGuard guard(creationGuard);
		vs->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_vs.insert(mk_pair(*vs->cName, vs));
		return vs;
	};
	{
		SVS* _vs = xr_new<SVS>();
		_vs->skinning = m_skinning;
		_vs->set_name(name);
		//_vs->vs				= NULL;
		//_vs->signature		= NULL;
		if (0 == stricmp(_name, "null"))
		{
			return register_vs(_vs);
		}

		_vs->source = _name;
		HRESULT const _hr = compile_vs(_name, name, m_skinning, _vs);
		if (FAILED(_hr) && probe_shaders::IsVariant(_name)) return register_vs(_vs); // never fatal: vs stays null

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_vs(_vs);
	}
}

void CResourceManager::_DeleteVS(const SVS* vs)
{
	if (0 == (vs->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*vs->cName);
	map_VS::iterator I = m_vs.find(N);
	if (I != m_vs.end())
	{
		m_vs.erase(I);
		xr_vector<SDeclaration*>::iterator iDecl;
		for (iDecl = v_declarations.begin(); iDecl != v_declarations.end(); ++iDecl)
		{
			xr_map<ID3DBlob*, ID3DInputLayout*>::iterator iLayout;
			if (!vs->signature) break; // a variant that did not compile
			iLayout = (*iDecl)->vs_to_layout.find(vs->signature->signature);
			if (iLayout != (*iDecl)->vs_to_layout.end())
			{
				//	Release vertex layout
				_RELEASE(iLayout->second);
				(*iDecl)->vs_to_layout.erase(iLayout);
			}
		}
		RCache.invalidate_layout_memo(); // a released layout must not survive as a memo hit
		return;
	}
	Msg("! ERROR: Failed to find compiled vertex-shader '%s'", *vs->cName);
}

//--------------------------------------------------------------------------------------------------------------
SPS* CResourceManager::_CreatePS(LPCSTR _name)
{
	PROF_EVENT("CResourceManager::_CreatePS", PROF_CAT(Streaming));
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	string_path name;
	xr_strcpy(name, _name);
	if (0 == ::Render->m_MSAASample) xr_strcat(name, "_0");
	if (1 == ::Render->m_MSAASample) xr_strcat(name, "_1");
	if (2 == ::Render->m_MSAASample) xr_strcat(name, "_2");
	if (3 == ::Render->m_MSAASample) xr_strcat(name, "_3");
	if (4 == ::Render->m_MSAASample) xr_strcat(name, "_4");
	if (5 == ::Render->m_MSAASample) xr_strcat(name, "_5");
	if (6 == ::Render->m_MSAASample) xr_strcat(name, "_6");
	if (7 == ::Render->m_MSAASample) xr_strcat(name, "_7");
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_PS::iterator I = m_ps.find(N);
		if (I != m_ps.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_ps = [this](SPS* ps)
	{
		xrCriticalSectionGuard guard(creationGuard);
		ps->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_ps.insert(mk_pair(*ps->cName, ps));
		return ps;
	};
	{
		SPS* _ps = xr_new<SPS>();
		_ps->set_name(name);
		if (0 == stricmp(_name, "null"))
		{
			_ps->ps = NULL;
			return register_ps(_ps);
		}

		_ps->source = _name;
		_ps->skinning = Engine.External.GetSkinningMode();
		HRESULT const _hr = compile_ps(_name, name, _ps->skinning, _ps);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_ps(_ps);
	}
}

void CResourceManager::_DeletePS(const SPS* ps)
{
	if (0 == (ps->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*ps->cName);
	map_PS::iterator I = m_ps.find(N);
	if (I != m_ps.end())
	{
		m_ps.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find compiled pixel-shader '%s'", *ps->cName);
}


//--------------------------------------------------------------------------------------------------------------
// Compiles a geometry shader's file for a skinning mode into target, cached as name.
static HRESULT compile_gs(LPCSTR name, int skinning, SGS* target)
{
	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(), name, ".gs");
	FS.update_path(cname, "$game_shaders$", cname);
	IReader* file = FS.r_open(cname);
	if (!file)
	{
		Msg("DX10: %s is missing. Replace with stub_default.gs", cname);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".gs");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}
	R_ASSERT2(file, cname);
	HRESULT const _hr = ::Render->shader_compile(name, (DWORD const*)file->pointer(), file->length(), "main", "gs_4_0",
	                                             D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning, (void*&)target);
	FS.r_close(file);
	return _hr;
}

SGS* CResourceManager::_CreateGS(LPCSTR name)
{
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_GS::iterator I = m_gs.find(N);
		if (I != m_gs.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_gs = [this](SGS* gs)
	{
		xrCriticalSectionGuard guard(creationGuard);
		gs->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_gs.insert(mk_pair(*gs->cName, gs));
		return gs;
	};
	{
		SGS* _gs = xr_new<SGS>();
		_gs->set_name(name);
		if (0 == stricmp(name, "null"))
		{
			_gs->gs = NULL;
			return register_gs(_gs);
		}

		_gs->skinning = Engine.External.GetSkinningMode();
		HRESULT const _hr = compile_gs(name, _gs->skinning, _gs);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_gs(_gs);
	}
}

void CResourceManager::_DeleteGS(const SGS* gs)
{
	if (0 == (gs->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*gs->cName);
	map_GS::iterator I = m_gs.find(N);
	if (I != m_gs.end())
	{
		m_gs.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find compiled geometry shader '%s'", *gs->cName);
}

//--------------------------------------------------------------------------------------------------------------
namespace
{
xrCriticalSection shader_reload_lock;
bool shader_reload_pending = false;
xr_string shader_reload_filter;

// The native shader a record wraps, and the name it was created from: vertex and pixel records keep it apart from
// their variant suffix, the others are named by it.
ID3DVertexShader*& native(SVS& s) { return s.vs; }
ID3DPixelShader*& native(SPS& s) { return s.ps; }
ID3DGeometryShader*& native(SGS& s) { return s.gs; }
#ifdef USE_DX11
ID3D11HullShader*& native(SHS& s) { return s.sh; }
ID3D11DomainShader*& native(SDS& s) { return s.sh; }
ID3D11ComputeShader*& native(SCS& s) { return s.sh; }
#endif
const shared_str& source_of(const SVS& s) { return s.source; }
const shared_str& source_of(const SPS& s) { return s.source; }
template <typename T>
const shared_str& source_of(const T& s) { return s.cName; }

// Compiles a record's current source for the skinning mode it was created under, into fresh.
HRESULT recompile(SVS& s, SVS& fresh) { return compile_vs(*s.source, *s.cName, s.skinning, &fresh); }
HRESULT recompile(SPS& s, SPS& fresh) { return compile_ps(*s.source, *s.cName, s.skinning, &fresh); }
HRESULT recompile(SGS& s, SGS& fresh) { return compile_gs(*s.cName, s.skinning, &fresh); }
#ifdef USE_DX11
template <typename T>
HRESULT recompile(T& s, T& fresh) { return CompileShader(*s.cName, s.skinning, &fresh); }
#endif

// Swaps a fresh compile of every wanted shader of one kind into its record. A shader that fails to compile keeps
// its code; the compiler error is in the log.
template <typename T, typename Map, typename Wanted, typename Retire>
void reload_kind(Map& map, const Wanted& wanted, const Retire& retire, xr_vector<const void*>& swapped, u32& reloaded,
	u32& failed)
{
	for (auto& it : map)
	{
		T* shader = it.second;
		if (!native(*shader) || !wanted(source_of(*shader)))
			continue;
		T fresh{}; // unregistered: its destructor releases what the swap leaves in it
		if (FAILED(recompile(*shader, fresh)))
		{
			++failed;
			continue;
		}
		retire(*shader, fresh);
		std::swap(native(*shader), native(fresh));
		std::swap(shader->constants.table, fresh.constants.table);
		std::swap(shader->constants.m_CBTable, fresh.constants.m_CBTable);
		swapped.push_back(shader);
		++reloaded;
	}
}
} // namespace

void CResourceManager::RequestShaderReload(LPCSTR filter)
{
	xrCriticalSectionGuard guard(shader_reload_lock);
	shader_reload_pending = true;
	shader_reload_filter = filter ? filter : "";
}

// Recompiles from the current source (loose files are read from disk, so edits to them count) and swaps each new
// shader into its record, so every pass using it takes it at once.
void CResourceManager::ServiceShaderReload()
{
	xr_string filter;
	{
		xrCriticalSectionGuard guard(shader_reload_lock);
		if (!shader_reload_pending)
			return;
		shader_reload_pending = false;
		filter = shader_reload_filter;
	}
	xrCriticalSectionGuard guard(creationGuard);
	resetShaderSourceIncludes();
	const auto wanted = [&](const shared_str& source)
	{
		return source.size() && (filter.empty() || strstr(*source, filter.c_str()));
	};
	const auto keep = [](auto&, auto&) {};
	// A vertex shader's input layouts were built against its old signature.
	const auto retire_layouts = [&](SVS& shader, SVS& fresh)
	{
		for (SDeclaration* decl : v_declarations)
		{
			auto layout = decl->vs_to_layout.find(shader.signature->signature);
			if (layout != decl->vs_to_layout.end())
			{
				_RELEASE(layout->second);
				decl->vs_to_layout.erase(layout);
			}
		}
		std::swap(shader.signature, fresh.signature);
	};
	u32 reloaded = 0, failed = 0;
	xr_vector<const void*> swapped;
	reload_kind<SVS>(m_vs, wanted, retire_layouts, swapped, reloaded, failed);
	reload_kind<SPS>(m_ps, wanted, keep, swapped, reloaded, failed);
	reload_kind<SGS>(m_gs, wanted, keep, swapped, reloaded, failed);
#ifdef USE_DX11
	reload_kind<SHS>(m_hs, wanted, keep, swapped, reloaded, failed);
	reload_kind<SDS>(m_ds, wanted, keep, swapped, reloaded, failed);
	reload_kind<SCS>(m_cs, wanted, keep, swapped, reloaded, failed);
#endif

	// A pass's constant table merges its shaders' tables; rebuild it for the new layouts, keeping each constant's
	// setup (blender-specific ones included) and binding the standard setups for names that are new.
	const auto was_swapped = [&](const void* shader)
	{
		return shader && std::find(swapped.begin(), swapped.end(), shader) != swapped.end();
	};
	for (SPass* pass : v_passes)
	{
		const bool changed = was_swapped(pass->ps._get()) || was_swapped(pass->vs._get()) || was_swapped(pass->gs._get())
#ifdef USE_DX11
			|| was_swapped(pass->hs._get()) || was_swapped(pass->ds._get()) || was_swapped(pass->cs._get())
#endif
			;
		if (!changed)
			continue;
		R_constant_table table;
		if (pass->ps)
			table.merge(&pass->ps->constants);
		if (pass->vs)
			table.merge(&pass->vs->constants);
		if (pass->gs)
			table.merge(&pass->gs->constants);
#ifdef USE_DX11
		if (pass->hs)
			table.merge(&pass->hs->constants);
		if (pass->ds)
			table.merge(&pass->ds->constants);
		if (pass->cs)
			table.merge(&pass->cs->constants);
#endif
		CBlender_Compile mapper;
		mapper.MapStandardConstants(table);
		if (pass->constants)
			for (ref_constant& constant : table.table)
				if (R_constant* old = pass->constants->get(*constant->name))
					if (old->handler)
						constant->handler = old->handler;
		pass->constants = _CreateConstantTable(table);
	}
	RCache.Invalidate();
	RCache.invalidate_layout_memo();
	++shader_reload_epoch;
	Msg("* r__shader_reload: %u shaders reloaded, %u kept after errors%s%s", reloaded, failed, filter.empty() ? "" : ", filter ",
		filter.c_str());
}

//--------------------------------------------------------------------------------------------------------------
static BOOL dcl_equal(D3DVERTEXELEMENT9* a, D3DVERTEXELEMENT9* b)
{
	// check sizes
	u32 a_size = D3DXGetDeclLength(a);
	u32 b_size = D3DXGetDeclLength(b);
	if (a_size != b_size) return FALSE;
	return 0 == memcmp(a, b, a_size * sizeof(D3DVERTEXELEMENT9));
}

SDeclaration* CResourceManager::_CreateDecl(D3DVERTEXELEMENT9* dcl)
{
	xrCriticalSectionGuard guard(creationGuard);
	// Search equal code
	for (u32 it = 0; it < v_declarations.size(); it++)
	{
		SDeclaration* D = v_declarations[it];;
		if (dcl_equal(dcl, &*D->dcl_code.begin())) return D;
	}

	// Create _new
	SDeclaration* D = xr_new<SDeclaration>();
	u32 dcl_size = D3DXGetDeclLength(dcl) + 1;
	//	Don't need it for DirectX 10 here
	//CHK_DX					(HW.pDevice->CreateVertexDeclaration(dcl,&D->dcl));
	D->dcl_code.assign(dcl, dcl + dcl_size);
	dx10BufferUtils::ConvertVertexDeclaration(D->dcl_code, D->dx10_dcl_code);
	D->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_declarations.push_back(D);
	return D;
}

void CResourceManager::_DeleteDecl(const SDeclaration* dcl)
{
	if (0 == (dcl->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_declarations, dcl)) return;
	Msg("! ERROR: Failed to find compiled vertex-declarator");
}

//--------------------------------------------------------------------------------------------------------------
R_constant_table* CResourceManager::_CreateConstantTable(R_constant_table& C)
{
	if (C.empty())		return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < v_constant_tables.size(); it++)
		if (v_constant_tables[it]->equal(C))
			return v_constant_tables[it];

	auto NewElem = xr_new<R_constant_table>(C);
	//NewElem->_copy(C);
	NewElem->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_constant_tables.push_back(NewElem);
	return NewElem;

	return v_constant_tables.back();
}

void CResourceManager::_DeleteConstantTable(const R_constant_table* C)
{
	if (0 == (C->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_constant_tables, C)) return;
	Msg("! ERROR: Failed to find compiled constant-table");
}

//--------------------------------------------------------------------------------------------------------------
#ifdef USE_DX11
CRT* CResourceManager::_CreateRT(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, bool useUAV, bool mips)
#else
CRT* CResourceManager::_CreateRT(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, bool mips)
#endif
{
	R_ASSERT(Name && Name[0] && w && h);

	// ***** first pass - search already created RT
	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_RT::iterator I = m_rtargets.find(N);
	if (I != m_rtargets.end()) return I->second;
	else
	{
		CRT* RT = xr_new<CRT>();
		RT->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_rtargets.insert(mk_pair(RT->set_name(Name), RT));
#ifdef USE_DX11
		if (Device.b_is_Ready) RT->create(Name, w, h, f, SampleCount, useUAV, mips);
#else
		if (Device.b_is_Ready) RT->create(Name, w, h, f, SampleCount, mips);
#endif
		return RT;
	}
}

void CResourceManager::_DeleteRT(const CRT* RT)
{
	if (0 == (RT->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	LPSTR N = LPSTR(*RT->cName);
	xrCriticalSectionGuard guard(creationGuard);
	map_RT::iterator I = m_rtargets.find(N);
	if (I != m_rtargets.end())
	{
		m_rtargets.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find render-target '%s'", *RT->cName);
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::DBG_VerifyGeoms()
{
	/*
	for (u32 it=0; it<v_geoms.size(); it++)
	{
	SGeometry* G					= v_geoms[it];

	D3DVERTEXELEMENT9		test	[MAX_FVF_DECL_SIZE];
	u32						size	= 0;
	G->dcl->GetDeclaration			(test,(unsigned int*)&size);
	u32 vb_stride					= D3DXGetDeclVertexSize	(test,0);
	u32 vb_stride_cached			= G->vb_stride;
	R_ASSERT						(vb_stride == vb_stride_cached);
	}
	*/
}

SGeometry* CResourceManager::CreateGeom(D3DVERTEXELEMENT9* decl, ID3DVertexBuffer* vb, ID3DIndexBuffer* ib)
{
	xrCriticalSectionGuard guard(creationGuard);
	R_ASSERT(decl && vb);

	SDeclaration* dcl = _CreateDecl(decl);
	u32 vb_stride = D3DXGetDeclVertexSize(decl, 0);

	// ***** first pass - search already loaded shader
	for (u32 it = 0; it < v_geoms.size(); it++)
	{
		SGeometry& G = *(v_geoms[it]);
		if ((G.dcl == dcl) && (G.vb == vb) && (G.ib == ib) && (G.vb_stride == vb_stride)) return v_geoms[it];
	}

	SGeometry* Geom = xr_new<SGeometry>();
	Geom->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	Geom->dcl = dcl;
	Geom->vb = vb;
	Geom->vb_stride = vb_stride;
	Geom->ib = ib;
	v_geoms.push_back(Geom);
	return Geom;
}

SGeometry* CResourceManager::CreateGeom(u32 FVF, ID3DVertexBuffer* vb, ID3DIndexBuffer* ib)
{
	D3DVERTEXELEMENT9 dcl [MAX_FVF_DECL_SIZE];
	xrCriticalSectionGuard guard(creationGuard);
	CHK_DX(D3DXDeclaratorFromFVF(FVF,dcl));
	SGeometry* g = CreateGeom(dcl, vb, ib);
	return g;
}

void CResourceManager::DeleteGeom(const SGeometry* Geom)
{
	if (0 == (Geom->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_geoms, Geom)) return;
	Msg("! ERROR: Failed to find compiled geometry-declaration");
}

//--------------------------------------------------------------------------------------------------------------
xr_task_group textures_load_tasks;
ref_texture CResourceManager::_CreateTexture(LPCSTR _Name)
{
	PROF_EVENT("_CreateTexture", PROF_CAT(Streaming));
	// DBG_VerifyTextures	();
	if (0 == xr_strcmp(_Name, "null")) return 0;
	//Msg("texture %s", _Name);
	R_ASSERT(_Name && _Name[0]);
	string_path Name;
	xr_strcpy(Name, _Name); //. andy if (strext(Name)) *strext(Name)=0;
	xrCriticalSectionGuard guard(creationGuard);
	fix_texture_name(Name);
	// ***** first pass - search already loaded texture
	LPSTR N = LPSTR(Name);
	map_TextureIt I = m_textures.find(N);
	if (I != m_textures.end()) return I->second;
	else
	{
		CTexture* T = xr_new<CTexture>();
		T->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_textures.insert(mk_pair(T->set_name(Name), T));
		if (ps_r__tex_holder_diag) // see DumpTextureHolders
		{
			T->DiagFrameCount = u16(RtlCaptureStackBackTrace(1, 28, T->DiagFrames, nullptr));
			T->DiagLevelGen = u16(g_tex_level_gen);
		}
		T->Preload();
        const ref_texture result(T); // Own caller result before any worker can complete.
        if (Device.b_is_Ready) QueueTextureLoad(result);
        return result;
	}
}

void CResourceManager::QueueTextureLoad(const ref_texture &texture) {
  if (!texture)
    return;
  bool expected = false;
  if (!texture->loadQueued.compare_exchange_strong(expected, true,
                                                   std::memory_order_acq_rel))
    return;
  const DWORD caller = GetCurrentThreadId();
  bool accepted = false;
  try {
    accepted = pendingTextureLoads.Submit(
        texture, texture._get(),
        [](auto work) { textures_load_tasks.run(work); },
        [caller](const ref_texture &owner) {
          if (caller != GetCurrentThreadId()) {
            PROF_THREAD("X-Ray PPL Thread")
          }
          try {
            owner->Load();
          } catch (...) {
            owner->bLoading = false;
            owner->loadQueued.store(false, std::memory_order_release);
            throw;
          }
          owner->loadQueued.store(false, std::memory_order_release);
        });
  } catch (...) {
    texture->loadQueued.store(false, std::memory_order_release);
    throw;
  }
  if (!accepted)
    texture->loadQueued.store(false, std::memory_order_release);
}
void CResourceManager::PrefetchTexture(LPCSTR name) {
  const auto texture = _CreateTexture(name);
  xrCriticalSectionGuard guard(creationGuard);
  if (texture && std::find(prefetchedTextures.begin(), prefetchedTextures.end(),
                           texture) == prefetchedTextures.end())
    prefetchedTextures.push_back(texture);
}
void CResourceManager::ReleasePrefetchedTextures() {
  xrCriticalSectionGuard guard(creationGuard);
  prefetchedTextures.clear();
}
void CResourceManager::CollectTextureLoads() {
  xrCriticalSectionGuard guard(creationGuard);
  pendingTextureLoads.Collect();
}
void CResourceManager::DrainTextureLoads(bool close) {
  if (close)
    pendingTextureLoads.Close();
  textures_load_tasks.wait();
  CollectTextureLoads();
}

namespace
{
std::atomic<u64> s_wait_us{0};
std::atomic<u32> s_wait_count{0};
std::atomic<u32> s_deferred{0};
xrCriticalSection s_worst_lock;
u64 s_worst_us = 0;
shared_str s_worst_name;

u32 s_residency_frame = u32(-1);
u32 s_deferred_window = 0;
u32 s_deferred_next_ms = 0;
#ifdef USE_DX11
u32 s_vram_next_ms = 0;
IDXGIAdapter3* s_adapter3 = nullptr;
bool s_adapter3_tried = false;

bool query_local_vram(DXGI_QUERY_VIDEO_MEMORY_INFO& local)
{
	if (!s_adapter3_tried)
	{
		s_adapter3_tried = true;
		if (HW.m_pAdapter)
			HW.m_pAdapter->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&s_adapter3);
	}
	return s_adapter3 && SUCCEEDED(s_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local));
}

#endif
}

void CResourceManager::NoteTextureWait(const CTexture* T, u64 us)
{
	s_wait_us.fetch_add(us, std::memory_order_relaxed);
	s_wait_count.fetch_add(1, std::memory_order_relaxed);
	xrCriticalSectionGuard guard(s_worst_lock);
	if (us > s_worst_us)
	{
		s_worst_us = us;
		s_worst_name = T->cName;
	}
}

void CResourceManager::NoteTextureDeferred()
{
	s_deferred.fetch_add(1, std::memory_order_relaxed);
}

void CResourceManager::ResidencyFrame()
{
	// Render() can run more than once per frame (scope viewport); report once.
	if (s_residency_frame == Device.dwFrame)
		return;
	s_residency_frame = Device.dwFrame;

	// Texture Residency (LOD swaps, classes, VRAM pressure trims) was retired for Texture Streaming
	// in v0.7.7. What stays is its telemetry: texture wait time and the VRAM usage log.
	const u64 waited = s_wait_us.exchange(0, std::memory_order_relaxed);
	const u32 waits = s_wait_count.exchange(0, std::memory_order_relaxed);
	u64 worst;
	shared_str worst_name;
	{
		xrCriticalSectionGuard guard(s_worst_lock);
		worst = s_worst_us;
		worst_name = s_worst_name;
		s_worst_us = 0;
		s_worst_name = nullptr;
	}
	if (ps_r__tex_wait_log && waited >= u64(ps_r__tex_wait_log) * 1000)
		Msg("! [TexWait] frame %u: render thread waited %.1f ms on %u texture load(s), longest %.1f ms: %s",
			Device.dwFrame, float(waited) / 1000.f, waits, float(worst) / 1000.f,
			worst_name.size() ? worst_name.c_str() : "?");

	// Deferred binds are expected while new textures stream in; summarise once a second,
	// only while the VRAM log is on (r__tex_vram_log).
	s_deferred_window += s_deferred.exchange(0, std::memory_order_relaxed);
	if (Device.dwTimeGlobal >= s_deferred_next_ms)
	{
		if (s_deferred_window && ps_r__tex_vram_log)
			Msg("* [TexWait] last second: %u bind(s) drew without a still-loading texture instead of waiting",
				s_deferred_window);
		s_deferred_window = 0;
		s_deferred_next_ms = Device.dwTimeGlobal + 1000;
	}

#ifdef USE_DX11
	const u32 now = Device.dwTimeGlobal;
	DXGI_QUERY_VIDEO_MEMORY_INFO local = {};
	if (!ps_r__tex_vram_log || now < s_vram_next_ms || !query_local_vram(local))
		return;
	s_vram_next_ms = now + u32(ps_r__tex_vram_log) * 1000;
	u64 tex_bytes = 0;
	u32 tex_count = 0;
	{
		xrCriticalSectionGuard guard(creationGuard);
		for (const auto& entry : m_textures)
		{
			// Staging textures not drawn yet live in system RAM, not VRAM.
			if (!entry.second->flags.bLoaded || entry.second->flags.bLoadedAsStaging)
				continue;
			tex_bytes += entry.second->TrueBytes ? entry.second->TrueBytes : entry.second->flags.MemoryUsage;
			++tex_count;
		}
	}
	const u64 mb = 1024 * 1024;
	// Usage above budget means the driver is paging video memory out to system RAM, a stutter source.
	Msg("%s [TexVRAM] usage %llu MB of budget %llu MB (%.0f%%), %u textures in VRAM %llu MB",
		local.CurrentUsage > local.Budget ? "!" : "*", local.CurrentUsage / mb, local.Budget / mb,
		local.Budget ? 100.0 * double(local.CurrentUsage) / double(local.Budget) : 0.0, tex_count, tex_bytes / mb);
#endif
}

void CResourceManager::DumpTextureResidency()
{
#ifdef USE_DX11
	struct Row
	{
		shared_str name;
		bool loaded;
		bool staging;
		u32 width, height, mips, array_size;
		u32 format;
		u64 true_bytes;
		u32 legacy_bytes;
		u32 idle_ms;
	};

	xr_vector<Row> rows;
	const u32 now = Device.dwTimeGlobal;
	{
		xrCriticalSectionGuard guard(creationGuard);
		rows.reserve(m_textures.size());
		for (const auto& entry : m_textures)
		{
			const CTexture* T = entry.second;
			const D3D_TEXTURE2D_DESC& d = T->get_desc_nowait();
			Row row;
			row.name = entry.first;
			row.loaded = T->flags.bLoaded != 0;
			row.staging = T->flags.bLoadedAsStaging != 0;
			row.width = d.Width;
			row.height = d.Height;
			row.mips = d.MipLevels;
			row.array_size = d.ArraySize;
			row.format = (u32)d.Format;
			row.true_bytes = T->TrueBytes;
			row.legacy_bytes = T->flags.MemoryUsage;
			row.idle_ms = now - T->dwLastUsedTime;
			rows.push_back(row);
		}
	}

	string64 stamp;
	string_path fname, path;
	xr_sprintf(fname, sizeof(fname), "tex_res_dump_%s.csv", timestamp(stamp));
	FS.update_path(path, "$logs$", fname);

	IWriter* W = FS.w_open(path);
	if (!W)
	{
		Msg("! [TexRes] dump: could not open [%s]", path);
		return;
	}

	W->w_string("name,loaded,staging,width,height,mips,array_size,format,true_bytes,legacy_bytes,idle_s");
	u64 total_true = 0, total_legacy = 0;
	u32 loaded_count = 0;
	string1024 line;
	for (const auto& row : rows)
	{
		xr_sprintf(line, sizeof(line), "%s,%d,%d,%u,%u,%u,%u,%u,%llu,%u,%.1f",
			row.name.c_str(), row.loaded ? 1 : 0, row.staging ? 1 : 0,
			row.width, row.height, row.mips, row.array_size, row.format,
			row.true_bytes, row.legacy_bytes, row.idle_ms / 1000.0f);
		W->w_string(line);
		if (row.loaded)
		{
			total_true += row.true_bytes;
			total_legacy += row.legacy_bytes;
			++loaded_count;
		}
	}
	FS.w_close(W);

	const u64 mb = 1024 * 1024;
	Msg("* [TexRes] dump: %u textures (%u loaded), true %llu MB, legacy %llu MB, wrote [%s]",
		(u32)rows.size(), loaded_count, total_true / mb, total_legacy / mb, path);
#endif
}

// DIAGNOSTIC (r__tex_holder_diag, 2026-11-27). After a fast travel the next level reloaded 5106
// textures (20 GB) because 4128 were still registered after the old level's unload, 3090 of them
// with exactly one reference left. A texture's creation call stack usually names its owner
// (particles, environment, a model cache, script UI...), so survivors are grouped by it.
// Addresses print as module+offset; resolve them with the build's PDB.
void CResourceManager::DumpTextureHolders()
{
	if (!ps_r__tex_holder_diag)
		return;
	struct Group
	{
		void* frames[28];
		u16 frame_count;
		u32 count = 0;
		u64 bytes = 0;
		u32 per_gen[4] = {};
		xr_vector<shared_str> examples;
	};
	xr_map<u64, Group> groups;
	u32 total = 0, skipped_special = 0;
	{
		xrCriticalSectionGuard guard(creationGuard);
		for (const auto& entry : m_textures)
		{
			const CTexture* T = entry.second;
			LPCSTR name = entry.first;
			if (T->flags.bUser || strchr(name, '$') || !strncmp(name, "ui\\", 3) || !strncmp(name, "ui/", 3))
			{
				++skipped_special;
				continue;
			}
			++total;
			// group by 20 frames: model textures share their first ~10 frames (model load ->
			// blender compile), the owner that created the model sits deeper
			const u16 key_frames = T->DiagFrameCount < 20 ? T->DiagFrameCount : 20;
			u64 key = 1469598103934665603ull;
			for (u16 i = 0; i < key_frames; ++i)
				key = (key ^ u64(uintptr_t(T->DiagFrames[i]))) * 1099511628211ull;
			Group& g = groups[key];
			if (!g.count)
			{
				g.frame_count = T->DiagFrameCount;
				for (u16 i = 0; i < T->DiagFrameCount; ++i)
					g.frames[i] = T->DiagFrames[i];
			}
			++g.count;
			g.bytes += T->TrueBytes ? T->TrueBytes : T->flags.MemoryUsage;
			++g.per_gen[T->DiagLevelGen < 3 ? T->DiagLevelGen : 3];
			if (g.examples.size() < 4)
				g.examples.push_back(entry.first);
		}
	}
	xr_vector<const Group*> sorted;
	for (const auto& it : groups)
		sorted.push_back(&it.second);
	std::sort(sorted.begin(), sorted.end(), [](const Group* a, const Group* b) { return a->count > b->count; });
	Msg("* [TexHolder] %u textures still registered after level unload (%u $/ui/user skipped), %u creation call sites; gen 0 = created before the first level",
		total, skipped_special, u32(sorted.size()));
	const u32 shown = sorted.size() < 40 ? u32(sorted.size()) : 40u;
	for (u32 n = 0; n < shown; ++n)
	{
		const Group& g = *sorted[n];
		string4096 frames = "";
		for (u16 i = 0; i < g.frame_count; ++i)
		{
			HMODULE module = nullptr;
			char module_name[MAX_PATH] = "?";
			uintptr_t base = 0;
			if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					LPCSTR(g.frames[i]), &module) && module)
			{
				GetModuleFileNameA(module, module_name, sizeof(module_name));
				base = uintptr_t(module);
			}
			LPCSTR short_name = strrchr(module_name, '\\');
			short_name = short_name ? short_name + 1 : module_name;
			string128 one;
			xr_sprintf(one, " %s+0x%llx", short_name, u64(uintptr_t(g.frames[i]) - base));
			xr_strcat(frames, one);
		}
		string512 examples = "";
		for (const shared_str& e : g.examples)
		{
			xr_strcat(examples, " ");
			xr_strcat(examples, e.c_str());
		}
		Msg("* [TexHolder] #%u: %u textures ~%llu MB (gen0 %u, gen1 %u, gen2 %u, gen3+ %u) e.g.%s | created at:%s",
			n + 1, g.count, g.bytes / (1024 * 1024), g.per_gen[0], g.per_gen[1], g.per_gen[2], g.per_gen[3],
			examples, frames);
	}
}

void CResourceManager::_DeleteTexture(const CTexture* T)
{
	// DBG_VerifyTextures	();

	if (0 == (T->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*T->cName);
	map_Texture::iterator I = m_textures.find(N);
	if (I != m_textures.end())
	{
		m_textures.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find texture surface '%s'", *T->cName);
}

CTexture* CResourceManager::_FindTexture(LPCSTR _Name)
{
	if (!_Name || !_Name[0]) return 0;
	if (0 == xr_strcmp(_Name, "null")) return 0;

	string_path Name;
	xr_strcpy(Name, _Name);
	fix_texture_name(Name);

	xrCriticalSectionGuard guard(creationGuard);
	map_TextureIt I = m_textures.find(LPSTR(Name));
	return I != m_textures.end() ? I->second : 0;
}

#ifdef DEBUG
void	CResourceManager::DBG_VerifyTextures	()
{
	map_Texture::iterator I		= m_textures.begin	();
	map_Texture::iterator E		= m_textures.end	();
	for (; I!=E; I++) 
	{
		R_ASSERT(I->first);
		R_ASSERT(I->second);
		R_ASSERT(I->second->cName);
		R_ASSERT(0==xr_strcmp(I->first,*I->second->cName));
	}
}
#endif

//--------------------------------------------------------------------------------------------------------------
CMatrix* CResourceManager::_CreateMatrix(LPCSTR Name)
{
	R_ASSERT(Name && Name[0]);
	if (0 == stricmp(Name, "$null")) return NULL;

	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_Matrix::iterator I = m_matrices.find(N);
	if (I != m_matrices.end()) return I->second;
	else
	{
		CMatrix* M = xr_new<CMatrix>();
		M->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		M->dwReference.store(1, std::memory_order_relaxed);
		m_matrices.insert(mk_pair(M->set_name(Name), M));
		return M;
	}
}

void CResourceManager::_DeleteMatrix(const CMatrix* M)
{
	if (0 == (M->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*M->cName);
	map_Matrix::iterator I = m_matrices.find(N);
	if (I != m_matrices.end())
	{
		m_matrices.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find xform-def '%s'", *M->cName);
}

//--------------------------------------------------------------------------------------------------------------
CConstant* CResourceManager::_CreateConstant(LPCSTR Name)
{
	R_ASSERT(Name && Name[0]);
	if (0 == stricmp(Name, "$null")) return NULL;

	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_Constant::iterator I = m_constants.find(N);
	if (I != m_constants.end()) return I->second;
	else
	{
		CConstant* C = xr_new<CConstant>();
		C->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		C->dwReference.store(1, std::memory_order_relaxed);
		m_constants.insert(mk_pair(C->set_name(Name), C));
		return C;
	}
}

void CResourceManager::_DeleteConstant(const CConstant* C)
{
	if (0 == (C->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*C->cName);
	map_Constant::iterator I = m_constants.find(N);
	if (I != m_constants.end())
	{
		m_constants.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find R1-constant-def '%s'", *C->cName);
}

//--------------------------------------------------------------------------------------------------------------
bool cmp_tl(const std::pair<u32, ref_texture>& _1, const std::pair<u32, ref_texture>& _2)
{
	return _1.first < _2.first;
}

STextureList* CResourceManager::_CreateTextureList(STextureList& L)
{
	xrCriticalSectionGuard guard(creationGuard);
	std::sort(L.begin(), L.end(), cmp_tl);
	for (u32 it = 0; it < lst_textures.size(); it++)
	{
		STextureList* base = lst_textures[it];
		if (L.equal(*base)) return base;
	}
	STextureList* lst = xr_new<STextureList>(L);
	//lst->_copy(L);
	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;

	lst_textures.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteTextureList(const STextureList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_textures, L)) return;
	Msg("! ERROR: Failed to find compiled list of textures");
}

//--------------------------------------------------------------------------------------------------------------
SMatrixList* CResourceManager::_CreateMatrixList(SMatrixList& L)
{
	BOOL bEmpty = TRUE;
	for (u32 i = 0; i < L.size(); i++)
		if (L[i])
		{
			bEmpty = FALSE;
			break;
		}
	if (bEmpty) return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < lst_matrices.size(); it++)
	{
		SMatrixList* base = lst_matrices[it];
		if (L.equal(*base)) return base;
	}
	SMatrixList* lst = xr_new<SMatrixList>(L);
	//lst->_copy(L);

	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	lst_matrices.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteMatrixList(const SMatrixList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_matrices, L)) return;
	Msg("! ERROR: Failed to find compiled list of xform-defs");
}

//--------------------------------------------------------------------------------------------------------------
SConstantList* CResourceManager::_CreateConstantList(SConstantList& L)
{
	BOOL bEmpty = TRUE;
	for (u32 i = 0; i < L.size(); i++)
		if (L[i])
		{
			bEmpty = FALSE;
			break;
		}
	if (bEmpty) return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < lst_constants.size(); it++)
	{
		SConstantList* base = lst_constants[it];
		if (L.equal(*base)) return base;
	}
	SConstantList* lst = xr_new<SConstantList>(L);
	//lst->_copy(L);

	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	lst_constants.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteConstantList(const SConstantList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_constants, L)) return;
	Msg("! ERROR: Failed to find compiled list of r1-constant-defs");
}

//--------------------------------------------------------------------------------------------------------------
dx10ConstantBuffer* CResourceManager::_CreateConstantBuffer(ID3DShaderReflectionConstantBuffer* pTable)
{
	VERIFY(pTable);
	xrCriticalSectionGuard guard(creationGuard);
	dx10ConstantBuffer* pTempBuffer = xr_new<dx10ConstantBuffer>(pTable);

	for (u32 it = 0; it < v_constant_buffer.size(); it++)
	{
		dx10ConstantBuffer* buf = v_constant_buffer[it];
		if (pTempBuffer->Similar(*buf))
		{
			xr_delete(pTempBuffer);
			return buf;
		}
	}

	pTempBuffer->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_constant_buffer.push_back(pTempBuffer);
	return pTempBuffer;
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::_DeleteConstantBuffer(const dx10ConstantBuffer* pBuffer)
{
	if (0 == (pBuffer->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_constant_buffer, pBuffer)) return;
	Msg("! ERROR: Failed to find compiled constant buffer");
}

//--------------------------------------------------------------------------------------------------------------
SInputSignature* CResourceManager::_CreateInputSignature(ID3DBlob* pBlob)
{
	VERIFY(pBlob);
	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < v_input_signature.size(); it++)
	{
		SInputSignature* sign = v_input_signature[it];
		if ((pBlob->GetBufferSize() == sign->signature->GetBufferSize()) &&
			(!(memcmp(pBlob->GetBufferPointer(), sign->signature->GetBufferPointer(), pBlob->GetBufferSize()))))
		{
			return sign;
		}
	}

	SInputSignature* pSign = xr_new<SInputSignature>(pBlob);

	pSign->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_input_signature.push_back(pSign);

	return pSign;
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::_DeleteInputSignature(const SInputSignature* pSignature)
{
	if (0 == (pSignature->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_input_signature, pSignature)) return;
	Msg("! ERROR: Failed to find compiled constant buffer");
}

#ifdef USE_DX11
// Texture reuse across a level change (r4_level_transition.cpp).
void CResourceManager::RetainTransitionTexture(LPCSTR name)
{
	if (!name || !name[0] || strchr(name, '$'))
		return;
	string_path normalized;
	xr_strcpy(normalized, name);
	fix_texture_name(normalized);
	_strlwr(normalized);
	xrCriticalSectionGuard guard(creationGuard);
	auto i = m_textures.find(normalized);
	if (i == m_textures.end())
		return;
	CTexture* t = i->second;
	if (t->IsLoading() || !t->flags.bLoaded || t->flags.bUser || !t->transitionSourceKey || t->transitionSourceKey != t->ReuseSourceKey())
		return;
	if (std::find(transitionTextures.begin(), transitionTextures.end(), t) == transitionTextures.end())
		transitionTextures.emplace_back(t);
}
void CResourceManager::ValidateTransitionTextures()
{
	xrCriticalSectionGuard guard(creationGuard);
	u64 bytes = 0;
	u32 invalid = 0;
	for (auto i = transitionTextures.begin(); i != transitionTextures.end();)
	{
		if (!(*i)->transitionSourceKey || (*i)->transitionSourceKey != (*i)->ReuseSourceKey())
		{
			i = transitionTextures.erase(i);
			++invalid;
		}
		else
		{
			bytes += (*i)->flags.MemoryUsage;
			++i;
		}
	}
	if (!strstr(Core.Params, "-no_texture_transition_reuse"))
		Msg("[PERF-TEXTURE-REUSE] phase=validate retained=%u invalid=%u bytes=%llu", u32(transitionTextures.size()), invalid, bytes);
}
void CResourceManager::ReleaseTransitionTextures()
{
	xrCriticalSectionGuard guard(creationGuard);
	if (transitionTextures.empty())
		return;
	u32 used = 0;
	u64 bytes = 0;
	for (const auto& t : transitionTextures)
	{
		if (t->dwReference.load(std::memory_order_relaxed) > 1)
		{
			++used;
			bytes += t->flags.MemoryUsage;
		}
	}
	Msg("[PERF-TEXTURE-REUSE] phase=release retained=%u owned_elsewhere=%u bytes=%llu", u32(transitionTextures.size()), used, bytes);
	transitionTextures.clear();
}
#endif
