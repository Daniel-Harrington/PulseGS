#include "GaussianFoveation.h"
#include "EyeTrackerFunctionLibrary.h"
#include "HAL/IConsoleManager.h"
#include "RenderingThread.h"
#include "SceneView.h"
#include "StereoRendering.h"

namespace GaussianFoveation
{
    static TAutoConsoleVariable<int32> Mode(TEXT("gs.GorgeFoveation"), 0,
        TEXT("Gorge splats: 0 full, 1 wide protected cone, 2 aggressive, 3 medium."), ECVF_RenderThreadSafe);
    static TAutoConsoleVariable<int32> EyeTracking(TEXT("gs.FoveationEyeTracking"), 1,
        TEXT("Use valid tracked gaze in stereo. Zero uses head direction."), ECVF_RenderThreadSafe);

    // These samples and the trailing ray are only accessed on the render thread.
    static FVector GazeDirection = FVector::ZeroVector;
    static const FSceneInterface* GazeScene = nullptr;
    static uint32 GazeFrame = 0;
    static FVector TrailingDirection = FVector::ForwardVector;
    static const FSceneInterface* PreviousScene = nullptr;
    static uint32 PreviousFrame = 0;

    bool IsEnabled() { return Mode.GetValueOnRenderThread() != 0; }

    void SampleGaze(const FSceneViewFamily& Family)
    {
        if (!Mode.GetValueOnGameThread() || !EyeTracking.GetValueOnGameThread() ||
            Family.Views.IsEmpty() || !IStereoRendering::IsStereoEyeView(*Family.Views[0]) || Family.Views[0]->bIsSceneCapture) return;
        FEyeTrackerGazeData Gaze;
        FVector Direction = FVector::ZeroVector;
        if (UEyeTrackerFunctionLibrary::GetGazeData(Gaze) && Gaze.ConfidenceValue > 0 && !Gaze.GazeDirection.ContainsNaN())
            Direction = Gaze.GazeDirection.GetSafeNormal();
        ENQUEUE_RENDER_COMMAND(GorgeGazeSample)(
            [Direction, Scene = Family.Scene, Frame = Family.FrameNumber](FRHICommandListImmediate&)
            { GazeScene = Scene; GazeFrame = Frame; GazeDirection = Direction; });
    }

    FGaussianFoveationFocus GetFocus(const FSceneView& View)
    {
        const auto& Family = *View.Family;
        FVector Origin = View.ViewMatrices.GetViewOrigin();
        FVector Head = View.GetViewDirection();
        double Guard = 0;
        double Cant = 0;
        if (IStereoRendering::IsStereoEyeView(View))
        {
            FVector Origins = FVector::ZeroVector, Axes = FVector::ZeroVector;
            int32 Eyes = 0;
            for (const FSceneView* Eye : Family.Views)
            {
                if (!IStereoRendering::IsStereoEyeView(*Eye) || Eye->PlayerIndex != View.PlayerIndex) continue;
                Origins += Eye->ViewMatrices.GetViewOrigin();
                Axes += Eye->GetViewDirection();
                ++Eyes;
            }
            if (Eyes > 0) { Origin = Origins / Eyes; Head = Axes.GetSafeNormal(); }
            Guard = 4.0;
            for (const FSceneView* Eye : Family.Views)
            {
                if (!IStereoRendering::IsStereoEyeView(*Eye) || Eye->PlayerIndex != View.PlayerIndex) continue;
                Guard = FMath::Max(Guard, FVector::Dist(Origin, Eye->ViewMatrices.GetViewOrigin()));
                Cant = FMath::Max(Cant, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Head | Eye->GetViewDirection(), -1.0, 1.0))));
            }
        }
        const bool bGaze = EyeTracking.GetValueOnRenderThread() && IStereoRendering::IsStereoEyeView(View) &&
            GazeScene == Family.Scene && GazeFrame == Family.FrameNumber && !GazeDirection.IsNearlyZero();
        const FVector Direction = bGaze ? GazeDirection : Head;
        if (PreviousScene != Family.Scene || Family.FrameNumber - PreviousFrame > 1 || TrailingDirection.Equals(Direction, 1e-5))
            TrailingDirection = Direction;
        else if (Family.FrameNumber != PreviousFrame)
        {
            const float Alpha = 1.f - FMath::Exp(-Family.Time.GetDeltaRealTimeSeconds() / .08f);
            const FVector Blend = FMath::Lerp(TrailingDirection, Direction, Alpha).GetSafeNormal();
            TrailingDirection = Blend.IsNearlyZero() ? Direction : Blend;
        }
        PreviousFrame = Family.FrameNumber;
        PreviousScene = Family.Scene;
        double ConeScale = 1.0;
        if (!IStereoRendering::IsStereoEyeView(View))
        {
            const double Focal = View.ViewMatrices.GetProjectionNoAAMatrix().M[0][0];
            ConeScale = FMath::Min(1.0, FMath::Atan(1.0 / FMath::Max(Focal, .01)) / FMath::DegreesToRadians(45.0));
        }
        const int32 Level = Mode.GetValueOnRenderThread();
        const bool bMedium = Level == 3;
        const bool bAdaptive = Level == 2 || bMedium;
        // Interpolate cone and shoulder independently for tracked gaze or head pose.
        const double Amount = bMedium ? .5 : (bAdaptive ? 1.0 : 0.0);
        const double HalfAngle = FMath::Lerp(bGaze ? 17.0 : 25.0, bGaze ? 6.0 : 8.0, Amount);
        const double Inner = FMath::DegreesToRadians(HalfAngle * ConeScale + Cant);
        const double Outer = Inner + FMath::DegreesToRadians(FMath::Lerp(18.0,6.0,Amount) * ConeScale);
        return { FVector4f(FVector3f(Origin), Guard), FVector3f(Direction), FVector3f(TrailingDirection),
                 FVector4f(FMath::Cos(Inner), FMath::Sin(Inner), FMath::Cos(Outer), FMath::Sin(Outer)), bAdaptive, bMedium };
    }
}
