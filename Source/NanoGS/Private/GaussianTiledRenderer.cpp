#include "GaussianTiledRenderer.h"
#include "GaussianGlobalAccumulator.h"
#include "GaussianSplatRenderer.h"
#include "GaussianSplatShaders.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "ShaderParameterUtils.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "SceneRendering.h"
#include "PipelineStateCache.h"
#include "RHIStaticStates.h"
#include "CommonRenderResources.h"
#include "RHIGPUReadback.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/RealtimeGPUProfiler.h"

DECLARE_GPU_STAT_NAMED(GSTileBuild,TEXT("GSTileBuild"));
DECLARE_GPU_STAT_NAMED(GSTileRender,TEXT("GSTileRender"));

static TAutoConsoleVariable<int32> CVarTiled(TEXT("gs.TiledRenderer"),0,
    TEXT("0 standard (default), 1 reference tiled."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarTileStats(TEXT("gs.TileStats"),0,
    TEXT("Explicit diagnostic: count attempted/depth-passing/blended samples per pixel. Adds overhead; leave off for timings."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarTileMask(TEXT("gs.TileSubtiles"),0,
    TEXT("Experimental conservative 8x4 subtile mask. No discarded contributing samples."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarTileEdge(TEXT("gs.TileSize"),16,
    TEXT("Experimental tile edge in pixels: 8 or 16."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarTileReferences(TEXT("gs.TileMaxReferences"),16*1024*1024,
    TEXT("Bounded tile-list capacity. Overflow renders the complete view with the standard renderer."),ECVF_RenderThreadSafe);

BEGIN_SHADER_PARAMETER_STRUCT(FTileBuildParameters,)
    SHADER_PARAMETER_SRV(StructuredBuffer<FGaussianSplatViewData>,SourceView)
    SHADER_PARAMETER_SRV(StructuredBuffer<uint>,SourceIds)
    SHADER_PARAMETER_SRV(StructuredBuffer<uint>,SourceParams)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,LocalOffsets)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,GroupOffsets)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,TileKeys)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,TileIds)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,TileParams)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,TileArgs)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,FallbackArgs)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,Status)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint2>,Ranges)
    SHADER_PARAMETER(uint32,TileEdge)
    SHADER_PARAMETER(uint32,SourceCount)
    SHADER_PARAMETER(uint32,GroupCount)
    SHADER_PARAMETER(uint32,ReferenceCapacity)
    SHADER_PARAMETER(FUintVector2,ImageSize)
    SHADER_PARAMETER(FUintVector2,ImageMin)
    SHADER_PARAMETER(FUintVector2,TileGrid)
END_SHADER_PARAMETER_STRUCT()

#define TILE_BUILD_SHADER(Name,Entry) \
class Name : public FGlobalShader { \
    DECLARE_GLOBAL_SHADER(Name); SHADER_USE_PARAMETER_STRUCT(Name,FGlobalShader); \
    using FParameters=FTileBuildParameters; \
}; \
IMPLEMENT_GLOBAL_SHADER(Name,"/Plugin/NanoGS/Private/GaussianTiled.usf",Entry,SF_Compute);
TILE_BUILD_SHADER(FTileCountCS,"CountCS")
TILE_BUILD_SHADER(FTilePrefixCS,"PrefixCS")
TILE_BUILD_SHADER(FTileScatterCS,"ScatterCS")
TILE_BUILD_SHADER(FTileResetCS,"ResetRangesCS")
TILE_BUILD_SHADER(FTileRangesCS,"RangesCS")
TILE_BUILD_SHADER(FTileFinalizeCS,"FinalizeCS")
#undef TILE_BUILD_SHADER

class FTileRenderCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FTileRenderCS);
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM6); }
    SHADER_USE_PARAMETER_STRUCT(FTileRenderCS,FGlobalShader);
    class FEight : SHADER_PERMUTATION_BOOL("TILE_EIGHT");
    class FStats : SHADER_PERMUTATION_BOOL("TILE_STATS");
    class FMask : SHADER_PERMUTATION_BOOL("TILE_MASK");
    using FPermutationDomain=TShaderPermutationDomain<FEight,FStats,FMask>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_SRV(StructuredBuffer<FGaussianSplatViewData>,SourceView)
        SHADER_PARAMETER_SRV(StructuredBuffer<uint>,SourceIds)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,TileIds)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint2>,Ranges)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,Status)
        SHADER_PARAMETER_TEXTURE(Texture2D<float>,OpaqueDepth)
        SHADER_PARAMETER_UAV(RWTexture2D<float4>,OutputColor)
        SHADER_PARAMETER_UAV(RWTexture2D<float>,OutputDepth)
        SHADER_PARAMETER_UAV(RWTexture2D<float4>,OutputVelocity)
        SHADER_PARAMETER_UAV(RWTexture2D<uint4>,OutputSamples)
        SHADER_PARAMETER(FUintVector2,ImageSize)
        SHADER_PARAMETER(FUintVector2,ImageMin)
        SHADER_PARAMETER(FUintVector2,TileGrid)
        SHADER_PARAMETER(FMatrix44f,PrevTranslatedWorldToClip)
        SHADER_PARAMETER(FVector3f,PreViewTranslation)
        SHADER_PARAMETER(FVector3f,PrevPreViewTranslation)
    END_SHADER_PARAMETER_STRUCT()
    static void ModifyCompilationEnvironment(const FGlobalShaderPermutationParameters& P,FShaderCompilerEnvironment& E)
    {
        FGlobalShader::ModifyCompilationEnvironment(P,E);E.SetDefine(TEXT("TILE_RENDER"),1);
        E.SetDefine(TEXT("TILE_EDGE"),FPermutationDomain(P.PermutationId).Get<FEight>()?8:16);
    }
};
IMPLEMENT_GLOBAL_SHADER(FTileRenderCS,"/Plugin/NanoGS/Private/GaussianTiled.usf","RenderCS",SF_Compute);

class FTilePresentPS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FTilePresentPS);
    SHADER_USE_PARAMETER_STRUCT(FTilePresentPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D<float4>,TiledColor)
        SHADER_PARAMETER_TEXTURE(Texture2D<float>,TiledDepth)
        SHADER_PARAMETER_TEXTURE(Texture2D<float4>,TiledVelocity)
        SHADER_PARAMETER(FUintVector2,PresentMin)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FTilePresentPS,"/Plugin/NanoGS/Private/GaussianTiled.usf","PresentPS",SF_Pixel);

