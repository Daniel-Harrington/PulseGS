#include "GaussianLayerReplay.h"
#include "GaussianSplatShaders.h"
#include "GaussianDataTypes.h"
#include "CommonRenderResources.h"
#include "PipelineStateCache.h"
#include "ProfilingDebugging/RealtimeGPUProfiler.h"
#include "RenderGraphUtils.h"
#include "RHIStaticStates.h"
#include "ShaderParameterUtils.h"

DECLARE_GPU_STAT_NAMED(GSReplay,TEXT("GSReplay"));

class FGaussianSaveDepthCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianSaveDepthCS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianSaveDepthCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, SceneZ)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, Snapshot)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
    END_SHADER_PARAMETER_STRUCT()
};
class FGaussianCompareDepthCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianCompareDepthCS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianCompareDepthCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, SceneZ)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, SavedOpaque)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, Changed)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
    END_SHADER_PARAMETER_STRUCT()
};
class FGaussianChooseDrawCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianChooseDrawCS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianChooseDrawCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<uint>, HasChanges)
        SHADER_PARAMETER_SRV(StructuredBuffer<uint>, VisibleParams)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, DrawArgs)
        SHADER_PARAMETER(uint32, QuadBatchSize)
    END_SHADER_PARAMETER_STRUCT()
};
class FGaussianReplayPS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianReplayPS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianReplayPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D, Layer)
        SHADER_PARAMETER_TEXTURE(Texture2D, LayerZ)
        SHADER_PARAMETER(FUintVector2, RectMin)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGaussianSaveDepthCS,"/Plugin/NanoGS/Private/LayerReplay.usf","SaveDepthCS",SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FGaussianCompareDepthCS,"/Plugin/NanoGS/Private/LayerReplay.usf","CompareCS",SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FGaussianChooseDrawCS,"/Plugin/NanoGS/Private/LayerReplay.usf","ChooseCS",SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FGaussianReplayPS,"/Plugin/NanoGS/Private/LayerReplay.usf","ReplayPS",SF_Pixel);

static FRDGTextureRef SaveEyeDepth(FRDGBuilder& Graph, FRDGTextureRef SceneZ, const FIntRect& Rect)
{
    auto Desc = FRDGTextureDesc::Create2D(Rect.Size(), PF_R32_FLOAT, FClearValueBinding::None,
        TexCreate_UAV | TexCreate_ShaderResource);
    auto* Z = Graph.CreateTexture(Desc,TEXT("GS.EyeDepth"));
    auto* P = Graph.AllocParameters<FGaussianSaveDepthCS::FParameters>();
    P->SceneZ = SceneZ;
    P->Snapshot = Graph.CreateUAV(Z);
    P->RectMin = FUintVector2(Rect.Min.X,Rect.Min.Y);
    P->RectSize = FUintVector2(Rect.Width(),Rect.Height());
    TShaderMapRef<FGaussianSaveDepthCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.SaveEyeDepth"),Shader,P,
        FComputeShaderUtils::GetGroupCount(Rect.Size(),FIntPoint(16,16)));
    return Z;
}

