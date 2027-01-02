#include "stdafx.h"
#if RENDER == R_R4
#include "../../xrServerEntities/smart_cast.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "ResourceManager.h"
#include "ModelPool.h"
#include "svp_console.h"
#include "scope_glass_eyepiece.h"

namespace
{
template <class Visit>
void each_mesh(CKinematics& model, Visit&& visit)
{
	for (const auto* list : { &model.children, &model.children_invisible })
		for (auto* child : *list)
			if (auto* mesh = smart_cast<CSkeletonX*>(child))
				visit(*mesh, *smart_cast<dxRender_Visual*>(child));
}

int scope_lense(dxRender_Visual& visual)
{
	const auto* element = visual.shader._get() ? visual.shader->E[0]._get() : nullptr;
	return element ? int(element->flags.iScopeLense) : 0;
}

// A mesh that may become scope glass: drawn with a glass source shader, not a 3DSS lens, not glass already.
bool glass_candidate(dxRender_Visual& visual)
{
	return !scope_lense(visual) && !visual.scope_glass_lens && scope_glass_source_shader(*visual.dbg_shader);
}

// Marks the model's meshes that are one of these lenses and that accept takes by their vertices.
template <class Accept>
void mark_copies(CKinematics& model, const std::vector<scope_glass_eyepiece::Shape>& lenses, Accept&& accept)
{
	if (lenses.empty())
		return;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		// Only first-person models: the same lens mesh dresses the world models too, which the glass pass never draws.
		if (!visual.hud || !glass_candidate(visual) || !mesh.ScopeSurfaceGeometry(vertices, indices) || !accept(vertices))
			return;
		const auto shape = scope_glass_eyepiece::ShapeOf(vertices, indices);
		if (std::none_of(lenses.begin(), lenses.end(),
			[&](const auto& lens) { return scope_glass_eyepiece::SameShape(shape, lens); }))
			return;
		visual.MarkScopeGlass();
		if (ps_r__scope_glass_debug)
			Msg("[scope-glass] %s/%s is a flipped magnifier's lens: scope glass", *visual.dbg_shader, *visual.dbg_texture);
	});
}

// The mesh hangs on 3DSS's mag_off bone: the magnifier flipped aside in a model that switches it by bones.
bool on_flipped_magnifier(CKinematics& model, const std::vector<scope_surface_vertex>& vertices)
{
	const u16 flipped = model.LL_BoneID("mag_off");
	if (flipped == BI_NONE || vertices.empty())
		return false;
	auto hangs = [&](u16 bone)
	{
		while (bone != BI_NONE && bone != flipped)
			bone = model.LL_GetData(bone).GetParentID();
		return bone == flipped;
	};
	return std::all_of(vertices.begin(), vertices.end(),
		[&](const scope_surface_vertex& v) { return hangs(u16(v.bone)) && hangs(u16(v.bone1)); });
}
// Universal check for a binocular HUD model path (covers dev_binoculars_hud, wpn_binoc_hud, etc.).
bool is_binocular_hud_model(LPCSTR model_name, bool any_hud_mesh)
{
	if (!model_name || !model_name[0])
		return false;
	string_path lower;
	xr_strcpy(lower, model_name);
	strlwr(lower);
	const bool is_binoc = strstr(lower, "binoc") != nullptr ||
		strstr(lower, "bino_") != nullptr || strstr(lower, "_bino") != nullptr;
	if (!is_binoc)
		return false;
	return any_hud_mesh || strstr(lower, "_hud") != nullptr || strstr(lower, "hud_") != nullptr;
}

bool has_lens_texture_hint(LPCSTR texture)
{
	if (!texture || !texture[0])
		return false;
	string_path lower;
	xr_strcpy(lower, texture);
	strlwr(lower);
	if (strstr(lower, "body") || strstr(lower, "frame") || strstr(lower, "case"))
		return false;
	return strstr(lower, "lens") != nullptr || strstr(lower, "glass") != nullptr ||
		strstr(lower, "optic") != nullptr || strstr(lower, "linza") != nullptr ||
		strstr(lower, "steklo") != nullptr || strstr(lower, "ocular") != nullptr ||
		strstr(lower, "mirror") != nullptr;
}
}

