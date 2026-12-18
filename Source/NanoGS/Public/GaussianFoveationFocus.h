#pragma once

#include "CoreMinimal.h"

struct FGaussianFoveationFocus
{
    FVector4f OriginGuard;
    FVector3f Direction;
    FVector3f TrailingDirection;
    FVector4f Angles;
    bool bDistanceAdaptive;
    bool bMedium = false;

    bool operator==(const FGaussianFoveationFocus& Other) const
    {
        return OriginGuard == Other.OriginGuard && Direction == Other.Direction &&
            TrailingDirection == Other.TrailingDirection && Angles == Other.Angles && bDistanceAdaptive == Other.bDistanceAdaptive && bMedium == Other.bMedium;
    }
};
