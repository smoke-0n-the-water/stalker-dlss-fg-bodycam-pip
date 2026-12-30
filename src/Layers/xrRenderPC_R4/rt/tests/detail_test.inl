// Detailed room light on open ground: how much of the sky each spot sees next to boxes, against a reference of many rays; what is left of
// the grain, how it follows a moving camera and a person who leaves, and what it costs.
static int DetailTest()
{
	const u32 W = 2258, Hh = 1270, w = (W + 1) / 2, h = (Hh + 1) / 2;
	const float pitch = .35f;
	int bad = 0;
	const auto check = [&](const char* what, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; };
	struct Solid { Fvector a, b; };
	const std::vector<Solid> solids = {{{-.5f, 0, 5}, {.5f, 1, 6}}, {{3, 0, 3}, {3.3f, 3, 9}}, {{-3, 0, 4}, {-2.9f, .3f, 7}}};
	S = ProbeTracer::Scene{};
	Pics.clear();
	Box({-120, -20, -120}, {120, 0, 120}, .5f);
	for (const Solid& s : solids) Box(s.a, s.b, .7f);
	EndModel();
	S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
	// the share of 20000 rays of 2 m that meet nothing
	const auto open = [&](float x, float z) {
		int free = 0;
		const int n = 20000;
		for (int i = 0; i < n; ++i)
		{
			const float u = (i + .5f) / n, v = fmodf(i * .618034f, 1.f) * 6.2831853f, r = sqrtf(u);
			const float o[3] = {x, .02f, z}, d[3] = {r * cosf(v), sqrtf(1 - u), r * sinf(v)};
			bool hit = false;
			for (const Solid& s : solids)
			{
				const float a[3] = {s.a.x, s.a.y, s.a.z}, b[3] = {s.b.x, s.b.y, s.b.z};
				float t0 = 0, t1 = 2;
				for (int k = 0; k < 3; ++k)
				{
					const float inv = 1 / (fabsf(d[k]) < 1e-7f ? 1e-7f : d[k]);
					const float p = (a[k] - o[k]) * inv, q = (b[k] - o[k]) * inv;
					t0 = _max(t0, _min(p, q));
					t1 = _min(t1, _max(p, q));
				}
				hit = hit || t0 < t1;
			}
			free += !hit;
		}
		return float(free) / n;
	};
	using Picture = std::vector<std::array<float, 4>>;
	const auto read = [&](ProbeTracer& t) {
		ID3D11Texture2D* copy = nullptr;
		D3D11_TEXTURE2D_DESC d;
		t.DetailLight()->GetDesc(&d);
		d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		HW.pDevice->CreateTexture2D(&d, nullptr, &copy);
		HW.pContext->CopyResource(copy, t.DetailLight());
		D3D11_MAPPED_SUBRESOURCE m;
		HW.pContext->Map(copy, 0, D3D11_MAP_READ, 0, &m);
		Picture p(size_t(w) * h);
		for (u32 y = 0; y < h; ++y)
			for (u32 x = 0; x < w; ++x)
			{
				const u16* q = (const u16*)((const u8*)m.pData + size_t(y) * m.RowPitch) + x * 4;
				p[size_t(y) * w + x] = {H(q[0]), H(q[1]), H(q[2]), H(q[3])};
			}
		HW.pContext->Unmap(copy, 0);
		copy->Release();
		return p;
	};
	const auto bmp = [&](const Picture& p, const char* name) {
		FILE* f = nullptr;
		fopen_s(&f, name, "wb");
		std::vector<u8> px(p.size() * 4);
		for (size_t i = 0; i < p.size(); ++i) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = u8(_min(_max(p[i][3], 0.f), 1.f) * 255);
		BITMAPFILEHEADER fh{0x4D42, DWORD(54 + px.size()), 0, 0, 54};
		BITMAPINFOHEADER bh{40, LONG(w), -LONG(h), 1, 32, 0};
		fwrite(&fh, 14, 1, f); fwrite(&bh, 40, 1, f); fwrite(px.data(), px.size(), 1, f);
		fclose(f);
	};
	int frame = 0;
	const auto run = [&](ProbeTracer& t, ID3D11Texture2D*& position, int frames, Fvector (*eye)(int), Fvector& last) {
		ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
		for (int i = 0; i < frames; ++i, ++frame)
		{
			last = eye(frame);
			bool traced;
			if (!t.Frame(last, L)) { puts("FAIL frame"); return false; }
			SunGround(t, position, W, Hh, last, pitch, {.4f, .8f, -.45f}, .0047f, traced);
			if (i > 20 && !traced) { puts("FAIL not traced"); return false; }
			t.DetailWait();
			HW.pContext->Flush();
			Sleep(4);
		}
		return true;
	};
	// mean and worst difference to the reference, over the ground the boxes leave free
	const auto compare = [&](const Picture& p, Fvector eye, float& mean, float& worst) {
		const float s = sinf(pitch), c = cosf(pitch);
		mean = worst = 0;
		int n = 0;
		for (float z = 3.1f; z < 8; z += .23f)
			for (float x = -4; x < 2.95f; x += .17f)
			{
				bool inside = false;
				for (const Solid& o : solids) inside = inside || (x > o.a.x - .04f && x < o.b.x + .04f && z > o.a.z - .04f && z < o.b.z + .04f);
				const float dx = x - eye.x, dz = z - eye.z, vy = -eye.y * c + dz * s, vz = dz * c + eye.y * s;
				const int px = int((dx / vz / .8f * .5f + .5f) * w), py = int((.5f - vy / vz / .45f * .5f) * h);
				if (inside || px < 2 || py < 2 || px >= int(w) - 2 || py >= int(h) - 2) continue;
				const float off = fabsf(p[size_t(py) * w + px][3] - open(x, z));
				mean += off;
				worst = _max(worst, off);
				++n;
			}
		mean /= _max(n, 1);
		return n;
	};
	DetailOn = true;
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		ID3D11Texture2D* position = nullptr;
		Fvector eye;
		const auto still = [](int) { return Fvector{.2f, 1.7f, .5f}; };
		const auto walk = [](int i) { return Fvector{.2f + sinf(i * .03f), 1.7f, .5f + .5f * sinf(i * .021f)}; }; // 3 cm a frame
		float mean, worst;
		if (!run(t, position, 200, still, eye)) return 1;
		const Picture a = read(t);
		bmp(a, "detail_still.bmp");
		int n = compare(a, eye, mean, worst);
		printf("  standing still, %d spots: %.3f from the reference on average, %.3f at worst\n", n, mean, worst);
		check("places are as open as they should be", mean < .02f && worst < .12f);
		if (!run(t, position, 41, still, eye)) return 1;
		const Picture b = read(t);
		double change = 0, light = 0;
		float most = 0, brightest = 0;
		int ground = 0;
		for (size_t i = size_t(w) * (h / 3); i < b.size(); ++i)
		{
			const float d = fabsf(a[i][3] - b[i][3]);
			change += d;
			most = _max(most, d);
			brightest = _max(brightest, fabsf(a[i][0] - b[i][0]));
			light += b[i][0];
			++ground;
		}
		printf("  41 frames later: %.4f different on average, %.3f at worst; its light %.3f at worst, %.4f on average\n", change / ground, most, brightest, light / ground);
		check("no grain when standing still", change / ground < .006 && most < .08f);
		check("what is close by sends light", light / ground > .001);
		if (!run(t, position, 200, walk, eye)) return 1;
		const Picture c = read(t);
		bmp(c, "detail_walk.bmp");
		n = compare(c, eye, mean, worst);
		printf("  walking, %d spots: %.3f from the reference on average, %.3f at worst\n", n, mean, worst);
		check("the same while walking", mean < .025f && worst < .15f);
		// a sheet stands at x -1.6, z 4, then it is gone
		const int sheet = t.AddModel(t.PrepareModel(Sheet(.4f, 1.8f, 20, ProbeTracer::kNoTexture, false)));
		const auto spot = [&](const Picture& p) { // 15 cm before it
			const float s = sinf(pitch), k = cosf(pitch), dz = 3.85f - .5f, vy = -1.7f * k + dz * s, vz = dz * k + 1.7f * s;
			return p[size_t((.5f - vy / vz / .45f * .5f) * h) * w + size_t((-1.8f / vz / .8f * .5f + .5f) * w)][3];
		};
		if (!run(t, position, 100, still, eye)) return 1;
		const float before = spot(read(t));
		Bodies.clear();
		Place(0, sheet, -1.6f, 0, 4);
		if (!run(t, position, 150, still, eye)) return 1;
		const Picture man = read(t);
		bmp(man, "detail_man.bmp");
		const float with = spot(man);
		Bodies.clear();
		if (!run(t, position, 30, still, eye)) return 1;
		const float after = spot(read(t));
		printf("  a person: the ground sees %.2f before, %.2f with, %.2f 30 frames after\n", before, with, after);
		check("people shade the ground at their feet", before - with > .15f);
		check("and it goes when they go", before - after < (before - with) * .45f);
		SunOn = false; // at night
		if (!run(t, position, 60, still, eye)) return 1;
		compare(read(t), eye, mean, worst);
		check("the same without the sun's rays", mean < .02f);
		position->Release();
		position = nullptr;
		Dip = .16f; // clear ground, 1.2 m from the next box
		if (!run(t, position, 200, still, eye)) return 1;
		const Picture dip = read(t);
		bmp(dip, "detail_dip.bmp");
		const float s = sinf(pitch), k = cosf(pitch), dx = 1.5f, dz = 3.2f, down = 1.7f + Dip, vy = -down * k + dz * s, vz = dz * k + down * s;
		const float inDip = dip[size_t((.5f - vy / vz / .45f * .5f) * h) * w + size_t((dx / vz / .8f * .5f + .5f) * w)][3], flat = open(eye.x + dx, eye.z + dz);
		printf("  16 cm below the ground's triangles: %.2f open, on them %.2f\n", inDip, flat);
		check("the ground does not darken its own dips", fabsf(inDip - flat) < .08f);
		Dip = 0;
		position->Release();
	}
	SunOn = true;
	for (const char* scene : {"clutter", "forest"})
	{
		printf("  %s\n", scene);
		fflush(stdout);
		if (*scene == 'c')
		{
			for (int i = 0; i < 6000; ++i) { const float x = (i * 7919 % 1000) * .012f - 5, z = 1 + (i * 104729 % 1009) * .012f, y = .1f + i % 13 * .1f; Box({x, 0, z}, {x + .15f, y, z + .15f}, .7f); }
			S.models.clear(); S.instances.clear(); EndModel();
			S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
		}
		else
			Forest();
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		ID3D11Texture2D* position = nullptr;
		Fvector eye;
		if (!run(t, position, 1100, [](int i) { return Fvector{1 + .2f * sinf(i * .03f), 1.7f, 1}; }, eye)) return 1;
		bmp(read(t), *scene == 'c' ? "detail_clutter.bmp" : "detail_forest.bmp");
		position->Release();
	}
	DetailOn = false;
	return bad;
}