// Marks the meshes of a just loaded model that lie on one of its 3DSS eyepieces as scope glass
// (scope_glass_eyepiece.h), and the same lens on its flipped-aside magnifier. Also universally detects
// separate lens submeshes on HUD binocular models (which lack 3DSS eyepieces). Called once per model from
// CKinematics::Load; copies keep the mark.
void scope_glass_mark_eyepiece_glass(CKinematics& model, LPCSTR model_name)
{
	std::vector<scope_glass_eyepiece::Eyepiece> eyepieces;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	size_t total_meshes = 0;
	bool any_hud_mesh = false;
	each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		++total_meshes;
		any_hud_mesh = any_hud_mesh || visual.hud;
		if (scope_lense(visual) == 3 && mesh.ScopeSurfaceGeometry(vertices, indices))
			if (const auto e = scope_glass_eyepiece::MakeEyepiece(vertices, indices); e.valid)
				eyepieces.push_back(e);
	});
	std::vector<scope_glass_eyepiece::Shape> found;
	if (!eyepieces.empty())
		each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
		{
			if (!glass_candidate(visual) || !mesh.ScopeSurfaceGeometry(vertices, indices) ||
				!scope_glass_eyepiece::IsEyepieceGlass(eyepieces, vertices, indices))
				return;
			visual.MarkScopeGlass();
			found.push_back(scope_glass_eyepiece::ShapeOf(vertices, indices));
			if (ps_r__scope_glass_debug)
				Msg("[scope-glass] %s/%s lies on its model's eyepiece: scope glass", *visual.dbg_shader, *visual.dbg_texture);
		});
	else if (total_meshes >= 2 && is_binocular_hud_model(model_name, any_hud_mesh))
	{
		// Tier 1: texture-hinted lens submeshes on multi-mesh binocular HUD models (Reworked Devices, GFY, Gunslinger, etc.).
		// Tier 2: pure geometric fallback (symmetric pair of flat circular lens discs) for mods with arbitrary texture names.
		std::vector<dxRender_Visual*> hinted;
		std::vector<dxRender_Visual*> geometric;
		each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
		{
			if (!glass_candidate(visual))
				return;
			const bool has_geom = mesh.ScopeSurfaceGeometry(vertices, indices);
			if (has_lens_texture_hint(*visual.dbg_texture))
			{
				// Guard against an entire body mesh whose texture path happens to match a broad word.
				if (!has_geom || scope_glass_eyepiece::IsBinocularLensGeometry(vertices, indices, false) ||
					strstr(*visual.dbg_texture, "lens") || strstr(*visual.dbg_texture, "Lens"))
					hinted.push_back(&visual);
			}
			else if (has_geom && scope_glass_eyepiece::IsBinocularLensGeometry(vertices, indices, true))
			{
				geometric.push_back(&visual);
			}
		});
		const auto& chosen = !hinted.empty() ? hinted : geometric;
		// Safety guard: never convert every submesh of a binocular model (protects single-material / fused models).
		if (!chosen.empty() && chosen.size() < total_meshes)
		{
			for (dxRender_Visual* visual : chosen)
			{
				visual->MarkScopeGlass();
				if (ps_r__scope_glass_debug)
					Msg("[scope-glass] binocular HUD %s: %s/%s -> scope glass",
						model_name ? model_name : "<unnamed>", *visual->dbg_shader, *visual->dbg_texture);
			}
		}
	}

	mark_copies(model, found, [&](const auto& v) { return on_flipped_magnifier(model, v); });
}

// A magnifier that flips by swapping its weapon's section has a model of its own for each state, the flipped one
// without an eyepiece. Marks that instance's copies of the lens on the eyepiece of the model with the magnifier up.
// It touches only the instance being attached and the other model's base, which the caller has loaded.
void scope_glass_mark_flipped(IRenderVisual* instance, LPCSTR up_visual, CModelPool& pool)
{
	auto* model = smart_cast<CKinematics*>(instance);
	if (!model)
		return;
	bool marked = false;
	each_mesh(*model, [&](CSkeletonX&, dxRender_Visual& visual) { marked = marked || visual.scope_glass_lens; });
	if (marked)
		return;
	string_path name;
	xr_strcpy(name, up_visual);
	strlwr(name);
	if (strext(name))
		*strext(name) = 0;
	auto* up = smart_cast<CKinematics*>(pool.Instance_Find(name));
	if (!up)
		return;
	std::vector<scope_glass_eyepiece::Shape> lenses;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	each_mesh(*up, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		if (visual.scope_glass_lens && mesh.ScopeSurfaceGeometry(vertices, indices))
			lenses.push_back(scope_glass_eyepiece::ShapeOf(vertices, indices));
	});
	mark_copies(*model, lenses, [](const auto&) { return true; });
}
#endif
