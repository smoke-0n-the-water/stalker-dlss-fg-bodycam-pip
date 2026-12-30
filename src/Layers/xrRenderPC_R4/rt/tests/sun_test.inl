// Ray traced sun shadows on open ground: where they fall, how soft they are, and what they cost at the game's size.
static bool PlayerShadow = true, Held = false; // Held: the ground passes for hands
static bool SunOn = true, DetailOn = false, LampOn = false;
static float Dip = 0; // the ground is the game's ground (parallax) and drawn this far below its triangles
static bool Relief = false; // with Dip: it is a wall's relief instead
static ProbeTracer::SunView Lamp; // in the world; SunGround turns it to the eye
static std::vector<ProbeTracer::SunView> MoreLamps; // the same, after the first; range 0 = none in that place
static ProbeTracer::Wind Breeze; // of the frame being traced
static ID3D11Texture2D* SunGround(ProbeTracer& t, ID3D11Texture2D*& position, u32 w, u32 h, Fvector eye, float pitch, Fvector sun, float spread, bool& traced)
{
	const float s = sinf(pitch), c = cosf(pitch);
	ProbeTracer::SunView V{};
	V.tangent[0] = .8f;
	V.tangent[1] = .45f;
	const float m[4][4] = {{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {eye.x, eye.y, eye.z, 1}};
	memcpy(V.invView, m, sizeof(m));
	const float l = sqrtf(sun.x * sun.x + sun.y * sun.y + sun.z * sun.z);
	V.toSun = {sun.x / l, sun.y / l, sun.z / l};
	V.toSunView = {V.toSun.x, V.toSun.y * c + V.toSun.z * s, V.toSun.z * c - V.toSun.y * s};
	V.spread = spread;
	if (!position)
	{
		std::vector<u16> px(size_t(w) * h * 4);
		for (u32 j = 0; j < h; ++j)
		{
			const float dy = (1 - (j + .5f) / h * 2) * V.tangent[1] * c - s; // up, for each metre of depth
			if (dy > -1e-3f) continue;
			const u16 z = Half(-(eye.y + Dip) / dy), n = Half(c / (1 + s)); // the ground's normal is (0, c, -s) there
			for (u32 i = 0; i < w; ++i) { u16* p = &px[(size_t(j) * w + i) * 4]; p[1] = n; p[2] = u16(z | (Held ? 0x8000 : 0)); p[3] = Half(Dip > 0 && !Relief ? -1.5f : 1); } // material 30 or 12
		}
		D3D11_TEXTURE2D_DESC d{w, h, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
		D3D11_SUBRESOURCE_DATA from{px.data(), w * 8, 0};
		HW.pDevice->CreateTexture2D(&d, &from, &position);
	}
	V.playerShadow = PlayerShadow;
	traced = t.SunInput(position) && (!SunOn || t.TraceSun(V, Bodies.data(), u32(Bodies.size())));
	if (LampOn)
	{
		std::vector<ProbeTracer::SunView> views{Lamp};
		views.insert(views.end(), MoreLamps.begin(), MoreLamps.end());
		const auto turn = [&](Fvector p) { return Fvector{p.x, p.y * c + p.z * s, p.z * c - p.y * s}; };
		for (ProbeTracer::SunView& to : views)
		{
			const ProbeTracer::SunView from = to;
			to = V;
			to.lamp = turn({from.lamp.x - eye.x, from.lamp.y - eye.y, from.lamp.z - eye.z});
			to.lampDirection = turn(from.lampDirection);
			to.lampRange = from.lampRange;
			to.lampCone = from.lampCone;
			to.lampNear = from.lampNear;
			to.held = from.held;
			to.spread = from.spread;
			to.playerShadow = from.playerShadow;
		}
		traced = t.TraceLamps(views.data(), u32(views.size()), Bodies.data(), u32(Bodies.size())) && traced;
	}
	if (DetailOn) traced = t.TraceDetail(V, Bodies.data(), u32(Bodies.size())) && traced;
	return t.SunShadow();
}
// What the game's own vertex shader does to a point of a leaf: runs the installed screenspace_wind.h.
static bool GameWind(const std::vector<u32>& waves, const ProbeTracer::Wind& w, Fvector pos, float base, float v, Fvector& off)
{
	const char* path = "C:\\Program Files (x86)\\GOG Galaxy\\Games\\S.T.A.L.K.E.R. GAMMA\\GAMMA\\mods\\190- Screen Space Shaders 24 - Ascii1457\\gamedata\\shaders\\r3\\screenspace_wind.h";
	FILE* f = nullptr;
	if (fopen_s(&f, path, "rb")) return false;
	std::string text(1 << 16, 0);
	text.resize(fread(&text[0], 1, text.size(), f));
	fclose(f);
	text = "cbuffer T : register(b0) { float3x4 m_xform; float4 at; };\n" + text +
	       "\nRWBuffer<float> O : register(u0);\n[numthreads(1,1,1)] void main() { float3 o = ssfx_wind_tree_branches(at.xyz, at.y - m_xform._24, at.w, ssfx_wind_setup(), false); O[0] = o.x; O[1] = o.y; O[2] = o.z; }";
	ID3DBlob *code = nullptr, *errors = nullptr;
	if (FAILED(D3DCompile(text.data(), text.size(), "wind", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY, 0, &code, &errors))) { puts(errors ? (char*)errors->GetBufferPointer() : "?"); return false; }
	ID3D11ShaderReflection* info = nullptr;
	D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&info));
	auto* ctx = HW.pContext;
	D3D11_SHADER_DESC sd;
	info->GetDesc(&sd);
	std::vector<IUnknown*> all{code, info};
	for (UINT i = 0; i < sd.ConstantBuffers; ++i)
	{
		auto* cb = info->GetConstantBufferByIndex(i);
		D3D11_SHADER_BUFFER_DESC bd;
		cb->GetDesc(&bd);
		if (bd.Type != D3D_CT_CBUFFER) continue;
		std::vector<float> data(bd.Size / 4);
		const auto set = [&](const char* name, std::vector<float> value) {
			D3D11_SHADER_VARIABLE_DESC vd;
			if (SUCCEEDED(cb->GetVariableByName(name)->GetDesc(&vd))) for (size_t k = 0; k < value.size() && k < vd.Size / 4; ++k) data[vd.StartOffset / 4 + k] = value[k];
		};
		set("m_xform", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
		for (int k = 0; k < 3; ++k) if (!strcmp(bd.Name, "T")) data[k * 4 + 3] = data[12 + k] = 0; // column by column: the last one is the place
		if (!strcmp(bd.Name, "T")) data[3 * 4 + 1] = base;
		set("at", {pos.x, pos.y, pos.z, v});
		set("wind_params", {1.57079f - atan2f(w.direction[1], w.direction[0]), w.speed * 1000, 0, 0});
		set("ssfx_wsetup_trees", {w.branchSpeed, w.trunkSpeed, w.bend, 0});
		set("ssfx_wind_anim", {w.anim[0], w.anim[1], w.anim[2], 0});
		D3D11_BUFFER_DESC d{bd.Size, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
		D3D11_SUBRESOURCE_DATA from{data.data(), 0, 0};
		ID3D11Buffer* b = nullptr;
		HW.pDevice->CreateBuffer(&d, &from, &b);
		D3D11_SHADER_INPUT_BIND_DESC at;
		info->GetResourceBindingDescByName(bd.Name, &at);
		ctx->CSSetConstantBuffers(at.BindPoint, 1, &b);
		all.push_back(b);
	}
	D3D11_TEXTURE2D_DESC td{256, 256, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
	D3D11_SUBRESOURCE_DATA from{waves.data(), 1024, 0};
	ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* srv = nullptr; ID3D11SamplerState* smp = nullptr; ID3D11Buffer *o = nullptr, *read = nullptr; ID3D11UnorderedAccessView* uav = nullptr; ID3D11ComputeShader* cs = nullptr;
	HW.pDevice->CreateTexture2D(&td, &from, &t);
	HW.pDevice->CreateShaderResourceView(t, nullptr, &srv);
	D3D11_SAMPLER_DESC smd{};
	smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; smd.MaxLOD = 9;
	HW.pDevice->CreateSamplerState(&smd, &smp);
	D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
	HW.pDevice->CreateBuffer(&bd, nullptr, &o);
	bd = {16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
	HW.pDevice->CreateBuffer(&bd, nullptr, &read);
	D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_FLOAT, D3D11_UAV_DIMENSION_BUFFER};
	ud.Buffer.NumElements = 4;
	HW.pDevice->CreateUnorderedAccessView(o, &ud, &uav);
	HW.pDevice->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &cs);
	ctx->CSSetShader(cs, nullptr, 0);
	ctx->CSSetShaderResources(0, 1, &srv);
	ctx->CSSetSamplers(0, 1, &smp);
	ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
	ctx->Dispatch(1, 1, 1);
	ctx->CopyResource(read, o);
	D3D11_MAPPED_SUBRESOURCE m;
	ctx->Map(read, 0, D3D11_MAP_READ, 0, &m);
	memcpy(&off, m.pData, 12);
	ctx->Unmap(read, 0);
	ID3D11UnorderedAccessView* none = nullptr;
	ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
	for (IUnknown* p : {(IUnknown*)t, (IUnknown*)srv, (IUnknown*)smp, (IUnknown*)o, (IUnknown*)read, (IUnknown*)uav, (IUnknown*)cs}) all.push_back(p);
	for (IUnknown* p : all) if (p) p->Release();
	return true;
}
static std::vector<u32> Swirl()
{
	std::vector<u32> w(256 * 256);
	for (int y = 0; y < 256; ++y)
		for (int x = 0; x < 256; ++x)
		{
			const float a = x * PI_MUL_2 / 256, b = y * PI_MUL_2 / 256;
			w[y * 256 + x] = u32(127 + 120 * sinf(a + 2 * sinf(b))) | u32(127 + 120 * cosf(2 * b + a)) << 8 | u32(127 + 120 * sinf(3 * a - b)) << 16;
		}
	return w;
}
static void Blow(int i) // another wind in every frame
{
	Breeze.on = true;
	Breeze.direction[0] = cosf(.3f); Breeze.direction[1] = sinf(.3f);
	Breeze.speed = .4f; Breeze.sqrtSpeed = sqrtf(.4f * 1.66f);
	Breeze.anim[0] = i * .031f; Breeze.anim[1] = i * .017f; Breeze.anim[2] = 7.1f + i * .05f; // far off its rest at the frame that is looked at
	Breeze.branchSpeed = 11; Breeze.trunkSpeed = .5f; Breeze.bend = 2;
}
static int SunTest()
{
	const u32 W = 2258, Hh = 1270;
	int bad = 0;
	const auto check = [&](const char* w, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", w); bad += !ok; };
	std::vector<u8> seen(size_t(W) * Hh);
	struct Shot { const char* name; Fvector eye; float pitch; Fvector sun; float spread; int frames; void (*move)(int frame) = nullptr; };
	int seenFrame = 0;
	const auto shoot = [&](ProbeTracer& t, const Shot& shot) {
		ID3D11Texture2D *position = nullptr, *read = nullptr;
		ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
		int got = 0;
		printf("  %s\n", shot.name);
		fflush(stdout);
		for (int i = 0; i < shot.frames; ++i)
		{
			bool traced;
			if (shot.move) shot.move(i);
			if (!t.Frame(shot.eye, L)) { puts("FAIL frame"); return false; }
			t.MoveTrees(Breeze, shot.eye);
			if (Breeze.on) Sleep(2); // the game draws its G-buffer now
			ID3D11Texture2D* sun = SunGround(t, position, W, Hh, shot.eye, shot.pitch, shot.sun, shot.spread, traced);
			got += traced;
			t.SunWait();
			if (traced && i > shot.frames - 40 && !read)
			{
				seenFrame = i;
				D3D11_TEXTURE2D_DESC d;
				sun->GetDesc(&d);
				d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				HW.pDevice->CreateTexture2D(&d, nullptr, &read);
				HW.pContext->CopyResource(read, sun);
			}
			HW.pContext->Flush();
			Sleep(6);
		}
		printf("  %d of %d frames traced\n", got, shot.frames);
		position->Release();
		if (!read) { puts("FAIL nothing traced"); return false; }
		D3D11_MAPPED_SUBRESOURCE m;
		HW.pContext->Map(read, 0, D3D11_MAP_READ, 0, &m);
		for (u32 y = 0; y < Hh; ++y) memcpy(&seen[size_t(y) * W], (const u8*)m.pData + size_t(y) * m.RowPitch, W);
		HW.pContext->Unmap(read, 0);
		read->Release();
		char name[64];
		sprintf_s(name, "sun_%s.bmp", shot.name);
		FILE* f = nullptr;
		fopen_s(&f, name, "wb");
		std::vector<u8> bmp(seen.size() * 4);
		for (size_t i = 0; i < seen.size(); ++i) bmp[i * 4] = bmp[i * 4 + 1] = bmp[i * 4 + 2] = seen[i];
		BITMAPFILEHEADER h{0x4D42, DWORD(54 + bmp.size()), 0, 0, 54};
		BITMAPINFOHEADER b{40, LONG(W), -LONG(Hh), 1, 32, 0};
		fwrite(&h, 14, 1, f); fwrite(&b, 40, 1, f); fwrite(bmp.data(), bmp.size(), 1, f);
		fclose(f);
		return true;
	};
	// the pixel that shows this spot of the ground
	const auto spot = [&](const Shot& v, float x, float z, float& px, float& py) {
		const float s = sinf(v.pitch), c = cosf(v.pitch), dx = x - v.eye.x, dy = -v.eye.y, dz = z - v.eye.z;
		const float vy = dy * c + dz * s, vz = dz * c - dy * s;
		px = (dx / vz / .8f * .5f + .5f) * W;
		py = (.5f - vy / vz / .45f * .5f) * Hh;
		return vz;
	};
	const auto at = [&](const Shot& v, float x, float z) { float px, py; spot(v, x, z, px, py); return seen[size_t(_min(_max(int(py), 0), int(Hh) - 1)) * W + _min(_max(int(px), 0), int(W) - 1)] / 255.f; };
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		// the wall at z 8, 4 m high, ends at x 6; its shadow comes towards the eye and reaches z 2
		const Shot wall{"wall", {6.5f, 1.7f, -.5f}, .35f, {0, 4, 6}, .01f, 200};
		if (!shoot(t, wall)) return 1;
		check("dark behind the wall", at(wall, 5, 7) == 0 && at(wall, 5, 4) == 0);
		check("light beside it and past its end", at(wall, 7, 7) == 1 && at(wall, 7, 4) == 1 && at(wall, 5, 1.6f) == 1);
		check("no light under the wall", at(wall, 5, 7.95f) == 0);
		const auto width = [&](float z) { float a = 0, b = 0; for (float x = 5.6f; x < 6.4f; x += .001f) { const float v = at(wall, x, z); if (v < .1f) a = x; if (v < .9f) b = x; } printf("  edge at z %.1f: from %.3f to %.3f\n", z, a, b); return Fvector{a, b, b - a}; };
		const Fvector near_ = width(7.8f), far_ = width(3.5f);
		check("the edge is where it should be", fabsf((near_.x + near_.y) / 2 - 6) < .015f && fabsf((far_.x + far_.y) / 2 - 6) < .015f);
		check("sharp at the wall, soft far from it", near_.z < .02f && far_.z > .05f && far_.z < .12f); // 5.4 m x 0.02, 80 % of it
		// a sheet 0.8 m wide and 1.8 m high at z 6, somewhere else in every frame; its shadow ends at z 3.3
		static int sheet;
		static const auto where = [](int frame) { return 8.5f + .4f * sinf(frame * .7f); };
		static bool player;
		sheet = t.AddModel(t.PrepareModel(Sheet(.4f, 1.8f, 20, ProbeTracer::kNoTexture, false)));
		const Shot man{"man", wall.eye, wall.pitch, wall.sun, wall.spread, 200, [](int i) { Bodies.clear(); Place(0, sheet, where(i), 0, 6); Bodies[0].player = player; }};
		if (!shoot(t, man)) return 1;
		const float x0 = where(seenFrame);
		float left = 0, right = 0;
		for (float x = x0 - .8f; x < x0 + .8f; x += .002f) if (at(man, x, 5.6f) < .5f) { if (!left) left = x; right = x; }
		printf("  a moving thing at %.3f: shadow from %.3f to %.3f\n", x0, left, right);
		check("its shadow is where it is in this very frame", fabsf(left - x0 + .4f) < .02f && fabsf(right - x0 - .4f) < .02f);
		check("and as long as it should be", at(man, x0, 3.7f) == 0 && at(man, x0, 3.f) == 1 && at(man, 5, 7) == 0);
		player = true;
		if (!shoot(t, man)) return 1;
		check("the player casts one too", at(man, where(seenFrame), 5) == 0);
		PlayerShadow = false;
		if (!shoot(t, man)) return 1;
		check("unless that is turned off", at(man, where(seenFrame), 5) == 1 && at(man, 5, 7) == 0);
		PlayerShadow = true;
		Held = true;
		if (!shoot(t, man)) return 1;
		check("nor on his own hands, which a wall shades all the same", at(man, where(seenFrame), 5) == 1 && at(man, 5, 7) == 0 && at(man, 7, 7) == 1);
		player = false;
		if (!shoot(t, man)) return 1;
		check("other people do shade them", at(man, where(seenFrame), 5) == 0);
		Held = false;
		// steeply down at the player's feet: his shadow has to go on to the bottom of the picture, less than 1.5 m away
		player = true;
		const Shot feet{"feet", {8.5f, 1.2f, 2.8f}, .8f, wall.sun, wall.spread, 200, [](int) { Bodies.clear(); Place(0, sheet, 8.5f, 0, 5); Bodies[0].player = true; }};
		if (!shoot(t, feet)) return 1;
		check("the player's shadow is whole close to the eye", at(feet, 8.5f, 4.5f) == 0 && at(feet, 8.5f, 3.6f) == 0 && at(feet, 8.5f, 3.2f) == 0);
		Bodies.clear();
		{ // the mirror takes the people the sun shadows made ready, without a list of its own
			const u32 w = 640, h = 360;
			const Fvector eye{8.5f, 1.7f, 0};
			ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
			ProbeTracer::Reflection R{};
			ID3D11Texture2D *position = nullptr, *read = nullptr;
			for (int i = 0; i < 150; ++i)
			{
				bool traced, st;
				Bodies.clear();
				Place(0, sheet, 8.5f, 0, 6);
				t.Frame(eye, L);
				SunGround(t, position, 800, 360, eye, .35f, {0, 4, 6}, .01f, traced);
				t.SunWait();
				Bodies.clear();
				ProbeTracer::Reflection r{};
				if (t.CurrentReflection(r)) R = r;
				if (!Puddle(t, w, h, eye, .35f, 0, st)) { puts("FAIL reflect"); return 1; }
				HW.pContext->Flush();
				Sleep(5);
			}
			float distance = 0;
			if (R.color)
			{
				D3D11_TEXTURE2D_DESC d;
				R.color->GetDesc(&d);
				d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				HW.pDevice->CreateTexture2D(&d, nullptr, &read);
				HW.pContext->CopyResource(read, R.color);
				D3D11_MAPPED_SUBRESOURCE m;
				HW.pContext->Map(read, 0, D3D11_MAP_READ, 0, &m);
				const float s = sinf(.35f), c = cosf(.35f), vy = -1.7f * c + 4.5f * s, vz = 4.5f * c + 1.7f * s; // ground at z 4.5
				distance = H(((const u16*)((const u8*)m.pData + size_t((.5f - vy / vz / .45f * .5f) * h) * m.RowPitch))[w / 2 * 4 + 3]);
				HW.pContext->Unmap(read, 0);
				read->Release();
			}
			position->Release();
			printf("  in the mirror it is %.2f m away\n", distance);
			check("the mirror shows what the sun shadows made ready", fabsf(distance - 1.6f) < .1f);
		}
		const Shot low{"low sun", {-60, 1.7f, -20}, .3f, {-1, .12f, -.3f}, .0047f, 120}; // the left half sees nothing but ground up to z 49
		if (!shoot(t, low)) return 1;
		size_t dark = 0;
		float x, y;
		spot(low, -60, 49, x, y);
		for (u32 j = u32(y) + 1; j < Hh; ++j) for (u32 i = 0; i < W / 2; ++i) dark += seen[size_t(j) * W + i] < 250;
		printf("  open ground under a low sun: %zu dark pixels\n", dark);
		check("open ground does not shade itself", dark == 0);
		Dip = .16f;
		const Shot dip{"dips in the ground", {-60, 1.7f, -20}, .3f, {-1, .4f, -.3f}, .0047f, 120};
		if (!shoot(t, dip)) return 1;
		dark = 0;
		for (u32 j = u32(y) + 1; j < Hh; ++j) for (u32 i = 0; i < W / 2; ++i) dark += seen[size_t(j) * W + i] < 250;
		printf("  ground drawn 16 cm below its triangles: %zu dark pixels\n", dark);
		check("the ground does not shade its own dips", dark == 0);
		Dip = .05f;
		Relief = true;
		if (!shoot(t, {"relief of a wall", dip.eye, dip.pitch, dip.sun, dip.spread, 120})) return 1;
		dark = 0;
		for (u32 j = u32(y) + 1; j < Hh; ++j) for (u32 i = 0; i < W / 2; ++i) dark += seen[size_t(j) * W + i] < 250;
		printf("  a wall drawn 5 cm below its triangles: %zu dark pixels\n", dark);
		check("nor does the relief of a wall", dark == 0);
		Relief = false;
		Dip = 0;
	}
	{ // trees in the wind: a mast that bends and a leaf that flutters, close and far
		S = ProbeTracer::Scene{};
		Box({-120, -20, -120}, {120, 0, 120}, .5f);
		EndModel();
		S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
		S.loose.resize(S.positions.size() / 3);
		S.waves = Swirl();
		const auto sheet = [&](float w, float low, float high, int n, float loose) {
			ProbeTracer::Mesh m{u32(S.positions.size() / 3), u32(n + 1) * 2, u32(S.indices.size()), u32(n) * 6, false};
			for (int j = 0; j <= n; ++j) for (int i = 0; i < 2; ++i) { S.positions.insert(S.positions.end(), {i ? w : -w, low + (high - low) * j / n, 0.f}); S.loose.push_back(loose); }
			for (int j = 0; j < n; ++j) for (int k : {0, 1, 2, 1, 3, 2}) S.indices.push_back(u16(j * 2 + k));
			for (int j = 0; j < n * 2; ++j) { S.colours.push_back(ProbeTracer::TriangleColour(90, 90, 90, 255, true)); S.details.insert(S.details.end(), 4, 0); }
			S.meshes.push_back(m); S.meshTextures.push_back(ProbeTracer::kNoTexture); EndModel();
		};
		sheet(.15f, 0, 10, 40, 0);
		sheet(.3f, 4.8f, 5.2f, 2, .8f);
		// the leaf is turned by a half and half as large, its instance 1 m up: heights count from there
		const Fvector mast{3, 0, 20}, leaf{8, 1, 20}, farMast{3, 0, 95};
		for (const Fvector& p : {mast, farMast}) { ProbeTracer::Instance in{1, {{1, 0, 0, p.x}, {0, 1, 0, p.y}, {0, 0, 1, p.z}}}; in.sway = ProbeTracer::Sway::Trunk; ProbeTracer::LeanOf(0, 10, in.lean); S.instances.push_back(in); }
		{ ProbeTracer::Instance in{2, {{-1, 0, 0, leaf.x}, {0, 1, 0, leaf.y}, {0, 0, -1, leaf.z}}}; in.sway = ProbeTracer::Sway::Branches; ProbeTracer::LeanOf(4.8f, 5.2f, in.lean); S.instances.push_back(in); }
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		const auto bend = [](float base, float h) { const float p = base + Breeze.anim[2] * Breeze.trunkSpeed, s = _min(1.f, Breeze.sqrtSpeed * 1.5f); return .006f * s * s * (cosf(p) * sinf(p * 5) + .5f) * Breeze.bend * h * h * (1 - h * .005f); };
		// the middle of the shadow along x at depth z, within 3 m of x
		const auto middle = [&](const Shot& v, float x, float z) { float sum = 0; int n = 0; for (float a = x - 3; a < x + 3; a += .01f) if (at(v, a, z) < .5f) { sum += a; ++n; } return n ? sum / n : -99.f; };
		// the sun is straight behind them: what is h high at z shades the ground at z - 1.5 h
		const Shot close{"trees near", {5, 12, -2}, .55f, {0, 4, 6}, .001f, 160, Blow};
		if (!shoot(t, close)) return 1;
		Blow(seenFrame);
		float worst = 0, most = 0;
		for (float h = 1; h < 9.9f; h += 1)
		{
			const float off = bend(0, h), dx = off * Breeze.direction[0], dz = off * Breeze.direction[1], got = middle(close, 3, 20 + dz - 1.5f * h);
			worst = _max(worst, fabsf(got - 3 - dx)); most = _max(most, fabsf(dx));
			printf("  mast at %.0f m: %.3f m off, should be %.3f\n", h, got - 3, dx);
		}
		check("a near trunk's shadow bends as the trunk does", worst < .03f && most > .1f);
		Fvector off{};
		if (!GameWind(S.waves, Breeze, {leaf.x, leaf.y + 5, leaf.z}, leaf.y, .2f, off)) puts("  (Screen Space Shaders 24 is not installed: the leaf is not checked)");
		else
		{
			// the shadow at rest first: the pixels tell the place only to a few centimetres, always the same way
			const auto spotOf = [&](const Shot& v, float& x, float& z) { x = z = 0; int n = 0; for (float a = 5; a < 11; a += .02f) for (float b = 8; b < 14; b += .02f) if (at(v, a, b) < .5f) { x += a; z += b; ++n; } x /= _max(n, 1); z /= _max(n, 1); return n > 100; };
			const int moved = seenFrame;
			const std::vector<u8> picture = seen;
			float restX, restZ, x, z;
			Breeze.on = false;
			if (!shoot(t, {"leaf at rest", close.eye, close.pitch, close.sun, close.spread, 100})) return 1;
			bool n = spotOf(close, restX, restZ) && fabsf(restX - leaf.x) < .03f && fabsf(restZ - leaf.z + 9) < .1f;
			seen = picture;
			seenFrame = moved;
			Blow(moved);
			n = spotOf(close, x, z) && n;
			const float wantX = restX + off.x, wantZ = restZ + off.z - 1.5f * off.y;
			printf("  leaf: the game moves it by %.3f, %.3f, %.3f; its shadow is at %.3f, %.3f, should be %.3f, %.3f\n", off.x, off.y, off.z, x, z, wantX, wantZ);
			check("a leaf's shadow goes where the installed shader draws the leaf", n && fabsf(x - wantX) < .03f && fabsf(z - wantZ) < .03f && fabsf(off.x) + fabsf(off.z) > .1f);
		}
		const Shot distant{"trees far", {3, 25, 15}, .32f, {0, 4, 6}, .001f, 160, Blow};
		if (!shoot(t, distant)) return 1;
		Blow(seenFrame);
		const float top = bend(0, 9) * Breeze.direction[0], got = middle(distant, 3, 95 + bend(0, 9) * Breeze.direction[1] - 13.5f) - 3, foot = middle(distant, 3, 94) - 3;
		printf("  far mast at 9 m: %.3f m off, bends %.3f; at its foot %.3f\n", got, top, foot);
		check("a far one leans about as far", fabsf(got - top) < _max(fabsf(top) * .2f, .06f) && fabsf(foot) < .12f);
		Breeze.on = false;
		const Shot calm{"trees still", close.eye, close.pitch, close.sun, close.spread, 160};
		if (!shoot(t, calm)) return 1;
		check("they stand straight again when that is turned off", fabsf(middle(calm, 3, 20 - 13.5f) - 3) < .02f);
	}
	Forest();
	for (int i = 0; i < 6000; ++i) // as many trees as a level of the game has, far away
	{
		ProbeTracer::Instance in{1, {{1, 0, 0, 130.f + i % 80 * 7}, {0, 1, 0, 0}, {0, 0, 1, i / 80 * 7.f}}, ProbeTracer::kLightRays};
		S.instances.push_back(in);
	}
	S.loose.assign(S.positions.size() / 3, .5f);
	S.waves = Swirl();
	for (ProbeTracer::Instance& in : S.instances) if (in.model) { in.sway = ProbeTracer::Sway::Branches; ProbeTracer::LeanOf(2.f, 10.f, in.lean); }
	ProbeTracer t;
	if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
	const Shot forest{"forest", {1, 1.7f, 1}, .15f, {.4f, .8f, -.45f}, .0047f, 900}, evening{"forest evening", {1, 1.7f, 1}, .15f, {.4f, .2f, -.45f}, .0047f, 900};
	if (!shoot(t, forest) || !shoot(t, evening)) return 1;
	Blow(0);
	const Shot windy{"forest in the wind", forest.eye, forest.pitch, forest.sun, forest.spread, 900, Blow};
	if (!shoot(t, windy)) return 1;
	{ // near trees keep their memory until it is full, far from here all of it is given out anew: the same trees must be back afterwards
		const auto gust = [](int) { Blow(5); };
		const auto stand = [&](ProbeTracer& on, float x, float z, const char* name) { return shoot(on, {name, {x, 1.7f, z}, .15f, {.4f, .8f, -.45f}, .0047f, 60, gust}); };
		if (!stand(t, 1, 1, "before a walk")) return 1;
		const std::vector<u8> first = seen;
		for (float x : {-75.f, 75.f, -40.f}) if (!stand(t, x, -x, "a walk")) return 1;
		if (!stand(t, 1, 1, "after a walk")) return 1;
		const std::vector<u8> back = seen;
		ProbeTracer other;
		if (!other.Create() || !other.BuildScene(S) || !Detail(other) || !stand(other, 1, 1, "without a walk")) { puts("FAIL create"); return 1; }
		size_t walked = 0, fresh = 0;
		for (size_t i = 0; i < seen.size(); ++i) walked += abs(int(back[i]) - first[i]) > 24, fresh += abs(int(back[i]) - seen[i]) > 24;
		printf("  after a walk %.4f %% of the pixels differ from before, %.4f %% from a fresh start\n", walked * 100. / seen.size(), fresh * 100. / seen.size());
		// before it the structures were built in another gust: a ray takes the first leaf it meets, so some edges are softer or harder
		check("trees stand and sway the same after a walk", walked * 1000 < seen.size() && fresh * 5000 < seen.size());
	}
	Breeze.on = false;
	static int men[4];
	for (int m = 0; m < 4; ++m) men[m] = t.AddModel(t.PrepareModel(Sheet(.4f, 1.8f, 80, m & 1, m & 1)));
	static int hold = -1; // the frame whose pose they stand still in
	const Shot crowd{"forest with 60 people", {1, 1.7f, 1}, .15f, {.4f, .8f, -.45f}, .0047f, 900, [](int i) {
		if (hold >= 0) i = hold;
		Bodies.clear();
		for (u32 b = 0; b < 60; ++b) Place(b, men[b % 4], 1 + (float(b % 10) - 5) * 1.5f + sinf(i * .05f + b) * .2f, 0, 5 + float(b / 10) * 3.f);
	}};
	if (!shoot(t, crowd)) return 1;
	{ // 768000 triangles, as in the game: every one of them casts its shadow from where it is now, not from a few frames ago
		const std::vector<u8> moving = seen;
		hold = seenFrame;
		if (!shoot(t, crowd)) return 1;
		hold = -1;
		size_t late = 0;
		for (size_t i = 0; i < seen.size(); ++i) late += abs(int(moving[i]) - seen[i]) > 24;
		printf("  %.4f %% of the pixels differ once they stand still\n", late * 100. / seen.size());
		check("no shadow in a crowd lags behind", late * 1000 < seen.size());
	}
	Bodies.clear();
	return bad;
}