namespace
{
struct FTileBuffer
{
    FBufferRHIRef Buffer;
    FUnorderedAccessViewRHIRef UAV;
    FShaderResourceViewRHIRef SRV;
    void Allocate(FRHICommandListBase& Cmd,uint32 Count,uint32 Stride=4,bool Indirect=false)
    {
        auto Desc=FRHIBufferCreateDesc::Create(TEXT("GSTileBuffer"),Count*Stride,Stride,
            BUF_UnorderedAccess|BUF_ShaderResource|BUF_StructuredBuffer|(Indirect?BUF_DrawIndirect:BUF_None)).SetInitialState(ERHIAccess::UAVCompute);
        Buffer=Cmd.CreateBuffer(Desc);
        UAV=Cmd.CreateUnorderedAccessView(Buffer,FRHIViewDesc::CreateBufferUAV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(Stride));
        SRV=Cmd.CreateShaderResourceView(Buffer,FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(Stride));
    }
    void Barrier(FRHICommandListImmediate& Cmd,ERHIAccess Access=ERHIAccess::UAVCompute)
    { Cmd.Transition(FRHITransitionInfo(Buffer,ERHIAccess::Unknown,Access)); }
};
struct FTileState
{
    FTileBuffer Keys,KeysAlt,Ids,IdsAlt,Histogram,Digits,Params,Args;
    FTileBuffer Local,Groups,Fallback,Status,Ranges;
    FGaussianGlobalAccumulator Sort;
    uint32 SourceCapacity=0,ReferenceCapacity=0,RangeCapacity=0,Edge=16,Count=0;
    bool Prepared=false;
    FMatrix44f PrevMatrix=FMatrix44f::Identity;
    FVector3f PrevTranslation=FVector3f::ZeroVector,Translation=FVector3f::ZeroVector;
    ~FTileState(){Sort.Release();}
    void Ensure(FRHICommandListImmediate& Cmd,uint32 Sources,uint32 References,uint32 Tiles)
    {
        if(References!=ReferenceCapacity)
        {
            Sort.Release();
            Keys.Allocate(Cmd,References);KeysAlt.Allocate(Cmd,References);
            Ids.Allocate(Cmd,References);IdsAlt.Allocate(Cmd,References);
            Histogram.Allocate(Cmd,256*FMath::DivideAndRoundUp(References,1024u));Digits.Allocate(Cmd,256);
            Params.Allocate(Cmd,2);Args.Allocate(Cmd,3,4,true);
            Sort.GlobalSortDistanceBuffer=Keys.Buffer;Sort.GlobalSortDistanceBufferUAV=Keys.UAV;
            Sort.GlobalSortDistanceBufferAlt=KeysAlt.Buffer;Sort.GlobalSortDistanceBufferAltUAV=KeysAlt.UAV;
            Sort.GlobalSortKeysBuffer=Ids.Buffer;Sort.GlobalSortKeysBufferUAV=Ids.UAV;Sort.GlobalSortKeysBufferSRV=Ids.SRV;
            Sort.GlobalSortKeysBufferAlt=IdsAlt.Buffer;Sort.GlobalSortKeysBufferAltUAV=IdsAlt.UAV;
            Sort.GlobalRadixHistogramBuffer=Histogram.Buffer;Sort.GlobalRadixHistogramBufferUAV=Histogram.UAV;
            Sort.GlobalRadixDigitOffsetBuffer=Digits.Buffer;Sort.GlobalRadixDigitOffsetBufferUAV=Digits.UAV;
            Sort.GlobalSortParamsBuffer=Params.Buffer;Sort.GlobalSortParamsBufferSRV=Params.SRV;Sort.GlobalSortParamsBufferUAV=Params.UAV;
            Sort.GlobalSortIndirectArgsGlobalBuffer=Args.Buffer;
            ReferenceCapacity=References;
        }
        if(Sources>SourceCapacity)
        {
            Local.Allocate(Cmd,Sources);Groups.Allocate(Cmd,FMath::DivideAndRoundUp(Sources,1024u));
            SourceCapacity=Sources;
        }
        if(Tiles>RangeCapacity){Ranges.Allocate(Cmd,Tiles,8);RangeCapacity=Tiles;}
        if(!Fallback.Buffer){Fallback.Allocate(Cmd,5,4,true);Status.Allocate(Cmd,3);}
    }
};
TUniquePtr<FTileState> TileStateStorage;

template<typename T>void Dispatch(FRHICommandListImmediate& Cmd,const FTileBuildParameters& P,FIntVector Groups)
{
    TShaderMapRef<T> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    SetComputePipelineState(Cmd,Shader.GetComputeShader());SetShaderParameters(Cmd,Shader,Shader.GetComputeShader(),P);
    Cmd.DispatchComputeShader(Groups.X,Groups.Y,Groups.Z);UnsetShaderUAVs(Cmd,Shader,Shader.GetComputeShader());
}

BEGIN_SHADER_PARAMETER_STRUCT(FTileComputePass,)
    RDG_TEXTURE_ACCESS(Preparation,ERHIAccess::SRVCompute)
    RDG_TEXTURE_ACCESS(SceneDepth,ERHIAccess::SRVCompute)
    SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>,Color)
    SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>,Depth)
    SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>,Velocity)
    SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<uint4>,Samples)
END_SHADER_PARAMETER_STRUCT()
BEGIN_SHADER_PARAMETER_STRUCT(FTilePresentPass,)
    RDG_TEXTURE_ACCESS(Color,ERHIAccess::SRVGraphics)
    RDG_TEXTURE_ACCESS(Depth,ERHIAccess::SRVGraphics)
    RDG_TEXTURE_ACCESS(Velocity,ERHIAccess::SRVGraphics)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()
}

bool FGaussianTiledRenderer::IsEnabled(){return CVarTiled.GetValueOnRenderThread()==1;}
void FGaussianTiledRenderer::BeginView(){if(TileStateStorage)TileStateStorage->Prepared=false;}
FRHIBuffer* FGaussianTiledRenderer::GetFallbackArgs(){return TileStateStorage&&TileStateStorage->Prepared?TileStateStorage->Fallback.Buffer.GetReference():nullptr;}

