#include "stdafx.h"
#pragma hdrstop

#include "ModelPool.h"
#include "../../xrCore/perf_slow_event.h"

// The spawn prefetch thread creates and releases models while the main thread does the same. These two
// flags describe the call in progress, so each thread needs its own; and the pool, the registry and the
// delete queue are guarded by PoolLock (they were shared without one, which corrupted them now and then
// and crashed the game when the pool was emptied at quit).
static thread_local BOOL t_force_discard = FALSE;
static thread_local BOOL t_allow_children_duplicate = TRUE;

#ifndef _EDITOR
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrEngine/fmesh.h"
#include "../../xrCore/spawn_cost.h"
#include "fhierrarhyvisual.h"
#include "SkeletonAnimated.h"
#include "fvisual.h"
#include "fprogressive.h"
#include "fskinned.h"
#include "flod.h"
#include "ftreevisual.h"
#include "ParticleGroup.h"
#include "ParticleEffect.h"
#else
    #include "fmesh.h"
    #include "fvisual.h"
    #include "fprogressive.h"
    #include "ParticleEffect.h"
    #include "ParticleGroup.h"
	#include "fskinned.h"
    #include "fhierrarhyvisual.h"
    #include "SkeletonAnimated.h"
	#include "IGame_Persistent.h"
#endif

dxRender_Visual* CModelPool::Instance_Create(u32 type)
{
	dxRender_Visual* V = NULL;

	// Check types
	switch (type)
	{
	case MT_NORMAL: // our base visual
		V = xr_new<Fvisual>();
		break;
	case MT_HIERRARHY:
		V = xr_new<FHierrarhyVisual>();
		break;
	case MT_PROGRESSIVE: // dynamic-resolution visual
		V = xr_new<FProgressive>();
		break;
	case MT_SKELETON_ANIM:
		V = xr_new<CKinematicsAnimated>();
		break;
	case MT_SKELETON_RIGID:
		V = xr_new<CKinematics>();
		break;
	case MT_SKELETON_GEOMDEF_PM:
		V = xr_new<CSkeletonX_PM>();
		break;
	case MT_SKELETON_GEOMDEF_ST:
		V = xr_new<CSkeletonX_ST>();
		break;
	case MT_PARTICLE_EFFECT:
		V = xr_new<PS::CParticleEffect>();
		break;
	case MT_PARTICLE_GROUP:
		V = xr_new<PS::CParticleGroup>();
		break;
#ifndef _EDITOR
	case MT_LOD:
		V = xr_new<FLOD>();
		break;
	case MT_TREE_ST:
		V = xr_new<FTreeVisual_ST>();
		break;
	case MT_TREE_PM:
		V = xr_new<FTreeVisual_PM>();
		break;
#endif
	default:
		FATAL("Unknown visual type");
		break;
	}
	R_ASSERT(V);
	V->Type = type;
	return V;
}

// DIAGNOSTIC (r__tex_holder_diag, 2026-11-27): which code holds model instances after a level
// unload. A registered instance that is not back in the Pool at that point is still owned by
// someone, and keeps its base model (and every texture of it) alive into the next level.
extern int ps_r__tex_holder_diag; // xrRender_console.cpp
namespace
{
struct ModelInstanceStack
{
	void* frames[28];
	u16 count;
};
xrCriticalSection s_instance_stack_lock;
xr_map<dxRender_Visual*, ModelInstanceStack>& instance_stacks()
{
	static xr_map<dxRender_Visual*, ModelInstanceStack>* map = xr_new<xr_map<dxRender_Visual*, ModelInstanceStack>>();
	return *map;
}
void note_instance(dxRender_Visual* V)
{
	if (!ps_r__tex_holder_diag || !V)
		return;
	ModelInstanceStack s{};
	s.count = u16(RtlCaptureStackBackTrace(2, 28, s.frames, nullptr));
	xrCriticalSectionGuard guard(s_instance_stack_lock);
	instance_stacks()[V] = s;
}
void forget_instance(dxRender_Visual* V)
{
	xrCriticalSectionGuard guard(s_instance_stack_lock);
	instance_stacks().erase(V);
}
// Copies that took a reference on a registered base in Instance_Duplicate but were never put in
// Registry: their owners free them with xr_delete, which never gives that reference back.
struct UnregisteredDuplicate
{
	shared_str base;
	ModelInstanceStack stack;
};
xr_map<dxRender_Visual*, UnregisteredDuplicate>& unregistered_duplicates()
{
	static xr_map<dxRender_Visual*, UnregisteredDuplicate>* map = xr_new<xr_map<dxRender_Visual*, UnregisteredDuplicate>>();
	return *map;
}
void note_unregistered_duplicate(dxRender_Visual* copy, const shared_str& base)
{
	if (!ps_r__tex_holder_diag)
		return;
	UnregisteredDuplicate d;
	d.base = base;
	d.stack.count = u16(RtlCaptureStackBackTrace(1, 28, d.stack.frames, nullptr));
	xrCriticalSectionGuard guard(s_instance_stack_lock);
	unregistered_duplicates()[copy] = d;
}
void note_registered(dxRender_Visual* copy)
{
	xrCriticalSectionGuard guard(s_instance_stack_lock);
	unregistered_duplicates().erase(copy);
}
}

