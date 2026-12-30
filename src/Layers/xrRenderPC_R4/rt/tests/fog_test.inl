// Light beams and haze: the sun through the doorway of the test room, sealed rooms, walls, a moving eye.
namespace fogtest
{
struct Eye { Fvector p, right, up, forward; };
static Eye Look(Fvector p, float yaw, float pitch) // yaw 0 looks along +z, 90 degrees along +x
{
	const float s = sinf(yaw), c = cosf(yaw), t = sinf(pitch), k = cosf(pitch);
	return {p, {c, 0, -s}, {-s * t, k, -c * t}, {s * k, t, c * k}};
}
static float Dot(Fvector a, Fvector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static const int W = 160, H_ = 90, N = 40;
static const float Near = .8f, Far = 80.f, Tx = .8f, Ty = .45f;
struct Grid
{
	std::vector<float> v; // four numbers for each cell: haze and pass, up to its end
	Fvector right, up, forward, eye;
	void At(int cells, float x, float y, float o[4]) const // before the end of so many cells
	{
		o[0] = o[1] = o[2] = 0; o[3] = 1;
		if (!cells) return;
		x = _min(_max(x - .5f, 0.f), W - 1.001f); y = _min(_max(y - .5f, 0.f), H_ - 1.001f);
		const int i = int(x), j = int(y); const float f = x - i, g = y - j;
		for (int c = 0; c < 4; ++c)
		{
			auto T = [&](int a, int b) { return v[((size_t(cells - 1) * H_ + b) * W + a) * 4 + c]; };
			o[c] = (T(i, j) * (1 - f) + T(i + 1, j) * f) * (1 - g) + (T(i, j + 1) * (1 - f) + T(i + 1, j + 1) * f) * g;
		}
	}
	bool Sum(Fvector p, float o[4], float shift = 0) const // as fog_combine.hlsl
	{
		const Fvector d{p.x - eye.x, p.y - eye.y, p.z - eye.z};
		const float z = Dot(d, forward), x = Dot(d, right) / z, y = -Dot(d, up) / z;
		if (z <= 0 || fabsf(x) > 1 || fabsf(y) > 1) return false;
		const float cell = _min(_max(log2f((z + shift) / Near) / log2f(Far / Near) * N, 0.f), float(N));
		const int c = _min(int(cell), N - 1); float a[4], b[4];
		At(c, (x * .5f + .5f) * W, (y * .5f + .5f) * H_, a); At(c + 1, (x * .5f + .5f) * W, (y * .5f + .5f) * H_, b);
		for (int i = 0; i < 4; ++i) o[i] = a[i] + (b[i] - a[i]) * (cell - c);
		return true;
	}
	bool Room(Fvector p, float o[4]) const // of the other grid, as fog_room in patches.py
	{
		const Fvector d{p.x - eye.x, p.y - eye.y, p.z - eye.z};
		const float z = Dot(d, forward), X = Dot(d, right) / z, Y = -Dot(d, up) / z;
		if (z <= 0 || fabsf(X) > 1 || fabsf(Y) > 1) return false;
		const auto depth = [](int c) { return c ? Near * powf(Far / Near, float(c) / N) : 0.f; };
		const float x = _min(_max((X * .5f + .5f) * W - .5f, 0.f), W - 1.001f), y = _min(_max((Y * .5f + .5f) * H_ - .5f, 0.f), H_ - 1.001f), far_ = _min(z, Far);
		const int c = _max(_min(int(floorf(log2f(far_ / Near) / log2f(Far / Near) * N)), N - 1), 0); const float part = _min((far_ - depth(c)) / (depth(c + 1) - depth(c)), 1.f);
		float known = 0; for (int k = 0; k < 4; ++k) o[k] = 0;
		for (int i = 0; i < 4; ++i)
		{
			const int a = int(x) + (i & 1), b = int(y) + (i >> 1); const float f = x - int(x), g = y - int(y);
			const auto T = [&](int cell, int k) { return v[((size_t(cell) * H_ + b) * W + a) * 4 + k]; };
			const float w = (i & 1 ? f : 1 - f) * (i >> 1 ? g : 1 - g) * (T(c, 3) < 0 ? .001f : 1.f) + 1e-6f;
			for (int k = 0; k < 4; ++k) { float e = T(c, k), s = c ? T(c - 1, k) : 0; if (k == 3) { if (e < 0) e = -1 - e; if (s < 0) s = -1 - s; } s *= depth(c); e *= depth(c + 1); o[k] += (s + (e - s) * part) * w; }
			known += w;
		}
		for (int k = 0; k < 4; ++k) o[k] /= known * z;
		return true;
	}
	float Light(Fvector p) const // what a place in the air sends to the eye, whatever the haze is
	{
		float a[4], b[4];
		if (!Sum(p, a, -.25f) || !Sum(p, b, .25f)) return -1;
		return (b[0] - a[0]) / _max(a[3] - b[3], 1e-7f);
	}
};
struct Smoke // Result::smoke, read as smoke_light in patches.py
{
	std::vector<float> v; Fvector right, up, forward, eye;
	Fvector At(Fvector p) const
	{
		const Fvector d{p.x - eye.x, p.y - eye.y, p.z - eye.z}; const float z = Dot(d, forward), k = _max(z, .25f);
		const float x = _min(_max((Dot(d, right) / k * .5f + .5f) * W - .5f, 0.f), W - 1.001f), y = _min(_max((-Dot(d, up) / k * .5f + .5f) * H_ - .5f, 0.f), H_ - 1.001f), c = _min(_max(log2f(_max(z, 1e-4f) / Near) / log2f(Far / Near) * N - .5f, 0.f), N - 1.001f);
		float o[3] = {}; for (int i = 0; i < 8; ++i) { const int a = int(x) + (i & 1), b = int(y) + (i >> 1 & 1), e = int(c) + (i >> 2); const float f = x - int(x), g = y - int(y), h = c - int(c), w = (i & 1 ? f : 1 - f) * (i & 2 ? g : 1 - g) * (i & 4 ? h : 1 - h); for (int q = 0; q < 3; ++q) o[q] += v[((size_t(e) * H_ + b) * W + a) * 3 + q] * w; }
		return {o[0], o[1], o[2]};
	}
};
static float Small(u32 bits, int mantissa) { const u32 e = bits >> mantissa & 31, m = bits & ((1u << mantissa) - 1); return e ? ldexpf(1.f + float(m) / float(1 << mantissa), int(e) - 15) : ldexpf(float(m) / float(1 << mantissa), -14); }
static bool Hit(Fvector o, Fvector d, float& best, Fvector* n) // the still scene, model 0
{
	bool hit = false;
	for (u32 m = S.models[0].firstMesh; m < S.models[0].firstMesh + S.models[0].meshCount; ++m)
		for (u32 i = 0; i < S.meshes[m].indexCount; i += 3)
		{
			const float* q[3];
			for (int k = 0; k < 3; ++k) q[k] = &S.positions[size_t(S.meshes[m].firstVertex + S.indices[S.meshes[m].firstIndex + i + k]) * 3];
			const Fvector a{q[0][0], q[0][1], q[0][2]}, e{q[1][0] - a.x, q[1][1] - a.y, q[1][2] - a.z}, f{q[2][0] - a.x, q[2][1] - a.y, q[2][2] - a.z};
			const Fvector h{d.y * f.z - d.z * f.y, d.z * f.x - d.x * f.z, d.x * f.y - d.y * f.x}; const float det = Dot(e, h);
			if (fabsf(det) < 1e-9f) continue;
			const Fvector s{o.x - a.x, o.y - a.y, o.z - a.z}; const float u = Dot(s, h) / det; if (u < 0 || u > 1) continue;
			const Fvector r{s.y * e.z - s.z * e.y, s.z * e.x - s.x * e.z, s.x * e.y - s.y * e.x}; const float v = Dot(d, r) / det; if (v < 0 || u + v > 1) continue;
			const float t = Dot(f, r) / det; if (t < 1e-3f || t >= best) continue;
			best = t; hit = true;
			if (n) { *n = {e.y * f.z - e.z * f.y, e.z * f.x - e.x * f.z, e.x * f.y - e.y * f.x}; const float l = sqrtf(Dot(*n, *n)) * (Dot(*n, d) > 0 ? -1 : 1); *n = {n->x / l, n->y / l, n->z / l}; }
		}
	return hit;
}
static void Picture(const char* name, const Grid& g, const Eye& e, const ProbeTracer::Light& L, float ambient)
{
	const int w = 640, h = 360; std::vector<u8> px(size_t(w) * h * 3);
	for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i)
	{
		const float x = ((i + .5f) / w * 2 - 1) * Tx, y = (1 - (j + .5f) / h * 2) * Ty;
		const Fvector d{e.forward.x + e.right.x * x + e.up.x * y, e.forward.y + e.right.y * x + e.up.y * y, e.forward.z + e.right.z * x + e.up.z * y};
		float t = 200, c = .55f; Fvector n;
		if (Hit(e.p, d, t, &n))
		{
			const Fvector p{e.p.x + d.x * t + n.x * .01f, e.p.y + d.y * t + n.y * .01f, e.p.z + d.z * t + n.z * .01f}; float far_ = 300;
			c = .6f * ambient * (.8f + .2f * n.y); const float nl = Dot(n, L.sunDir); if (L.sun && nl > 0 && !Hit(p, L.sunDir, far_, nullptr)) c += .6f * nl * L.sunColor.x;
		}
		float f[4] = {0, 0, 0, 1}; g.Sum({e.p.x + d.x * t, e.p.y + d.y * t, e.p.z + d.z * t}, f); c = c * f[3] + f[0];
		c = powf(_min(c, 1.f), 1 / 2.2f); for (int k = 0; k < 3; ++k) px[(size_t(h - 1 - j) * w + i) * 3 + k] = u8(c * 255);
	}
	BITMAPFILEHEADER fh{0x4D42, DWORD(54 + px.size()), 0, 0, 54}; BITMAPINFOHEADER ih{40, w, h, 1, 24}; FILE* out = fopen(name, "wb"); fwrite(&fh, 14, 1, out); fwrite(&ih, 40, 1, out); fwrite(px.data(), 1, px.size(), out); fclose(out);
}
} // namespace fogtest

