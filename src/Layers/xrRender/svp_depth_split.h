#pragma once
// The lens draws the world from the scope's front end, and the gun, its laser and its muzzle flash in the same
// real depth. The gun can start 5 mm from that camera, and with the near plane there surfaces a few centimetres
// apart at 50 m share one depth value: they flickered in the lens. So the world keeps the main view's near plane
// (svp_world_near), and what may be nearer is drawn in two parts that meet exactly there: beyond it in the
// world's depth, before it in a thin slice in front of all the world.
#include "svp_depth_range.h"

#if RENDER == R_R4
// draw(last) runs once, or twice with the scope's camera split; the projection it finds is put back
template <typename F>
void svp_draw_split(F draw)
{
	const auto& vp = Device.m_SecondViewport;
	if (!Device.true_pip_on || !vp.m_render_pass_is_svp || !svp_depth::Split(vp.svp_near, vp.svp_world_near))
	{
		draw(true);
		return;
	}
	const Fmatrix project = Device.mProject, full = Device.mFullTransform;
	const auto use = [](const Fmatrix& p) {
		Device.mProject = p;
		Device.mFullTransform.mul(Device.mProject, Device.mView);
		RCache.set_xform_project(Device.mProject);
	};
	Fmatrix part = project;
	part._33 = Device.matrices[1].mProject._33;
	part._43 = Device.matrices[1].mProject._43;
	use(part);
	RImplementation.rmNormal();
	draw(false);

	svp_depth::Range(vp.svp_near, vp.svp_world_near, part._33, part._43);
	use(part);
	IRender_Target* target = RImplementation.Target;
	const D3D_VIEWPORT slice = {0, 0, float(target->get_width()), float(target->get_height()), 0, svp_depth::kSlice};
	HW.pContext->RSSetViewports(1, &slice);
	draw(true);

	RImplementation.rmNormal();
	Device.mProject = project;
	Device.mFullTransform = full;
	RCache.set_xform_project(Device.mProject);
}
#else
template <typename F>
void svp_draw_split(F draw) { draw(true); }
#endif