void CModelPool::DumpLiveInstances()
{
	if (!ps_r__tex_holder_diag)
		return;
	xr_set<dxRender_Visual*> pooled;
	for (const auto& it : Pool)
		pooled.insert(it.second);
	struct Group
	{
		ModelInstanceStack stack{};
		u32 count = 0;
		xr_vector<shared_str> examples;
	};
	xr_map<u64, Group> groups;
	u32 live = 0, unknown = 0;
	{
		xrCriticalSectionGuard guard(s_instance_stack_lock);
		for (const auto& it : Registry)
		{
			dxRender_Visual* V = it.first;
			if (pooled.count(V))
				continue;
			++live;
			const auto found = instance_stacks().find(V);
			ModelInstanceStack s{};
			if (found != instance_stacks().end())
				s = found->second;
			else
				++unknown;
			const u16 key_frames = s.count < 20 ? s.count : 20;
			u64 key = 1469598103934665603ull;
			for (u16 i = 0; i < key_frames; ++i)
				key = (key ^ u64(uintptr_t(s.frames[i]))) * 1099511628211ull;
			Group& g = groups[key];
			if (!g.count)
				g.stack = s;
			++g.count;
			if (g.examples.size() < 4)
				g.examples.push_back(it.second);
		}
	}
	{
		u32 zero = 0, positive = 0;
		u64 refs_total = 0;
		{
			xrSRWLockGuard g(ModelsLock, true);
			for (const ModelDef& m : Models)
			{
				if (m.refs) { ++positive; refs_total += m.refs; }
				else ++zero;
			}
		}
		Msg("* [ModelLive] base models after unload: %u with refs > 0 (%llu refs in all), %u with refs 0", positive, refs_total, zero);
	}
	{
		struct DupGroup { ModelInstanceStack stack{}; u32 count = 0; xr_vector<shared_str> examples; };
		xr_map<u64, DupGroup> dup_groups;
		{
			xrCriticalSectionGuard guard(s_instance_stack_lock);
			for (const auto& it : unregistered_duplicates())
			{
				const ModelInstanceStack& st = it.second.stack;
				const u16 key_frames = st.count < 12 ? st.count : 12;
				u64 key = 1469598103934665603ull;
				for (u16 i = 0; i < key_frames; ++i)
					key = (key ^ u64(uintptr_t(st.frames[i]))) * 1099511628211ull;
				DupGroup& g = dup_groups[key];
				if (!g.count) g.stack = st;
				++g.count;
				if (g.examples.size() < 4) g.examples.push_back(it.second.base);
			}
		}
		xr_vector<const DupGroup*> dups;
		for (const auto& it : dup_groups) dups.push_back(&it.second);
		std::sort(dups.begin(), dups.end(), [](const DupGroup* a, const DupGroup* b) { return a->count > b->count; });
		Msg("* [ModelLive] %u unregistered copies took a base reference this session (never released), %u call sites",
			u32(unregistered_duplicates().size()), u32(dups.size()));
		for (u32 n = 0; n < dups.size() && n < 15; ++n)
		{
			string4096 frames = "";
			for (u16 i = 0; i < dups[n]->stack.count; ++i)
			{
				HMODULE module = nullptr;
				uintptr_t base = 0;
				if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
						LPCSTR(dups[n]->stack.frames[i]), &module) && module)
					base = uintptr_t(module);
				string64 one;
				xr_sprintf(one, " +0x%llx", u64(uintptr_t(dups[n]->stack.frames[i]) - base));
				xr_strcat(frames, one);
			}
			string512 examples = "";
			for (const shared_str& e : dups[n]->examples) { xr_strcat(examples, " "); xr_strcat(examples, e.c_str()); }
			Msg("* [ModelLive] dup #%u: %u copies of e.g.%s | at:%s", n + 1, dups[n]->count, examples, frames);
		}
	}

	xr_vector<const Group*> sorted;
	for (const auto& it : groups)
		sorted.push_back(&it.second);
	std::sort(sorted.begin(), sorted.end(), [](const Group* a, const Group* b) { return a->count > b->count; });
	Msg("* [ModelLive] %u model instances still held after level unload (%u pooled, %u without a recorded stack), %u base models, %u creation sites",
		live, u32(pooled.size()), unknown, u32(Models.size()), u32(sorted.size()));
	const u32 shown = sorted.size() < 30 ? u32(sorted.size()) : 30u;
	for (u32 n = 0; n < shown; ++n)
	{
		const Group& g = *sorted[n];
		string4096 frames = "";
		for (u16 i = 0; i < g.stack.count; ++i)
		{
			HMODULE module = nullptr;
			char module_name[MAX_PATH] = "?";
			uintptr_t base = 0;
			if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					LPCSTR(g.stack.frames[i]), &module) && module)
			{
				GetModuleFileNameA(module, module_name, sizeof(module_name));
				base = uintptr_t(module);
			}
			LPCSTR short_name = strrchr(module_name, '\\');
			short_name = short_name ? short_name + 1 : module_name;
			string128 one;
			xr_sprintf(one, " %s+0x%llx", short_name, u64(uintptr_t(g.stack.frames[i]) - base));
			xr_strcat(frames, one);
		}
		string512 examples = "";
		for (const shared_str& e : g.examples)
		{
			xr_strcat(examples, " ");
			xr_strcat(examples, e.c_str());
		}
		Msg("* [ModelLive] #%u: %u instances e.g.%s | created at:%s", n + 1, g.count, examples, frames);
	}
}

