# HDR output, step 1: HDR on, same picture

`r_hdr 0/1` (default 0, vid_restart), `r_hdr_white` 80 to 500 nits (default 200, at once). DX12 exe only.

- `HdrOutput.{h,cpp}`: one D3D11 compute pass, SDR frame (gamma 2.2) to Rec.2020 PQ, R10G10B10A2. No engine headers.
- `D3D12PresentBridge`: with HDR on, the game draws into a plain 8-bit texture per slot (`sdr11`); `SubmitFrame` converts
  it into the 10-bit shared surface that goes to the back buffer. `m_desc.Format` stays the game's format,
  `OutputFormat()` is the swap chain's. Screenshots, UI, scopes and save pictures read the 8-bit texture as before.
- Frame generation: the HUD-less image is converted the same way (a second pass), FSR's context and the DLSS-G inputs
  use the 10-bit format.
- `r_hdr 1` on a display that is not in HDR mode: a log line, everything as with 0. Looked up at start and at each
  vid_restart, for the display the window is on.
- `r_hdr 0`: same formats, same calls as before; the colour space is also set again after a resize (SDR).

Lab (`rt/tests/run.ps1 hdr`): 0.55 of 1023 steps worst error against the formula, at most 2 of 256 greys merge (near
black, white 100 nits), 0.070 ms at 3840x2160 on the RTX 5080, twice that with frame generation.

Not shown by the lab: the HDR display itself. Bright lights above white are step 2.
