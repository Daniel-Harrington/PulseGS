// Scratch is touched only inside the paired raster pass and its right-eye
// consumer. The right eye verifies the same family and frame before use.
BEGIN_SHADER_PARAMETER_STRUCT(FRepairParameters,)
    SHADER_PARAMETER_SRV(StructuredBuffer<FGaussianSplatViewData>, LeftView)
    SHADER_PARAMETER_SRV(StructuredBuffer<FGaussianSplatViewData>, RightView)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, Keys)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, Counts)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, Slots)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, Work)
    SHADER_PARAMETER_UAV(RWStructuredBuffer<uint>, Schedule)
    SHADER_PARAMETER_TEXTURE(Texture2D<uint>, Tiles)
    SHADER_PARAMETER(FUintVector2, ImageSize)
    SHADER_PARAMETER(FUintVector2, CellSize)
    SHADER_PARAMETER(uint32, SourceCount)
END_SHADER_PARAMETER_STRUCT()
#define REPAIR_SHADER(Name,Entry) \
class Name : public FGlobalShader { \
    DECLARE_GLOBAL_SHADER(Name); SHADER_USE_PARAMETER_STRUCT(Name,FGlobalShader); \
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM6); } \
    using FParameters=FRepairParameters; \
}; \
IMPLEMENT_GLOBAL_SHADER(Name,"/Plugin/NanoGS/Private/RepairTiles.usf",Entry,SF_Compute);
REPAIR_SHADER(FGSRepairReset,"ResetCS")
REPAIR_SHADER(FGSRepairBin,"BinCS")
REPAIR_SHADER(FGSWideSchedule,"WideArgsCS")
REPAIR_SHADER(FGSWideBin,"WideCS")
REPAIR_SHADER(FGSRepairSchedule,"ArgsCS")
REPAIR_SHADER(FGSRepairDraw,"DrawCS")
#undef REPAIR_SHADER

struct FRepairStorage
{
    struct FBuffer
    {
        FBufferRHIRef Data;
        FUnorderedAccessViewRHIRef UAV;
        FShaderResourceViewRHIRef SRV;
        void Barrier(FRHICommandListImmediate& Cmd,ERHIAccess Access=ERHIAccess::UAVCompute)
        {
            Cmd.Transition(FRHITransitionInfo(Data,ERHIAccess::Unknown,Access));
        }
        void Init(FRHICommandListImmediate& Cmd,uint32 Size,bool Indirect=false)
        {
            if(!Data || Data->GetSize()<Size*4)
            {
                auto Desc=FRHIBufferCreateDesc::Create(TEXT("GS.Repair"),Size*4,4,
                    BUF_StructuredBuffer|BUF_ShaderResource|BUF_UnorderedAccess|(Indirect?BUF_DrawIndirect:BUF_None))
                    .SetInitialState(ERHIAccess::UAVCompute);
                Data=Cmd.CreateBuffer(Desc);
                UAV=Cmd.CreateUnorderedAccessView(Data,FRHIViewDesc::CreateBufferUAV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(4));
                SRV=Cmd.CreateShaderResourceView(Data,FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(4));
            }
            else Barrier(Cmd);
        }
    };
    FBuffer Counts,Slots,Work,Schedule;
    const FSceneViewFamily* Family=nullptr;
    uint32 Frame=0;
    template<class T> void Run(FRHICommandListImmediate& Cmd,FRepairParameters& P,uint32 Count)
    {
        TShaderMapRef<T> CS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        SetComputePipelineState(Cmd,CS.GetComputeShader());
        SetShaderParameters(Cmd,CS,CS.GetComputeShader(),P);
        if(Count) Cmd.DispatchComputeShader(Count,1,1);
        else Cmd.DispatchIndirectComputeShader(Schedule.Data,0);
        UnsetShaderUAVs(Cmd,CS,CS.GetComputeShader());
    }
};
static FRepairStorage Repairs;
void FGaussianMotionPair::ReleaseTiles() { Repairs=FRepairStorage(); }

void FGaussianMotionPair::RenderTiles(FRHICommandListImmediate& Cmd,const FSceneView& View,
    FGaussianGlobalAccumulator& L,FGaussianGlobalAccumulator& R,FRHITexture* TilesIn,uint32 Count)
{
    const auto Rect=static_cast<const FViewInfo&>(View).ViewRect;
    FRepairParameters P{};
    P.ImageSize=FUintVector2(Rect.Width(),Rect.Height());
    P.CellSize=FUintVector2((Rect.Width()+3)/4,(Rect.Height()+3)/4);
    uint32 Cells=2*P.CellSize.X*P.CellSize.Y;
    if(Cells>600000 || Count>65535u*256) return;
    auto& S=Repairs;
    S.Family=View.Family; S.Frame=View.Family->FrameNumber;
    S.Counts.Init(Cmd,Cells); S.Slots.Init(Cmd,64*Cells);
    S.Work.Init(Cmd,Cells+2+Count*2); S.Schedule.Init(Cmd,3,true);
    Cmd.ClearUAVUint(S.Counts.UAV,FUintVector4(0));

    S.Counts.Barrier(Cmd);S.Work.Barrier(Cmd);
    Cmd.Transition(FRHITransitionInfo(L.GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
    Cmd.Transition(FRHITransitionInfo(R.GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::SRVCompute));
    auto KeyBarrier=[&](){Cmd.Transition(FRHITransitionInfo(L.GlobalSortDistanceBufferAlt,ERHIAccess::Unknown,ERHIAccess::UAVCompute));};
    KeyBarrier();
    P.LeftView=L.GlobalViewDataBufferSRV; P.RightView=R.GlobalViewDataBufferSRV;
    P.Keys=L.GlobalSortDistanceBufferAltUAV; P.SourceCount=Count;
    P.Tiles=TilesIn; P.Work=S.Work.UAV; P.Schedule=S.Schedule.UAV;
    P.Counts=S.Counts.UAV; P.Slots=S.Slots.UAV;
    S.Run<FGSRepairReset>(Cmd,P,1);
    S.Work.Barrier(Cmd);
    S.Schedule.Barrier(Cmd,ERHIAccess::IndirectArgs);
    S.Run<FGSRepairBin>(Cmd,P,0);
    S.Schedule.Barrier(Cmd);
    S.Work.Barrier(Cmd);S.Counts.Barrier(Cmd);S.Slots.Barrier(Cmd);KeyBarrier();
    S.Run<FGSWideSchedule>(Cmd,P,1);
    S.Schedule.Barrier(Cmd,ERHIAccess::IndirectArgs);
    S.Work.Barrier(Cmd);
    S.Run<FGSWideBin>(Cmd,P,0);
    S.Work.Barrier(Cmd);S.Counts.Barrier(Cmd);S.Slots.Barrier(Cmd);KeyBarrier();
    S.Schedule.Barrier(Cmd);
    S.Run<FGSRepairSchedule>(Cmd,P,1);
    S.Schedule.Barrier(Cmd,ERHIAccess::IndirectArgs);
    S.Work.Barrier(Cmd);
    S.Run<FGSRepairDraw>(Cmd,P,0);
    S.Counts.Barrier(Cmd,ERHIAccess::SRVGraphics);
    S.Slots.Barrier(Cmd,ERHIAccess::SRVGraphics);
    static bool Logged=false;
    if(!Logged) UE_LOG(LogTemp,Display,TEXT("GS_LOCAL paired repair queue, 64 references, T=1/4096"));
    Logged=true;
}