dxRender_Visual* CModelPool::Instance_Duplicate(dxRender_Visual* V)
{
	PERF_SCOPE("model_duplicate", "");
	R_ASSERT(V);
	dxRender_Visual* N = Instance_Create(V->Type);
	N->Copy(V);
	N->Spawn();
	{
		// inc ref counter: exclusive, refs++ is a write. Under the shared lock two threads duplicating the
		// same base model could lose an increment and the base be freed while an instance still uses it.
		xrSRWLockGuard g(ModelsLock);
		auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
		if (it != Models.end() && it->model == V)
		{
			it->refs++;
			note_unregistered_duplicate(N, it->name); // r__tex_holder_diag; Create() clears it on Registry.insert
		}
		return N;
	}
}

dxRender_Visual* CModelPool::Instance_Load(const char* N, BOOL allow_register, bool assert)
{
	PERF_SCOPE("model_load", N);
	dxRender_Visual* V;
	string_path fn;
	string_path name;

	// Add default ext if no ext at all
	if (0 == strext(N)) strconcat(sizeof(name), name, N, ".ogf");
	else xr_strcpy(name, sizeof(name), N);

	// Load data from MESHES or LEVEL
	if (!FS.exist(N))
	{
		if (!FS.exist(fn, "$level$", name))
			if (!FS.exist(fn, "$game_meshes$", name))
			{
#ifdef _EDITOR
				Msg("!Can't find model file '%s'.",name);
                return 0;
#else
				if (assert)	
					Debug.fatal(DEBUG_INFO, "Can't find model file '%s'.", name);
				else
					return nullptr;
#endif
			}
	}
	else
	{
		xr_strcpy(fn, N);
	}

	// Actual loading
#ifdef DEBUG
	if (bLogging)		Msg		("- Uncached model loading: %s",fn);
#endif // DEBUG

	IReader* data = [&] { PERF_SCOPE("model_file_open", N); return FS.r_open(fn); }();
	ogf_header H;
	data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
	V = Instance_Create(H.type);
	V->Load(N, data, 0);
	FS.r_close(data);
	g_pGamePersistent->RegisterModel(V);

	// Registration
	if (allow_register) 
		V = Instance_Register(N, V);

	return V;
}

