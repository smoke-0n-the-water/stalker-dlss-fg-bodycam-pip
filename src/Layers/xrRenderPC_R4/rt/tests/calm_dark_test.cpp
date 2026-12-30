// The dark shadow of a rail on a dim wall, through the light smoothing of the installed combine_1.ps, four frames in a row.
// Started by calm_dark_test.py, which compiles the shaders.
#define main wet_ground_main // only its helpers
#include "wet_ground_test.cpp"
#undef main

// light in the middle column of the picture, from the upper edge of the shadow to the lower one
static std::vector<float> Across(Target& t)
{
	D3D11_TEXTURE2D_DESC d;
	t.tex->GetDesc(&d);
	d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D* s;
	dev->CreateTexture2D(&d, nullptr, &s);
	ctx->CopyResource(s, t.tex);
	D3D11_MAPPED_SUBRESOURCE m;
	ctx->Map(s, 0, D3D11_MAP_READ, 0, &m);
	std::vector<float> all;
	for (int y = N / 2 - 10; y <= N / 2 + 10; y += 2)
		all.push_back(((float*)((char*)m.pData + y * m.RowPitch))[N / 2 * 4]);
	ctx->Unmap(s, 0);
	s->Release();
	return all;
}

int main()
{
	D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	const char* vs = "void main(uint i : SV_VertexID, out float4 t : TEXCOORD0, out float2 j : TEXCOORD1, out float4 p : SV_Position)"
		"{ t = float4((i << 1) & 2, i & 2, 0, 1); j = 0; p = float4(t.xy * float2(2, -2) + float2(-1, 1), 0, 1); }";
	ID3DBlob *b = nullptr, *e = nullptr;
	D3DCompile(vs, strlen(vs), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &b, &e);
	ID3D11VertexShader* v;
	dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &v);
	ctx->VSSetShader(v, nullptr, 0);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	D3D11_VIEWPORT vp = {0, 0, N, N, 0, 1};
	ctx->RSSetViewports(1, &vp);

	Target pos = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), col = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), light = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
	Target out = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
	Values val;
	const float w = 2258, h = 1270, ty = 0.52f, tx = ty * w / h; // Walter's picture: 4K, DLSS Balanced
	val["screen_res"] = {w, h, 1 / w, 1 / h};
	val["pos_decompression_params"] = {tx, -ty, 2 * tx / w, -2 * ty / h};
	val["m_V"] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	val["L_sun_dir_w"] = val["L_sun_dir_e"] = {0.3f, -0.8f, 0.5f, 0};
	val["L_sun_color"] = {0.5f, 0.5f, 0.5f, 0};
	Pass("calm_scene.cso").Draw(val, {}, {pos.rtv, col.rtv, light.rtv});
	int failures = 0;
	for (const char* tree : {"stock", "patched"})
	{
		Pass combine(("calm_light_" + std::string(tree) + ".cso").c_str());
		std::vector<float> low(11, 1e9f), high(11, 0.f);
		printf("%s, light across the shadow in percent of the wall beside it\n", tree);
		for (int frame = 0; frame < 4; ++frame)
		{
			val["ssfx_timedelta"] = {1 / 60.f, float(frame), 0, 0};
			combine.Draw(val, {{"s_position", pos.srv}, {"s_diffuse", col.srv}, {"s_accumulator", light.srv}}, {out.rtv});
			const std::vector<float> a = Across(out);
			printf("  frame %d:", frame);
			for (int i = 0; i < 11; ++i)
				low[i] = min(low[i], a[i]), high[i] = max(high[i], a[i]), printf(" %3.0f", a[i] * 100 / 0.01f);
			printf("\n");
		}
		float swing = 0;
		for (int i = 0; i < 11; ++i) swing = max(swing, (high[i] - low[i]) * 100 / 0.01f);
		const bool ok = !strcmp(tree, "stock") ? swing > 20 : swing == 0; // the stock one shows that the test sees the flicker
		failures += !ok;
		printf("  it changes by up to %.0f percent from frame to frame  %s\n", swing, ok ? "ok" : "FAIL");
	}
	printf("failures: %d\n", failures);
	return failures != 0;
}
