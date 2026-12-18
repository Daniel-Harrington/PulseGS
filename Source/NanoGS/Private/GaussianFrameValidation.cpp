#include "GaussianFrameValidation.h"
#include "Async/Async.h"
#include "GaussianTiledRenderer.h"
#include "GaussianGlobalAccumulator.h"
#include "GaussianDataTypes.h"
#include "Misc/CommandLine.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RHIGPUReadback.h"
#include "SceneView.h"
#include "StereoRendering.h"
#include "SceneRendering.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"

class FGaussianValidationDepthCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGaussianValidationDepthCS);
    SHADER_USE_PARAMETER_STRUCT(FGaussianValidationDepthCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>,DepthTexture)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>,DepthBits)
        SHADER_PARAMETER(FUintVector2,ViewSize)
        SHADER_PARAMETER(FUintVector2,ViewMin)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGaussianValidationDepthCS,"/Plugin/NanoGS/Private/ValidationDepth.usf","MainCS",SF_Compute);

namespace
{
FString PendingCapture;
uint8 PendingEyeMask = 0;
uint32 FirstEyeFrame = 0;
FAutoConsoleCommand CaptureCommand(TEXT("gs.CaptureFrame"),TEXT("Diagnostic: save next Gaussian color/depth and ordered surviving IDs."),
    FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
{
    const bool bStereo = Args.Num() == 2 && Args[1] == TEXT("stereo");
    if (Args.Num() != 1 && !bStereo) return;
    FString Tag=Args[0];
    for (TCHAR& C:Tag) if (!FChar::IsAlnum(C) && C!='_' && C!='-') C='_';
    ENQUEUE_RENDER_COMMAND(ArmGaussianCapture)([Tag, bStereo](FRHICommandListImmediate&)
    {
        PendingCapture = Tag;
        PendingEyeMask = bStereo ? 3 : 0;
    });
}));

BEGIN_SHADER_PARAMETER_STRUCT(FCaptureParameters,)
    RDG_TEXTURE_ACCESS(Color,ERHIAccess::CopySrc)
    RDG_TEXTURE_ACCESS(Samples,ERHIAccess::CopySrc)
    RDG_BUFFER_ACCESS(Depth,ERHIAccess::CopySrc)
    RDG_BUFFER_ACCESS(OpaqueDepth,ERHIAccess::CopySrc)
END_SHADER_PARAMETER_STRUCT()

TArray<uint32> ReadWords(FRHICommandListImmediate& Cmd,FRHIBuffer* Buffer,uint32 Count)
{
    TArray<uint32> Result;
    if (!Count) return Result;
    Result.SetNumUninitialized(Count);
    FRHIGPUBufferReadback Copy(TEXT("GSFrameValidation"));
    Cmd.Transition(FRHITransitionInfo(Buffer,ERHIAccess::Unknown,ERHIAccess::CopySrc));
    Copy.EnqueueCopy(Cmd,Buffer,Count*4);
    Cmd.SubmitCommandsAndFlushGPU();Cmd.BlockUntilGPUIdle();
    FMemory::Memcpy(Result.GetData(),Copy.Lock(Count*4),Count*4);Copy.Unlock();
    return Result;
}
void SaveWords(const FString& File,const TArray<uint32>& Words)
{
    FFileHelper::SaveArrayToFile(TArrayView<const uint8>(reinterpret_cast<const uint8*>(Words.GetData()),Words.Num()*4),*File);
}
}

static FRDGBufferRef CaptureDepthBits(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Depth)
{
    const FIntRect Rect=static_cast<const FViewInfo&>(View).ViewRect;
    const uint32 Pixels=Rect.Width()*Rect.Height();
    FRDGBufferRef Bits=Graph.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(4,Pixels),TEXT("GSValidationDepth"));
    auto* P=Graph.AllocParameters<FGaussianValidationDepthCS::FParameters>();
    P->DepthTexture=Depth;P->DepthBits=Graph.CreateUAV(Bits);P->ViewSize=FUintVector2(Rect.Width(),Rect.Height());P->ViewMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
    TShaderMapRef<FGaussianValidationDepthCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GSValidationDepth"),Shader,P,FIntVector(FMath::DivideAndRoundUp(Rect.Width(),8),FMath::DivideAndRoundUp(Rect.Height(),8),1));
    return Bits;
}

