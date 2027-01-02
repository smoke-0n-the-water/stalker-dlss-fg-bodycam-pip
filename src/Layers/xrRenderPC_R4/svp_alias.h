#pragma once

// Points a named alias texture at a render target. surface_set() recreates a D3D11 shader view on every
// call; the target's own texture already owns a live view of the same surface (created by the very same
// surface_set path), so it is shared instead. Falls back to surface_set() whenever that view is not there.
inline void svp_alias_to_target(ref_texture& alias, const ref_rt& target)
{
	if (alias->surface_is(target->pSurface))
		return;
	CTexture* own = target->pTexture._get();
	if (own && own->surface_is(target->pSurface) && own->get_SRView())
		alias->bind_existing_view(target->pSurface, own->get_SRView(), &own->get_desc_nowait());
	else
		alias->surface_set(target->pSurface);
}
