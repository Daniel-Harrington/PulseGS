#pragma once
#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
#include "RHIResources.h"

struct FGaussianGlobalAccumulator;
class FSceneView;

/** Optional dense renderer. No opacity early termination or point reduction. */
class FGaussianTiledRenderer
{
public:
    static bool IsEnabled();
    static void BeginView();
    static void Prepare(FRHICommandListImmediate& Cmd, const FSceneView& View,
        FGaussianGlobalAccumulator* Source, uint32 Count);
    static FRHIBuffer* GetFallbackArgs();
    static FRDGTextureRef AddRenderPasses(FRDGBuilder& Graph, const FSceneView& View,
        FGaussianGlobalAccumulator* Source, FRDGTextureRef Intermediate,
        FRDGTextureRef Depth, FRDGTextureRef Velocity);
    static void Release();
    static bool CaptureStats(FRHICommandListImmediate& Cmd, const FString& Tag);
};
