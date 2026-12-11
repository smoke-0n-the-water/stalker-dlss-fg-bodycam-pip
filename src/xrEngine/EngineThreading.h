#pragma once

namespace XRay::Engine
{
	void PreRenderThread();
    void PreRenderPostTransformsThread();
	void CalculateBonesThread();
	void GameThread();

	// The thread that runs the frame and the scene render (set each frame before GameThread starts).
	extern DWORD FrameThreadId;
	// Raised when CalculateBonesThread is queued, lowered when it returns.
	extern std::atomic<int> BonesPending;
}
