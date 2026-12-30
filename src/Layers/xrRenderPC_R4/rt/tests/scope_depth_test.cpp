// The depth of the PiP Scope, svp_depth_range.h: which gaps a 24 bit depth buffer tells apart, before and after
// the world got its own near plane, and that the gun's two parts, the world and all of the order stay right.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "svp_depth_range.h"

static uint32_t Stored(float n, float f, float z, float top = 1.f)
{
	float a, b;
	svp_depth::Range(n, f, a, b);
	return uint32_t(double((z * a + b) / z) * top * 16777215.0 + .5);
}
static uint32_t Gun(float n, float world, float f, float z) { return z < world ? Stored(n, world, z, svp_depth::kSlice) : Stored(world, f, z); }

int main()
{
	int bad = 0;
	const auto check = [&](const char* what, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; };
	const float gun = .005f, world = .2f, f = 400;
	const auto gap = [&](float n, float z) { float g = .0001f; while (Stored(n, f, z + g) <= Stored(n, f, z) + 1) g *= 1.05f; return g; };
	for (float z : {10.f, 30.f, 50.f, 100.f, 200.f}) printf("  at %3.0f m the lens told apart %6.1f mm, now %5.2f mm\n", z, gap(gun, z) * 1000, gap(world, z) * 1000);
	check("1 cm at 100 m has an order", gap(world, 100) < .01f);
	check("it had none before", gap(gun, 100) > .05f);
	bool gunInOrder = true, seam = true, beforeWorld = true;
	for (float z = .0055f; z < 2; z *= 1.002f) gunInOrder &= Gun(gun, world, f, z) < Gun(gun, world, f, z + (z < .2f && z + .001f >= .2f ? .002f : .001f));
	for (float z = .0055f; z < .2f; z += .001f) { seam &= Gun(gun, world, f, z) < Gun(gun, world, f, .2005f); beforeWorld &= Gun(gun, world, f, z) < Stored(world, f, .2005f); }
	check("the gun covers itself in the right order, to the millimetre", gunInOrder);
	check("its two parts meet without a gap in the order", seam);
	check("what is nearer than the world's near plane is before the world", beforeWorld);
	bool same = true;
	for (float z = .2f; z < 50; z *= 1.1f) same &= Gun(gun, world, f, z) == Stored(world, f, z);
	check("beyond it gun, laser and world share one depth", same);
	check("no split when both start at the same place", !svp_depth::Split(.2f, .2f) && svp_depth::Split(.005f, .2f));
	return bad;
}
