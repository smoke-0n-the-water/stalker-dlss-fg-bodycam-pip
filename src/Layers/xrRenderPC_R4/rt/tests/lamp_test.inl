// The shadows of the flashlight and of lamps: where they fall, how soft they are, what is left alone, and what they cost at the game's size.
static int LampTest()
{
	const u32 W = 2258, Hh = 1270;
	int bad = 0;
	const auto check = [&](const char* w, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", w); bad += !ok; };
	std::vector<u8> seen(size_t(W) * Hh);
	Fvector eye{0, 3, -2};
	float pitch = .45f;
	int seenFrame = 0;
	u32 layer = 0; // whose picture
	const auto shoot = [&](ProbeTracer& t, const char* name, int frames, void (*move)(int) = nullptr) {
		ID3D11Texture2D *position = nullptr, *read = nullptr;
		D3D11_TEXTURE2D_DESC d{};
		ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
		int got = 0;
		printf("  %s\n", name);
		fflush(stdout);
		for (int i = 0; i < frames; ++i)
		{
			bool traced;
			if (move) move(i);
			if (!t.Frame(eye, L)) { puts("FAIL frame"); return false; }
			SunGround(t, position, W, Hh, eye, pitch, {.4f, .8f, -.45f}, .0047f, traced);
			got += traced;
			if (i & 1) { t.SunWait(); t.LampWait(); } else { t.LampWait(); t.SunWait(); }
			if (traced && i > frames - 40 && !read)
			{
				seenFrame = i;
				t.LampShadow()->GetDesc(&d);
				d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				if (d.Width != (W + 1) / 2 * 2 || d.Height != (Hh + 1) / 2 * 2) { puts("FAIL the size"); return false; }
				HW.pDevice->CreateTexture2D(&d, nullptr, &read);
				HW.pContext->CopyResource(read, t.LampShadow());
			}
			HW.pContext->Flush();
			Sleep(6);
		}
		printf("  %d of %d frames traced\n", got, frames);
		position->Release();
		if (!read) { puts("FAIL nothing traced"); return false; }
		D3D11_MAPPED_SUBRESOURCE m;
		HW.pContext->Map(read, 0, D3D11_MAP_READ, 0, &m);
		const u32 w2 = d.Width / 2, h2 = d.Height / 2, atX = (layer & 1) * w2, atY = (layer >> 1) * h2;
		for (u32 y = 0; y < Hh; ++y) for (u32 x = 0; x < W; ++x) // half the size: made whole as patches.LAMP does on even ground
		{
			const auto from = [&](u32 h, u32 v) { return u32(((const u8*)m.pData)[size_t(atY + _min(v, h2 - 1)) * m.RowPitch + atX + _min(h, w2 - 1)]); };
			const u32 h = x / 2, v = y / 2, l = x & 1, b = y & 1;
			seen[size_t(y) * W + x] = u8((from(h, v) + from(h + l, v) + from(h, v + b) + from(h + l, v + b)) / 4);
		}
		HW.pContext->Unmap(read, 0);
		read->Release();
		char file[64];
		sprintf_s(file, "lamp_%s.bmp", name);
		FILE* f = nullptr;
		fopen_s(&f, file, "wb");
		std::vector<u8> bmp(seen.size() * 4);
		for (size_t i = 0; i < seen.size(); ++i) bmp[i * 4] = bmp[i * 4 + 1] = bmp[i * 4 + 2] = seen[i];
		BITMAPFILEHEADER h{0x4D42, DWORD(54 + bmp.size()), 0, 0, 54};
		BITMAPINFOHEADER b{40, LONG(W), -LONG(Hh), 1, 32, 0};
		fwrite(&h, 14, 1, f); fwrite(&b, 40, 1, f); fwrite(bmp.data(), bmp.size(), 1, f);
		fclose(f);
		return true;
	};
	const auto at = [&](float x, float z) { // the picture at this spot of the ground
		const float s = sinf(pitch), c = cosf(pitch), dx = x - eye.x, dy = -eye.y, dz = z - eye.z;
		const float vy = dy * c + dz * s, vz = dz * c - dy * s;
		const int px = int((dx / vz / .8f * .5f + .5f) * W), py = int((.5f - vy / vz / .45f * .5f) * Hh);
		return seen[size_t(_min(_max(py, 0), int(Hh) - 1)) * W + _min(_max(px, 0), int(W) - 1)] / 255.f;
	};
	const auto edge = [&](float x, float a, float b) { // along z, from dark to light: where, and how wide
		float dark = a, light = b;
		for (float z = a; z < b; z += .002f) if (at(x, z) < .1f) dark = z;
		for (float z = b; z > a; z -= .002f) if (at(x, z) > .9f) light = z;
		printf("  edge from %.3f to %.3f\n", dark, light);
		return Fvector{(dark + light) / 2, light - dark, 0};
	};
	S = ProbeTracer::Scene{};
	Box({-120, -20, -120}, {120, 0, 120}, .5f);
	Box({-.5f, 0, 4}, {.5f, 1, 4.02f}, .7f);     // before the lamp
	Box({1.5f, 0, 4}, {2.5f, .2f, 4.02f}, .7f); // the same, low
	Box({6, 0, 4}, {7, 1, 4.02f}, .7f);          // outside its cone
	Quad({2.3f, .1f, 6}, {.6f, 0, 0}, {0, 0, .3f}, {0, 1, 0}, .7f); // a rail close to a surface, with a face to the lamp only
	Box({-1, 0, 16}, {1, 1, 16.02f}, .7f);       // beyond its reach
	EndModel();
	S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
	LampOn = true;
	SunOn = false;
	const float l = sqrtf(1 + .3f * .3f);
	Lamp.lamp = {0, 2, 0};
	Lamp.lampDirection = {0, -.3f / l, 1 / l};
	Lamp.lampRange = 15;
	Lamp.lampCone = .8f;
	Lamp.spread = .03f;
	Lamp.playerShadow = false;
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		if (!shoot(t, "wall", 150)) return 1;
		check("dark behind the wall, up to where the lamp sees over it", at(0, 5) == 0 && at(0, 7.5f) == 0 && at(0, 8.6f) == 1);
		check("light beside it and before it", at(1.4f, 7) == 1 && at(-1.4f, 7) == 1 && at(0, 3.8f) == 1);
		check("it widens as it should", at(.8f, 7.5f) == 0 && at(-.8f, 7.5f) == 0 && at(1.05f, 7.5f) == 1);
		check("no light under the wall", at(0, 4.06f) == 0);
		check("a rail 10 cm before a surface shades it with its back too", at(2.75f, 6.47f) == 0 && at(2.75f, 6.1f) == 1 && at(2.75f, 6.8f) == 1);
		const Fvector high = edge(0, 7, 9.5f), low = edge(2, 4.04f, 4.7f);
		float slit = 4.02f; // the rays start 1 cm out, so that much behind a thin wall can stay light
		while (at(2, slit) > .1f && slit < 4.3f) slit += .001f;
		printf("  light up to %.0f mm behind the low wall\n", (slit - 4.02f) * 1000);
		check("dark from 1.5 cm behind a thin wall on", slit < 4.035f);
		// the rays start 2 cm and 0.12 % of the depth above the ground, and the light comes in low
		const auto want = [&](float height, float z) { const float o = .02f + .0012f * ((z - eye.z) * cosf(pitch) + eye.y * sinf(pitch)); return 4.02f * (2 - o) / (2 - height); };
		printf("  should be %.3f and %.3f\n", want(1, 8), want(.2f, 4.4f));
		check("the edges are where they should be", fabsf(high.x - want(1, 8)) < .05f && fabsf(low.x - want(.2f, 4.4f)) < .02f);
		// halfway between lamp and ground the edge is as wide as the lamp, 80 % of 6 cm; near the wall a tenth of that. On top comes a
		// pixel of the half size picture, 5 cm there and 1.4 cm near the wall, and one of the whole picture, as it is counted in those.
		check("soft far from the wall, sharp close to it", high.y > .035f && high.y < .13f && low.y < .025f);
		// one row of the half size picture is 5 cm of the ground there, so a single view may be off by half of that; many must not
		{
			const float was = pitch;
			float off = 0;
			for (int i = 0; i < 8; ++i)
			{
				pitch = was + (i - 4) * .0037f;
				if (!shoot(t, "wall, other views", 12)) return 1;
				off += (edge(0, 7, 9.5f).x - want(1, 8)) / 8;
			}
			pitch = was;
			printf("  %.0f mm off on average\n", off * 1000);
			check("shadows are not shifted to one side", fabsf(off) < .02f);
			if (!shoot(t, "wall", 60)) return 1;
		}
		check("nothing outside the cone or out of reach", at(8, 5.5f) == 1 && at(0, 17) == 1);
		const std::vector<u8> alone = seen;
		static int sheet;
		sheet = t.AddModel(t.PrepareModel(Sheet(.4f, 1, 20, ProbeTracer::kNoTexture, false)));
		static bool player;
		static const auto where = [](int frame) { return -2.5f + .3f * sinf(frame * .7f); };
		const auto man = [](int i) { Bodies.clear(); Place(0, sheet, where(i), 0, 5); Bodies[0].player = player; };
		if (!shoot(t, "man", 150, man)) return 1;
		check("a moving thing casts one, where it is in this very frame", at(where(seenFrame) * 1.5f, 7.5f) == 0 && at((where(seenFrame) - .4f) * 1.5f - .06f, 7.5f) == 1 && at(0, 6) == 0);
		player = true;
		if (!shoot(t, "player", 100, man)) return 1;
		check("who carries it casts none", at(where(seenFrame) * 1.5f, 7.5f) == 1 && at(0, 6) == 0);
		Bodies.clear();
		SunOn = true;
		if (!shoot(t, "with the sun", 150)) return 1;
		check("the sun changes nothing", seen == alone);
		const auto still = man;
		player = false;
		if (!shoot(t, "man with the sun", 150, still)) return 1;
		check("nor for people", at(where(seenFrame) * 1.5f, 7.5f) == 0);
		Bodies.clear();
		t.ReleaseSun();
		SunOn = false;
		if (!shoot(t, "sun gone", 100)) return 1;
		check("nor does turning it off", seen == alone);
		t.ReleaseLamp();
		check("gone when turned off", !t.LampShadow());
		Held = true;
		if (!shoot(t, "hands", 100)) return 1;
		check("none on hands and gun", at(0, 5) == 1);
		// lamps beside the flashlight, one place left empty
		Held = false;
		ProbeTracer::SunView room{};
		room.lampCone = -2; // all around
		room.lampDirection = {0, 0, 0};
		room.lampRange = 9;
		room.lampNear = 1;
		room.spread = .03f;
		room.held = true;
		room.lamp = {2, 1, 8}; // behind the walls: they shade towards the eye
		ProbeTracer::SunView none{}, last = room;
		last.lamp = {-3, 2, 6};
		MoreLamps = {room, none, last};
		if (!shoot(t, "flashlight and two lamps", 150)) return 1;
		check("lamps change nothing for the flashlight", seen == alone);
		layer = 1;
		if (!shoot(t, "first lamp", 60)) return 1;
		check("a lamp of its own, all around", at(2, 6) == 1 && at(2, 9) == 1 && at(-1, 2.6f) == 0 && at(2, 12) == 1);
		layer = 3;
		if (!shoot(t, "last lamp", 60)) return 1;
		check("and the last place is right with one left empty", at(-3, 5) == 1 && at(0, 5) == 1 && at(1.2f, 3.f) == 0);
		player = true;
		layer = 1;
		static const auto carrier = [](int) { Bodies.clear(); Place(0, sheet, 2, 0, 6); Bodies[0].player = true; };
		if (!shoot(t, "the player before a lamp", 100, carrier)) return 1;
		check("the player's body shades a lamp", at(2, 5) == 0);
		Held = true;
		if (!shoot(t, "hands before a lamp", 100, carrier)) return 1;
		check("not his own hands, which the lamp lights and the wall shades", at(2, 5) == 1 && at(-1, 2.6f) == 0);
		Held = false;
		player = false;
		Bodies.clear();
		MoreLamps.clear();
		layer = 0;
		if (!shoot(t, "lamps gone", 60)) return 1;
		check("nothing of them stays", seen == alone);
		Lamp.lamp = {0, .5f, 3.95f}; // the wall is 5 cm before it
		if (!shoot(t, "at the wall", 100)) return 1;
		check("what touches the lamp does not cover it", at(0, 6) == 1);
	}
	// a lamp in a shade whose sides face outwards only, over a table
	S = ProbeTracer::Scene{};
	Box({-120, -20, -120}, {120, 0, 120}, .5f);
	Box({-.3f, 1.7f, 5.7f}, {.3f, 2.3f, 6.3f}, .7f);
	Box({-.5f, 1.2f, 5.5f}, {.5f, 1.22f, 6.5f}, .7f);
	EndModel();
	S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
	Lamp.lamp = {0, 2, 6};
	Lamp.lampDirection = {0, 0, 0};
	Lamp.lampCone = -2;
	Lamp.lampRange = 9;
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		if (!shoot(t, "lampshade, both sides count", 100)) return 1;
		check("a closed box lets no light out", at(2.5f, 6) == 0);
		Lamp.lampNear = 1;
		if (!shoot(t, "lampshade", 100)) return 1;
		check("a lampshade does, and the table below still casts its shadow", at(2.5f, 6) == 1 && at(0, 4) == 1 && at(0, 5.5f) == 0 && at(.8f, 6) == 0);
		Lamp.lampNear = 0;
	}
	Forest();
	for (ProbeTracer::Instance& in : S.instances) if (in.model) in.transform[1][3] = -2.5f; // crowns down to the ground: the hard case
	ProbeTracer t;
	if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
	eye = {1, 1.7f, 1};
	pitch = .15f;
	Lamp.lamp = {1.25f, 1.5f, 1.1f};
	Lamp.lampDirection = {0, -.15f, .9887f};
	Lamp.lampRange = 40;
	Lamp.lampCone = .68f;
	Lamp.spread = .015f;
	if (!shoot(t, "forest", 900)) return 1;
	static int men[4];
	for (int m = 0; m < 4; ++m) men[m] = t.AddModel(t.PrepareModel(Sheet(.4f, 1.8f, 57, m & 1, m & 1)));
	ProbeTracer::SunView fire = Lamp;
	fire.lampCone = -2;
	fire.lampDirection = {0, 0, 0};
	fire.lampRange = 8;
	fire.lampNear = 1;
	fire.held = fire.playerShadow = true;
	fire.spread = .05f;
	MoreLamps = {fire, fire, fire};
	MoreLamps[0].lamp = {-1, 2, 5};
	MoreLamps[1].lamp = {3, 2.5f, 7};
	MoreLamps[2].lamp = {1, 1, 10};
	const float reach = Lamp.lampRange;
	Lamp.lampRange = 0;
	if (!shoot(t, "forest, three lamps", 900)) return 1;
	Lamp.lampRange = reach;
	if (!shoot(t, "forest, flashlight and three lamps", 900)) return 1;
	SunOn = true;
	if (!shoot(t, "forest with sun, flashlight, three lamps and 60 people", 900, [](int i) {
		Bodies.clear();
		for (u32 b = 0; b < 60; ++b) Place(b, men[b % 4], 1 + (float(b % 10) - 5) * 1.5f + sinf(i * .05f + b) * .2f, 0, 5 + float(b / 10) * 3.f);
	})) return 1;
	Bodies.clear();
	MoreLamps.clear();
	LampOn = false;
	return bad;
}
