#include "GaussianPackedGPUAsset.h"
#include "GaussianSplatAsset.h"
#include "GaussianSplatRenderData.h"
#include "Misc/SecureHash.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

void UGaussianPackedGPUAsset::Serialize(FArchive& Ar)
{
    Super::Serialize(Ar);
    Payload.Serialize(Ar, this);
}

bool UGaussianPackedGPUAsset::Matches(const UGaussianSplatAsset& Source) const
{
    return PackingVersion == 1 && SplatCount == Source.GetSplatCount()
        && PositionFormat == Source.PositionFormat && SourceBounds == Source.GetBounds()
        && Payload.GetBulkDataSize() == int64(SplatCount) * GaussianSplattingConstants::PackedSplatStride;
}

bool UGaussianPackedGPUAsset::Read(const UGaussianSplatAsset& Source, TArray<uint8>& Out) const
{
    if (!Matches(Source)) return false;
    auto& Bulk = const_cast<FByteBulkData&>(Payload);
    const void* Data = Bulk.LockReadOnly();
    if (!Data) { Bulk.Unlock(); return false; }
    Out.SetNumUninitialized(int32(Bulk.GetBulkDataSize()));
    FMemory::Memcpy(Out.GetData(), Data, Out.Num());
    Bulk.Unlock();
    if (Bulk.CanLoadFromDisk()) Bulk.UnloadBulkData();
    return true;
}

void UGaussianPackedGPUAsset::Build(const UGaussianSplatAsset& Source)
{
    TArray<uint8> Data;
    FGaussianSplatRenderData::BuildPackedGPUData(&Source, Data);
    FSHAHash Hash;
    FSHA1::HashBuffer(Data.GetData(), Data.Num(), Hash.Hash);
    PackedSHA1 = Hash.ToString();
    PackingVersion = 1;
    SplatCount = Source.GetSplatCount();
    PositionFormat = Source.PositionFormat;
    SourceBounds = Source.GetBounds();
    Payload.Lock(LOCK_READ_WRITE);
    FMemory::Memcpy(Payload.Realloc(Data.Num()), Data.GetData(), Data.Num());
    Payload.Unlock();
    Payload.SetBulkDataFlags(BULKDATA_Force_NOT_InlinePayload);
    MarkPackageDirty();
}

#if !UE_BUILD_SHIPPING
namespace
{
FAutoConsoleCommand ValidatePackedCaches(TEXT("gs.ValidatePackedCaches"),TEXT("Verify loaded cooked GPU records against source packing; explicit CPU diagnostic."),
    FConsoleCommandDelegate::CreateLambda([]
{
    TArray<FString> Results;
    bool Passed=true;
    for (TObjectIterator<UGaussianSplatAsset> It;It;++It)
    {
        auto* A=*It;
        if (!A->PackedGPUCache) continue;
        const double Start=FPlatformTime::Seconds();
        const FString Cached=A->GetPackedGPUHash();
        const double CacheMs=(FPlatformTime::Seconds()-Start)*1000.;
        const double SourceStart=FPlatformTime::Seconds();
        const FString Source=A->GetSourcePackedGPUHash();
        const double SourceMs=(FPlatformTime::Seconds()-SourceStart)*1000.;
        const bool Same=Cached==Source && Cached==A->PackedGPUCache->PackedSHA1 && A->PackedGPUCache->Matches(*A);
        Passed&=Same;
        Results.Add(FString::Printf(TEXT("{\"asset\":\"%s\",\"identical\":%s,\"sha1\":\"%s\",\"cache_ms\":%.3f,\"source_ms\":%.3f}"),*A->GetName(),Same?TEXT("true"):TEXT("false"),*Cached,CacheMs,SourceMs));
        UE_LOG(LogTemp,Display,TEXT("GS_PACKED_VALIDATION %s Identical=%d CacheMs=%.3f SourceMs=%.3f"),*A->GetName(),Same,CacheMs,SourceMs);
    }
    Passed&=Results.Num()>0;
    FFileHelper::SaveStringToFile(FString::Printf(TEXT("{\"passed\":%s,\"assets\":[%s]}"),Passed?TEXT("true"):TEXT("false"),*FString::Join(Results,TEXT(","))),*(FPaths::ProjectDir()/TEXT("Reports/packed_cooked_validation.json")));
}));
}
#endif
