// HDR output (HdrOutput.cpp) without the game: known greys and colours through the pass into a surface shared with
// D3D12 as the presentation bridge makes it, compared with the PQ formula in double precision. run.ps1 hdr
#include "HdrOutput.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
using Microsoft::WRL::ComPtr;

static int failures = 0;
static void Expect(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++failures; }
static double Pq(double nits)
{
    const double y = pow(std::clamp(nits / 10000.0, 0.0, 1.0), 2610.0 / 16384.0);
    return pow((3424.0 / 4096.0 + 2413.0 / 128.0 * y) / (1.0 + 2392.0 / 128.0 * y), 2523.0 / 32.0);
}
static void Expected(const unsigned char* c, double white, double* out)
{
    const double m[3][3] = {{0.6274039, 0.3292830, 0.0433131}, {0.0690973, 0.9195404, 0.0113623}, {0.0163914, 0.0880133, 0.8955953}};
    for (int i = 0; i < 3; ++i)
    {
        double light = 0;
        for (int j = 0; j < 3; ++j) light += m[i][j] * pow(c[j] / 255.0, 2.2);
        out[i] = Pq(light * white) * 1023.0;
    }
}
#define CHECK(x) do { const HRESULT r = (x); if (FAILED(r)) { printf("FAIL 0x%08lX " #x "\n", r); return 1; } } while (0)

int main()
{
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    CHECK(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context));
    ComPtr<ID3D11Device5> device5; CHECK(device.As(&device5));
    ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter; CHECK(device.As(&dxgi)); CHECK(dxgi->GetAdapter(&adapter));
    ComPtr<ID3D12Device> device12; CHECK(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12)));

    std::string display;
    const bool hdr = HdrOutput::DisplayInHdr(GetDesktopWindow(), &display);
    printf("display %s in HDR mode: %d\n", display.c_str(), int(hdr));
    Expect(!display.empty(), "the window's display is found");

    HdrOutput output;
    const UINT sizes[][2] = {{1921, 1081}, {3840, 2160}};
    for (const auto& size : sizes)
    {
        const UINT w = size[0], h = size[1];
        // As D3D12PresentBridge::CreateSharedTexture makes it.
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT; heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC resource{};
        resource.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        resource.Width = w; resource.Height = h; resource.DepthOrArraySize = resource.MipLevels = 1; resource.SampleDesc.Count = 1;
        resource.Format = HdrOutput::Format;
        resource.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> shared12; ComPtr<ID3D11Texture2D> shared11; HANDLE handle{};
        CHECK(device12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &resource, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&shared12)));
        CHECK(device12->CreateSharedHandle(shared12.Get(), nullptr, GENERIC_ALL, nullptr, &handle));
        CHECK(device5->OpenSharedResource1(handle, IID_PPV_ARGS(&shared11))); CloseHandle(handle);
        ComPtr<ID3D11UnorderedAccessView> uav; CHECK(device->CreateUnorderedAccessView(shared11.Get(), nullptr, &uav));

        // Row 0: 256 greys; the rest: every mix of 6 steps per channel, so the edges are covered too.
        std::vector<unsigned char> pixels(size_t(w) * h * 4, 255);
        for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x)
        {
            unsigned char* p = &pixels[(size_t(y) * w + x) * 4];
            if (y == 0) p[0] = p[1] = p[2] = (unsigned char)(x & 255);
            else { const UINT n = (x + y * 7) % 216; p[0] = (unsigned char)(n % 6 * 51); p[1] = (unsigned char)(n / 6 % 6 * 51); p[2] = (unsigned char)(n / 36 * 51); }
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels.data(), w * 4, 0};
        ComPtr<ID3D11Texture2D> sdr, read; CHECK(device->CreateTexture2D(&desc, &data, &sdr));
        desc.Format = HdrOutput::Format; desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        CHECK(device->CreateTexture2D(&desc, nullptr, &read));

        for (const float white : {200.f, 100.f, 400.f})
        {
            CHECK(output.Convert(device.Get(), context.Get(), sdr.Get(), uav.Get(), white));
            context->CopyResource(read.Get(), shared11.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{}; CHECK(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            double worst = 0; int merged = 0, falling = 0; unsigned previous = 0, top = 0;
            for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x)
            {
                const unsigned v = ((const unsigned*)((const char*)mapped.pData + size_t(y) * mapped.RowPitch))[x];
                if (y == 0 && x < 256)
                {
                    const unsigned grey = v & 1023;
                    if (x && grey == previous) ++merged;
                    if (x && grey < previous) ++falling;
                    previous = top = grey;
                }
                else if (y > 4 && y + 4 < h && x > 4 && x + 4 < w && (x + y) % 97) continue; // edges in full, a sample inside
                double e[3]; Expected(&pixels[(size_t(y) * w + x) * 4], white, e);
                for (int c = 0; c < 3; ++c) worst = std::max(worst, fabs(e[c] - double(v >> (10 * c) & 1023)));
            }
            context->Unmap(read.Get(), 0);
            printf("%ux%u white %.0f nits: worst error %.2f of 1023 steps, white is step %u (formula %.1f), greys that became equal %d\n",
                w, h, white, worst, top, Pq(white) * 1023.0, merged);
            Expect(worst < 1.0, "colours and brightness follow the HDR10 formula, edges included");
            Expect(!falling && merged <= 4, "every grey keeps its step");
        }
    }

    // Cost at 4K, on the last surface size.
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 3840; desc.Height = 2160; desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> source, target; CHECK(device->CreateTexture2D(&desc, nullptr, &source));
        desc.Format = HdrOutput::Format; desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        CHECK(device->CreateTexture2D(&desc, nullptr, &target));
        ComPtr<ID3D11UnorderedAccessView> uav; CHECK(device->CreateUnorderedAccessView(target.Get(), nullptr, &uav));
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; ComPtr<ID3D11Query> disjoint, begin, end;
        CHECK(device->CreateQuery(&q, &disjoint)); q.Query = D3D11_QUERY_TIMESTAMP;
        CHECK(device->CreateQuery(&q, &begin)); CHECK(device->CreateQuery(&q, &end));
        for (int warm = 0; warm < 2; ++warm)
        {
            context->Begin(disjoint.Get()); context->End(begin.Get());
            for (int i = 0; i < 400; ++i) CHECK(output.Convert(device.Get(), context.Get(), source.Get(), uav.Get(), 200.f));
            context->End(end.Get()); context->End(disjoint.Get());
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{}; UINT64 a{}, b{};
            while (context->GetData(disjoint.Get(), &dj, sizeof(dj), 0) != S_OK) Sleep(0);
            while (context->GetData(begin.Get(), &a, sizeof(a), 0) != S_OK) {}
            while (context->GetData(end.Get(), &b, sizeof(b), 0) != S_OK) {}
            if (warm) printf("3840x2160: %.3f ms per frame\n", double(b - a) * 1000.0 / double(dj.Frequency) / 400.0);
        }
    }
    printf("%s\n", failures ? "FAILED" : "ALL PASSED");
    return failures ? 1 : 0;
}