// Under a few trees with open country around: a leaf in front is no wall. What is far away and seen through the crown has as much
// open air before it as what is seen beside it, and the weather's fog must not jump from one column of the grid to the next.
static void Forest();
static int FogTrees()
{
	using namespace fogtest;
	int bad = 0; const auto check = [&](const char* n, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", n); bad += !ok; };
	const ProbeTracer::Scene keep = S; Forest(); S.instances.resize(1);
	for (int i = 0; i < 9; ++i) for (u32 k = 0; k < 2; ++k) S.instances.push_back({1 + k, {{1, 0, 0, float(i % 3 - 1) * 3.5f}, {0, 1, 0, -1.5f}, {0, 0, 1, float(i / 3 - 1) * 3.5f}}, k ? ProbeTracer::kLeafRays : ProbeTracer::kLightRays});
	ProbeTracer t; if (!t.Create() || !t.BuildScene(S)) { puts("FAIL create"); return 1; }
	ProbeTracer::Light L{}; L.sunDir = {.3f, .5f, -.81f}; L.sunColor = {1, 1, 1}; L.skyColor = {1, 1, 1}; L.sun = true;
	ProbeTracer::Fog F{}; F.tangent[0] = Tx; F.tangent[1] = Ty; F.density = 1; L.fog = &F; ProbeTracer::Result r{};
	const Eye e = Look({.5f, 1.7f, .5f}, .4f, .25f); F.right = e.right; F.up = e.up; F.forward = e.forward; ID3D11Texture2D* copy = nullptr;
	const auto step = [&](int n) { for (int i = 0; i < n; ++i) { if (!t.Frame(e.p, L)) { puts("FAIL frame"); ++bad; return; } HW.pContext->Flush(); Sleep(scale > 1 ? 150 : 5); } t.Current(r); };
	const int w = 640, h = 360; std::vector<float> share(w * h), before; float jump = 0, most = 0, change = 0; double mean = 0; int n = 0, far_ = 0;
	step(500);
	for (int shot = 0; shot < 8; ++shot)
	{
		step(3); if (!r.fogRoom) { puts("FAIL no grid"); return 1; }
		D3D11_TEXTURE2D_DESC d; r.fogRoom->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (!copy) HW.pDevice->CreateTexture2D(&d, nullptr, &copy); HW.pContext->CopyResource(copy, r.fogRoom);
		Grid g; g.v.resize(size_t(W) * H_ * N * 4); D3D11_MAPPED_SUBRESOURCE m; HW.pContext->Map(copy, 0, D3D11_MAP_READ, 0, &m);
		for (int k = 0; k < N; ++k) for (int y = 0; y < H_; ++y) for (int x = 0; x < W; ++x) for (int c = 0; c < 4; ++c) g.v[((size_t(k) * H_ + y) * W + x) * 4 + c] = H(((const u16*)((const char*)m.pData + (k / 8 * H_ + y) * m.RowPitch))[(k % 8 * W + x) * 4 + c]);
		HW.pContext->Unmap(copy, 0); g.right = {r.fogRight.x, r.fogRight.y, r.fogRight.z}; g.up = {r.fogUp.x, r.fogUp.y, r.fogUp.z}; g.forward = {r.fogForward.x, r.fogForward.y, r.fogForward.z}; g.eye = e.p;
		for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i)
		{
			const float X = ((i + .5f) / w * 2 - 1) * Tx, Y = (1 - (j + .5f) / h * 2) * Ty; float o[4] = {0, 0, 0, -1}; const Fvector d_{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y};
			if (d_.y > .03f) g.Room({e.p.x + d_.x * 70, e.p.y + d_.y * 70, e.p.z + d_.z * 70}, o);
			const float s = share[size_t(j) * w + i] = o[3]; if (s < 0) continue;
			if (i && share[size_t(j) * w + i - 1] >= 0) jump = _max(jump, fabsf(s - share[size_t(j) * w + i - 1])), far_ += fabsf(s - share[size_t(j) * w + i - 1]) > .1f;
			if (!before.empty() && before[size_t(j) * w + i] >= 0) change = _max(change, fabsf(s - before[size_t(j) * w + i]));
			most = _max(most, s); mean += s; ++n;
		}
		before = share;
	}
	printf("  under trees, 70 m away: closed share %.3f on average, %.3f at most; jumps by up to %.3f from one pixel to the next (%d of them over 0.1), changes by up to %.3f while standing still\n", mean / n, most, jump, far_, change);
	check("what is seen past leaves has open air before it", most < .4f); check("no blocks in the fog behind a crown", jump < .06f); check("and it stays still", change < .06f);
	step(600); if (copy) copy->Release(); S = keep;
	return bad;
}

