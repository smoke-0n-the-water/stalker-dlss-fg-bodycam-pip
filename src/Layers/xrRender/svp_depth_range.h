#pragma once
// the numbers behind svp_depth_split.h, checked by xrRenderPC_R4/rt/tests/scope_depth_test.cpp

namespace svp_depth
{
// The world has less than this only within 0.4 mm of its near plane, and 24 bits still tell 0.3 mm apart in it.
constexpr float kSlice = 0.002f;

inline bool Split(float gun, float world) { return gun > 0.f && world > gun * 1.01f; }

// _33 and _43 of a projection from near to far
inline void Range(float nearest, float farthest, float& m33, float& m43)
{
	m33 = farthest / (farthest - nearest);
	m43 = -nearest * m33;
}
}
