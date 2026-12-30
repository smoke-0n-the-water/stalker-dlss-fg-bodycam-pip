// The light of tracer rounds on open ground: as bright as the sum over the line says, dark behind a wall, no gap at the end of the line,
// and what it costs at the game's size with one and with eight of them.
static int StreakTest()
{
	const u32 W = 2258, Hh = 1270, w = (W + 1) / 2, h = (Hh + 1) / 2;
	const float pitch = .35f;
	const Fvector eye{0, 1.7f, 0};
	int bad = 0;
	const auto check = [&](const char* what, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; };
	const auto scene = [&](bool clutter) {
		S = ProbeTracer::Scene{};
		Pics.clear();
		Box({-120, -20, -120}, {120, 0, 120}, .5f);
		Box({-4, 0, 6}, {4, .6f, 6.1f}, .7f); // a low wall between the line and the ground beyond
		if (clutter)
			for (int i = 0; i < 6000; ++i) { const float x = (i * 7919 % 1000) * .012f - 6, z = 2 + (i * 104729 % 1009) * .012f, y = .1f + i % 13 * .1f; Box({x, 0, z}, {x + .15f, y, z + .15f}, .7f); }
		EndModel();
		S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
	};
	const auto run = [&](ProbeTracer& t, ID3D11Texture2D*& position, const std::vector<ProbeTracer::Streak>& list, int frames) {
		ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
		int got = 0;
		for (int i = 0; i < frames; ++i)
		{
			if (!t.Frame(eye, L)) { puts("FAIL frame"); return -1; }
			t.SetStreaks(list.data(), u32(list.size()));
			bool traced;
			SunGround(t, position, W, Hh, eye, pitch, {.4f, .8f, -.45f}, .0047f, traced);
			ProbeTracer::SunView V{};
			V.tangent[0] = .8f;
			V.tangent[1] = .45f;
			const float s = sinf(pitch), c = cosf(pitch), m[4][4] = {{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {eye.x, eye.y, eye.z, 1}};
			memcpy(V.invView, m, sizeof(m));
			got += t.TraceStreaks(V, Bodies.data(), u32(Bodies.size()));
			t.StreakWait();
			HW.pContext->Flush();
			Sleep(4);
		}
		return got;
	};
	const auto read = [&](ProbeTracer& t, const char* name) {
		ID3D11Texture2D* copy = nullptr;
		D3D11_TEXTURE2D_DESC d;
		t.StreakLight()->GetDesc(&d);
		d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		HW.pDevice->CreateTexture2D(&d, nullptr, &copy);
		HW.pContext->CopyResource(copy, t.StreakLight());
		D3D11_MAPPED_SUBRESOURCE m;
		HW.pContext->Map(copy, 0, D3D11_MAP_READ, 0, &m);
		std::vector<float> p(size_t(w) * h);
		for (u32 y = 0; y < h; ++y)
			for (u32 x = 0; x < w; ++x) p[size_t(y) * w + x] = H(((const u16*)((const u8*)m.pData + size_t(y) * m.RowPitch))[x * 4]);
		HW.pContext->Unmap(copy, 0);
		copy->Release();
		FILE* f = nullptr;
		fopen_s(&f, name, "wb");
		std::vector<u8> px(p.size() * 4);
		for (size_t i = 0; i < p.size(); ++i) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = u8(_min(sqrtf(_max(p[i], 0.f)), 1.f) * 255);
		BITMAPFILEHEADER fh{0x4D42, DWORD(54 + px.size()), 0, 0, 54};
		BITMAPINFOHEADER bh{40, LONG(w), -LONG(h), 1, 32, 0};
		fwrite(&fh, 14, 1, f); fwrite(&bh, 40, 1, f); fwrite(px.data(), px.size(), 1, f);
		fclose(f);
		return p;
	};
	// 4 by 4 around the spot: each two by two looks at the whole line
	const auto at = [&](const std::vector<float>& p, float x, float z) {
		const float s = sinf(pitch), c = cosf(pitch), dx = x - eye.x, dz = z - eye.z, vy = -eye.y * c + dz * s, vz = dz * c + eye.y * s;
		const int px = int((dx / vz / .8f * .5f + .5f) * w), py = int((.5f - vy / vz / .45f * .5f) * h);
		float sum = 0;
		for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) sum += p[size_t(py - 2 + j) * w + px - 2 + i];
		return sum / 16;
	};
	const auto line = [](Fvector a, Fvector b, float power) { return ProbeTracer::Streak{{a.x, a.y, a.z}, 0, {b.x, b.y, b.z}, 0, {power, power * .5f, 0}, 0}; };
	const auto sum = [](const ProbeTracer::Streak& s, float x, float z, float wall) { // over 4000 bits of it, the wall at z = 6 takes some away
		const float d[3] = {s.head[0] - s.tail[0], s.head[1] - s.tail[1], s.head[2] - s.tail[2]}, len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		double e = 0;
		for (int i = 0; i < 4000; ++i)
		{
			const float k = (i + .5f) / 4000, p[3] = {s.tail[0] + d[0] * k - x, s.tail[1] + d[1] * k, s.tail[2] + d[2] * k - z}, r2 = p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
			const float side = z < 6 ? 6 : 6.1f, zw = (side - z) / p[2]; // where it passes the wall
			if (wall > 0 && (z < 6) != (p[2] + z < 6) && p[1] * zw < wall && fabsf(x + p[0] * zw) < 4) continue;
			e += p[1] / (r2 * sqrtf(r2)) * len / 4000;
		}
		return float(e * s.power[0]);
	};
	scene(false);
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		ID3D11Texture2D* position = nullptr;
		check("nothing is there before the first one", !t.StreaksReady() && run(t, position, {}, 3) == 0 && t.StreaksReady());
		const ProbeTracer::Streak across = line({-3, 1, 4}, {3, 1.2f, 4.5f}, .5f), ahead = line({.4f, 1.4f, 2}, {.7f, 1.1f, 5.8f}, .5f), past = line({.4f, 1.4f, 2}, {1.f, .9f, 10}, .5f);
		const struct { const char* name; ProbeTracer::Streak s; } shots[] = {{"across", across}, {"ahead", ahead}, {"past the wall", past}};
		for (const auto& shot : shots)
		{
			if (run(t, position, {shot.s}, 60) < 50) { puts("FAIL not traced"); return 1; }
			char file[64];
			sprintf_s(file, "streak_%s.bmp", shot.name);
			const auto p = read(t, file);
			float mean = 0, worst = 0, partly = 0;
			int n = 0;
			for (float z = 2.6f; z < 5.8f; z += .31f)
				for (float x = -1.5f; x < 1.6f; x += .23f)
				{
					const float want = sum(shot.s, x, z, .6f), off = fabsf(at(p, x, z) - want) / want;
					if (want < sum(shot.s, x, z, 0) * .999f) { partly = _max(partly, off); continue; } // four rays tell how much the wall hides
					mean += off;
					worst = _max(worst, off);
					++n;
				}
			printf("  %s, %d spots: %.1f%% off on average, %.1f%% at worst, %.1f%% where the wall hides a part of it; %.3f right below\n", shot.name, n, mean / _max(n, 1) * 100, worst * 100, partly * 100, sum(shot.s, 0, 4.2f, .6f));
			check("as bright as the line says", (n > 40 || shot.s.head[2] > 6) && mean <= n * .03f && worst < .1f && partly < .35f);
			if (&shot == shots)
			{
				const float dark = at(p, 0, 6.5f), open = sum(shot.s, 0, 6.5f, 0);
				printf("  behind the wall %.4f, without it %.4f\n", dark, open);
				check("the wall keeps its light away", dark < open * .02f);
			}
		}
		// a puddle ahead shows the line overhead, and nothing of it once it is gone
		int lit[2] = {-1, -1};
		for (int k = 0; k < 2; ++k)
		{
			const ProbeTracer::Streak over = line({-2, 2, 4.5f}, {2, 2, 4.5f}, .5f);
			t.SetStreaks(&over, k ? 0 : 1);
			ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
			ID3D11Texture2D* seen = nullptr;
			for (int i = 0; i < 30; ++i)
			{
				bool started;
				ProbeTracer::Reflection R{};
				if (!t.Frame(eye, L)) { puts("FAIL frame"); return 1; }
				if (t.CurrentReflection(R)) seen = R.color;
				if (i == 29 && seen)
				{
					ID3D11Texture2D* copy = nullptr;
					D3D11_TEXTURE2D_DESC d;
					seen->GetDesc(&d);
					d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					HW.pDevice->CreateTexture2D(&d, nullptr, &copy);
					HW.pContext->CopyResource(copy, seen);
					D3D11_MAPPED_SUBRESOURCE m;
					HW.pContext->Map(copy, 0, D3D11_MAP_READ, 0, &m);
					lit[k] = 0;
					for (u32 y = 0; y < d.Height; ++y)
						for (u32 x = 0; x < d.Width; ++x) lit[k] += fabsf(H(((const u16*)((const u8*)m.pData + size_t(y) * m.RowPitch))[x * 4]) - 5) < .1f;
					HW.pContext->Unmap(copy, 0);
					copy->Release();
				}
				if (!Puddle(t, 640, 360, eye, pitch, 0, started)) { puts("FAIL reflect"); return 1; }
				HW.pContext->Flush();
				Sleep(4);
			}
		}
		printf("  a puddle shows it in %d pixels, then in %d\n", lit[0], lit[1]);
		check("puddles mirror it", lit[0] > 200 && lit[1] == 0);
		check("gone in the next frame", run(t, position, {}, 2) == 0);
		t.ReleaseStreaks();
		check("and it comes back", run(t, position, {across}, 5) >= 4);
		position->Release();
	}
	scene(true);
	for (int count : {1, 8})
	{
		printf("  clutter, %d\n", count);
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		std::vector<ProbeTracer::Streak> list;
		for (int i = 0; i < count; ++i) list.push_back(line({-4.f + i, 1.3f, 3.f + i % 3}, {4.f - i, 1.5f, 11.f - i % 4}, .4f));
		ID3D11Texture2D* position = nullptr;
		if (run(t, position, list, 1500 / (count > 1 ? 2 : 1)) < 600) { puts("FAIL not traced"); return 1; }
		read(t, count == 1 ? "streak_clutter.bmp" : "streak_clutter8.bmp");
		position->Release();
	}
	return bad;
}
