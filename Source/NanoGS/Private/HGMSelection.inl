// Invoked inside the NanoGS draw pass before projection. The two tree levels
// share one persistent state buffer, with fine nodes first and roots last.
#include "StereoRendering.h"
#include "HGMFit.h"

class FHGMSelectCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FHGMSelectCS);
    SHADER_USE_PARAMETER_STRUCT(FHGMSelectCS, FGlobalShader);
    class FBlocks : SHADER_PERMUTATION_BOOL("HGM_BLOCKS");
    using FPermutationDomain=TShaderPermutationDomain<FBlocks>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D<float>,BlockDepth)
        SHADER_PARAMETER(FVector4f,BlockScreen)
        SHADER_PARAMETER(FVector4f,BlockProjection)
        SHADER_PARAMETER_SRV(ByteAddressBuffer, Tree)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<float2>, History)
        SHADER_PARAMETER(FMatrix44f, Model)
        SHADER_PARAMETER(FMatrix44f, LClip)
        SHADER_PARAMETER(FMatrix44f, RClip)
        SHADER_PARAMETER(FVector4f, LPlanes)
        SHADER_PARAMETER(FVector4f, RPlanes)
        SHADER_PARAMETER(FVector4f, LeftOrigin)
        SHADER_PARAMETER(FVector4f, RightOrigin)
        SHADER_PARAMETER(FVector4f, Limits)
        SHADER_PARAMETER(FVector4f, ScaleFocal)
        SHADER_PARAMETER(uint32, Leaves)
        SHADER_PARAMETER(uint32, RootPass)
        SHADER_PARAMETER(uint32, FitMode)
        SHADER_PARAMETER(uint32, ResetHistory)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P)
    {
        return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5);
    }
};
IMPLEMENT_GLOBAL_SHADER(FHGMSelectCS,"/Plugin/NanoGS/Private/HGMSelect.usf","MainCS",SF_Compute);

static uint32 SelectHGM(FRHICommandListImmediate& Cmd, const FSceneView& View,
                      FGaussianSplatGPUResources& Res, const FMatrix& Model, float Scale,
                      const FVector4f& Limits, bool bNearCone, FRHITexture* BlockDepth, bool bGuard)
{
    const auto& Eyes = View.Family->Views;
    const bool Stereo = IStereoRendering::IsStereoEyeView(View) && Eyes.Num()==2 &&
        Eyes[0]->bIsViewInfo && Eyes[1]->bIsViewInfo;
    auto Setup = [bGuard](const FSceneView& Eye, FMatrix44f& Clip, FVector4f& Sides)
    {
        const auto& M = Eye.ViewMatrices;
        FMatrix VP = M.GetViewMatrix() * M.GetProjectionNoAAMatrix();
        if(bGuard) VP=PulseProjection(VP,static_cast<const FViewInfo&>(Eye).ViewRect.Size());
        Clip = FMatrix44f(VP);
        const FVector W = VP.GetColumn(3), X = VP.GetColumn(0), Y = VP.GetColumn(1);
        Sides = FVector4f((W+X).Size(), (W-X).Size(), (W+Y).Size(), (W-Y).Size());
        const FIntRect Rect = static_cast<const FViewInfo&>(Eye).ViewRect;
        return float(.5 * FMath::Max(Rect.Width()*FMath::Abs(M.GetProjectionMatrix().M[0][0]),
                                     Rect.Height()*FMath::Abs(M.GetProjectionMatrix().M[1][1])));
    };
    FHGMSelectCS::FParameters P{};
    P.Model = FMatrix44f(Model);
    P.Limits = Limits;
    P.FitMode = !GSSeven() && !Res.bHGMLegacy && Limits.X==12.f && Limits.Y==0.f ? HGMFitMode() : 0u;
    if(GSVariant(4) && !Res.bHGMLegacy && Limits.X==3.f && bNearCone) P.FitMode=5;
    const FSceneView& L = Stereo ? *Eyes[0] : View;
    const FSceneView& R = Stereo ? *Eyes[1] : View;
    const float Left = Setup(L, P.LClip, P.LPlanes);
    const float Right = Setup(R, P.RClip, P.RPlanes);
    // Clip W is axial distance only for a perspective projection.
    const bool bCone = bNearCone && L.IsPerspectiveProjection() && R.IsPerspectiveProjection();
    P.LeftOrigin = FVector4f(FVector3f(L.ViewMatrices.GetViewOrigin()), bCone ? 1.f : 0.f);
    P.RightOrigin = FVector4f(FVector3f(R.ViewMatrices.GetViewOrigin()), 0.f);
    const float MaxScale = Model.GetMaximumAxisScale();
    P.ScaleFocal = FVector4f(MaxScale, MaxScale*FMath::Max(1.f,Scale), Left, Right);
    P.Tree = Res.HGMTree;
    P.History = Res.HGMStateUAV;
    P.Leaves = Res.GetSplatCount();
    P.ResetHistory = Res.bHGMReset;
    Res.bHGMReset = false;
    const uint32 Fine = (P.Leaves + 3) / 4;
    FHGMSelectCS::FPermutationDomain Perm;
    Perm.Set<FHGMSelectCS::FBlocks>(BlockDepth && Stereo);
    if (BlockDepth && Stereo)
    {
        auto Size=static_cast<const FViewInfo&>(L).ViewRect.Size();
        if(bGuard) Size+=PulseBorder()*2;
        P.BlockDepth=BlockDepth;
        const bool Flow=GSFlow() && Size.Y>=96;
        const int Edge=Flow?8:16;
        P.BlockScreen=FVector4f(Size.X,Size.Y,(Size.X+Edge-1)/Edge,(Size.Y+Edge-1)/Edge);
        auto PL=L.ViewMatrices.GetProjectionNoAAMatrix(), PR=R.ViewMatrices.GetProjectionNoAAMatrix();
        P.BlockProjection=FVector4f(PL.M[2][2],PL.M[3][2],PR.M[2][2],PR.M[3][2]);
    }
    TShaderMapRef<FHGMSelectCS> CS(GetGlobalShaderMap(GMaxRHIFeatureLevel),Perm);
    Cmd.Transition(FRHITransitionInfo(Res.HGMState, ERHIAccess::Unknown, ERHIAccess::UAVCompute));
    const bool Middle=P.FitMode && P.FitMode!=5;
    for (int32 Level = Middle ? 2 : 1; Level >= 0; --Level)
    {
        if (Level != (Middle ? 2 : 1)) Cmd.Transition(FRHITransitionInfo(Res.HGMState,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
        // 1 = 64 leaves, 2 = 16 leaves, 0 = four leaves.
        P.RootPass = Middle ? (Level==2 ? 1 : Level==1 ? 2 : 0) : Level;
        const uint32 Count = P.RootPass==1 ? (Fine+15)/16 : P.RootPass==2 ? (Fine+3)/4 : Fine;
        SetComputePipelineState(Cmd,CS.GetComputeShader());
        SetShaderParameters(Cmd,CS,CS.GetComputeShader(),P);
        Cmd.DispatchComputeShader((Count+255)/256,1,1);
        UnsetShaderUAVs(Cmd,CS,CS.GetComputeShader());
    }
    Cmd.Transition(FRHITransitionInfo(Res.HGMState,ERHIAccess::UAVCompute,ERHIAccess::SRVCompute));
    return P.FitMode;
}
