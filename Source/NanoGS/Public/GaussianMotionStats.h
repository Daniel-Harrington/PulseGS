#pragma once
#include "CoreMinimal.h"

// Monotonic render-thread counters. One increment per primary stereo view.
NANOGS_API void GetGaussianMotionCounts(uint32& Refreshes, uint32& Reprojections);

// Stereo pairs with exactly one eye fully refreshed.
NANOGS_API uint32 GetGaussianMixedCount();

// Pairs built from the most recent padded surface without a new geometry pass.
NANOGS_API uint32 GetGaussianSurfaceCount();

// Small movements rendered from unmerged stereo references.
NANOGS_API uint32 GetGaussianMicroCount();

// Reuse counts depth-checked dispatches. Changed occluders trigger a GPU redraw.
NANOGS_API void GetGaussianSettleCounts(uint32& Full,uint32& Cached);
