// Every order of switching both features on and off, at any point of a frame: never both alive, and the one that
// is wanted does start. In the order of a real frame: OnFrame, then the upscaler.
#include <cstdio>
#include "../neural_guard.h"
int main()
{
	int bad = 0, runs = 0;
	const int frames = 4, points = 2; // 2 bits (neural, rays) set before each half of a frame
	for (int amd = 0; amd < 2; ++amd)
		for (int code = 0; code < 1 << (2 * points * frames); ++code, ++runs)
		{
			bool rays = false, neural = false;
			for (int f = 0; f < frames + 3; ++f) // the last switches stay for three more frames
			{
				auto on = [&](int half, int bit) { int at = f < frames ? f * points + half : frames * points - 1; return bool(code >> (at * 2 + bit) & 1); };
				rays = on(0, 1) && !neural_guard::RayTracingWaits(amd, on(0, 0), neural);
				if (amd && rays && neural) ++bad;
				if (!on(1, 0)) neural = false; // the upscaler frees it
				else if (amd && neural_guard::NeuralMayRun(true, rays)) neural = true;
				if (rays && neural) ++bad;
			}
			const int last = frames * points - 1;
			const bool wantNeural = code >> (last * 2) & 1, wantRays = code >> (last * 2 + 1) & 1;
			if (neural != (amd && wantNeural)) ++bad;
			if (rays != (wantRays && !(amd && wantNeural))) ++bad; // other cards: unchanged
		}
	printf("%d orders, failures: %d\n", runs, bad);
	return bad != 0;
}
