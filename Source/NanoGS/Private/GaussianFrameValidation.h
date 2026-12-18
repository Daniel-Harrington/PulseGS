#pragma once
#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
class FSceneView;
struct FGaussianGlobalAccumulator;
FRDGBufferRef CaptureGaussianOpaqueDepth(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Depth);
void AddGaussianFrameValidation(FRDGBuilder& Graph, const FSceneView& View,
    FRDGTextureRef Color, FRDGTextureRef Depth, FGaussianGlobalAccumulator* Accumulator,
    uint32 TotalCount, bool bCompact, FRDGTextureRef Samples=nullptr, FRDGBufferRef OpaqueDepth=nullptr);

#if !UE_BUILD_SHIPPING
void AddGaussianCountProbe(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Color,
    FGaussianGlobalAccumulator* Accumulator, uint32 Total, int32 Order, bool bReused);
#endif
