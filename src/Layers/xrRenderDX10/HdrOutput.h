#pragma once
// HDR output (r_hdr, DX12): the finished SDR frame converted to HDR10 (Rec.2020, PQ) for the display.
// The game itself keeps drawing in SDR; D3D12PresentBridge runs this pass before presenting.
// Independent of the engine, so rt/tests can run it.
#include <d3d11_1.h>
#include <wrl/client.h>
#include <string>

class HdrOutput
{
public:
    static constexpr DXGI_FORMAT Format = DXGI_FORMAT_R10G10B10A2_UNORM;

    // The display showing the window is in HDR mode now. display: its name, for the log.
    static bool DisplayInHdr(HWND window, std::string* display = nullptr);

    // Writes the whole of source (SDR, readable by shaders) to target (Format, same size).
    // The caller gives a context without the game's bindings; this leaves its own unbound.
    HRESULT Convert(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source,
        ID3D11UnorderedAccessView* target, float whiteNits);
    void Reset();

private:
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_shader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
    struct CachedView
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        UINT width{0};
        UINT height{0};
    };
    CachedView m_views[6];
    size_t m_viewNext{0};
    float m_white{-1.f};
};
