// A CPU that is three frames ahead of a busy graphics card, as in the game without frame generation: nearly every frame
// has to bring a new mirror picture, the one of the frame before. It used to draw over pictures that finished just before it looked for a free one.
static int Ahead()
{
	static const char src[] = "RWTexture2D<float4> O:register(u0);[numthreads(8,8,1)]void main(uint3 i:SV_DispatchThreadID){float4 c=i.xyxy;[loop]for(uint k=0;k<400;++k)c=sin(c*1.01+k);O[i.xy]=c;}";
	ID3DBlob* b = nullptr;
	if (FAILED(D3DCompile(src, sizeof(src) - 1, "", nullptr, nullptr, "main", "cs_5_0", 0, 0, &b, nullptr))) { puts("FAIL load shader"); return 1; }
	ID3D11ComputeShader* cs = nullptr;
	HW.pDevice->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
	D3D11_TEXTURE2D_DESC d{1920, 1080, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
	ID3D11Texture2D* o = nullptr;
	ID3D11UnorderedAccessView* uav = nullptr;
	HW.pDevice->CreateTexture2D(&d, nullptr, &o);
	HW.pDevice->CreateUnorderedAccessView(o, nullptr, &uav);
	ID3D11Query* q[3]{};
	D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
	for (auto& x : q) HW.pDevice->CreateQuery(&qd, &x);
	const auto load = [&](int n) {
		HW.pContext->CSSetShader(cs, nullptr, 0);
		HW.pContext->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
		for (int i = 0; i < n; ++i) HW.pContext->Dispatch(240, 135, 1);
	};
	const auto wait = [&](ID3D11Query* x) { while (HW.pContext->GetData(x, nullptr, 0, 0) != S_OK) YieldProcessor(); };
	const auto now = [] { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return double(t.QuadPart) * 1000 / f.QuadPart; };
	load(50); HW.pContext->End(q[0]); wait(q[0]);
	const double start = now();
	load(200); HW.pContext->End(q[0]); wait(q[0]);
	const double each = (now() - start) / 200;
	int bad = 0;
	Bodies.clear();
	for (const double frame : {6.0, 9.0, 14.0}) // of the graphics card, in ms
		for (const double late : {0.3, 0.7}) // how far into the frame the ground is drawn
		{
			ProbeTracer t;
			if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
			ProbeTracer::Light L{{0, .8f, -.6f}, {3, 3, 3}, {1, 1, 1}, true};
			const int all = _max(int(frame / each), 2), before = _max(int(all * late), 1);
			int fresh = 0, gap = 0, worst = 0;
			float last = -1, age = 0;
			const int warm = 120, frames = 720;
			for (int i = 0; i < frames; ++i)
			{
				if (!t.Frame({-20, 1.7f, 8}, L)) { puts("FAIL frame"); return 1; }
				ProbeTracer::Reflection R{};
				if (t.CurrentReflection(R) && i >= warm)
				{
					const float from = R.view.invView[3][0];
					age += i - (from + 20) * 1000;
					if (from != last) { ++fresh; gap = 0; }
					else worst = _max(worst, ++gap);
					last = from;
				}
				load(before);
				bool st;
				if (!Puddle(t, 320, 180, {-20 + i * .001f, 1.7f, 8}, .35f, 0, st)) { puts("FAIL reflect"); return 1; }
				load(all - before);
				HW.pContext->End(q[i % 3]);
				HW.pContext->Flush();
				if (i >= 2) wait(q[(i + 1) % 3]);
			}
			const bool ok = fresh > (frames - warm) * 9 / 10 && worst <= 3 && age < (frames - warm) * 1.3f;
			printf("%s  %.0f ms frames, drawn at %.0f %%: a new picture in %.0f %% of them, at most %d without, %.1f frames old\n", ok ? "ok  " : "FAIL",
			       frame, late * 100, fresh * 100.0 / (frames - warm), worst, age / (frames - warm));
			bad += !ok;
			HW.pContext->ClearState();
		}
	return bad;
}
