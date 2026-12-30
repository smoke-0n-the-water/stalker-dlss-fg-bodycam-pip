#pragma once

// AMD's neural rendering and ray tracing never run together: a tester's RX 6900 XT showed coloured blocks over the
// whole desktop with both on. The cause is not known; this is a precaution. Neural rendering goes first.
// Both sides ask before they start, so a setting that changes in the middle of a frame cannot overlap them either.
// Plain logic, tests/neural_guard_test.cpp runs it without the game.
namespace neural_guard
{
// usable: an AMD card with the runtime installed; wanted: switched on and the FSR 4 upscaler runs; alive: it holds memory
constexpr bool RayTracingWaits(bool usable, bool wanted, bool alive) { return usable && (wanted || alive); }
constexpr bool NeuralMayRun(bool wanted, bool rayTracingAlive) { return wanted && !rayTracingAlive; }
}
