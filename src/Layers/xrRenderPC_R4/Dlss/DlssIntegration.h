#pragma once
#include "DlssTemporal.h"
#include "../../xrRender/RenderDimensions.h"

namespace dlss
{
// Shared temporal scene integration (historical DLSS name). The selected backend
// is latched at target creation; console/UI changes only apply on vid_restart.
void InitializeTargets();
void ReleaseTargets();
void ShutdownDevice();
void BeginScene();
void EndScene(bool invalidateHistory = false);
// Texture mip bias while the scene is drawn: the main view's for the upscaler, the plain r__tf_mipbias
// for the scope (SVP) pass, which is never upscaled. Called on every target switch.
void SelectMipBias(bool scopePass);
bool Active();
bool Configured();
// SSS 24's ssfx_upscaling_setup.x: 0 none, 1 FSR, 2 DLSS (while Active()).
unsigned UpscalerKind();
void InvalidateHistory();
// DLSS takes linear HDR input (r_dlss_hdr_input)
bool HdrInput();
unsigned RenderWidth();
unsigned RenderHeight();
Offset RasterJitter();
Offset PreviousRasterJitter();
ID3DDepthStencilView* SceneDepth();
ID3D11Texture2D* SceneDepthTexture();
ID3D11Texture2D* Output();
bool Evaluate(ID3D11Texture2D* color, ID3D11Texture2D* motion);

// Video-menu guards. Ids match the r_upscaler / r_frame_generation tokens.
// The first DLSS query probes NGX once per device; call on the render thread.
bool UpscalerSupported(unsigned id);
bool FrameGenerationSupported(unsigned id);
// "dlss=1 fsr3=1 fsr_dx12=3.1.6 fg_dlss=1 fg_fsr=3.1.6 fg_fsr_max=5 nnr=1" (fg_dlss: 0/1/restart; fg_fsr_max: 0..5).
void SupportSummary(char* text, unsigned size);
// AMD's neural rendering, for rt/neural_guard.h.
void NeuralRendering(bool& usable, bool& wanted, bool& alive);
}