void FGaussianTiledRenderer::Prepare(FRHICommandListImmediate& Cmd,const FSceneView& View,FGaussianGlobalAccumulator* Source,uint32 Count)
{
    RHI_BREADCRUMB_EVENT_STAT(Cmd,GSTileBuild,"GSTileBuild");
    const auto& Rect=static_cast<const FViewInfo&>(View).ViewRect;
    const uint32 Edge=CVarTileEdge.GetValueOnRenderThread()==8?8:16;
    const FUintVector2 Grid(FMath::DivideAndRoundUp(uint32(Rect.Width()),Edge),FMath::DivideAndRoundUp(uint32(Rect.Height()),Edge));
    if(!TileStateStorage)TileStateStorage=MakeUnique<FTileState>();
    auto& S=*TileStateStorage;S.Edge=Edge;S.Count=Count;S.Ensure(Cmd,Count,FMath::Clamp(CVarTileReferences.GetValueOnRenderThread(),256,32*1024*1024),Grid.X*Grid.Y);
    const FMatrix Current=View.ViewMatrices.GetTranslatedViewMatrix()*View.ViewMatrices.GetProjectionNoAAMatrix();
    S.PrevMatrix=FMatrix44f(Current);S.Translation=FVector3f(View.ViewMatrices.GetPreViewTranslation());S.PrevTranslation=S.Translation;
    if(auto* Previous=Source->PrevFrameDataPerView.Find(View.State); Previous && !View.bCameraCut)
    {S.PrevMatrix=FMatrix44f(Previous->TranslatedViewProjectionMatrix);S.PrevTranslation=FVector3f(Previous->PreViewTranslation);}
    FTileBuildParameters P;
    P.SourceView=Source->GlobalViewDataBufferSRV;P.SourceIds=Source->GlobalSortKeysBufferSRV;P.SourceParams=Source->GlobalSortParamsBufferSRV;
    P.LocalOffsets=S.Local.UAV;P.GroupOffsets=S.Groups.UAV;P.TileKeys=S.Keys.UAV;P.TileIds=S.Ids.UAV;
    P.TileParams=S.Params.UAV;P.TileArgs=S.Args.UAV;P.FallbackArgs=S.Fallback.UAV;P.Status=S.Status.UAV;P.Ranges=S.Ranges.UAV;
    P.TileEdge=Edge;P.SourceCount=Count;P.GroupCount=FMath::DivideAndRoundUp(Count,1024u);P.ReferenceCapacity=S.ReferenceCapacity;
    P.ImageSize=FUintVector2(Rect.Width(),Rect.Height());P.ImageMin=FUintVector2(Rect.Min.X,Rect.Min.Y);P.TileGrid=Grid;
    Cmd.Transition(FRHITransitionInfo(Source->GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
    Cmd.Transition(FRHITransitionInfo(Source->GlobalSortKeysBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
    S.Local.Barrier(Cmd);S.Groups.Barrier(Cmd);S.Params.Barrier(Cmd);S.Args.Barrier(Cmd);S.Fallback.Barrier(Cmd);S.Status.Barrier(Cmd);
    Dispatch<FTileCountCS>(Cmd,P,FIntVector(P.GroupCount,1,1));S.Groups.Barrier(Cmd);S.Local.Barrier(Cmd);
    Dispatch<FTilePrefixCS>(Cmd,P,FIntVector(1,1,1));S.Groups.Barrier(Cmd);S.Status.Barrier(Cmd);S.Params.Barrier(Cmd);
    S.Keys.Barrier(Cmd);S.Ids.Barrier(Cmd);
    Dispatch<FTileScatterCS>(Cmd,P,FIntVector(FMath::DivideAndRoundUp(Count,256u),1,1));S.Keys.Barrier(Cmd);S.Ids.Barrier(Cmd);
    S.Params.Barrier(Cmd,ERHIAccess::SRVCompute);S.Args.Barrier(Cmd,ERHIAccess::IndirectArgs);
    FGaussianSplatRenderer::DispatchRadixSortGlobalIndirect(Cmd,&S.Sort,Grid.X*Grid.Y<=65536?2:4);
    S.Keys.Barrier(Cmd);S.Ids.Barrier(Cmd);S.Params.Barrier(Cmd);S.Ranges.Barrier(Cmd);
    Dispatch<FTileResetCS>(Cmd,P,FIntVector(FMath::DivideAndRoundUp(Grid.X*Grid.Y,256u),1,1));S.Ranges.Barrier(Cmd);
    TShaderMapRef<FTileRangesCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    SetComputePipelineState(Cmd,Shader.GetComputeShader());SetShaderParameters(Cmd,Shader,Shader.GetComputeShader(),P);
    Cmd.DispatchIndirectComputeShader(S.Args.Buffer,0);UnsetShaderUAVs(Cmd,Shader,Shader.GetComputeShader());
    S.Ranges.Barrier(Cmd);S.Status.Barrier(Cmd);S.Fallback.Barrier(Cmd);
    Dispatch<FTileFinalizeCS>(Cmd,P,FIntVector(1,1,1));S.Status.Barrier(Cmd);
    S.Fallback.Barrier(Cmd,ERHIAccess::IndirectArgs);S.Prepared=true;
}

FRDGTextureRef FGaussianTiledRenderer::AddRenderPasses(FRDGBuilder& Graph,const FSceneView& View,FGaussianGlobalAccumulator* Source,
    FRDGTextureRef Intermediate,FRDGTextureRef Depth,FRDGTextureRef Velocity)
{
    const FIntRect Rect=static_cast<const FViewInfo&>(View).ViewRect;
    auto MakeTexture=[&](EPixelFormat Format,const TCHAR* Name)
    {
        return Graph.CreateTexture(FRDGTextureDesc::Create2D(Rect.Size(),Format,FClearValueBinding::None,TexCreate_UAV|TexCreate_ShaderResource),Name);
    };
    const bool Stats=CVarTileStats.GetValueOnRenderThread()!=0;
    auto Samples=Stats?MakeTexture(PF_R32G32B32A32_UINT,TEXT("GSTileSampleCounts")):nullptr;
    auto Color=MakeTexture(PF_FloatRGBA,TEXT("GSTileColor"));auto Z=MakeTexture(PF_R32_FLOAT,TEXT("GSTileDepth"));
    auto V=MakeTexture(PF_FloatRGBA,TEXT("GSTileVelocity"));
    auto* C=Graph.AllocParameters<FTileComputePass>();C->Preparation=Intermediate;C->SceneDepth=Depth;
    C->Color=Graph.CreateUAV(Color);C->Depth=Graph.CreateUAV(Z);C->Velocity=Graph.CreateUAV(V);C->Samples=Samples?Graph.CreateUAV(Samples):nullptr;
    Graph.AddPass(RDG_EVENT_NAME("GaussianTiles_SharedPixelRender"),C,ERDGPassFlags::Compute,
        [C,Rect,Source,Stats](FRHICommandListImmediate& Cmd)
    {
        RHI_BREADCRUMB_EVENT_STAT(Cmd,GSTileRender,"GSTileRender");
        if(!TileStateStorage || !TileStateStorage->Prepared){Cmd.ClearUAVFloat(C->Color->GetRHI(),FVector4f(0,0,0,0));if(C->Samples)Cmd.ClearUAVUint(C->Samples->GetRHI(),FUintVector4(0,0,0,0));return;}
        auto& S=*TileStateStorage;
        Cmd.Transition(FRHITransitionInfo(Source->GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
        Cmd.Transition(FRHITransitionInfo(Source->GlobalSortKeysBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
        S.Ids.Barrier(Cmd);S.Ranges.Barrier(Cmd);S.Status.Barrier(Cmd);
        FTileRenderCS::FParameters P;
        P.SourceView=Source->GlobalViewDataBufferSRV;P.SourceIds=Source->GlobalSortKeysBufferSRV;P.TileIds=S.Ids.UAV;P.Ranges=S.Ranges.UAV;P.Status=S.Status.UAV;
        P.OpaqueDepth=C->SceneDepth->GetRHI();P.OutputColor=C->Color->GetRHI();P.OutputDepth=C->Depth->GetRHI();P.OutputVelocity=C->Velocity->GetRHI();P.OutputSamples=C->Samples?C->Samples->GetRHI():nullptr;
        P.ImageSize=FUintVector2(Rect.Width(),Rect.Height());P.ImageMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
        P.TileGrid=FUintVector2(FMath::DivideAndRoundUp(uint32(Rect.Width()),S.Edge),FMath::DivideAndRoundUp(uint32(Rect.Height()),S.Edge));
        P.PrevTranslatedWorldToClip=S.PrevMatrix;P.PreViewTranslation=S.Translation;P.PrevPreViewTranslation=S.PrevTranslation;
        FTileRenderCS::FPermutationDomain Permutation;Permutation.Set<FTileRenderCS::FEight>(S.Edge==8);Permutation.Set<FTileRenderCS::FStats>(Stats);Permutation.Set<FTileRenderCS::FMask>(S.Edge==16 && S.Count<=0x01000000u && CVarTileMask.GetValueOnRenderThread()!=0);
        TShaderMapRef<FTileRenderCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel),Permutation);
        SetComputePipelineState(Cmd,Shader.GetComputeShader());SetShaderParameters(Cmd,Shader,Shader.GetComputeShader(),P);
        Cmd.DispatchComputeShader(P.TileGrid.X,P.TileGrid.Y,1);UnsetShaderUAVs(Cmd,Shader,Shader.GetComputeShader());
    });
    auto* P=Graph.AllocParameters<FTilePresentPass>();P->Color=Color;P->Depth=Z;P->Velocity=V;
    P->RenderTargets[0]=FRenderTargetBinding(Intermediate,ERenderTargetLoadAction::ELoad);
    if(Velocity)P->RenderTargets[1]=FRenderTargetBinding(Velocity,ERenderTargetLoadAction::ELoad);
    P->RenderTargets.DepthStencil=FDepthStencilBinding(Depth,ERenderTargetLoadAction::ELoad,ERenderTargetLoadAction::ELoad,FExclusiveDepthStencil::DepthWrite_StencilWrite);
    Graph.AddPass(RDG_EVENT_NAME("GaussianTiles_PresentColorDepthVelocity"),P,ERDGPassFlags::Raster,[P,Rect](FRHICommandListImmediate& Cmd)
    {
        TShaderMapRef<FGaussianSplatCompositeVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));TShaderMapRef<FTilePresentPS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FGraphicsPipelineStateInitializer Pipeline;Cmd.ApplyCachedRenderTargets(Pipeline);
        Pipeline.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
        Pipeline.DepthStencilState=TStaticDepthStencilState<true,CF_DepthNearOrEqual,true,CF_Always,SO_Keep,SO_Keep,SO_Replace,false,CF_Always,SO_Keep,SO_Keep,SO_Keep,0x08,0x08>::GetRHI();
        Pipeline.BlendState=TStaticBlendState<CW_RGBA,BO_Add,BF_One,BF_Zero,BO_Add,BF_One,BF_Zero,CW_RGBA,BO_Add,BF_One,BF_Zero,BO_Add,BF_One,BF_Zero>::GetRHI();
        Pipeline.PrimitiveType=PT_TriangleList;Pipeline.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
        Pipeline.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();Pipeline.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
        SetGraphicsPipelineState(Cmd,Pipeline,0x08);Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
        FTilePresentPS::FParameters Params;Params.TiledColor=P->Color->GetRHI();Params.TiledDepth=P->Depth->GetRHI();Params.TiledVelocity=P->Velocity->GetRHI();Params.PresentMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
        SetShaderParameters(Cmd,PS,PS.GetPixelShader(),Params);Cmd.SetStreamSource(0,nullptr,0);Cmd.DrawPrimitive(0,1,1);
    });
    return Samples;
}

void FGaussianTiledRenderer::Release(){TileStateStorage.Reset();}

bool FGaussianTiledRenderer::CaptureStats(FRHICommandListImmediate& Cmd,const FString& Tag)
{
#if !UE_BUILD_SHIPPING
    if(!IsEnabled() || !TileStateStorage || !TileStateStorage->Prepared) return false;
    auto& S=*TileStateStorage;
    FRHIGPUBufferReadback Readback(TEXT("GSTileStatus"));
    S.Status.Barrier(Cmd,ERHIAccess::CopySrc);Readback.EnqueueCopy(Cmd,S.Status.Buffer,12);
    Cmd.SubmitCommandsAndFlushGPU();Cmd.BlockUntilGPUIdle();
    const uint32* Data=static_cast<const uint32*>(Readback.Lock(12));
    const FString Json=FString::Printf(TEXT("{\"fallback\":%u,\"references\":%u,\"capacity\":%u,\"order_errors\":%u,\"tile_size\":%u}"),Data[0],Data[1],S.ReferenceCapacity,Data[2],S.Edge);
    const bool Used=Data[0]==0;Readback.Unlock();
    FFileHelper::SaveStringToFile(Json,*(FPaths::ProjectDir()/TEXT("Reports/RenderValidation")/(Tag+TEXT(".tiles.json"))));
    return Used;
#else
    return false;
#endif
}
