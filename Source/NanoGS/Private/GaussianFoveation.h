#pragma once

#include "GaussianFoveationFocus.h"

class FSceneView;
class FSceneViewFamily;

namespace GaussianFoveation
{
    bool IsEnabled();
    void SampleGaze(const FSceneViewFamily& Family);
    FGaussianFoveationFocus GetFocus(const FSceneView& View);
}
