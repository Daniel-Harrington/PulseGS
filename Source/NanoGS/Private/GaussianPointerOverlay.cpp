#include "GaussianPointerOverlay.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "ShaderParameterUtils.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "PipelineStateCache.h"
#include "CommonRenderResources.h"
#include "SceneView.h"
#include "SceneRendering.h"

namespace
{
    // Render-thread-owned. Submit transfers a bounded snapshot, without locks
    // or GPU readbacks. No pass is drawn when annotations and beam are absent.
    const FSceneInterface* PointerScene = nullptr;
    TArray<FGaussianPointerMark> PointerMarks;
    FVector BeamA, BeamB;
    bool bDrawBeam = false;
}

class FGaussianPointerVS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianPointerVS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianPointerVS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_ARRAY(FVector4f, PointerCorners, [388])
        SHADER_PARAMETER_ARRAY(FVector4f, PointerParams, [97])
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5); }
};
class FGaussianPointerPS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianPointerPS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianPointerPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D, PointerSplatMask)
        SHADER_PARAMETER_TEXTURE(Texture2D, PointerSceneDepth)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5); }
};
IMPLEMENT_GLOBAL_SHADER(FGaussianPointerVS,"/Plugin/NanoGS/Private/GaussianPointerOverlay.usf","MainVS",SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FGaussianPointerPS,"/Plugin/NanoGS/Private/GaussianPointerOverlay.usf","MainPS",SF_Pixel);

void FGaussianPointerOverlay::Submit(const FSceneInterface* Scene,TArray<FGaussianPointerMark> Marks,FVector Start,FVector End,bool bBeam)
{
    if (Marks.Num()>MaxMarks) Marks.SetNum(MaxMarks);
    ENQUEUE_RENDER_COMMAND(ArcticPointerSnapshot)([Scene,Marks=MoveTemp(Marks),Start,End,bBeam](FRHICommandListImmediate&) mutable
    { PointerScene=Scene;PointerMarks=MoveTemp(Marks);BeamA=Start;BeamB=End;bDrawBeam=bBeam; });
}

bool FGaussianPointerOverlay::NeedsMask(const FSceneView& View)
{
    return (bDrawBeam || !PointerMarks.IsEmpty()) && View.Family && PointerScene==View.Family->Scene;
}

void FGaussianPointerOverlay::Draw(FRHICommandListImmediate& RHICmdList,const FSceneView& View,FRHITexture* Mask,FRHITexture* Depth)
{
    static bool bReported=false;
    if(PointerMarks.IsEmpty())bReported=false;
    if(!bReported && !PointerMarks.IsEmpty())
    {
        bReported=true;
        UE_LOG(LogTemp,Display,TEXT("ARCTIC_POINTER_RENDER Marks=%d SceneMatches=%d Mask=%d Depth=%d"),PointerMarks.Num(),View.Family && PointerScene==View.Family->Scene,Mask!=nullptr,Depth!=nullptr);
    }
    if ((!bDrawBeam && PointerMarks.IsEmpty()) || !View.Family || PointerScene!=View.Family->Scene || !Mask || !Depth) return;
    SCOPED_DRAW_EVENT(RHICmdList,ArcticTemporaryPointer);
    TShaderMapRef<FGaussianPointerVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FGaussianPointerPS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FGaussianPointerVS::FParameters VP = {};
    const FMatrix Matrix=View.ViewMatrices.GetViewProjectionMatrix();
    const FVector Eye=View.ViewMatrices.GetViewOrigin();
    int32 Count=0;
    const auto AddQuad=[&](const FVector& A,const FVector& B,const FVector& C,const FVector& D,float Opacity,bool bBeam,float Aspect)
    {
        if(Count>=97)return;
        const FVector Points[]={A,B,C,D};FVector4f Clip[4];
        for(int32 I=0;I<4;++I){const FVector4 P=Matrix.TransformFVector4(FVector4(Points[I],1));if(P.W<.1)return;Clip[I]=FVector4f(P);}
        for(int32 I=0;I<4;++I)VP.PointerCorners[Count*4+I]=Clip[I];
        VP.PointerParams[Count]=FVector4f(Opacity,bBeam?1.f:0.f,Aspect,0);++Count;
    };
    for(const FGaussianPointerMark& M:PointerMarks)
    {
        if(M.Opacity<=.001f || FVector::DotProduct(M.Normal,Eye-M.Center)<=0)continue;
        FVector U,V;const FVector Along=FVector::VectorPlaneProject(M.Center-M.Tail,M.Normal);
        const float HalfLength=Along.Size()*.5f;
        if(HalfLength>.01f){U=Along.GetSafeNormal();V=FVector::CrossProduct(M.Normal,U).GetSafeNormal();}
        else M.Normal.FindBestAxisVectors(U,V);
        U*=HalfLength+M.Radius;V*=M.Radius;
        const FVector Center=(M.Center+M.Tail)*.5f+M.Normal*1.5f;
        AddQuad(Center-U-V,Center+U-V,Center-U+V,Center+U+V,M.Opacity,false,(HalfLength+M.Radius)/M.Radius);
    }
    if(bDrawBeam)
    {
        const FVector Along=(BeamB-BeamA).GetSafeNormal();
        const FVector Side=FVector::CrossProduct(Along,(Eye-(BeamA+BeamB)*.5f).GetSafeNormal()).GetSafeNormal()*.10f;
        AddQuad(BeamA-Side,BeamA+Side,BeamB-Side,BeamB+Side,.48f,true,1.f);
    }
    if(!Count)return;
    FGraphicsPipelineStateInitializer State;RHICmdList.ApplyCachedRenderTargets(State);
    State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
    State.DepthStencilState=TStaticDepthStencilState<false,CF_Always>::GetRHI();
    State.BlendState=TStaticBlendState<CW_RGB,BO_Add,BF_One,BF_InverseSourceAlpha>::GetRHI();
    State.PrimitiveType=PT_TriangleList;
    State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
    State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
    SetGraphicsPipelineState(RHICmdList,State,0);
    const FIntRect Rect=static_cast<const FViewInfo&>(View).ViewRect;
    RHICmdList.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
    SetShaderParameters(RHICmdList,VS,VS.GetVertexShader(),VP);
    FGaussianPointerPS::FParameters PP;PP.PointerSplatMask=Mask;PP.PointerSceneDepth=Depth;
    SetShaderParameters(RHICmdList,PS,PS.GetPixelShader(),PP);
    RHICmdList.SetStreamSource(0,nullptr,0);RHICmdList.DrawPrimitive(0,2,Count);
}
