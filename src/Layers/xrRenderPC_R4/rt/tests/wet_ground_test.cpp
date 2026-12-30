// Runs the installed gloss pass with the wet ground patch, and reflect_input after it, on a flat plane 1.7 m under the eye.
// Windows' software renderer, so it can run beside the game. Started by wet_ground_test.py, which compiles the shaders.
#include <d3d11.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
typedef std::map<std::string, std::vector<float>> Values;
typedef std::map<std::string, ID3D11ShaderResourceView*> Views;
static const int N = 256;
static ID3D11Device* dev;
static ID3D11DeviceContext* ctx;

struct Target { ID3D11Texture2D* tex; ID3D11RenderTargetView* rtv; ID3D11ShaderResourceView* srv; };
static Target Make(DXGI_FORMAT f)
{
	Target t = {};
	D3D11_TEXTURE2D_DESC d = {N, N, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
	dev->CreateTexture2D(&d, nullptr, &t.tex);
	dev->CreateRenderTargetView(t.tex, nullptr, &t.rtv);
	dev->CreateShaderResourceView(t.tex, nullptr, &t.srv);
	return t;
}

struct Pass
{
	ID3D11PixelShader* ps = nullptr;
	ID3D11ShaderReflection* refl = nullptr;
	explicit Pass(const char* file)
	{
		std::ifstream f(file, std::ios::binary);
		std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
		if (b.empty() || FAILED(dev->CreatePixelShader(b.data(), b.size(), nullptr, &ps)) ||
			FAILED(D3DReflect(b.data(), b.size(), __uuidof(ID3D11ShaderReflection), (void**)&refl)))
			printf("FAIL  cannot load %s\n", file), exit(1);
	}
	void Draw(const Values& values, const Views& views, std::vector<ID3D11RenderTargetView*> rtv)
	{
		ID3D11ShaderResourceView* none[32] = {};
		ctx->PSSetShaderResources(0, 32, none);
		D3D11_SHADER_DESC sd;
		refl->GetDesc(&sd);
		for (UINT i = 0; i < sd.BoundResources; ++i)
		{
			D3D11_SHADER_INPUT_BIND_DESC bd;
			refl->GetResourceBindingDesc(i, &bd);
			if (bd.Type == D3D_SIT_TEXTURE)
			{
				auto it = views.find(bd.Name);
				ID3D11ShaderResourceView* v = it == views.end() ? nullptr : it->second;
				ctx->PSSetShaderResources(bd.BindPoint, 1, &v);
			}
			else if (bd.Type == D3D_SIT_CBUFFER)
			{
				ID3D11ShaderReflectionConstantBuffer* cb = refl->GetConstantBufferByName(bd.Name);
				D3D11_SHADER_BUFFER_DESC cd;
				cb->GetDesc(&cd);
				std::vector<char> data((cd.Size + 15) & ~15u, 0);
				for (UINT k = 0; k < cd.Variables; ++k)
				{
					D3D11_SHADER_VARIABLE_DESC vd;
					cb->GetVariableByIndex(k)->GetDesc(&vd);
					auto it = values.find(vd.Name);
					if (it != values.end())
						memcpy(&data[vd.StartOffset], it->second.data(), min((size_t)vd.Size, it->second.size() * 4));
				}
				D3D11_BUFFER_DESC d = {(UINT)data.size(), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER};
				D3D11_SUBRESOURCE_DATA init = {data.data()};
				ID3D11Buffer* b = nullptr;
				dev->CreateBuffer(&d, &init, &b);
				ctx->PSSetConstantBuffers(bd.BindPoint, 1, &b);
				b->Release();
			}
		}
		for (auto* r : rtv) { const float zero[4] = {}; ctx->ClearRenderTargetView(r, zero); }
		ctx->OMSetRenderTargets((UINT)rtv.size(), rtv.data(), nullptr);
		ctx->PSSetShader(ps, nullptr, 0);
		ctx->Draw(3, 0);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
	}
};

// share of the plane, of the columns [x0, x1), that asks for a wet ground ray
static float Share(Target& t, int x0, int x1)
{
	D3D11_TEXTURE2D_DESC d;
	t.tex->GetDesc(&d);
	d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D* s;
	dev->CreateTexture2D(&d, nullptr, &s);
	ctx->CopyResource(s, t.tex);
	D3D11_MAPPED_SUBRESOURCE m;
	ctx->Map(s, 0, D3D11_MAP_READ, 0, &m);
	int n = 0;
	for (int y = 0; y < N; ++y)
		for (int x = x0; x < x1; ++x)
			n += ((float*)((char*)m.pData + y * m.RowPitch))[x * 4 + 3] == 5.f;
	ctx->Unmap(s, 0);
	s->Release();
	return 100.f * n / (N * (x1 - x0));
}

typedef std::vector<std::array<float, 4>> Normals; // w 1 = has a wet ground ray

static Normals Read(Target& t, float kind = 4.f) // from this kind on
{
	D3D11_TEXTURE2D_DESC d;
	t.tex->GetDesc(&d);
	d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D* s;
	dev->CreateTexture2D(&d, nullptr, &s);
	ctx->CopyResource(s, t.tex);
	D3D11_MAPPED_SUBRESOURCE m;
	ctx->Map(s, 0, D3D11_MAP_READ, 0, &m);
	Normals all(N * N);
	for (int i = 0; i < N * N; ++i)
	{
		const float* p = (float*)((char*)m.pData + i / N * m.RowPitch) + i % N * 4;
		// ProbeOctDecode
		float x = p[0], z = p[1], y = 1 - fabsf(x) - fabsf(z);
		if (y < 0) { const float a = x; x = (1 - fabsf(z)) * (a < 0 ? -1.f : 1.f), z = (1 - fabsf(a)) * (z < 0 ? -1.f : 1.f); }
		const float l = sqrtf(x * x + y * y + z * z);
		all[i] = {x / l, y / l, z / l, p[3] >= kind ? 1.f : 0.f};
	}
	ctx->Unmap(s, 0);
	s->Release();
	return all;
}

static float Angle(const std::array<float, 4>& a, const std::array<float, 4>& b)
{
	return acosf(min(1.f, a[0] * b[0] + a[1] * b[1] + a[2] * b[2])) * 57.2958f;
}

// mean angle, in degrees, between the mirror normals in these columns and those `step` pixels to the right in the other picture
static float Differ(const Normals& a, const Normals& b, int x0, int x1, int step)
{
	double sum = 0;
	int n = 0;
	for (int y = 70; y < N - 70; ++y)
		for (int x = x0; x < x1; ++x)
			if (a[y * N + x][3] > 0 && b[y * N + x + step][3] > 0)
				sum += Angle(a[y * N + x], b[y * N + x + step]), ++n;
	return n ? float(sum / n) : -1.f;
}

int main()
{
	D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	const char* vs = "void main(uint i : SV_VertexID, out float4 p : SV_Position, out float2 t : TEXCOORD0)"
		"{ t = float2((i << 1) & 2, i & 2); p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }";
	ID3DBlob *b = nullptr, *e = nullptr;
	D3DCompile(vs, strlen(vs), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &b, &e);
	ID3D11VertexShader* v;
	dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &v);
	ctx->VSSetShader(v, nullptr, 0);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	D3D11_VIEWPORT vp = {0, 0, N, N, 0, 1};
	ctx->RSSetViewports(1, &vp);
	D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
	sd.MaxLOD = 1000.f;
	ID3D11SamplerState* samp;
	dev->CreateSamplerState(&sd, &samp);
	for (UINT i = 0; i < 16; ++i)
		ctx->PSSetSamplers(i, 1, &samp);

	Pass scene("wet_scene.cso"), gloss("ssfx_ssr_gloss.cso"), input("reflect_input.cso");
	Target pos = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), col = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), mv = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
	Target g = Make(DXGI_FORMAT_R8G8B8A8_UNORM), out = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
	int failures = 0;
	// what: material, 0 = nothing expected, 1 = something expected. mark -1 = the terrain shaders' own
	struct Case { const char* name; float mtl, soil, mark, hemi, wet, strength; int expect; } cases[] = {
		{"wet soil", 1.333334f, 1, -1, 0.5f, 1, 1, 1},
		{"wet soil, strength 4", 1.333334f, 1, -1, 0.5f, 1, 4, 1},
		{"wet road, rough stone", 0.126f, 0, 0, 0.5f, 1, 1, 1}, // materials 0 to 3 are (n + 0.5) / 4
		{"wet road, new material", 1.2475f, 0, 0, 0.5f, 1, 1, 1},
		{"wet road, stone", 0.376f, 0, 0, 0.5f, 1, 1, 1},
		{"wet road, strength 4", 0.376f, 0, 0, 0.5f, 1, 4, 1},
		{"dry soil", 1.333334f, 1, -1, 0.5f, 0, 1, 0},
		{"dry road", 0.376f, 0, 0, 0.5f, 0, 1, 0},
		{"soil under a roof", 1.333334f, 1, -1, 0.02f, 1, 1, 0},
		{"road under a roof", 0.376f, 0, 0, 0.02f, 1, 1, 0},
		{"switched off", 1.333334f, 1, -1, 0.5f, 1, 0, 0},
		{"a person lying flat", 0.376f, 0, -0.7f, 0.5f, 1, 4, 0},
		{"the hands", 0.376f, 0, 1, 0.5f, 1, 4, 0},
	};
	printf("share of a flat plane (3 to 75 degrees below level) with a wet ground ray, per gloss after the rain\n");
	printf("%-26s 0.2-0.3 0.3-0.4 0.4-0.5 0.5-0.6 0.6-0.7\n", "");
	for (const Case& c : cases)
	{
		Values val;
		val["wet_test"] = {c.mtl, c.soil, c.mark, c.hemi};
		val["rain_params"] = {c.wet, c.wet, 0, 0};
		val["rt_wet_params"] = {c.strength, 0, 0, 0};
		val["ssfx_ssr_2"] = {1, 1, 1, 1};
		val["reflect_input"] = {1, 0, 0, 0};
		val["screen_res"] = {N, N, 1.f / N, 1.f / N};
		const float ty = 3.7f, tx = 0.2f;
		val["pos_decompression_params"] = {tx, 0.05f, 2 * tx / N, -ty / N};
		val["m_inv_V"] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
		val["m_V"] = val["m_inv_V"];
		scene.Draw(val, {}, {pos.rtv, col.rtv, mv.rtv});
		Views views = {{"s_position", pos.srv}, {"s_diffuse", col.srv}, {"s_motion_vectors", mv.srv}};
		gloss.Draw(val, views, {g.rtv});
		views["s_gloss_data"] = g.srv;
		input.Draw(val, views, {out.rtv});
		float most = 0;
		printf("%-26s", c.name);
		for (int k = 2; k < 7; ++k) // columns are the gloss, 0 to 1
		{
			const float s = Share(out, k * N / 10, (k + 1) * N / 10);
			most = max(most, s);
			printf(" %5.0f %%", s);
		}
		const bool ok = c.expect ? most > 25.f : most == 0.f;
		failures += !ok;
		printf("  %s\n", ok ? "ok" : "FAIL");
	}
	// 4 m ahead at 25 degrees with the pixels of a real picture: soil with pebbles and 2 cm of parallax must mirror calmly
	Values val;
	val["wet_test"] = {1.333334f, 1, -1, 0.5f};
	val["wet_bumps"] = {0.02f, 0.25f, 0, 0};
	val["rain_params"] = {1, 1, 0, 0};
	val["rt_wet_params"] = {4, 0, 0, 0};
	val["ssfx_ssr_2"] = {1, 1, 1, 1};
	val["reflect_input"] = {1, 0, 0, 0};
	val["screen_res"] = {N, N, 1.f / N, 1.f / N};
	const float half = 0.0008f * N / 2;
	val["pos_decompression_params"] = {half, -(0.42f - half), 2 * half / N, -2 * half / N};
	val["pos_decompression_params"][1] = 0.42f - half;
	val["m_inv_V"] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	val["m_V"] = val["m_inv_V"];
	auto draw = [&](float right, float ahead, float gun) {
		val["wet_slope"] = {right, ahead, gun, 0};
		scene.Draw(val, {}, {pos.rtv, col.rtv, mv.rtv});
		Views views = {{"s_position", pos.srv}, {"s_diffuse", col.srv}, {"s_motion_vectors", mv.srv}};
		gloss.Draw(val, views, {g.rtv});
		views["s_gloss_data"] = g.srv;
		input.Draw(val, views, {out.rtv});
		return Read(out);
	};
	const Normals level = draw(0, 0, 0);
	const float unrest = Differ(level, level, 70, N - 70, 1);
	const bool calm = unrest >= 0.f && unrest < 0.6f;
	failures += !calm;
	printf("mirror normals of neighbours on rough wet soil differ by %.2f degrees  %s\n", unrest, calm ? "ok" : "FAIL");
	// the held gun in front of sloping ground: the ground next to it must mirror as if the gun were not there
	const Normals open = draw(0.12f, 0.08f, 0), covered = draw(0.12f, 0.08f, 170);
	const std::array<float, 4> slope = {-0.1188f, 0.9898f, -0.0792f, 1};
	float off = Differ(Normals(N * N, slope), open, 100, 170, 0);
	bool ok = off >= 0.f && off < 1.5f;
	failures += !ok;
	printf("mirror normals on a slope are %.2f degrees off  %s\n", off, ok ? "ok" : "FAIL");
	float worst = 0;
	for (int x = 100; x < 168; x += 4)
	{
		const float c = Differ(open, covered, x, x + 4, 0);
		worst = c < 0 ? 99.f : max(worst, c);
	}
	ok = worst < 1.5f;
	failures += !ok;
	printf("next to the held gun they change by %.2f degrees at worst  %s\n", worst, ok ? "ok" : "FAIL");
	off = Differ(covered, covered, 100, 168, 1);
	ok = off >= 0.f && off < 0.8f;
	failures += !ok;
	printf("neighbours next to it differ by %.2f degrees  %s\n", off, ok ? "ok" : "FAIL");
	// a puddle with ripples: by default its rays hardly follow them, at 1 they do as the installed shaders want
	val["wet_slope"] = {0, 0, 0, 0};
	val["wet_bumps"] = {0, 0.1f, 0.95f, 0};
	float torn[2], tilt = 0;
	for (int k = 0; k < 2; ++k)
	{
		const float ripples = k ? 1.f : 0.1f;
		val["reflect_input"] = {1, 0, ripples, 0};
		val["rt_wet_params"] = {4, 0, ripples, 0};
		scene.Draw(val, {}, {pos.rtv, col.rtv, mv.rtv});
		Views views = {{"s_position", pos.srv}, {"s_diffuse", col.srv}, {"s_motion_vectors", mv.srv}};
		gloss.Draw(val, views, {g.rtv});
		views["s_gloss_data"] = g.srv;
		input.Draw(val, views, {out.rtv});
		const Normals water = Read(out, 2.f);
		torn[k] = Differ(water, water, 70, N - 70, 1);
		if (!k) tilt = Differ(Normals(N * N, {0, 1, 0, 1}), water, 70, N - 70, 0);
		if (Share(out, 0, N) > 0) torn[k] = -1; // that would be wet ground
	}
	ok = torn[0] >= 0 && torn[0] < 0.3f && torn[1] > 1 && tilt < 1;
	failures += !ok;
	printf("neighbours in a rippled puddle differ by %.2f degrees, %.2f with all ripples; %.2f degrees off level  %s\n", torn[0], torn[1], tilt, ok ? "ok" : "FAIL");
	val["wet_bumps"] = {0.02f, 0.25f, 0, 0};
	// the held gun, round and with fine bumps: its rays follow the shape and leave out the bumps, or every pixel mirrors something else
	val["wet_slope"] = {0, 0, 0, 0.3f};
	val["reflect_input"] = {2, 1, 0, 0}; // one ray for 2 x 2 pixels, as in the game
	scene.Draw(val, {}, {pos.rtv, col.rtv, mv.rtv});
	input.Draw(val, {{"s_position", pos.srv}, {"s_diffuse", col.srv}, {"s_motion_vectors", mv.srv}, {"s_gloss_data", g.srv}, {"s_gun_held", col.srv}}, {out.rtv});
	const Normals gun = Read(out);
	double shape = 0, next = 0;
	int count = 0;
	for (int y = 8; y < N / 2 - 8; ++y)
		for (int x = 8; x < N / 2 - 8; ++x, ++count)
		{
			const float a = (2 * x + 1 - N / 2) * 0.008f;
			shape += Angle(gun[y * N + x], {sinf(a), 0, -cosf(a), 1}), next += Angle(gun[y * N + x], gun[y * N + x + 1]);
			if (gun[y * N + x][3] == 0) shape += 1e6;
		}
	ok = shape / count < 5 && next / count < 3;
	failures += !ok;
	printf("the bumpy gun's rays are %.2f degrees off its shape, neighbours differ by %.2f  %s\n", shape / count, next / count, ok ? "ok" : "FAIL");
	printf("failures: %d\n", failures);
	return failures != 0;
}