dxRender_Visual* CModelPool::Instance_Load(LPCSTR name, IReader* data, BOOL allow_register)
{
	PERF_SCOPE("model_load_data", name);
	dxRender_Visual* V;

	ogf_header H;
	data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
	V = Instance_Create(H.type);
	V->Load(name, data, 0);

	// Registration
	if (allow_register) 
		V = Instance_Register(name, V);
	return V;
}

dxRender_Visual* CModelPool::Instance_Register(LPCSTR N, dxRender_Visual* V)
{
	// Registration
	shared_str S(N);
	xrSRWLockGuard g(ModelsLock);

	// Double-check for duplicate model
	for (auto& M : Models)
	{
		if (M.name == S)
		{
			// Slop-Ray 2026-11-27: no refs++ here. refs counts handed-out instances, and the caller
			// (Create) takes that reference itself through Instance_Duplicate. Counting it here too
			// gave the base one reference no instance ever releases whenever two threads loaded the
			// same model at once, so it could never reach 0: the model and all its textures stayed
			// for the rest of the session and were reloaded on every level change (~10 GB after two
			// changes, found with r__tex_holder_diag).

			// Destroy the redundant one we just loaded
			V->Release();
			xr_delete(V);

			// Return the existing model
			return M.model;
		}
	}

	ModelDef M;
	M.name = S;
	M.model = V;

	auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
	Models.insert(it, std::move(M));

	return V;
}


void CModelPool::Destroy()
{
	// Pool
	Pool.clear();

	// Registry
	while (!Registry.empty())
	{
		REGISTRY_IT it = Registry.begin();
		dxRender_Visual* V = (dxRender_Visual*)it->first;
		if (!V)
		{
			Registry.erase(it);
			continue;
		}
#ifdef _DEBUG
		Msg				("ModelPool: Destroy object: '%s'",*V->dbg_name);
#endif
		DeleteInternal(V,TRUE);
	}

	// Base/Reference
	{
		xrSRWLockGuard g(ModelsLock);
		for (auto& M : Models)
		{
			M.model->Release();
			xr_delete(M.model);
		}
		Models.clear();
	}

	// cleanup motions container
	g_pMotionsContainer->clean(false);
}

CModelPool::CModelPool()
{
	bLogging = TRUE;
	g_pMotionsContainer = xr_new<motions_container>();
}

CModelPool::~CModelPool()
{
	Destroy();
	xr_delete(g_pMotionsContainer);
}

dxRender_Visual* CModelPool::Instance_Find(LPCSTR N)
{
	shared_str S(N);
	dxRender_Visual* Model = 0;
	xrSRWLockGuard g(ModelsLock, true);

	for (auto& M : Models)
	{
		if (S == M.name)
		{
			Model = M.model;
			break;
		}
	}
	return Model;
}

