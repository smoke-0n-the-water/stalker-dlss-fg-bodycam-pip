#include "stdafx.h"

#include "../../xrEngine/render.h"
#include "../../xrEngine/Fmesh.h"
#include "FBasicVisual.h"
#include "ParticleEffect.h"

// pip SVP geometry cull, rejects items outside the SVP frustum before the draw, armed only
// between svp_cull_begin/end around the SVP gbuffer pass
static CFrustum s_svp_cull_frustum;
static bool s_svp_cull_on = false; // frustum armed for this SVP gbuffer pass
static bool s_svp_cull_world = false; // also reject world geometry, grass culling can arm the frustum alone

void CDSGraphManager::svp_cull_begin(Fmatrix& full_xform, bool cull_world)
{
	s_svp_cull_frustum.CreateFromMatrix(full_xform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	s_svp_cull_on = true;
	s_svp_cull_world = cull_world;
}

void CDSGraphManager::svp_cull_end()
{
	s_svp_cull_on = false;
	s_svp_cull_world = false;
}

CDSGraphManager::SvpForwardCull::SvpForwardCull()
{
	if (!ps_r__svp_cull || !Device.true_pip_on || !Device.m_SecondViewport.m_render_pass_is_svp || s_svp_cull_on)
		return;
	Fmatrix full;
	full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
	svp_cull_begin(full, true);
	armed = true;
}

CDSGraphManager::SvpForwardCull::~SvpForwardCull()
{
	if (armed)
		svp_cull_end();
}

bool CDSGraphManager::svp_cull_active()
{
	return s_svp_cull_on;
}

bool CDSGraphManager::svp_cull_reject(dxRender_Visual* V, Fmatrix* M)
{
	// armed for the SVP gbuffer only; a recorder draws the main view's passes meanwhile
	if (!s_svp_cull_on || !s_svp_cull_world || !V)
		return false;
	// World particles: the sphere follows the live particles each update, in the effect's own space when it
	// is attached (flRT_XFORM). The margin covers sprites stretched along their path and a late update.
	if (V->Type == MT_PARTICLE_EFFECT)
	{
		const auto* effect = static_cast<const PS::CParticleEffect*>(V);
		if (effect->m_RT_Flags.is(PS::CParticleEffect::flRT_HUDmode))
			return false; // drawn with the weapon's projection
		Fvector center = V->vis.sphere.P;
		float radius = V->vis.sphere.R * 1.5f;
		if (effect->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
		{
			const Fmatrix& at = effect->m_XFORM;
			at.transform_tiny(center, V->vis.sphere.P);
			radius *= _sqrt(_max(at.i.square_magnitude(), _max(at.j.square_magnitude(), at.k.square_magnitude())));
		}
		if (!_valid(center) || !_valid(radius) || radius <= 0.f)
			return false;
		return !s_svp_cull_frustum.testSphere_dirty(center, radius);
	}
	// dynamic vis spheres are rest-pose baked and drop animated parts, only world statics cull,
	// the sorted lists tag world statics with &Fidentity so accept that alongside a null matrix
	if (M && M != &Fidentity)
		return false;
	// world static: the geometry (and so vis.sphere) is already in world space
	const bool reject = !s_svp_cull_frustum.testSphere_dirty(V->vis.sphere.P, V->vis.sphere.R);
	// count the identity-matrix rejects (sorted-list world statics) separately
	if (reject && M == &Fidentity && ps_r__svp_stats)
		++svp_counters.cull_reject_ident;
	if (reject)
	{
		if (!svp_ledger_cull_reject)
			svp_ledger_cull_reject = 1; // any world-static cone reject
		if (M == &Fidentity && !svp_ledger_cull_reject_ident)
			svp_ledger_cull_reject_ident = 1;
	}
	return reject;
}