void FGaussianLayerReplay::Prepare(FRDGBuilder& Graph, FRDGTextureRef SceneZ, FGaussianDrawPass* Draw,
    FGaussianGlobalAccumulator& Source, const FIntRect& Rect)
{
    if (!Layer || !Opaque || !Depth)
    {
        Graph.QueueTextureExtraction(SaveEyeDepth(Graph,SceneZ,Rect), &Opaque);
        return;
    }
    // Compare every opaque depth bit on the GPU. A moving hand or any other
    // changed occluder selects the full sorted draw without a CPU readback.
    auto* Changed = Graph.CreateBuffer(FRDGBufferDesc::CreateBufferDesc(4,1),TEXT("GS.DepthChanged"));
    auto* P = Graph.AllocParameters<FGaussianCompareDepthCS::FParameters>();
    P->SceneZ = SceneZ;
    P->SavedOpaque = Graph.RegisterExternalTexture(Opaque);
    P->Changed = Graph.CreateUAV(Changed,PF_R32_UINT);
    P->RectMin = FUintVector2(Rect.Min.X,Rect.Min.Y);
    P->RectSize = FUintVector2(Rect.Width(),Rect.Height());
    AddClearUAVPass(Graph,P->Changed,0u);
    TShaderMapRef<FGaussianCompareDepthCS> Compare(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.CompareEyeDepth"),Compare,P,
        FComputeShaderUtils::GetGroupCount(Rect.Size(),FIntPoint(16,16)));

    Draw->ReplayArgs = Graph.CreateBuffer(FRDGBufferDesc::CreateIndirectDesc(14u),TEXT("GS.ReplayArgs"));
    Draw->SavedLayer = Graph.RegisterExternalTexture(Layer);
    Draw->SavedDepth = Graph.RegisterExternalTexture(Depth);
    auto* Q = Graph.AllocParameters<FGaussianChooseDrawCS::FParameters>();
    Q->HasChanges = Graph.CreateSRV(Changed,PF_R32_UINT);
    Q->VisibleParams = Source.GlobalSortParamsBufferSRV;
    Q->DrawArgs = Graph.CreateUAV(Draw->ReplayArgs,PF_R32_UINT);
    Q->QuadBatchSize = GaussianSplattingConstants::QuadsPerInstance;
    TShaderMapRef<FGaussianChooseDrawCS> Choose(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.ChooseDraw"),Choose,Q,FIntVector(1,1,1));
}

void FGaussianLayerReplay::Save(FRDGBuilder& Graph, FRDGTextureRef Color, FRDGTextureRef SceneZ, const FIntRect& Rect)
{
    Graph.QueueTextureExtraction(Color, &Layer);
    Graph.QueueTextureExtraction(SaveEyeDepth(Graph,SceneZ,Rect), &Depth);
}

void FGaussianLayerReplay::DrawLayer(FRHICommandListImmediate& Cmd, const FGaussianDrawPass& Draw, const FIntRect& Rect)
{
    RHI_BREADCRUMB_EVENT_STAT(Cmd,GSReplay,"GSReplay");
    TShaderMapRef<FGaussianSplatCompositeVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FGaussianReplayPS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FGraphicsPipelineStateInitializer State;
    Cmd.ApplyCachedRenderTargets(State);
    State.RasterizerState = TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
    State.DepthStencilState = TStaticDepthStencilState<true,CF_DepthNearOrEqual,
        true,CF_Always,SO_Keep,SO_Keep,SO_Replace,false,CF_Always,SO_Keep,SO_Keep,SO_Keep,0x08,0x08>::GetRHI();
    State.BlendState = TStaticBlendState<>::GetRHI();
    State.PrimitiveType = PT_TriangleList;
    State.BoundShaderState.VertexDeclarationRHI = GEmptyVertexDeclaration.VertexDeclarationRHI;
    State.BoundShaderState.VertexShaderRHI = VS.GetVertexShader();
    State.BoundShaderState.PixelShaderRHI = PS.GetPixelShader();
    SetGraphicsPipelineState(Cmd,State,0x08);
    Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
    FGaussianReplayPS::FParameters Params;
    Params.Layer = Draw.SavedLayer->GetRHI();
    Params.LayerZ = Draw.SavedDepth->GetRHI();
    Params.RectMin = FUintVector2(Rect.Min.X,Rect.Min.Y);
    SetShaderParameters(Cmd,PS,PS.GetPixelShader(),Params);
    Cmd.SetStreamSource(0,nullptr,0);
    Cmd.DrawPrimitiveIndirect(Draw.ReplayArgs->GetRHI(),10 * sizeof(uint32));
}

#include "GaussianMotion.inl"