dxRender_Visual* CModelPool::Create(const char* name, IReader* data, bool assert)
{
	PROF_EVENT("CModelPool::Create", PROF_CAT(Streaming));
	PERF_SCOPE("model_create", name);
#ifdef _EDITOR
	if (!name||!name[0])	return 0;
#endif
	spawn_cost::Scope cost(spawn_cost::Model);
	string_path low_name;
	VERIFY(xr_strlen(name)<sizeof(low_name));
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// 0. Search POOL
	dxRender_Visual* pooled = nullptr;
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		POOL_IT it = Pool.find(low_name);
		if (it != Pool.end())
		{
			pooled = it->second;
			Pool.erase(it);
		}
	}
	if (pooled)
	{
		// 1. Instance found
		pooled->Spawn();
		note_instance(pooled); // r__tex_holder_diag
		return pooled;
	}
	else
	{
		// 1. Search for already loaded model (reference, base model)
		dxRender_Visual* Base = Instance_Find(low_name);

		if (0 == Base)
		{
			// 2. If not found
			spawn_cost::Scope load_cost(spawn_cost::ModelLoad);
			t_allow_children_duplicate = FALSE;
			if (data) Base = Instance_Load(low_name, data, TRUE);
			else Base = Instance_Load(low_name, TRUE, assert);
			if (!Base)
			{
				// If not found and assert is false, return nullptr
				return nullptr;
			}
			t_allow_children_duplicate = TRUE;
#ifdef _EDITOR
			if (!Base)		return 0;
#endif
		}
		// 3. If found - return (cloned) reference
		dxRender_Visual* Model = Instance_Duplicate(Base);
		{
			xrCriticalSectionGuard pool_guard(&PoolLock);
			Registry.insert(mk_pair(Model, low_name));
		}
		note_instance(Model); // r__tex_holder_diag
		note_registered(Model);
		return Model;
	}
}

dxRender_Visual* CModelPool::CreateChild(LPCSTR name, IReader* data)
{
	string256 low_name;
	VERIFY(xr_strlen(name)<256);
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// Slop-Ray 2026-11-27: the copy-or-not choice no longer depends on bAllowChildrenDuplicate.
	// That is one flag shared by every thread: Create() clears it while it loads a base model and
	// sets it again afterwards, so with models loading on several threads at once (spawns on the
	// main thread, level load and prefetch on workers) a child loaded fresh here was often
	// duplicated and the fresh instance - never registered, never owned - leaked with its shaders
	// and textures. Measured: ~10 GB of NPC, item and weapon textures from earlier levels still
	// registered after every level unload (r__tex_holder_diag), so each level change reloaded them.

	// 1. A registered model used as a child (an external LOD, for instance): always a copy. Returning
	// the base itself (the old path while the flag was clear) let its owner xr_delete a model the
	// pool still lists. Not put in Registry: CKinematics frees m_lod with xr_delete, which would
	// leave a dangling key. The copy keeps a reference on the base, as before.
	dxRender_Visual* Base = Instance_Find(low_name);
	if (Base)
		return Instance_Duplicate(Base);

	// 2. Not registered (inline children "<model>:<n>" never are): a fresh instance the parent owns
	// and deletes (FHierrarhyVisual / CKinematics destructors).
	if (data) Base = Instance_Load(low_name, data, FALSE);
	else Base = Instance_Load(low_name, FALSE);
	return Base;
}

extern  xr_atomic_bool ENGINE_API g_bRendering; 

void CModelPool::DeleteInternal(dxRender_Visual* & V, BOOL bDiscard)
{
	VERIFY(!g_bRendering);
	if (!V) return;
	V->Depart();
	if (bDiscard || t_force_discard)
	{
		Discard(V, TRUE);
	}
	else
	{
		//
		xrCriticalSectionGuard pool_guard(&PoolLock);
		REGISTRY_IT it = Registry.find(V);
		if (it != Registry.end())
		{
			// Registry entry found - move it to pool and reset changed shader/texture if necessary
			xr_vector<IRenderVisual*>* children = V->get_children();
			V->SetHudShaders(V->hud_def);
			if (children)
				for (auto* child : *children)
                {
					child->ResetShaderTexture();
                }
			else
            {
				V->ResetShaderTexture();
            }

			Pool.insert(mk_pair(it->second, V));
		}
		else
		{
			// Registry entry not-found - just special type of visual / particles / etc.
			xr_delete(V);
		}
	}
	V = NULL;
}

void CModelPool::DeleteDeffered(dxRender_Visual* &V)
{
	if (nullptr==V)
		return;

	xrCriticalSectionGuard guard(&deffered_del_lock);

    if (std::find(ModelsToDeleteDeffer.begin(), ModelsToDeleteDeffer.end(), V) == ModelsToDeleteDeffer.end())
	    ModelsToDeleteDeffer.push_back(V);
	V = nullptr;
}

