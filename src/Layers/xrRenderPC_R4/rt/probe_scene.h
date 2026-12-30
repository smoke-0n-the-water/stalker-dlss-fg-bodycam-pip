#pragma once

#ifdef XR_RT
#include "probe_tracer.h"

// The current level's static meshes and trees with one colour per triangle, read from level.geom on demand (nothing is
// kept in memory while Probe Light is off). Grass and moving objects are left out;
// doors come from ProbeObjects.
// textures: what Scene::meshTextures counts through
bool CollectProbeScene(ProbeTracer::Scene& scene, std::vector<ref_texture>& textures);
// fences, bars: drawn with an alpha test
bool ProbeSurfaceHasHoles(Shader* shader);
// The colour texture (may be null) of a surface. false = it is none (light cones, distortion).
bool ProbeSurface(Shader* shader, CTexture*& texture, bool& solid);
#endif
