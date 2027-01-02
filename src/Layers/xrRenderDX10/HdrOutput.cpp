// See HdrOutput.h. No engine headers or PCH here.
#include "HdrOutput.h"
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace
{
// An SDR display shows the frame with gamma 2.2; the same light in nits, white at whiteNits.
constexpr char kShader[] = R"(
Texture2D<float4> sdr : register(t0);
RWTexture2D<unorm float4> hdr : register(u0);
cbuffer P : register(b0) { float white; float3 unused; };

float3 Pq(float3 nits)
{
    const float3 y = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}

[numthreads(8, 8, 1)] void main(uint3 p : SV_DispatchThreadID)
{
    uint w, h;
    hdr.GetDimensions(w, h);
    if (p.x >= w || p.y >= h) return;
    const float3 light = pow(saturate(sdr.Load(int3(p.xy, 0)).rgb), 2.2);
    const float3x3 rec709ToRec2020 = {
        0.6274039, 0.3292830, 0.0433131,
        0.0690973, 0.9195404, 0.0113623,
        0.0163914, 0.0880133, 0.8955953 };
    hdr[p.xy] = float4(Pq(mul(rec709ToRec2020, light) * white), 1.0);
})";
}

bool HdrOutput::DisplayInHdr(HWND window, std::string* display)
{
    // A new factory: an old one keeps describing the displays as they were when it was made.
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) == S_OK; ++a)
    {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o)
        {
            ComPtr<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)) || desc.Monitor != monitor) continue;
            if (display)
            {
                char name[64]{};
                WideCharToMultiByte(CP_UTF8, 0, desc.DeviceName, -1, name, int(sizeof(name) - 1), nullptr, nullptr);
                *display = name;
            }
            return desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        }
    }
    return false;
}

HRESULT HdrOutput::Convert(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source,
    ID3D11UnorderedAccessView* target, float whiteNits)
{
    if (!device || !context || !source || !target) return E_INVALIDARG;
    HRESULT result = S_OK;
    if (!m_shader)
    {
        ComPtr<ID3DBlob> code, errors;
        result = D3DCompile(kShader, sizeof(kShader) - 1, "HDR output", nullptr, nullptr, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(result)) return result;
        result = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &m_shader);
        if (FAILED(result)) return result;
    }
    const float constants[4]{whiteNits, 0.f, 0.f, 0.f};
    if (!m_constants)
    {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(constants);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        result = device->CreateBuffer(&desc, nullptr, &m_constants);
        if (FAILED(result)) return result;
        m_white = -1.f;
    }
    if (m_white != whiteNits)
    {
        context->UpdateSubresource(m_constants.Get(), 0, nullptr, constants, 0, 0);
        m_white = whiteNits;
    }
    ID3D11ShaderResourceView* srv = nullptr;
    UINT width = 0, height = 0;
    for (const auto& entry : m_views)
    {
        if (entry.source.Get() == source && entry.view)
        {
            srv = entry.view.Get();
            width = entry.width;
            height = entry.height;
            break;
        }
    }
    if (!srv)
    {
        ComPtr<ID3D11ShaderResourceView> created;
        result = device->CreateShaderResourceView(source, nullptr, &created);
        if (FAILED(result)) return result;
        D3D11_TEXTURE2D_DESC size{};
        source->GetDesc(&size);
        auto& slot = m_views[m_viewNext];
        m_viewNext = (m_viewNext + 1) % (sizeof(m_views) / sizeof(m_views[0]));
        slot.source = source;
        slot.view = created;
        slot.width = size.Width;
        slot.height = size.Height;
        srv = slot.view.Get();
        width = size.Width;
        height = size.Height;
    }

    context->CSSetShader(m_shader.Get(), nullptr, 0);
    context->CSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
    context->CSSetShaderResources(0, 1, &srv);
    context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    context->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
    ID3D11UnorderedAccessView* noTarget{};
    ID3D11ShaderResourceView* noSource{};
    context->CSSetUnorderedAccessViews(0, 1, &noTarget, nullptr);
    context->CSSetShaderResources(0, 1, &noSource);
    return S_OK;
}

void HdrOutput::Reset()
{
    m_shader.Reset();
    m_constants.Reset();
    for (auto& entry : m_views)
    {
        entry.view.Reset();
        entry.source.Reset();
        entry.width = 0;
        entry.height = 0;
    }
    m_viewNext = 0;
    m_white = -1.f;
}