void CModelPool::Delete(dxRender_Visual* &V, BOOL bDiscard)
{
	if (nullptr==V)
		return;
	if (g_bRendering)
	{
		VERIFY(!bDiscard);
		xrCriticalSectionGuard pool_guard(&PoolLock);
		ModelsToDelete.push_back(V);
	}
	else
	{
		DeleteInternal(V,bDiscard);
	}
	V =	nullptr;
}

void CModelPool::DeleteQueue()
{
	xr_vector<dxRender_Visual*> queued;
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		queued.swap(ModelsToDelete);
	}
	for (u32 it = 0; it < queued.size(); it++)
		DeleteInternal(queued[it]);
}

void CModelPool::DeleteQueuedDeffer()
{
	xrCriticalSectionGuard guard(&deffered_del_lock);

    for (dxRender_Visual* Vis : ModelsToDeleteDeffer)
    {
        if (Vis)
            DeleteInternal(Vis);
    }	

	ModelsToDeleteDeffer.clear();
}

void CModelPool::Discard(dxRender_Visual* & V, BOOL b_complete)
{
	//
	xrCriticalSectionGuard pool_guard(&PoolLock);
	REGISTRY_IT it = Registry.find(V);
	if (it != Registry.end())
	{
		// Base
		const shared_str& name = it->second;
		dxRender_Visual* to_delete = nullptr;
		{
			xrSRWLockGuard g(ModelsLock);

			for (u32 i = 0; i < Models.size(); i++)
			{
				auto I = Models.begin() + i;
				if (I->name == name)
				{
					if (b_complete || strchr(*name, '#'))
					{
						VERIFY(I->refs>0);
						I->refs--;
						if (0 == I->refs)
						{
							to_delete = I->model;
							Models.erase(I);
						}
						break;
					}
					else
					{
						if (I->refs > 0)
							I->refs--;
						break;
					}
				}
			}
		}
		if (to_delete)
		{
			// Release outside ModelsLock: compound visuals may recursively call Discard() on children.
			const BOOL prev_force = t_force_discard;
			t_force_discard = TRUE;
			to_delete->Release();
			xr_delete(to_delete);
			t_force_discard = prev_force;
		}
		// Registry
		forget_instance(V); // r__tex_holder_diag
		xr_delete(V);
		Registry.erase(it);
	}
	else
	{
		// Registry entry not-found - just special type of visual / particles / etc.
		xr_delete(V);
	}
	V = NULL;
}

void CModelPool::Prefetch()
{
	Logging(FALSE);
	// prefetch visuals
	string256 section;
	strconcat(sizeof(section), section, "prefetch_visuals_", g_pGamePersistent->m_game_params.m_game_type);
	CInifile::Sect& sect = pSettings->r_section(section);
	for (CInifile::SectCIt I = sect.Data.begin(); I != sect.Data.end(); I++)
	{
		const CInifile::Item& item = *I;
		dxRender_Visual* V = Create(item.first.c_str());
		Delete(V,FALSE);
	}
	Logging(TRUE);
}

void CModelPool::Prefetch_One(LPCSTR N, bool assert)
{
	Device.WaitSceneRendered(); // GameThread changes this only outside the scene render
	dxRender_Visual* V = Create(N, 0, assert);
	if (V)
		Delete(V,FALSE);
}

bool CModelPool::Exists(LPCSTR N, bool no_prefetch)
{
	string_path low_name;
	VERIFY(xr_strlen(N) < sizeof(low_name));
	xr_strcpy(low_name, N);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// Search pool and return early if exists
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		POOL_IT it = Pool.find(low_name);
		if (it != Pool.end())
			return true;
	}

	// Search for already loaded model (reference, base model) and return early if exists
	dxRender_Visual* Base = Instance_Find(low_name);
	if (Base)
		return true;

	// Prefetch model
    if (no_prefetch) return false;
	dxRender_Visual* V = Create(N, 0, false);
	if (V) 
	{
		Delete(V, FALSE);
		return true;
	}

	return false;
}

dxRender_Visual* CModelPool::CreatePE(PS::CPEDef* source)
{
	PS::CParticleEffect* V = (PS::CParticleEffect*)Instance_Create(MT_PARTICLE_EFFECT);
	V->Compile(source);
	return V;
}

