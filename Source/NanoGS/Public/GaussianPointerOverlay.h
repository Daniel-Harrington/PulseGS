#pragma once
#include "CoreMinimal.h"
#include "RHIResources.h"

class FSceneInterface;
class FSceneView;
class FRHICommandListImmediate;

/** Temporary surface annotations, composited after splats; never modify scan data. */
struct FGaussianPointerMark
{
    FVector Center = FVector::ZeroVector;
    FVector Normal = FVector::UpVector;
    float Radius = 8.f;
    float Opacity = 0.f;
    FVector Tail = FVector::ZeroVector;
};

class NANOGS_API FGaussianPointerOverlay
{
public:
    static constexpr int32 MaxMarks = 96;
    static void Submit(const FSceneInterface* Scene, TArray<FGaussianPointerMark> Marks, FVector BeamStart, FVector BeamEnd, bool bBeam);
    static bool NeedsMask(const FSceneView& View);
    static void Draw(FRHICommandListImmediate& RHICmdList, const FSceneView& View, FRHITexture* SplatMask, FRHITexture* SceneDepth);
};
