// When the graphics card is out of memory or too slow: no attempt every frame, and nothing is freed under it.
static bool (*Refuse)(const D3D12_RESOURCE_DESC&) = nullptr; // which textures there is no memory for
static u32 Refused = 0;
static ID3D12CommandQueue* TracerQueue = nullptr;
static HRESULT (STDMETHODCALLTYPE* RealResource)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
static HRESULT (STDMETHODCALLTYPE* RealQueue)(ID3D12Device*, const D3D12_COMMAND_QUEUE_DESC*, REFIID, void**);
static HRESULT STDMETHODCALLTYPE TestResource(ID3D12Device* d, const D3D12_HEAP_PROPERTIES* h, D3D12_HEAP_FLAGS f, const D3D12_RESOURCE_DESC* r, D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID id, void** out)
{
	if (Refuse && Refuse(*r)) { ++Refused; return E_OUTOFMEMORY; }
	return RealResource(d, h, f, r, s, c, id, out);
}
static HRESULT STDMETHODCALLTYPE TestQueue(ID3D12Device* d, const D3D12_COMMAND_QUEUE_DESC* q, REFIID id, void** out)
{
	const HRESULT hr = RealQueue(d, q, id, out);
	if (SUCCEEDED(hr)) TracerQueue = static_cast<ID3D12CommandQueue*>(*out);
	return hr;
}
static int FullTest()
{
	int bad = 0;
	const auto check = [&](const char* n, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", n); bad += !ok; };
	ID3D12Device5* device = nullptr;
	if (FAILED(HW.b.d->QueryInterface(IID_PPV_ARGS(&device)))) return 1;
	void** table = *reinterpret_cast<void***>(device);
	const auto hook = [&](int i, void* with, auto& real) {
		DWORD old;
		VirtualProtect(&table[i], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
		real = reinterpret_cast<std::remove_reference_t<decltype(real)>>(table[i]);
		table[i] = with;
		VirtualProtect(&table[i], sizeof(void*), old, &old);
	};
	hook(27, reinterpret_cast<void*>(&TestResource), RealResource);
	hook(8, reinterpret_cast<void*>(&TestQueue), RealQueue);
	{
		ProbeTracer t;
		if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
		check("the test sees the tracer's queue", TracerQueue != nullptr);
		ProbeTracer::Light L{{0, .8f, -.6f}, {3, 3, 3}, {1, 1, 1}, true};
		ID3D11Texture2D *ground = nullptr, *small_ = nullptr;
		bool lit = false;
		const auto frames = [&](int n, ID3D11Texture2D*& g, u32 w, u32 h) {
			int good = 0;
			Refused = 0;
			for (int i = 0; i < n; ++i)
			{
				if (!t.Frame({0, 1.7f, -20}, L)) { puts("FAIL frame"); ++bad; }
				SunGround(t, g, w, h, {0, 1.7f, -20}, .3f, {.5f, .7f, -.5f}, .0047f, lit);
				good += lit;
				if (lit) t.SunWait();
				HW.pContext->Flush();
				Sleep(scale > 1 ? 60 : 8);
			}
			return good;
		};
		Refuse = [](const D3D12_RESOURCE_DESC& r) { return r.Width == 640 && r.Format == DXGI_FORMAT_R16G16B16A16_FLOAT; };
		int good = frames(30, ground, 640, 360);
		printf("  no memory for the view: %u attempts in 30 frames\n", Refused);
		check("one attempt, not one a frame", !good && Refused == 1);
		t.ReleaseSun(); // as when the setting is turned off
		good = frames(10, ground, 640, 360);
		check("one more when a setting changes", !good && Refused == 1);
		good = frames(30, small_, 320, 180);
		check("another size works", good > 5 && !Refused);
		Refuse = nullptr;
		good = frames(30, ground, 640, 360);
		check("and the first one once there is memory", good > 5);
		t.ReleaseSun();
		Refuse = [](const D3D12_RESOURCE_DESC& r) { return r.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && r.Width == 640 && r.Format != DXGI_FORMAT_R16G16B16A16_FLOAT; };
		good = frames(30, ground, 640, 360);
		printf("  no memory for the shadows: %u attempts in 30 frames\n", Refused);
		check("the shadows try once as well", !good && Refused == 1);
		Refuse = nullptr;
		good = frames(10, ground, 640, 360);
		check("and stay off", !good);
		t.ReleaseSun();
		good = frames(30, ground, 640, 360);
		check("until the setting changes", good > 5);
		ground->Release();
		small_->Release();
	}
	{
		// the graphics card is held up for longer than a level build waits
		ID3D12Fence* gate = nullptr;
		device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
		ProbeTracer t;
		if (!t.Create()) { puts("FAIL create"); return 1; }
		TracerQueue->Wait(gate, 1);
		check("a build that takes too long gives up", !t.BuildScene(S));
		gate->Signal(1); // now it runs, with everything it needs
		Sleep(scale > 1 ? 5000 : 1000);
		check("the device survives it", device->GetDeviceRemovedReason() == S_OK);
		t.Destroy();
		gate->Release();
	}
	hook(27, reinterpret_cast<void*>(RealResource), RealResource);
	hook(8, reinterpret_cast<void*>(RealQueue), RealQueue);
	device->Release();
	return bad;
}