dxRender_Visual* CModelPool::CreatePG(PS::CPGDef* source)
{
	PS::CParticleGroup* V = (PS::CParticleGroup*)Instance_Create(MT_PARTICLE_GROUP);
	V->Compile(source);
	return V;
}

void CModelPool::ClearPool(BOOL b_complete)
{
	xrCriticalSectionGuard pool_guard(&PoolLock);
	POOL_IT _I = Pool.begin();
	POOL_IT _E = Pool.end();
	for (; _I != _E; _I++)
	{
		Discard(_I->second, b_complete);
	}
	Pool.clear();

	if (!b_complete)
		return;

	// Slop-Ray 2026-11-27: a complete clear also frees base models nothing references any more.
	// CLevel disconnect runs models_Clear(FALSE) first (Level_network.cpp): that empties the pool
	// but keeps every base, as a cache for the next level. The level_Unload clear for
	// r__clear_resources_on_unload / r__clear_models_on_unload then found an empty pool and freed
	// nothing, so unused bases and all their textures piled up level after level: 349, 449, 457
	// bases with refs 0 after three unloads, process memory 19 -> 31 GB (r__tex_holder_diag).
	// Collected under the lock and deleted after it: deleting a base deletes its children, and a
	// registered child would take ModelsLock again.
	xr_vector<dxRender_Visual*> unused;
	{
		xrSRWLockGuard g(ModelsLock);
		for (auto I = Models.begin(); I != Models.end();)
		{
			if (I->refs == 0)
			{
				unused.push_back(I->model);
				I = Models.erase(I);
			}
			else
				++I;
		}
	}
	for (dxRender_Visual* base : unused)
	{
		t_force_discard = TRUE;
		base->Release();
		xr_delete(base);
		t_force_discard = FALSE;
	}
	if (!unused.empty())
		Msg("* [ModelPool] freed %u unused base models", u32(unused.size()));
}

void CModelPool::dump()
{
	Log("--- model pool --- begin:");
	u32 sz = 0;
	u32 k = 0;
	xrSRWLockGuard g(ModelsLock, true);
	for (xr_vector<ModelDef>::iterator I = Models.begin(); I != Models.end(); I++)
	{
		CKinematics* K = PCKinematics(I->model);
		if (K)
		{
			u32 cur = K->mem_usage(false);
			sz += cur;
			Msg("#%3d: [%3d/%5d Kb] - %s", k++, I->refs, cur / 1024, I->name.c_str());
		}
	}
	Msg("--- models: %d, mem usage: %d Kb ", k, sz / 1024);
	sz = 0;
	k = 0;
	int free_cnt = 0;
	for (REGISTRY_IT it = Registry.begin(); it != Registry.end(); it++)
	{
		CKinematics* K = PCKinematics((dxRender_Visual*)it->first);
		VERIFY(K);
		if (K)
		{
			u32 cur = K->mem_usage(true);
			sz += cur;
			bool b_free = (Pool.find(it->second) != Pool.end());
			if (b_free) ++free_cnt;
			Msg("#%3d: [%s] [%5d Kb] - %s", k++, (b_free) ? "free" : "used", cur / 1024, it->second.c_str());
		}
	}
	Msg("--- instances: %d, free %d, mem usage: %d Kb ", k, free_cnt, sz / 1024);
	Log("--- model pool --- end.");
}

