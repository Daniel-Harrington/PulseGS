#pragma once

#include "CoreMinimal.h"
#include "Serialization/BulkData.h"
#include "GaussianDataTypes.h"
#include "GaussianPackedGPUAsset.generated.h"

class UGaussianSplatAsset;

/** Derived build data, kept separate from the original scan bulk payloads. */
UCLASS()
class NANOGS_API UGaussianPackedGPUAsset : public UObject
{
    GENERATED_BODY()
public:
    virtual void Serialize(FArchive& Ar) override;
    bool Matches(const UGaussianSplatAsset& Source) const;
    bool Read(const UGaussianSplatAsset& Source, TArray<uint8>& Out) const;
    void Build(const UGaussianSplatAsset& Source);

    UPROPERTY() int32 PackingVersion = 1;
    UPROPERTY() int32 SplatCount = 0;
    UPROPERTY() EGaussianPositionFormat PositionFormat = EGaussianPositionFormat::Float32;
    UPROPERTY() FBox SourceBounds;
    UPROPERTY() FString PackedSHA1;
private:
    FByteBulkData Payload;
};