static int FogTest()
{
	using namespace fogtest;
	int bad = FogTrees(); if (getenv("FOG_TREES")) return bad;
	const auto check = [&](const char* n, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", n); bad += !ok; };
	ProbeTracer t; if (!t.Create() || !t.BuildScene(S)) { puts("FAIL create"); return 1; }
	ProbeTracer::Light L{}; const float q = sqrtf(.5f); L.sunDir = {0, q, q}; L.sunColor = {3, 3, 3}; L.skyColor = {1, 1, 1}; L.sun = true;
	ProbeTracer::Fog F{}; F.tangent[0] = Tx; F.tangent[1] = Ty; F.density = 1; L.fog = &F;
	Eye e = Look({-2.6f, 1.5f, 1.2f}, 1.35f, -.05f); ID3D11Texture2D* copy = nullptr; ProbeTracer::Result r{};
	const auto step = [&](int n) { for (int i = 0; i < n; ++i) { F.right = e.right; F.up = e.up; F.forward = e.forward; if (!t.Frame(e.p, L)) { puts("FAIL frame"); ++bad; return; } HW.pContext->Flush(); Sleep(scale > 1 ? 150 : 5); } t.Current(r); };
	Fvector eyes[8]{}; // the grid belongs to the eye of the trace it came from; one trace a frame, seen with the next one
	const auto grab = [&](Grid& g, Fvector eye, bool room = false) {
		if (!r.fog) { puts("FAIL no grid"); ++bad; return; }
		D3D11_TEXTURE2D_DESC d; r.fog->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (!copy) HW.pDevice->CreateTexture2D(&d, nullptr, &copy); HW.pContext->CopyResource(copy, room ? r.fogRoom : r.fog);
		g.v.resize(size_t(W) * H_ * N * 4); D3D11_MAPPED_SUBRESOURCE m; HW.pContext->Map(copy, 0, D3D11_MAP_READ, 0, &m);
		for (int k = 0; k < N; ++k) for (int y = 0; y < H_; ++y) for (int x = 0; x < W; ++x) for (int c = 0; c < 4; ++c) g.v[((size_t(k) * H_ + y) * W + x) * 4 + c] = H(((const u16*)((const char*)m.pData + (k / 8 * H_ + y) * m.RowPitch))[(k % 8 * W + x) * 4 + c]);
		HW.pContext->Unmap(copy, 0); g.right = {r.fogRight.x, r.fogRight.y, r.fogRight.z}; g.up = {r.fogUp.x, r.fogUp.y, r.fogUp.z}; g.forward = {r.fogForward.x, r.fogForward.y, r.fogForward.z}; g.eye = eye; };
	(void)eyes;
	{ // under a roof in the open: the sky beside the post must look like the sky further away from it
		const Eye was = e; Grid g; e = Look({-63, 1.5f, 55.7f}, 3.14159f, .1f); step(300); grab(g, e.p); float worst_ = 0, sum_ = 0; int n_ = 0;
		for (int i = 0; i < 640; ++i) { const float X = ((i + .5f) / 640 * 2 - 1) * Tx, Y = .02f; const Fvector d{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}; float z = 300, o[4]; if (Hit(e.p, d, z, nullptr)) continue; g.Sum({e.p.x + d.x * 78, e.p.y + d.y * 78, e.p.z + d.z * 78}, o); worst_ = _max(worst_, o[0]); sum_ += o[0]; ++n_; }
		printf("  sky behind a post under a roof +%.4f on average, +%.4f at the brightest\n", sum_ / n_, worst_); check("no bright edge around things in front of the sky", sum_ > 0 && worst_ < sum_ / n_ * 1.3f); Picture("fog_post.bmp", g, e, L, .05f); if (getenv("FOG_POST")) return bad; e = was; }
	Grid a, b; step(400); grab(a, e.p); int nan = 0; for (float v : a.v) nan += !(v >= 0 && v < 1e4f); check("the grid has no broken values", !nan);
	const Fvector in{0, .9f, 2.4f}, beside{-1.7f, .9f, 2.4f}, above{0, 2.4f, 2.4f}, behind{1.7f, .9f, 2.6f}; const float beam = a.Light(in), dark = a.Light(beside), top = a.Light(above), other = a.Light(behind);
	printf("  light in the beam %.4f, before it %.4f, above it %.4f, past it %.4f\n", beam, dark, top, other);
	check("the sun lights the air in the doorway", beam > .3f); check("not the air beside it", dark >= 0 && dark < beam * .2f && other < beam * .2f); check("nor above it", top >= 0 && top < beam * .2f);
	Picture("fog_room.bmp", a, e, L, .05f);
	// grain: the same view a while later
	double grain = 0, sum = 0; const auto compare = [&](const Grid& x, const Grid& y, float depth) { double d = 0, s = 0; for (int j = 3; j < H_ - 3; ++j) for (int i = 3; i < W - 3; ++i) { const float X = ((i + .5f) / W * 2 - 1) * Tx, Y = (1 - (j + .5f) / H_ * 2) * Ty; float o[4], p[4], z = depth; Hit(e.p, {e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}, z, nullptr); const Fvector at{e.p.x + (e.forward.x + e.right.x * X + e.up.x * Y) * z, e.p.y + (e.forward.y + e.right.y * X + e.up.y * Y) * z, e.p.z + (e.forward.z + e.right.z * X + e.up.z * Y) * z}; if (!x.Sum(at, o) || !y.Sum(at, p)) continue; d += fabsf(o[0] - p[0]); s += (o[0] + p[0]) * .5f; } grain = 100 * d / _max(s, 1e-9); sum = s; };
	step(50); grab(b, e.p); compare(a, b, 5); printf("  a still picture changes by %.2f %%\n", grain); check("a still picture stays still", grain < 3);
	// walk and turn at a normal pace, 60 frames, then look at once
	const Eye was = e; const auto walk = [&](int n, float side, float turn, bool shot) { float yaw = .75f; for (int i = 0; i < n; ++i) { const Fvector last = e.p; yaw += turn; e = Look({e.p.x, e.p.y, e.p.z + side}, yaw, -.05f); step(1); eyes[0] = last; } if (shot) step(0); };
	Grid c; e = Look({was.p.x, was.p.y, was.p.z - .9f}, 1.35f - .6f, -.05f); step(200); walk(60, .015f, .01f, false); // ends where it was before
	e = Look(e.p, 1.35f, -.05f); step(2); grab(c, e.p); compare(a, c, 5); printf("  after a walk and a turn it differs by %.2f %% from the picture standing there; the beam is %.4f\n", grain, c.Light(in)); check("walking and turning keep it in place", grain < 8 && fabsf(c.Light(in) - beam) < beam * .15f && c.Light(beside) < beam * .2f);
	Picture("fog_walked.bmp", c, e, L, .05f);
	{ const Eye still = e; e = Look(e.p, 1.35f - .9f, -.05f); step(120); e = still; step(2); grab(c, e.p); compare(a, c, 5); printf("  right after a sudden turn it differs by %.2f %%\n", grain); check("a sudden turn is fine at once", grain < 12); Picture("fog_turned.bmp", c, e, L, .05f); }
	L.sun = false; step(60); grab(b, e.p); printf("  beam %.4f 60 frames after the sun went\n", b.Light(in)); check("the beam goes with the sun", b.Light(in) < beam * .15f); L.sun = true;
	// a sealed room in full sun: nothing may come in, up to the walls
	e = Look({50.5f, 1.5f, 40.5f}, .8f, 0); step(500); grab(b, e.p); float worst = 0; Fvector where{}; for (int j = 0; j < H_; ++j) for (int i = 0; i < W; ++i) { const float X = ((i + .5f) / W * 2 - 1) * Tx, Y = (1 - (j + .5f) / H_ * 2) * Ty; const Fvector d{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}; float far_ = 60, o[4]; if (!Hit(e.p, d, far_, nullptr)) continue; b.Sum({e.p.x + d.x * far_, e.p.y + d.y * far_, e.p.z + d.z * far_}, o); if (o[0] > worst) { worst = o[0]; where = {e.p.x + d.x * far_, e.p.y + d.y * far_, e.p.z + d.z * far_}; } }
	printf("  brightest haze in a sealed room %.5f, in front of %.2f %.2f %.2f\n", worst, where.x, where.y, where.z); check("no light through walls", worst < .004f);
	{ const Fvector sun = L.sunColor; L.sunColor = {0, 0, 0}; step(3); grab(c, e.p); float o[4]; c.Sum(where, o); printf("  of it %.5f without the sun\n", o[0]); L.sunColor = sun; }
	// step 2: a lamp in the first of the two rooms, seen there and from the next room; then the flashlight
	{
		const float density = F.density; F.density = .1f; L.sun = false;
		ProbeTracer::Lamp lamp[32]; for (auto& l : lamp) l = {{300, 50, 300}, .01f, {1, 1, 1}, 1, {0, -1, 0}, -2}; lamp[0] = {{52, 2.2f, 42}, 1 / 64.f, {1.5f, 1.2f, .6f}, 1.22f, {0, -1, 0}, -2}; L.lamps = lamp; L.lampCount = 1;
		const auto pixel = [&](const Grid& g, float X, float Y, float o[4]) { const Fvector d{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}; float z = 70; Hit(e.p, d, z, nullptr); g.Sum({e.p.x + d.x * z, e.p.y + d.y * z, e.p.z + d.z * z}, o); };
		const auto brightest = [&](const Grid& g) { float m = 0, o[4]; for (int j = 0; j < H_; ++j) for (int i = 0; i < W; ++i) { pixel(g, ((i + .5f) / W * 2 - 1) * Tx, (1 - (j + .5f) / H_ * 2) * Ty, o); m = _max(m, o[0]); } return m; };
		e = Look({50.5f, 1.6f, 42}, 1.5708f, 0); F.lamps = 0; step(400); grab(a, e.p); const float none = brightest(a);
		F.lamps = 1; step(150); grab(b, e.p); float at[4], side[4]; pixel(b, 0, .4f, at); pixel(b, .75f, -.4f, side); printf("  a lamp's halo %.4f, at the edge of the picture %.4f; without beams %.4f\n", at[0], side[0], none);
		check("a lamp has a halo", at[0] > none + .01f && at[0] > side[0] * 1.5f); check("in its own colour", at[2] < at[0] * .6f); Picture("fog_lamp.bmp", b, e, L, .05f);
		step(50); grab(c, e.p); compare(b, c, 5); printf("  it changes by %.2f %% while standing still\n", grain); check("the halo stays still", grain < 3);
		{ // cone lamp
			lamp[0].direction = {0, -1, 0}; lamp[0].cosHalfCone = cosf(.5f); step(150); grab(b, e.p); const float in_ = b.Light({52, 1, 42}), out_ = b.Light({52, 1, 42.95f}); printf("  under a spot lamp %.3f, beside its beam %.3f\n", in_, out_); check("a spot lamp has a beam", out_ >= 0 && in_ > out_ * 2 + .01f); Picture("fog_spot.bmp", b, e, L, .05f); lamp[0].cosHalfCone = -2; }
		// the room at the origin has a lamp just outside its wall
		lamp[0] = {{-4, 1.5f, 0}, 1 / 64.f, {3, 3, 3}, 3, {0, -1, 0}, -2}; e = Look({2.5f, 1.5f, 1}, -1.9f, 0); L.skyColor = {0, 0, 0}; step(400); grab(b, e.p); F.lamps = 0; step(150); grab(c, e.p); float through = 0, tx_ = 0, ty_ = 0; for (int j = 0; j < H_; ++j) for (int i = 0; i < W; ++i) { const float X = ((i + .5f) / W * 2 - 1) * Tx, Y = (1 - (j + .5f) / H_ * 2) * Ty; float o[4], q_[4]; pixel(b, X, Y, o); pixel(c, X, Y, q_); if (o[0] - q_[0] > through) { through = o[0] - q_[0]; tx_ = X; ty_ = Y; } } F.lamps = 1; printf("  a strong lamp behind the wall: haze %.5f, of it from its beam at most %.5f, at %.2f %.2f of the view: %.2f %.2f %.2f\n", brightest(b), through, tx_, ty_, e.forward.x + e.right.x * tx_, ty_, e.forward.z + e.right.z * tx_); check("no halo through a wall", through < .0005f); L.skyColor = {1, 1, 1};
		// thirty-two lamps in both rooms: grain and cost
		for (int i = 0; i < 32; ++i) lamp[i] = {{(i & 1 ? 55.f : 50.6f) + (i % 4) * .8f, 2.6f, 40.5f + (i % 5) * .7f}, 1 / 64.f, {.3f, .25f, .2f}, .26f, {0, -1, 0}, -2}; L.lampCount = 32; e = Look({50.5f, 1.5f, 40.5f}, .8f, 0); step(400); grab(b, e.p); step(50); grab(c, e.p); compare(b, c, 5); printf("  thirty-two lamps change by %.2f %%\n", grain); check("many lamps stay still", grain < 3); if (scale == 1) { puts("  cost: thirty-two lamps"); step(700); }
		// the flashlight
		L.lampCount = 0; ProbeTracer::Torch T{}; T.tangent = .5f; T.color = {4, 4, 3}; T.invRangeSq = 1 / 900.f; std::vector<float> disc(64 * 64); for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) { const float u = (x - 31.5f) / 32, v = (y - 31.5f) / 32; disc[y * 64 + x] = u * u + v * v < .8f; } ProbeTracer::AimTorch(disc.data(), 64, T);
		e = Look({50.5f, 1.6f, 42}, 1.5708f, 0); T.position = {50.5f, 1.4f, 42.2f}; T.direction = e.forward; T.right = e.right; T.up = e.up; step(200); grab(a, e.p); F.torch = &T; F.torchStrength = 1; step(3); grab(b, e.p); float o0[4], o1[4], o2[4], o3[4]; pixel(a, 0, 0, o0); pixel(b, 0, 0, o1); pixel(b, .75f, 0, o2); pixel(a, .75f, 0, o3); printf("  flashlight: middle +%.4f, edge +%.4f\n", o1[0] - o0[0], o2[0] - o3[0]); check("the flashlight has a beam", o1[0] - o0[0] > .003f && o2[0] - o3[0] < (o1[0] - o0[0]) * .4f); Picture("fog_torch.bmp", b, e, L, .05f);
		F.torch = nullptr; step(3); grab(c, e.p); pixel(c, 0, 0, o2); check("which goes at once", fabsf(o2[0] - o0[0]) < .0005f);
		F.lamps = 0; F.density = density; L.sun = true; L.lamps = nullptr;
	}
	{ // the weather's fog: how much of the way to what is seen has no sky above. Errors count as they show in the thickest fog of the game, 1 % for each metre
		const auto shares = [&](const Grid& g, int w, float y0, float y1, float& low, float& high, float& mean, Fvector* where_ = nullptr) { low = 9; high = -9; mean = 0; int n = 0; for (int j = 0; j < 60; ++j) for (int i = 0; i < w; ++i) { const float X = ((i + .5f) / w * 2 - 1) * Tx, Y = y0 + (y1 - y0) * (j + .5f) / 60; const Fvector d{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}; float z = 78, o[4]; Hit(e.p, d, z, nullptr); if (!g.Room({e.p.x + d.x * z, e.p.y + d.y * z, e.p.z + d.z * z}, o)) continue; if (o[3] < low) { low = o[3]; if (where_) *where_ = {X, Y, z}; } high = _max(high, o[3]); mean += o[3]; ++n; } mean /= n; };
		float low, high, mean, o[4], p[4]; Fvector at{};
		const auto shown = [&](const Grid& g, float& open_, float& light_) { open_ = light_ = 0; for (int j = 0; j < H_; ++j) for (int i = 0; i < W; ++i) { const float X = ((i + .5f) / W * 2 - 1) * Tx, Y = (1 - (j + .5f) / H_ * 2) * Ty; const Fvector d{e.forward.x + e.right.x * X + e.up.x * Y, e.forward.y + e.right.y * X + e.up.y * Y, e.forward.z + e.right.z * X + e.up.z * Y}; float z = 78, q_[4]; Hit(e.p, d, z, nullptr); if (!g.Room({e.p.x + d.x * z, e.p.y + d.y * z, e.p.z + d.z * z}, q_)) continue; open_ = _max(open_, (1 - q_[3]) * z * .01f); light_ = _max(light_, q_[0] * z * .01f); } };
		e = Look({50.5f, 1.5f, 40.5f}, .8f, 0); step(500); grab(b, e.p, true); shares(b, 160, -Ty, Ty, low, high, mean, &at); b.Room({e.p.x + e.forward.x * 3, 1.5f, e.p.z + e.forward.z * 3}, o);
		printf("  weather fog in a sealed room: closed share %.3f to %.3f (least at %.2f %.2f, %.2f m), its light %.4f\n", low, high, at.x, at.y, at.z, o[0]); float leak, glow; shown(b, leak, glow); printf("  thickest fog: %.4f of the daylight fog is left at the worst place, the dark room lights it by %.4f of the sky\n", leak, glow); check("all of it takes the light of the room", leak < .005f && high <= 1.001f); check("and a dark room gives none", glow < .005f);
		step(50); grab(c, e.p, true); float move = 0; for (size_t i = 3; i < b.v.size(); i += 4) if (b.v[i] >= 0 && c.v[i] >= 0) move = _max(move, fabsf(b.v[i] - c.v[i]) * .01f * Near * powf(Far / Near, float(i / 4 / (W * H_) + 1) / N)); printf("  it changes by at most %.4f while standing still\n", move); check("the lit fog stays still", move < .005f);
		e = Look({-30, 1.7f, 0}, 3.14f, .02f); step(400); grab(b, e.p, true); shares(b, 160, -Ty, Ty, low, high, mean); printf("  outside: closed share %.3f at most, %.4f on average\n", high, mean); check("the fog outside stays as it is", mean < .02f);
		e = Look({0, 1.5f, -1.5f}, 0, 0); step(400); grab(b, e.p, true); b.Room({0, 1.5f, 1.5f}, o); b.Room({0, 1.5f, 70}, p); printf("  from the room through its door: %.3f inside, %.3f far outside\n", o[3], p[3]); check("through a door the open air counts as open", o[3] > .6f && p[3] < .2f);
		{ // both sides of the post under the roof: things at the same distance, the way to them passes the post or not
			e = Look({-63, 1.5f, 55.7f}, 3.14159f, .1f); step(300); grab(b, e.p, true); float jump = 0, last = -1; for (int i = 0; i < 640; ++i) { const float X = ((i + .5f) / 640 * 2 - 1) * Tx; const Fvector d{e.forward.x + e.right.x * X + e.up.x * .02f, e.forward.y + e.right.y * X + e.up.y * .02f, e.forward.z + e.right.z * X + e.up.z * .02f}; float z = 300; if (Hit(e.p, d, z, nullptr)) continue; b.Room({e.p.x + d.x * 40, e.p.y + d.y * 40, e.p.z + d.z * 40}, o); if (last >= 0) jump = _max(jump, fabsf(o[3] - last)); last = o[3]; }
			printf("  beside a post under a roof the share jumps by at most %.3f\n", jump); check("no edge in the fog around things in front", jump < .06f); }
	}
	{ // the light for smoke: a place in the air of each kind
		F.particles = true; L.lamps = nullptr; L.lampCount = 0; F.lamps = 0; Smoke m, n;
		ID3D11Texture2D* read = nullptr;
		const auto smoke = [&](Smoke& g) {
			if (!r.smoke) { puts("FAIL no light for smoke"); ++bad; return; }
			D3D11_TEXTURE2D_DESC d; r.smoke->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (!read) HW.pDevice->CreateTexture2D(&d, nullptr, &read); HW.pContext->CopyResource(read, r.smoke);
			g.v.resize(size_t(W) * H_ * N * 3); D3D11_MAPPED_SUBRESOURCE q_; HW.pContext->Map(read, 0, D3D11_MAP_READ, 0, &q_);
			for (int k = 0; k < N; ++k) for (int y = 0; y < H_; ++y) for (int x = 0; x < W; ++x) { const u32 b = ((const u32*)((const char*)q_.pData + (k / 8 * H_ + y) * q_.RowPitch))[k % 8 * W + x]; float* o = &g.v[((size_t(k) * H_ + y) * W + x) * 3]; o[0] = Small(b & 2047, 6); o[1] = Small(b >> 11 & 2047, 6); o[2] = Small(b >> 22, 5); }
			HW.pContext->Unmap(read, 0); g.right = {r.fogRight.x, r.fogRight.y, r.fogRight.z}; g.up = {r.fogUp.x, r.fogUp.y, r.fogUp.z}; g.forward = {r.fogForward.x, r.fogForward.y, r.fogForward.z}; g.eye = r.fogEye; };
		const auto flicker = [&](Fvector p) { float low = 1e9f, high = 0; for (int i = 0; i < 40; ++i) { step(1); smoke(n); const float l = n.At(p).x; low = _min(low, l); high = _max(high, l); } return (high - low) / _max(high, 1e-4f) * 100; };
		e = Look({-30, 1.7f, 0}, 3.14f, .02f); step(300); smoke(m); const Fvector out{-30, 1.7f, -12}; const float day = m.At(out).x; check("the grid knows the eye it was made from", fabsf(m.eye.x + 30) < .01f && fabsf(m.eye.y - 1.7f) < .01f);
		const float daily = flicker(out); e = Look({50.5f, 1.5f, 40.5f}, .8f, 0); step(500); smoke(m); float dark = 0; for (int i = 0; i < 40; ++i) dark = _max(dark, m.At({51.f + i % 5 * .3f, .6f + i / 5 * .25f, 41.2f + i % 5 * .3f}).x);
		printf("  smoke outside gets %.3f (changes by %.1f %%), in a sealed room at most %.5f\n", day, daily, dark); check("smoke in daylight is lit", day > 1.f && daily < 6); check("in a sealed room it is dark", dark < day * .01f);
		e = Look({-2.6f, 1.5f, 1.2f}, 1.35f, -.05f); step(400); smoke(m); const float in_ = m.At(in).x, by = m.At(beside).x, edge = flicker(in); printf("  in the sun of the doorway %.3f (changes by %.1f %%), beside it %.3f\n", in_, edge, by); check("the sun of a doorway lights it, the shade beside does not", in_ > by * 3); check("without flicker", edge < 12);
		ProbeTracer::Lamp lamp[1] = {{{52, 2.2f, 42}, 1 / 64.f, {1.5f, 1.2f, .6f}, 1.22f, {0, -1, 0}, -2}}; L.lamps = lamp; L.lampCount = 1; L.sun = false; e = Look({50.5f, 1.6f, 42}, 1.5708f, 0); step(400); smoke(m); const Fvector near_ = m.At({52, 1.5f, 42}), away = m.At({52, 1.2f, 43.8f}); const float still = flicker({52, 1.5f, 42}); float o[4]; grab(b, e.p); b.Sum({52, 1.5f, 42}, o);
		printf("  under a lamp %.3f %.3f %.3f (changes by %.1f %%), two metres off %.3f; its beam is off: haze %.4f\n", near_.x, near_.y, near_.z, still, away.x, o[0]); check("a lamp lights it in its colour, with beams off", near_.x > .5f && near_.z < near_.x * .6f && away.x < near_.x * .6f && away.x > 0 && still < 6);
		lamp[0].position = {-4, 1.5f, 0}; lamp[0].color = {3, 3, 3}; lamp[0].brightness = 3; L.skyColor = {0, 0, 0}; e = Look({2.5f, 1.5f, 1}, -1.9f, 0); step(400); smoke(m); float through = 0; for (int i = 0; i < 25; ++i) through = _max(through, m.At({-2.5f + i % 5 * .5f, 1.f + i / 5 * .3f, 0}).x); printf("  a strong lamp behind the wall gives it at most %.4f\n", through); check("not through a wall", through < .05f); L.skyColor = {1, 1, 1};
		F.particles = false; step(8); check("off again: no light for smoke, the beams stay", !r.smoke && r.fog); L.lamps = nullptr; L.lampCount = 0; L.sun = true; if (read) read->Release();
	}
	if (getenv("FOG_SHORT")) return bad;
	// outside: how grey does it get
	const auto open = [&](const char* n, float yaw) { e = Look({-30, 1.7f, 0}, yaw, .02f); step(300); grab(b, e.p); float o[4], p[4]; b.Sum({e.p.x + e.forward.x * 20, e.p.y + e.forward.y * 20, e.p.z + e.forward.z * 20}, o); b.Sum({e.p.x + e.forward.x * 78, e.p.y + e.forward.y * 78, e.p.z + e.forward.z * 78}, p); printf("  outside, %s: 20 m away +%.3f, %.0f %% comes through; 78 m +%.3f, %.0f %%\n", n, o[0], o[3] * 100, p[0], p[3] * 100); return p[3]; };
	check("the air outside stays clear", open("sun behind", 3.14f) > .8f); open("towards the sun", 0);
	// under the half solid leaves
	L.sunDir = {.3f, .8f, .52f}; e = Look({30, 1.2f, -33}, .3f, .15f); step(400); grab(b, e.p); Picture("fog_leaves.bmp", b, e, L, .1f);
	if (scale == 1) { puts("  cost: outside, then in the room"); e = Look({-30, 1.7f, 0}, 0, 0); step(700); e = was; step(700); puts("  the same with the light for smoke"); F.particles = true; e = Look({-30, 1.7f, 0}, 0, 0); step(700); e = was; step(700); F.particles = false; }
	L.fog = nullptr; step(1); check("off at once", !r.fog); step(5); L.fog = &F; step(8); grab(b, e.p); check("and on again", r.fog != nullptr); if (copy) copy->Release();
	return bad;
}
