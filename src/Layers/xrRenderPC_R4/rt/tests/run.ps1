# Runs ProbeTracer without the game on a small test level (ground, room with a doorway, sunlit wall outside).
# .\run.ps1        on the graphics card, about 25 s (not while a game is running)
# .\run.ps1 warp   on Windows' software renderer, about 2 min; its timings mean nothing and light has less time to settle
# .\run.ps1 release   only the release while DX11 frames are in flight
# .\run.ps1 crowd     what many moving things cost, 1280 x 720 (alone, for its timings)
# .\run.ps1 fog       only the light beams; leaves pictures fog_*.bmp in %TEMP%\probe_tracer_test
# .\run.ps1 trees     only trees in the mirror and what they cost (alone); leaves pictures tree_*.bmp there
# .\run.ps1 ahead     mirror pictures while the CPU is three frames ahead (alone, for its timings)
# .\run.ps1 sun       sun shadows and what they cost in a forest (alone); leaves pictures sun_*.bmp there
# .\run.ps1 lamp      the flashlight's shadows and what they cost (alone); leaves pictures lamp_*.bmp there
# .\run.ps1 detail    detailed room light and its cost (alone); leaves pictures detail_*.bmp there
# .\run.ps1 streak    the light of tracer rounds and its cost (alone); leaves pictures streak_*.bmp there
# .\run.ps1 full      no memory for the rays, and a graphics card that is too slow for the level build, about 20 s
# .\run.ps1 hdr       the HDR output pass (HdrOutput.cpp) and its cost at 4K, some seconds
# .\run.ps1 scope     the depth numbers of the PiP Scope (svp_depth_range.h), no graphics card needed
# .\run.ps1 light     everything but that; the two can run at the same time from separate %TEMP% folders
# Add -Dx11 for the DX11 exe's way: the tracer makes its own D3D12 device
param([string]$Mode = '', [switch]$Dx11)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:TEMP $(if ($Dx11) { 'probe_tracer_test_dx11' } else { 'probe_tracer_test' })
New-Item -ItemType Directory -Force "$work\shaders" | Out-Null
Copy-Item "$PSScriptRoot\stdafx.h", "$PSScriptRoot\tracer_test.cpp", "$PSScriptRoot\fog_test.inl", "$PSScriptRoot\trees_test.inl", "$PSScriptRoot\ahead_test.inl", "$PSScriptRoot\sun_test.inl", "$PSScriptRoot\lamp_test.inl", "$PSScriptRoot\detail_test.inl", "$PSScriptRoot\streak_test.inl", "$PSScriptRoot\full_test.inl", "$PSScriptRoot\..\probe_tracer.h" $work
Copy-Item "$PSScriptRoot\..\shaders\detail_blur_cs.h", "$PSScriptRoot\..\shaders\detail_trace_cs.h", "$PSScriptRoot\..\shaders\fog_trace_cs.h", "$PSScriptRoot\..\shaders\lamp_blur_cs.h", "$PSScriptRoot\..\shaders\lamp_trace_cs.h", "$PSScriptRoot\..\shaders\probe_trace_cs.h", "$PSScriptRoot\..\shaders\reflect_trace_cs.h", "$PSScriptRoot\..\shaders\skin_cs.h", "$PSScriptRoot\..\shaders\streak_trace_cs.h", "$PSScriptRoot\..\shaders\sun_blur_cs.h", "$PSScriptRoot\..\shaders\sun_trace_cs.h", "$PSScriptRoot\..\shaders\sun_wide_cs.h", "$PSScriptRoot\..\shaders\torch_points_cs.h", "$PSScriptRoot\..\shaders\torch_probes_cs.h", "$PSScriptRoot\..\shaders\tree_wind_cs.h" "$work\shaders"
Get-Content "$PSScriptRoot\..\probe_tracer.cpp" | Where-Object { $_ -notmatch 'D3D12PresentBridge\.h' } | Set-Content "$work\probe_tracer.cpp"
if ($Mode -eq 'hdr') {
	Copy-Item "$PSScriptRoot\hdr_test.cpp", "$PSScriptRoot\..\..\..\xrRenderDX10\HdrOutput.h", "$PSScriptRoot\..\..\..\xrRenderDX10\HdrOutput.cpp" $work
}
$vs = Get-ChildItem 'C:\Program Files*\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
Push-Location $work
try {
	if ($Mode -eq 'scope') {
		cmd /c "`"$($vs.FullName)`" >nul 2>nul && cl -nologo -std:c++17 -EHsc -O2 -W3 -I`"$PSScriptRoot\..\..\..\xrRender`" `"$PSScriptRoot\scope_depth_test.cpp`" -Fe:scope_depth_test.exe"
		if ($LASTEXITCODE) { exit 1 }
		& .\scope_depth_test.exe
		exit $LASTEXITCODE
	}
	if ($Mode -eq 'hdr') {
		cmd /c "`"$($vs.FullName)`" >nul 2>nul && cl -nologo -std:c++17 -EHsc -O2 -W3 -DNOMINMAX -I. HdrOutput.cpp hdr_test.cpp -Fe:hdr_test.exe -link d3d12.lib d3d11.lib dxgi.lib user32.lib"
		if ($LASTEXITCODE) { exit 1 }
		& .\hdr_test.exe
		exit $LASTEXITCODE
	}
	cmd /c "`"$($vs.FullName)`" >nul 2>nul && cl -nologo -std:c++17 -EHsc -O2 -DXR_RT $(if (!$Dx11) { '-DXR_DX12_BRIDGE' }) -I. probe_tracer.cpp tracer_test.cpp -Fe:tracer_test.exe -link d3d12.lib d3d11.lib dxgi.lib dxguid.lib d3dcompiler.lib"
	if ($LASTEXITCODE) { exit 1 }
	if ($Mode) { & .\tracer_test.exe $Mode } else { & .\tracer_test.exe }
	exit $LASTEXITCODE
} finally { Pop-Location }
