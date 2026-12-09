# 1. Bodycam V0.4 is ported, not merged

Date: 2026-12-10. Decided by Walter.

## Context

Bodycam V0.4 (asuparabekon tag `2026.12.9-bodycam-mt`, commit `6d1c38b29`) arrives as one squashed commit of 1,522 files on top of 0.3.1. It shares no history with our line after 0.3.1. Inside the squash are:

- upstream X-Ray Monolith MT (`dev-mt`) up to `a5b7ae2a5`, which is a real descendant of the `707ca7680` we already merged;
- Bodycam's own work: motion, arm IK, scopes, Steam Audio, loading and stability fixes, Texture Streaming;
- rewrites our engine cannot take as they are: a render backend refactor (`g_render_ctx`, `render_context`, the deferred-context sun recorder), a LuaJIT GC change written for the 2015 LuaJIT, and its own DLSS path (`r__upscaler`).

V0.4 is DX11 only. Our engine presents through the DX12 Present Bridge for frame generation, has its own Native Upscaler (DLSS, FSR3, FSR4) and its own LuaJIT GC work. A trial 3-way merge gave about 690 conflict hunks.

## Decision

1. Upstream is merged with real history: `a5b7ae2a5` is merged into our line as one merge commit (the Upstream Sync).
2. Bodycam's own changes are ported one area at a time, each area its own commit, built in DX12 and DX11-AVX.
3. Not taken: the render backend refactor and sun recorder, V0.4's LuaJIT GC change, the Bodycam Upscaler, and static tree instancing (built on the refactor).
4. Texture Streaming is taken and Texture Residency is retired, in the same release. The two swap the same texture surfaces and must not share a build.
5. Code ported from V0.4 is rewritten to our engine: plain `RCache` for `g_render_ctx->backend`, `dlss::` for `Upscaler::`, and anything that presents goes through the Present Bridge.

## Consequences

- Future Bodycam releases are diffed against a synthetic base (the previous Bodycam release merged with the upstream commit it says it is synced to) to separate Bodycam's own changes from upstream's.
- Our tree will differ from Bodycam's in the areas listed under "Not taken". Fixes Bodycam makes inside those areas need hand porting or are not applicable.
- Each ported area can be reverted alone, which makes bisecting a regression possible.
