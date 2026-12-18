#include "GaussianSplatRenderer.h"
#include "ProfilingDebugging/RealtimeGPUProfiler.h"
DECLARE_GPU_STAT_NAMED(GSVisibility,TEXT("GSVisibility"));

#include "GaussianGlobalAccumulator.h"
#include "GaussianDataTypes.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "ShaderParameterUtils.h"
#include "RHICommandList.h"
#include "PipelineStateCache.h"

BEGIN_SHADER_PARAMETER_STRUCT(FDenseVisibilityParameters,)
    SHADER_PARAMETER_SRV(StructuredBuffer<FGaussianSplatViewData>,DenseViewData)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,CandidateKeys)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseTileOffsets)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseDistances)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseIds)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseSortParams)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseSortArgs)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,CopyArgs)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>,DenseDrawArgs)
    SHADER_PARAMETER(uint32,DenseCount)
    SHADER_PARAMETER(uint32,DenseTiles)
    SHADER_PARAMETER(uint32,QuadBatchSize)
END_SHADER_PARAMETER_STRUCT()

#define DENSE_SHADER(Name,Entry) \
class Name:public FGlobalShader { \
    DECLARE_GLOBAL_SHADER(Name);SHADER_USE_PARAMETER_STRUCT(Name,FGlobalShader); \
    using FParameters=FDenseVisibilityParameters; \
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P){return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5);} \
}; \
IMPLEMENT_GLOBAL_SHADER(Name,"/Plugin/NanoGS/Private/DenseVisibility.usf",Entry,SF_Compute);
DENSE_SHADER(FDenseVisibilityPrepareCS,"PrepareCS")
DENSE_SHADER(FDenseVisibilityCountCS,"CountCS")
DENSE_SHADER(FDenseVisibilityPrefixCS,"PrefixCS")
DENSE_SHADER(FDenseVisibilityScatterCS,"ScatterCS")
#undef DENSE_SHADER

void FGaussianSplatRenderer::DispatchDenseVisibility(FRHICommandListImmediate& RHICmdList,FGaussianGlobalAccumulator* A,uint32 Count,bool bKeysReady)
{
	RHI_BREADCRUMB_EVENT_STAT(RHICmdList,GSVisibility,"GSVisibility");
    SCOPED_DRAW_EVENT(RHICmdList,GaussianDenseVisibility);
    A->EnsureCompactionBuffersAllocated(RHICmdList);
    const uint32 Tiles=FMath::DivideAndRoundUp(Count,1024u);
    if(!A->DenseTileOffsetsBuffer.IsValid() || A->DenseTileCapacity<Tiles)
    {
        A->DenseTileOffsetsBufferUAV.SafeRelease();A->DenseTileOffsetsBuffer.SafeRelease();
        FRHIBufferCreateDesc Desc=FRHIBufferCreateDesc::Create(TEXT("DenseTileOffsets"),FMath::Max(1u,Tiles)*4,4,BUF_UnorderedAccess|BUF_StructuredBuffer).SetInitialState(ERHIAccess::UAVCompute);
        A->DenseTileOffsetsBuffer=RHICmdList.CreateBuffer(Desc);
        A->DenseTileOffsetsBufferUAV=RHICmdList.CreateUnorderedAccessView(A->DenseTileOffsetsBuffer,FRHIViewDesc::CreateBufferUAV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(4));
        A->DenseTileCapacity=Tiles;
    }
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
    FBufferRHIRef Outputs[]={A->DenseTileOffsetsBuffer,A->GlobalSortDistanceBuffer,A->GlobalSortKeysBuffer,A->GlobalSortParamsBuffer,A->GlobalSortIndirectArgsGlobalBuffer,A->GlobalCalcDistIndirectArgsBuffer,A->GlobalDrawIndirectArgsBuffer};
    for(const FBufferRHIRef& Buffer:Outputs)RHICmdList.Transition(FRHITransitionInfo(Buffer,ERHIAccess::Unknown,ERHIAccess::UAVCompute));
    FDenseVisibilityParameters P={};
    P.DenseViewData=A->GlobalViewDataBufferSRV;P.DenseTileOffsets=A->DenseTileOffsetsBufferUAV;
    P.CandidateKeys=A->GlobalSortDistanceBufferAltUAV;
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortDistanceBufferAlt,ERHIAccess::Unknown,ERHIAccess::UAVCompute));
    P.DenseDistances=A->GlobalSortDistanceBufferUAV;P.DenseIds=A->GlobalSortKeysBufferUAV;
    P.DenseSortParams=A->GlobalSortParamsBufferUAV;P.DenseSortArgs=A->GlobalSortIndirectArgsGlobalBufferUAV;
    P.QuadBatchSize=GaussianSplattingConstants::QuadsPerInstance;
    P.CopyArgs=A->GlobalCalcDistIndirectArgsBufferUAV;
    P.DenseDrawArgs=A->GlobalDrawIndirectArgsBufferUAV;P.DenseCount=Count;P.DenseTiles=Tiles;
    if (!bKeysReady)
    {
        // Validation callers supply preprojected view records without a projection dispatch.
        TShaderMapRef<FDenseVisibilityPrepareCS> Prepare(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        SetComputePipelineState(RHICmdList,Prepare.GetComputeShader());
        SetShaderParameters(RHICmdList,Prepare,Prepare.GetComputeShader(),P);
        RHICmdList.DispatchComputeShader(FMath::DivideAndRoundUp(Count,256u),1,1);
        UnsetShaderUAVs(RHICmdList,Prepare,Prepare.GetComputeShader());
        RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortDistanceBufferAlt,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
    }
    TShaderMapRef<FDenseVisibilityCountCS> CountShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FDenseVisibilityPrefixCS> PrefixShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FDenseVisibilityScatterCS> ScatterShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    SetComputePipelineState(RHICmdList,CountShader.GetComputeShader());SetShaderParameters(RHICmdList,CountShader,CountShader.GetComputeShader(),P);
    RHICmdList.DispatchComputeShader(Tiles,1,1);UnsetShaderUAVs(RHICmdList,CountShader,CountShader.GetComputeShader());
    RHICmdList.Transition(FRHITransitionInfo(A->DenseTileOffsetsBuffer,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
    SetComputePipelineState(RHICmdList,PrefixShader.GetComputeShader());SetShaderParameters(RHICmdList,PrefixShader,PrefixShader.GetComputeShader(),P);
    RHICmdList.DispatchComputeShader(1,1,1);UnsetShaderUAVs(RHICmdList,PrefixShader,PrefixShader.GetComputeShader());
    RHICmdList.Transition(FRHITransitionInfo(A->DenseTileOffsetsBuffer,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
    SetComputePipelineState(RHICmdList,ScatterShader.GetComputeShader());SetShaderParameters(RHICmdList,ScatterShader,ScatterShader.GetComputeShader(),P);
    RHICmdList.DispatchComputeShader(Tiles,1,1);UnsetShaderUAVs(RHICmdList,ScatterShader,ScatterShader.GetComputeShader());
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortDistanceBuffer,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortKeysBuffer,ERHIAccess::UAVCompute,ERHIAccess::UAVCompute));
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortParamsBuffer,ERHIAccess::UAVCompute,ERHIAccess::SRVCompute));
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalSortIndirectArgsGlobalBuffer,ERHIAccess::UAVCompute,ERHIAccess::IndirectArgs));
    RHICmdList.Transition(FRHITransitionInfo(A->GlobalDrawIndirectArgsBuffer,ERHIAccess::UAVCompute,ERHIAccess::IndirectArgs));
}

class FMirrorOrderCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FMirrorOrderCS);
    SHADER_USE_PARAMETER_STRUCT(FMirrorOrderCS, FGlobalShader);
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P)
    {
        return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5);
    }
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, AIds)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, ADepths)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, AArgs)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, AParams)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, BIds)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, BDepths)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, BArgs)
        SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, BParams)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FMirrorOrderCS,"/Plugin/NanoGS/Private/MirrorOrder.usf","MainCS",SF_Compute);

void MirrorOrder(FRHICommandListImmediate& Cmd, FGaussianGlobalAccumulator& A,
                 FGaussianGlobalAccumulator& B, uint32 N)
{
    B.EnsureCompactionBuffersAllocated(Cmd);
    TShaderMapRef<FMirrorOrderCS> CS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FMirrorOrderCS::FParameters P{};
    auto ToCompute = [&](FRHIBuffer* Buffer)
    {
        Cmd.Transition(FRHITransitionInfo(Buffer, ERHIAccess::Unknown, ERHIAccess::UAVCompute));
    };
    ToCompute(A.GlobalSortKeysBuffer); P.AIds = A.GlobalSortKeysBufferUAV;
    ToCompute(A.GlobalSortDistanceBuffer); P.ADepths = A.GlobalSortDistanceBufferUAV;
    ToCompute(A.GlobalDrawIndirectArgsBuffer); P.AArgs = A.GlobalDrawIndirectArgsBufferUAV;
    ToCompute(A.GlobalSortParamsBuffer); P.AParams = A.GlobalSortParamsBufferUAV;
    ToCompute(B.GlobalSortKeysBuffer); P.BIds = B.GlobalSortKeysBufferUAV;
    ToCompute(B.GlobalSortDistanceBuffer); P.BDepths = B.GlobalSortDistanceBufferUAV;
    ToCompute(B.GlobalDrawIndirectArgsBuffer); P.BArgs = B.GlobalDrawIndirectArgsBufferUAV;
    ToCompute(B.GlobalSortParamsBuffer); P.BParams = B.GlobalSortParamsBufferUAV;
    SetComputePipelineState(Cmd, CS.GetComputeShader());
    SetShaderParameters(Cmd, CS, CS.GetComputeShader(), P);
    // The prefix pass schedules only the visible stereo union. One group
    // is still required to copy draw counts when the union is empty.
    Cmd.Transition(FRHITransitionInfo(A.GlobalCalcDistIndirectArgsBuffer,ERHIAccess::Unknown,ERHIAccess::IndirectArgs));
    Cmd.DispatchIndirectComputeShader(A.GlobalCalcDistIndirectArgsBuffer,0);
    UnsetShaderUAVs(Cmd, CS, CS.GetComputeShader());
}