void CModelPool::memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system)
{
	vb_mem_video = 0;
	vb_mem_system = 0;
	ib_mem_video = 0;
	ib_mem_system = 0;

	xr_vector<ModelDef>::iterator it = Models.begin();
	xr_vector<ModelDef>::const_iterator en = Models.end();
	xrSRWLockGuard g(ModelsLock, true);

	for (; it != en; ++it)
	{
		dxRender_Visual* ptr = it->model;
		Fvisual* vis_ptr = fast_dynamic_cast<Fvisual*>(ptr);

		if (vis_ptr == NULL)
			continue;
#if !defined(USE_DX10) && !defined(USE_DX11)
		D3DINDEXBUFFER_DESC IB_desc;
		D3DVERTEXBUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		if (IB_desc.Pool == D3DPOOL_DEFAULT ||
			IB_desc.Pool == D3DPOOL_MANAGED)
			ib_mem_video += IB_desc.Size;

		if (IB_desc.Pool == D3DPOOL_MANAGED ||
			IB_desc.Pool == D3DPOOL_SCRATCH)
			ib_mem_system += IB_desc.Size;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		if (VB_desc.Pool == D3DPOOL_DEFAULT ||
			VB_desc.Pool == D3DPOOL_MANAGED)
			vb_mem_video += IB_desc.Size;

		if (VB_desc.Pool == D3DPOOL_MANAGED ||
			VB_desc.Pool == D3DPOOL_SCRATCH)
			vb_mem_system += IB_desc.Size;

#else
		D3D_BUFFER_DESC IB_desc;
		D3D_BUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		ib_mem_video += IB_desc.ByteWidth;
		ib_mem_system += IB_desc.ByteWidth;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		vb_mem_video += IB_desc.ByteWidth;
		vb_mem_system += IB_desc.ByteWidth;

#endif
	}
}

#ifdef _EDITOR
IC bool	_IsBoxVisible(dxRender_Visual* visual, const Fmatrix& transform)
{
    Fbox 		bb; 
    bb.xform	(visual->vis.box,transform);
    return 		::Render->occ_visible(bb);
}
IC bool	_IsValidShader(dxRender_Visual* visual, u32 priority, bool strictB2F)
{
	if (visual->shader)
        return (priority==visual->shader->E[0]->flags.iPriority)&&(strictB2F==visual->shader->E[0]->flags.bStrictB2F);
    return false;
}

void 	CModelPool::Render(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F, float m_fLOD)
{
    // render visual
    xr_vector<dxRender_Visual*>::iterator I,E;
    switch (m_pVisual->Type){
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            CKinematics* pV		= fast_dynamic_cast<CKinematics*>(m_pVisual); VERIFY(pV);
            if (fis_zero(m_fLOD,EPS)&&pV->m_lod){
		        if (_IsValidShader(pV->m_lod,priority,strictB2F)){
	                RCache.set_Shader		(pV->m_lod->shader?pV->m_lod->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
        	        pV->m_lod->Render		(1.f);
                }
            }else{
                I = pV->children.begin		();
                E = pV->children.end		();
                for (; I!=E; I++){
                    if (_IsValidShader(*I,priority,strictB2F)){
                        RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
                        RCache.set_xform_world	(mTransform);
                        (*I)->Render		 	(m_fLOD);
                    }
                }
            }
        }
    }break;
    case MT_HIERRARHY:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            FHierrarhyVisual* pV		= fast_dynamic_cast<FHierrarhyVisual*>(m_pVisual); VERIFY(pV);
            I = pV->children.begin		();
            E = pV->children.end		();
            for (; I!=E; I++){
		        if (_IsValidShader(*I,priority,strictB2F)){
	                RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
        	        (*I)->Render		 	(m_fLOD);
                }
            }
        }
    }break;
    case MT_PARTICLE_GROUP:{
        PS::CParticleGroup* pG			= fast_dynamic_cast<PS::CParticleGroup*>(m_pVisual); VERIFY(pG);
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            RCache.set_xform_world	  		(mTransform);
            for (PS::CParticleGroup::SItemVecIt i_it=pG->items.begin(); i_it!=pG->items.end(); i_it++){
                xr_vector<dxRender_Visual*>	visuals;
                i_it->GetVisuals			(visuals);
                for (xr_vector<dxRender_Visual*>::iterator it=visuals.begin(); it!=visuals.end(); it++)
                    Render					(*it,Fidentity,priority,strictB2F,m_fLOD);
            }
        }
    }break;
    case MT_PARTICLE_EFFECT:{
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(m_fLOD);
            }
        }
    }break;
    default:
        if (_IsBoxVisible(m_pVisual,mTransform)){
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(m_fLOD);
            }
        }
        break;
    }
}

void 	CModelPool::RenderSingle(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD)
{
	for (int p=0; p<4; p++){
    	Render(m_pVisual,mTransform,p,false,m_fLOD);
    	Render(m_pVisual,mTransform,p,true,m_fLOD);
    }
}
void CModelPool::OnDeviceDestroy()
{
	Destroy();
}
#endif