FRDGBufferRef CaptureGaussianOpaqueDepth(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Depth)
{
#if !UE_BUILD_SHIPPING
    static const bool bProbe = FParse::Param(FCommandLine::Get(), TEXT("ArcticOpaqueDepthProbe"));
    if (bProbe && Depth && !PendingCapture.IsEmpty() && !View.bIsSceneCapture)
        return CaptureDepthBits(Graph, View, Depth);
#endif
    return nullptr;
}

void AddGaussianFrameValidation(FRDGBuilder& Graph,const FSceneView& View,
    FRDGTextureRef Color,FRDGTextureRef Depth,FGaussianGlobalAccumulator* Accumulator,
    uint32 TotalCount,bool bCompact,FRDGTextureRef Samples,FRDGBufferRef OpaqueDepth)
{
#if !UE_BUILD_SHIPPING
    if (PendingCapture.IsEmpty() || !Depth || !Accumulator) return;
    FString Tag = PendingCapture;
    if (PendingEyeMask)
    {
        if (View.bIsSceneCapture || !IStereoRendering::IsStereoEyeView(View)) return;
        const uint32 Frame = View.Family->FrameNumber;
        if (PendingEyeMask == 3) FirstEyeFrame = Frame;
        if (Frame != FirstEyeFrame)
        {
            UE_LOG(LogTemp, Error, TEXT("Incomplete stereo capture %s"), *Tag);
            PendingCapture.Reset();
            PendingEyeMask = 0;
            return;
        }
        const bool bLeft = IStereoRendering::IsAPrimaryView(View);
        const uint8 EyeBit = bLeft ? 1 : 2;
        if (!(PendingEyeMask & EyeBit)) return;
        PendingEyeMask &= ~EyeBit;
        Tag += bLeft ? TEXT("_eyeL") : TEXT("_eyeR");
    }
    if (!PendingEyeMask) PendingCapture.Reset();
    const FIntRect Rect=static_cast<const FViewInfo&>(View).ViewRect;
    const uint32 Pixels=Rect.Width()*Rect.Height();
    FRDGBufferRef Bits=CaptureDepthBits(Graph, View, Depth);
    auto* C=Graph.AllocParameters<FCaptureParameters>();C->Color=Color;C->Depth=Bits;C->Samples=Samples;C->OpaqueDepth=OpaqueDepth;
    Graph.AddPass(RDG_EVENT_NAME("GSValidationReadback"),C,ERDGPassFlags::Readback,
        [Tag,C,Rect,Pixels,Accumulator,TotalCount,bCompact,
         Origin=View.ViewMatrices.GetViewOrigin(),Direction=View.GetViewDirection(),ViewFrame=View.Family->FrameNumber](FRHICommandListImmediate& Cmd)
    {
        const FString Folder=FPaths::ProjectDir()/TEXT("Reports/RenderValidation");
        IFileManager::Get().MakeDirectory(*Folder,true);
        if (C->OpaqueDepth)
            SaveWords(Folder/(Tag+TEXT(".opaqueDepth")), ReadWords(Cmd, C->OpaqueDepth->GetRHI(), Pixels));
        const bool TilePath=FGaussianTiledRenderer::CaptureStats(Cmd,Tag);
        uint32 Count=TotalCount;
        if (bCompact) Count=ReadWords(Cmd,Accumulator->GlobalDrawIndirectArgsBuffer,5)[1];
        if(C->Samples)
        {
            FRHIGPUTextureReadback Counts(TEXT("GSTileSamples"));Counts.EnqueueCopy(Cmd,C->Samples->GetRHI());
            Cmd.SubmitCommandsAndFlushGPU();Cmd.BlockUntilGPUIdle();
            int32 Pitch=0;const uint32* Values=static_cast<const uint32*>(Counts.Lock(Pitch));
            uint64 Attempts=0,DepthPassed=0,Blended=0;uint32 MaxBlends=0;uint64 Histogram[65]={};
            TArray<uint8> Raw;Raw.SetNumUninitialized(Pixels*16);
            for(int32 Y=0;Y<Rect.Height();++Y)
            {
                const uint32* Row=Values+Y*Pitch*4;
                FMemory::Memcpy(Raw.GetData()+Y*Rect.Width()*16,Row,Rect.Width()*16);
                for(int32 X=0;X<Rect.Width();++X)
                {
                    Attempts+=Row[X*4];DepthPassed+=Row[X*4+1];Blended+=Row[X*4+2];
                    MaxBlends=FMath::Max(MaxBlends,Row[X*4+2]);++Histogram[FMath::Min(Row[X*4+2],64u)];
                }
            }
            Counts.Unlock();TArray<FString> H;for(uint64 N:Histogram)H.Add(LexToString(N));
            const FString Json=FString::Printf(TEXT("{\"width\":%d,\"height\":%d,\"source_splat_count\":%u,\"camera_visible_count\":%u,\"tiled_path_used\":%s,\"attempted_pixel_splat_tests\":%llu,\"depth_passed\":%llu,\"blended_samples\":%llu,\"mean_blends_per_pixel\":%.6f,\"max_blends_per_pixel\":%u,\"blend_histogram_0_to_63_then_64plus\":[%s],\"instrumented_not_timing_capture\":true}"),Rect.Width(),Rect.Height(),TotalCount,Count,TilePath?TEXT("true"):TEXT("false"),Attempts,DepthPassed,Blended,double(Blended)/Pixels,MaxBlends,*FString::Join(H,TEXT(",")));
            FFileHelper::SaveStringToFile(Json,*(Folder/(Tag+TEXT(".work.json"))));
            FFileHelper::SaveArrayToFile(Raw,*(Folder/(Tag+TEXT(".samples.u32x4"))));

        }

        auto Ids=ReadWords(Cmd,Accumulator->GlobalSortKeysBuffer,Count);
        if (FParse::Param(FCommandLine::Get(), TEXT("ArcticFootprintProbe")) && !Ids.IsEmpty())
        {
            // Sample one visible splat in each depth-rank interval, after the timed run.
            const uint32 N = FMath::Min<uint32>(Ids.Num(), 4096);
            const uint32 Stride = sizeof(FGaussianSplatViewData);
            const auto Desc = FRHIBufferCreateDesc::Create(TEXT("GaussianFootprintProbe"), N * Stride, 0,
                BUF_SourceCopy).SetInitialState(ERHIAccess::CopyDest);
            FBufferRHIRef Sample = Cmd.CreateBuffer(Desc);
            Cmd.Transition(FRHITransitionInfo(Accumulator->GlobalViewDataBuffer, ERHIAccess::Unknown, ERHIAccess::CopySrc));
            FRandomStream Random(17381);
            for (uint32 I = 0; I < N; ++I)
            {
                const int32 First = uint64(I) * Ids.Num() / N;
                const int32 End = uint64(I + 1) * Ids.Num() / N;
                const uint32 Id = Ids[Random.RandRange(First, End - 1)];
                Cmd.CopyBufferRegion(Sample, I * Stride, Accumulator->GlobalViewDataBuffer, uint64(Id) * Stride, Stride);
            }
            SaveWords(Folder/(Tag+TEXT(".footprints")), ReadWords(Cmd, Sample, N * Stride / sizeof(uint32)));
            UE_LOG(LogTemp, Display, TEXT("GS_FOOTPRINT_PROBE %s sampled=%u visible=%u"), *Tag, N, Count);
            return;
        }
        auto Keys=ReadWords(Cmd,Accumulator->GlobalSortDistanceBuffer,Count);
        if (!bCompact)
        {
            TArray<uint32> ValidIds,ValidKeys;
            for (int32 I=0;I<Ids.Num();++I) if (Keys[I]!=0xffffffffu) {ValidIds.Add(Ids[I]);ValidKeys.Add(Keys[I]);}
            Ids=MoveTemp(ValidIds);Keys=MoveTemp(ValidKeys);
        }
        SaveWords(Folder/(Tag+TEXT(".ids")),Ids);SaveWords(Folder/(Tag+TEXT(".keys")),Keys);
        SaveWords(Folder/(Tag+TEXT(".depth")),ReadWords(Cmd,C->Depth->GetRHI(),Pixels));
        FRHIGPUTextureReadback Texture(TEXT("GSValidationColor"));
        Texture.EnqueueCopy(Cmd,C->Color->GetRHI(),FResolveRect(Rect.Min.X,Rect.Min.Y,Rect.Max.X,Rect.Max.Y));
        Cmd.SubmitCommandsAndFlushGPU();Cmd.BlockUntilGPUIdle();
        int32 Pitch=0;const uint8* Source=static_cast<const uint8*>(Texture.Lock(Pitch));
        const uint32 Bpp=GPixelFormats[C->Color->Desc.Format].BlockBytes;
        TArray<uint8> Bytes;Bytes.SetNumUninitialized(Pixels*Bpp);
        for (int32 Y=0;Y<Rect.Height();++Y) FMemory::Memcpy(Bytes.GetData()+Y*Rect.Width()*Bpp,Source+Y*Pitch*Bpp,Rect.Width()*Bpp);
        Texture.Unlock();FFileHelper::SaveArrayToFile(Bytes,*(Folder/(Tag+TEXT(".color"))));
        FFileHelper::SaveStringToFile(FString::Printf(TEXT("{\"width\":%d,\"height\":%d,\"color_bytes_per_pixel\":%u,\"survivors\":%d,\"view_frame\":%u,\"eye_origin\":[%.9f,%.9f,%.9f],\"eye_direction\":[%.9f,%.9f,%.9f]}"),Rect.Width(),Rect.Height(),Bpp,Ids.Num(),ViewFrame,Origin.X,Origin.Y,Origin.Z,Direction.X,Direction.Y,Direction.Z),*(Folder/(Tag+TEXT(".json"))));
        AsyncTask(ENamedThreads::GameThread,[]{IConsoleManager::Get().FindConsoleVariable(TEXT("gs.TileStats"))->Set(0,ECVF_SetByConsole);});
        UE_LOG(LogTemp,Display,TEXT("GS_FRAME_CAPTURE %s %dx%d survivors=%d"),*Tag,Rect.Width(),Rect.Height(),Ids.Num());
    });
#endif
}

#if !UE_BUILD_SHIPPING
void AddGaussianCountProbe(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Color,
    FGaussianGlobalAccumulator* Accumulator, uint32 Total, int32 Order, bool bReused)
{
    auto* C = Graph.AllocParameters<FCaptureParameters>();
    C->Color = Color;
    Graph.AddPass(RDG_EVENT_NAME("GSCountProbe"),C,ERDGPassFlags::Readback,
        [Accumulator, Total, Order, bReused, Frame=View.Family->FrameNumber,
         Left=IStereoRendering::IsAPrimaryView(View)](FRHICommandListImmediate& Cmd)
    {
        const uint32 Visible = ReadWords(Cmd,Accumulator->GlobalDrawIndirectArgsBuffer,5)[1];
        UE_LOG(LogTemp,Display,TEXT("GS_COUNT frame=%u eye=%c total=%u visible=%u sh=%d reuse=%d"),
            Frame,Left ? 'L':'R',Total,Visible,Order,bReused);
    });
}
#endif
