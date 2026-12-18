#include "GaussianSplatRenderer.h"
#include "GaussianGlobalAccumulator.h"
#include "GaussianDataTypes.h"
#include "RHICommandList.h"
#include "RHIGPUReadback.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if !UE_BUILD_SHIPPING
namespace
{
TArray<uint32> ReadWords(FRHICommandListImmediate& Cmd,const FBufferRHIRef& Buffer,uint32 Count)
{
    TArray<uint32> Result;Result.SetNumUninitialized(Count);
    FRHIGPUBufferReadback Copy(TEXT("GaussianValidation"));
    Cmd.Transition(FRHITransitionInfo(Buffer,ERHIAccess::Unknown,ERHIAccess::CopySrc));
    Copy.EnqueueCopy(Cmd,Buffer,Count*4);
    Cmd.SubmitCommandsAndFlushGPU();Cmd.BlockUntilGPUIdle();
    check(Copy.IsReady());FMemory::Memcpy(Result.GetData(),Copy.Lock(Count*4),Count*4);Copy.Unlock();
    return Result;
}

void ValidateAlgorithms(FRHICommandListImmediate& Cmd)
{
    bool Passed=true;TArray<FString> Cases;
    // Partial stripes/tiles, equal depth ties, random keys, empty visibility,
    // and a full quarry-sized workload all exercise the actual GPU kernels.
    const uint32 Sizes[]={1,15,31,32,63,64,255,256,257,1023,1024,1025,8193,1048583,8529257};
    for(uint32 Count:Sizes)
    {
        for(uint32 Pattern=0;Pattern<(Count<2000?3u:1u);++Pattern)
        {
            FGaussianGlobalAccumulator A;A.ResizeIfNeeded(Cmd,Count);
            TArray<FGaussianSplatViewData> Data;Data.SetNumZeroed(Count);
            uint32 Seed=0x12345678u;
            for(uint32 I=0;I<Count;++I)
            {
                Seed^=Seed<<13;Seed^=Seed>>17;Seed^=Seed<<5;
                const bool Visible=Pattern==1?true:Pattern==2?false:(I%7!=0 && I%13!=0);
                // Deliberate duplicates, exact power-of-two division, endpoints.
                const float Depth=static_cast<float>((Seed>>16)&1023u)/1024.f;
                Data[I].ClipPosition=FVector4f(0,0,Depth*4.f,Visible?4.f:-1.f);
            }
            Cmd.Transition(FRHITransitionInfo(A.GlobalViewDataBuffer,ERHIAccess::Unknown,ERHIAccess::CopyDest));
            void* Dest=Cmd.LockBuffer(A.GlobalViewDataBuffer,0,Count*sizeof(FGaussianSplatViewData),RLM_WriteOnly);
            FMemory::Memcpy(Dest,Data.GetData(),Count*sizeof(FGaussianSplatViewData));Cmd.UnlockBuffer(A.GlobalViewDataBuffer);
            FGaussianSplatRenderer::DispatchCalcDistancesGlobal(Cmd,&A,Count);
            FGaussianSplatRenderer::DispatchRadixSortGlobal(Cmd,&A,Count,0);
            TArray<uint32> Reference=ReadWords(Cmd,A.GlobalSortKeysBuffer,Count);
            TArray<uint32> ReferenceDepths=ReadWords(Cmd,A.GlobalSortDistanceBuffer,Count);
            FGaussianSplatRenderer::DispatchCalcDistancesGlobal(Cmd,&A,Count);
            FGaussianSplatRenderer::DispatchRadixSortGlobal(Cmd,&A,Count,1);
            TArray<uint32> Fast=ReadWords(Cmd,A.GlobalSortKeysBuffer,Count);
            const bool SameSort=Reference==Fast;
            TArray<uint32> Surviving;
            for(uint32 Id:Reference)if(Data[Id].ClipPosition.W>0)Surviving.Add(Id);
            FGaussianSplatRenderer::DispatchDenseVisibility(Cmd,&A,Count);
            FGaussianSplatRenderer::DispatchRadixSortGlobalIndirect(Cmd,&A);
            const TArray<uint32> Args=ReadWords(Cmd,A.GlobalDrawIndirectArgsBuffer,10);
            const uint32 Visible=Args[1];
            constexpr uint32 BatchSize = GaussianSplattingConstants::QuadsPerInstance;
            const bool BatchArgsCorrect = Args[5] == BatchSize * 6 &&
                Args[6] == FMath::DivideAndRoundUp(Visible, BatchSize) &&
                Args[7] == 0 && Args[8] == 0 && Args[9] == 0;
            TArray<uint32> Compact=Visible?ReadWords(Cmd,A.GlobalSortKeysBuffer,Visible):TArray<uint32>();
            const bool SameCompact=Compact==Surviving;
            bool Stable=true;
            for(uint32 I=1;I<Count;++I)
                if(ReferenceDepths[I]==ReferenceDepths[I-1] && Reference[I]<Reference[I-1]){Stable=false;break;}
            Passed&=SameSort && SameCompact && Stable && BatchArgsCorrect;
            Cases.Add(FString::Printf(TEXT("{\"count\":%u,\"pattern\":%u,\"visible\":%u,\"sort_identical\":%s,\"compact_order_identical\":%s,\"reference_stable\":%s,\"batch_args_correct\":%s}"),Count,Pattern,Visible,SameSort?TEXT("true"):TEXT("false"),SameCompact?TEXT("true"):TEXT("false"),Stable?TEXT("true"):TEXT("false"),BatchArgsCorrect?TEXT("true"):TEXT("false")));
            UE_LOG(LogTemp,Display,TEXT("GS_GPU_VALIDATION N=%u Pattern=%u Visible=%u Sort=%d Compact=%d Stable=%d"),Count,Pattern,Visible,SameSort,SameCompact,Stable);
        }
    }
    const FString Json=FString::Printf(TEXT("{\"passed\":%s,\"wave_size_min\":%d,\"cases\":[%s]}"),Passed?TEXT("true"):TEXT("false"),GRHIGlobals.MinimumWaveSize,*FString::Join(Cases,TEXT(",")));
    FFileHelper::SaveStringToFile(Json,*(FPaths::ProjectDir()/TEXT("Reports/gaussian_algorithm_validation.json")));
}
FAutoConsoleCommand ValidateCommand(TEXT("gs.ValidateAlgorithms"),TEXT("Explicit GPU reference comparison; stalls only during validation."),FConsoleCommandDelegate::CreateLambda([]
{
    ENQUEUE_RENDER_COMMAND(GaussianAlgorithmValidation)([](FRHICommandListImmediate& Cmd){ValidateAlgorithms(Cmd);});
}));
}
#endif
