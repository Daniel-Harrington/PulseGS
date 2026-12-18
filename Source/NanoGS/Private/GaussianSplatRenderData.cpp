// Copyright Epic Games, Inc. All Rights Reserved.

#include "GaussianSplatRenderData.h"
#include "HGMFit.h"
#include "GaussianSplatAsset.h"
#include "RHICommandList.h"
#include "Misc/SecureHash.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

FString FGaussianSplatRenderData::GetCPUPackedHash() const
{
    FSHAHash Hash;FSHA1::HashBuffer(PackedSplatData.GetData(),PackedSplatData.Num(),Hash.Hash);
    return Hash.ToString();
}

FGaussianSplatRenderData::FGaussianSplatRenderData()
{
}

FGaussianSplatRenderData::~FGaussianSplatRenderData()
{
	ReleaseGPUBuffers();
}

void FGaussianSplatRenderData::BuildPackedGPUData(const UGaussianSplatAsset* Asset, TArray<uint8>& OutData)
{
	const int32 Count = Asset->GetSplatCount();
	TArray<uint8> RawPositionData;
	TArray<uint8> RawOtherData;
	TArray<uint8> RawColorTextureData;
	Asset->GetPositionData(RawPositionData);
	Asset->GetOtherData(RawOtherData);
	Asset->GetColorTextureData(RawColorTextureData);

	const int32 ColorTexWidth = Asset->ColorTextureWidth;
	const int32 ColorTexHeight = Asset->ColorTextureHeight;
	const FFloat16Color* ColorPixels = nullptr;
	bool bHasColor = (RawColorTextureData.Num() > 0 && ColorTexWidth > 0 && ColorTexHeight > 0);
	if (bHasColor)
	{
		ColorPixels = reinterpret_cast<const FFloat16Color*>(RawColorTextureData.GetData());
	}

	OutData.SetNumUninitialized(Count * GaussianSplattingConstants::PackedSplatStride);
	uint32* PackedPtr = reinterpret_cast<uint32*>(OutData.GetData());
	const float* PosFloats = reinterpret_cast<const float*>(RawPositionData.GetData());
	const float* OtherFloats = reinterpret_cast<const float*>(RawOtherData.GetData());

	for (int32 i = 0; i < Count; i++)
	{
		FVector3f Position(
			PosFloats[i * 3 + 0],
			PosFloats[i * 3 + 1],
			PosFloats[i * 3 + 2]);

		const float* OtherBase = OtherFloats + i * 7;
		FQuat4f Rotation(OtherBase[0], OtherBase[1], OtherBase[2], OtherBase[3]);
		FVector3f Scale(OtherBase[4], OtherBase[5], OtherBase[6]);

		float ColorR = 1.0f, ColorG = 1.0f, ColorB = 1.0f, Opacity = 1.0f;
		if (bHasColor)
		{
			int32 TexX, TexY;
			GaussianSplattingUtils::SplatIndexToTextureCoord(i, ColorTexWidth, TexX, TexY);
			if (TexY < ColorTexHeight)
			{
				const FFloat16Color& Pixel = ColorPixels[TexY * ColorTexWidth + TexX];
				ColorR = FMath::Clamp(Pixel.R.GetFloat(), 0.0f, 1.0f);
				ColorG = FMath::Clamp(Pixel.G.GetFloat(), 0.0f, 1.0f);
				ColorB = FMath::Clamp(Pixel.B.GetFloat(), 0.0f, 1.0f);
				Opacity = FMath::Clamp(Pixel.A.GetFloat(), 0.0f, 1.0f);
			}
		}

		GaussianSplattingUtils::PackSplatToUint4(
			Position, Rotation, Scale,
			ColorR, ColorG, ColorB, Opacity,
			&PackedPtr[i * 4]);
	}
}

void FGaussianSplatRenderData::Initialize(UGaussianSplatAsset* Asset)
{
	FScopeLock Lock(&InitLock);

	if (bIsInitialized)
	{
		return;
	}

	if (!Asset || !Asset->IsValid())
	{
		return;
	}

	AssetName = Asset->GetName();
	SplatCount = Asset->GetSplatCount();
	PositionFormat = Asset->PositionFormat;

	// The cooked cache contains the exact records produced by the reference packer.
	const double PackingStart = FPlatformTime::Seconds();
	const bool bUsedPackedCache = Asset->ReadPackedGPUData(PackedSplatData);
	if (!bUsedPackedCache)
	{
		BuildPackedGPUData(Asset, PackedSplatData);
	}
	UE_LOG(LogTemp, Log, TEXT("GaussianPackedGPU %s Cache=%d Count=%d CPUms=%.3f"),
		*AssetName, bUsedPackedCache, SplatCount, (FPlatformTime::Seconds()-PackingStart)*1000.0);

	// The optional foveation file is keyed to the exact packed source records.
	if ((Asset->bHasPulseTree || SplatCount >= 5000000) && !Asset->IsNaniteEnabled())
		FSHA1::HashBuffer(PackedSplatData.GetData(), PackedSplatData.Num(), PackedHash.Hash);


    // Load chunk data
	CachedChunkData = Asset->ChunkData;

	SHBands = Asset->SHBands;

	// Load Nanite cluster data
	bEnableNanite = Asset->IsNaniteEnabled();

	if (bEnableNanite && Asset->HasClusterHierarchy())
	{
		const FGaussianClusterHierarchy& Hierarchy = Asset->GetClusterHierarchy();
		Hierarchy.ToGPUClusters(CachedClusterData);
		ClusterCount = CachedClusterData.Num();
		LeafClusterCount = Hierarchy.NumLeafClusters;
		bHasClusterData = true;

		const uint32 OriginalSplatCount = Hierarchy.TotalSplatCount;
		LODSplatCount = Hierarchy.TotalLODSplatCount;
		bHasLODSplats = (LODSplatCount > 0);

		// Build splat-to-cluster index mapping
		CachedSplatClusterIndices.SetNumZeroed(SplatCount);

		for (int32 ClusterIdx = 0; ClusterIdx < Hierarchy.Clusters.Num(); ++ClusterIdx)
		{
			const FGaussianCluster& Cluster = Hierarchy.Clusters[ClusterIdx];
			if (Cluster.IsLeaf())
			{
				for (uint32 i = 0; i < Cluster.SplatCount; ++i)
				{
					uint32 SplatIdx = Cluster.SplatStartIndex + i;
					if (SplatIdx < OriginalSplatCount)
					{
						CachedSplatClusterIndices[SplatIdx] = ClusterIdx;
					}
				}
			}
		}

		for (int32 ClusterIdx = 0; ClusterIdx < Hierarchy.Clusters.Num(); ++ClusterIdx)
		{
			const FGaussianCluster& Cluster = Hierarchy.Clusters[ClusterIdx];
			if (!Cluster.IsLeaf() && Cluster.LODSplatCount > 0)
			{
				for (uint32 i = 0; i < Cluster.LODSplatCount; ++i)
				{
					uint32 SplatIdx = Cluster.LODSplatStartIndex + i;
					if (SplatIdx < static_cast<uint32>(SplatCount))
					{
						CachedSplatClusterIndices[SplatIdx] = ClusterIdx;
					}
				}
			}
		}
	}
	else
	{
		bHasClusterData = false;
		ClusterCount = 0;
		LeafClusterCount = 0;
		bHasLODSplats = false;
		LODSplatCount = 0;
	}

	bIsInitialized = true;

	UE_LOG(LogTemp, Verbose, TEXT("GaussianSplatRenderData: Created shared CPU data for asset '%s' (%d splats)"),
		*AssetName, SplatCount);
}

namespace
{
void UploadSHBuffer(FRHICommandListBase& RHICmdList, FRHIBuffer* Buffer,
	const UGaussianSplatAsset& Asset, uint32 DataSize)
{
	constexpr uint32 ChunkSize = 32 * 1024 * 1024;
	TArray<uint8> ReadBuffer;
	ReadBuffer.SetNumUninitialized(FMath::Min(ChunkSize, DataSize));
	uint32 Offset = 0;
	while (Offset < DataSize)
	{
		const uint32 Size = FMath::Min(ChunkSize, DataSize - Offset);
		if (!Asset.ReadSHDataRange(Offset, MakeArrayView(ReadBuffer.GetData(), static_cast<int32>(Size))))
		{
			break;
		}

		void* Upload = RHICmdList.LockBuffer(Buffer, Offset, Size, RLM_WriteOnly);
		FMemory::Memcpy(Upload, ReadBuffer.GetData(), Size);
		RHICmdList.UnlockBuffer(Buffer);
		Offset += Size;
	}

	if (Offset == DataSize)
	{
		UE_LOG(LogTemp, Verbose, TEXT("Gaussian SH upload streamed %u bytes in %u chunks for %s"),
			DataSize, FMath::DivideAndRoundUp(DataSize, ChunkSize), *Asset.GetName());
		return;
	}

	// Newly imported and legacy assets can have resident or non-seekable bulk data.
	ReadBuffer.Empty();
	Asset.GetSHData(ReadBuffer);
	check(ReadBuffer.Num() == DataSize);
	void* Upload = RHICmdList.LockBuffer(Buffer, Offset, DataSize - Offset, RLM_WriteOnly);
	FMemory::Memcpy(Upload, ReadBuffer.GetData() + Offset, DataSize - Offset);
	RHICmdList.UnlockBuffer(Buffer);
}
}

FShaderResourceViewRHIRef FGaussianSplatRenderData::GetOrLoadFoveationHierarchy(FRHICommandListBase& RHICmdList, bool bHGM)
{
	check(IsInRenderingThread());
    auto& Tree = bHGM ? HGMBuffer : FoveationBuffer;
    auto& TreeSRV = bHGM ? HGMBufferSRV : FoveationBufferSRV;
    auto& Attempted = bHGM ? bHGMLoadAttempted : bFoveationLoadAttempted;
	if (Attempted || SplatCount < 5000000 || bEnableNanite)
		return TreeSRV;
	Attempted = true;

	// Portable builds only use an embedded tree. Never pick up another
    // project's external file merely because it has the same asset name.
    if (bHGM) return nullptr;
    const bool bFit = bHGM && HGMFitMode()!=0;
    const FString Path = FPaths::ProjectContentDir() / (bFit ? TEXT("HGMFit") : bHGM ? TEXT("HGM") : TEXT("Foveation")) / (AssetName + TEXT(".gsf"));
	TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
	if (!Reader || Reader->TotalSize() < 32)
    {
        UE_LOG(LogTemp, Warning, TEXT("Foveation unavailable for %s: missing or truncated %s; using full detail"), *AssetName, *Path);
        return nullptr;
    }
	const int64 Groups = (int64(SplatCount) + 3) / 4;
	const int64 FineBytes = 4LL * SplatCount + 144 * Groups;
	const int64 CoarseBytes = 144 * ((Groups + 15) / 16);
	const int64 Bytes = Reader->TotalSize() - 32;
	const char* Version = nullptr;
	const int64 Standard = FineBytes + CoarseBytes + 16*Groups;
    const int64 Middle = (Groups+3)/4;
    const int64 Extended = Standard + 144*Middle + 8*(Groups+Middle+(Groups+15)/16);
    if (bFit && Bytes == Extended) Version = "GFV4";
    else if (Bytes == FineBytes) Version = "GFV1";
	else if (Bytes == FineBytes + CoarseBytes) Version = "GFV2";
	else if (Bytes == FineBytes + CoarseBytes + 16 * Groups) Version = "GFV3";
	if (!Version || Bytes > MAX_uint32 || (bHGM && Bytes != (bFit ? Extended : Standard)))
    {
        UE_LOG(LogTemp, Warning, TEXT("Foveation unavailable for %s: unexpected hierarchy size %lld; using full detail"), *AssetName, Bytes);
        return nullptr;
    }

	uint8 Header[32];
	uint32 Counts[2];
	Reader->Serialize(Header, sizeof(Header));
	FMemory::Memcpy(Counts, Header + 4, sizeof(Counts));
	if (Reader->IsError() || FMemory::Memcmp(Header, Version, 4) ||
		Counts[0] != uint32(SplatCount) || Counts[1] != uint32(Groups) ||
		FMemory::Memcmp(Header + 12, PackedHash.Hash, sizeof(PackedHash.Hash)))
    {
        UE_LOG(LogTemp, Warning, TEXT("Foveation unavailable for %s: hierarchy header/source hash mismatch; using full detail"), *AssetName);
		return nullptr;
    }

	const auto Desc = FRHIBufferCreateDesc::Create(TEXT("GorgeFoveationHierarchy"), uint32(Bytes), 0,
		BUF_Static | BUF_ShaderResource | BUF_ByteAddressBuffer).SetInitialState(ERHIAccess::SRVMask);
	Tree = RHICmdList.CreateBuffer(Desc);
	constexpr uint32 ChunkBytes = 32 * 1024 * 1024;
	for (uint32 Offset = 0; Offset < uint32(Bytes);)
	{
		const uint32 Size = FMath::Min(ChunkBytes, uint32(Bytes) - Offset);
		void* Upload = RHICmdList.LockBuffer(Tree, Offset, Size, RLM_WriteOnly);
		Reader->Serialize(Upload, Size);
		RHICmdList.UnlockBuffer(Tree);
		if (Reader->IsError())
		{
			Tree.SafeRelease();
			return nullptr;
		}
		Offset += Size;
	}
	TreeSRV = RHICmdList.CreateShaderResourceView(Tree,
		FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Raw));
	UE_LOG(LogTemp, Display, TEXT("Foveation ready for %s: %lld fine groups"), *AssetName, Groups);
	return TreeSRV;
}

void FGaussianSplatRenderData::CreateGPUBuffers(FRHICommandListBase& RHICmdList, const UGaussianSplatAsset& Asset)
{
	FScopeLock Lock(&GPUInitLock);

	if (bGPUBuffersCreated)
	{
		return;
	}

	int32 SharedBufferCount = 0;
	if (Asset.OceanXLData.Num() == SplatCount * 4)
	{
		const uint32 Bytes = Asset.OceanXLData.Num() * sizeof(FVector4f);
		OceanXLBuffer = RHICmdList.CreateBuffer(FRHIBufferCreateDesc::Create(TEXT("OceanXLPrimitives"), Bytes, sizeof(FVector4f),
			BUF_Static | BUF_ShaderResource | BUF_StructuredBuffer).SetInitialState(ERHIAccess::SRVMask));
		void* Upload = RHICmdList.LockBuffer(OceanXLBuffer, 0, Bytes, RLM_WriteOnly);
		FMemory::Memcpy(Upload, Asset.OceanXLData.GetData(), Bytes);
		RHICmdList.UnlockBuffer(OceanXLBuffer);
		OceanXLBufferSRV = RHICmdList.CreateShaderResourceView(OceanXLBuffer,
			FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Structured).SetStride(sizeof(FVector4f)));
	}
	// --- Packed splat buffer ---
	if (PackedSplatData.Num() > 0)
	{
		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianPackedSplatBuffer"),
			PackedSplatData.Num(),
			0,
			BUF_Static | BUF_ShaderResource | BUF_ByteAddressBuffer)
			.SetInitialState(ERHIAccess::SRVMask);
		PackedSplatBuffer = RHICmdList.CreateBuffer(Desc);

		void* Data = RHICmdList.LockBuffer(PackedSplatBuffer, 0, PackedSplatData.Num(), RLM_WriteOnly);
		FMemory::Memcpy(Data, PackedSplatData.GetData(), PackedSplatData.Num());
		RHICmdList.UnlockBuffer(PackedSplatBuffer);

		PackedSplatBufferSRV = RHICmdList.CreateShaderResourceView(
			PackedSplatBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Raw));
		SharedBufferCount++;
	}

	// --- SH buffer (always create at least a dummy for shader binding) ---
	{
		const uint32 DataSize = SHBands > 0 ? static_cast<uint32>(Asset.GetSHDataSize()) : 0;
		const uint32 SHDataSize = FMath::Max(DataSize, 16u);

		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianSHBuffer"),
			SHDataSize,
			0,
			BUF_Static | BUF_ShaderResource | BUF_ByteAddressBuffer)
			.SetInitialState(ERHIAccess::SRVMask);
		SHBuffer = RHICmdList.CreateBuffer(Desc);

		if (DataSize > 0)
		{
			UploadSHBuffer(RHICmdList, SHBuffer, Asset, DataSize);
		}
		else
		{
			void* Data = RHICmdList.LockBuffer(SHBuffer, 0, SHDataSize, RLM_WriteOnly);
			FMemory::Memzero(Data, SHDataSize);
			RHICmdList.UnlockBuffer(SHBuffer);
		}

		SHBufferSRV = RHICmdList.CreateShaderResourceView(
			SHBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Raw));
		SharedBufferCount++;
	}

	// --- Chunk buffer (always create at least a dummy for shader binding) ---
	{
		uint32 ChunkCount = CachedChunkData.Num();
		if (ChunkCount == 0)
		{
			ChunkCount = 1;
		}

		const uint32 ChunkSize = ChunkCount * sizeof(FGaussianChunkInfo);
		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianChunkBuffer"),
			ChunkSize,
			sizeof(FGaussianChunkInfo),
			BUF_Static | BUF_ShaderResource | BUF_StructuredBuffer)
			.SetInitialState(ERHIAccess::SRVMask);
		ChunkBuffer = RHICmdList.CreateBuffer(Desc);

		void* Data = RHICmdList.LockBuffer(ChunkBuffer, 0, ChunkSize, RLM_WriteOnly);
		if (CachedChunkData.Num() > 0)
		{
			FMemory::Memcpy(Data, CachedChunkData.GetData(), ChunkSize);
		}
		else
		{
			FMemory::Memzero(Data, ChunkSize);
		}
		RHICmdList.UnlockBuffer(ChunkBuffer);

		ChunkBufferSRV = RHICmdList.CreateShaderResourceView(
			ChunkBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(sizeof(FGaussianChunkInfo)));
		SharedBufferCount++;
	}

	// --- Index buffer (6 indices per quad) ---
	{
		TArray<uint16> Indices;
		const uint16 Corners[] = {0, 1, 2, 1, 3, 2};
		Indices.Reserve(6 * GaussianSplattingConstants::QuadsPerInstance);
		for (uint32 Quad = 0; Quad < GaussianSplattingConstants::QuadsPerInstance; ++Quad)
			for (uint16 Corner : Corners)
				Indices.Add(static_cast<uint16>(4 * Quad + Corner));

		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianSplatIndexBuffer"),
			Indices.Num() * sizeof(uint16),
			sizeof(uint16),
			BUF_Static | BUF_IndexBuffer)
			.SetInitialState(ERHIAccess::VertexOrIndexBuffer);
		IndexBuffer = RHICmdList.CreateBuffer(Desc);

		void* Data = RHICmdList.LockBuffer(IndexBuffer, 0, Indices.Num() * sizeof(uint16), RLM_WriteOnly);
		FMemory::Memcpy(Data, Indices.GetData(), Indices.Num() * sizeof(uint16));
		RHICmdList.UnlockBuffer(IndexBuffer);
		SharedBufferCount++;
	}

	// --- Cluster buffer (static, from asset) ---
	if (bHasClusterData && CachedClusterData.Num() > 0)
	{
		const uint32 BufferSize = CachedClusterData.Num() * sizeof(FGaussianGPUCluster);
		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianClusterBuffer"),
			BufferSize,
			sizeof(FGaussianGPUCluster),
			BUF_Static | BUF_ShaderResource | BUF_StructuredBuffer)
			.SetInitialState(ERHIAccess::SRVMask);
		ClusterBuffer = RHICmdList.CreateBuffer(Desc);

		void* Data = RHICmdList.LockBuffer(ClusterBuffer, 0, BufferSize, RLM_WriteOnly);
		FMemory::Memcpy(Data, CachedClusterData.GetData(), BufferSize);
		RHICmdList.UnlockBuffer(ClusterBuffer);

		ClusterBufferSRV = RHICmdList.CreateShaderResourceView(
			ClusterBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(sizeof(FGaussianGPUCluster)));
		SharedBufferCount++;
	}

	// --- Splat-to-cluster index buffer (static, from asset; or dummy for non-Nanite) ---
	{
		const uint32 BufferSize = CachedSplatClusterIndices.Num() > 0
			? CachedSplatClusterIndices.Num() * sizeof(uint32)
			: sizeof(uint32);  // dummy 1-element buffer for shader binding

		FRHIBufferCreateDesc Desc = FRHIBufferCreateDesc::Create(
			TEXT("GaussianSplatClusterIndexBuffer"),
			BufferSize,
			sizeof(uint32),
			BUF_Static | BUF_ShaderResource | BUF_StructuredBuffer)
			.SetInitialState(ERHIAccess::SRVMask);
		SplatClusterIndexBuffer = RHICmdList.CreateBuffer(Desc);

		void* Data = RHICmdList.LockBuffer(SplatClusterIndexBuffer, 0, BufferSize, RLM_WriteOnly);
		if (CachedSplatClusterIndices.Num() > 0)
		{
			FMemory::Memcpy(Data, CachedSplatClusterIndices.GetData(), BufferSize);
		}
		else
		{
			FMemory::Memzero(Data, BufferSize);
		}
		RHICmdList.UnlockBuffer(SplatClusterIndexBuffer);

		SplatClusterIndexBufferSRV = RHICmdList.CreateShaderResourceView(
			SplatClusterIndexBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(sizeof(uint32)));
		SharedBufferCount++;
	}

	// Free CPU-side cached data after GPU upload
	PackedSplatData.Empty();
	CachedChunkData.Empty();
	CachedClusterData.Empty();
	CachedSplatClusterIndices.Empty();

	// The asset owns both the packed source and hierarchy. Only keep
    // the GPU copy after upload when a saved backing file is available.
    if (Asset.bHasPulseTree && !bEnableNanite && HGMFitMode()==5 && SHBands>=1 && SHBands<=3)
    {
        bHGMLoadAttempted = true;
        const int64 Fine=(int64(SplatCount)+3)/4;
        const int64 Bytes=4LL*SplatCount+16*Fine+152*(Fine+(Fine+15)/16+(Fine+3)/4);
        if (Bytes<=MAX_int32 && Asset.PulseTree.GetBulkDataSize()==Bytes+32)
        {
            const uint8* Data=static_cast<const uint8*>(Asset.PulseTree.LockReadOnly());
            if (Data && !FMemory::Memcmp(Data,"GFV4",4) &&
                !FMemory::Memcmp(Data+4,&SplatCount,4) && !FMemory::Memcmp(Data+8,&Fine,4) &&
                !FMemory::Memcmp(Data+12,PackedHash.Hash,20))
            {
                HGMBuffer=RHICmdList.CreateBuffer(FRHIBufferCreateDesc::Create(TEXT("Pulse.HGM"),
                    uint32(Bytes),0,BUF_Static|BUF_ShaderResource|BUF_ByteAddressBuffer).SetInitialState(ERHIAccess::SRVMask));
                for (uint32 Offset=0; Offset<uint32(Bytes); )
                {
                    const uint32 Size=FMath::Min(32u*1024*1024,uint32(Bytes)-Offset);
                    void* Dst=RHICmdList.LockBuffer(HGMBuffer,Offset,Size,RLM_WriteOnly);
                    FMemory::Memcpy(Dst,Data+32+Offset,Size);
                    RHICmdList.UnlockBuffer(HGMBuffer);
                    Offset+=Size;
                }
                HGMBufferSRV=RHICmdList.CreateShaderResourceView(HGMBuffer,
                    FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Raw));
                UE_LOG(LogTemp,Display,TEXT("PULSE_TREE loaded %s (%d splats)"),*AssetName,SplatCount);
            }
            Asset.PulseTree.Unlock();
            if (Asset.PulseTree.CanLoadFromDisk()) Asset.PulseTree.UnloadBulkData();
        }
        if (!HGMBufferSRV) UE_LOG(LogTemp,Warning,TEXT("Pulse tree mismatch on %s, using full splats"),*AssetName);
    }
    bGPUBuffersCreated = true;

	UE_LOG(LogTemp, Verbose, TEXT("GaussianSplatRenderData: Created %d shared GPU buffers for asset '%s'"),
		SharedBufferCount, *AssetName);
}

void FGaussianSplatRenderData::ReleaseGPUBuffers()
{
	OceanXLBufferSRV.SafeRelease();
	OceanXLBuffer.SafeRelease();
	bFoveationLoadAttempted = false;
    bHGMLoadAttempted = false;
	HGMBufferSRV.SafeRelease();
    HGMBuffer.SafeRelease();
    FoveationBufferSRV.SafeRelease();
	FoveationBuffer.SafeRelease();
	PackedSplatBuffer.SafeRelease();
	PackedSplatBufferSRV.SafeRelease();
	SHBuffer.SafeRelease();
	SHBufferSRV.SafeRelease();
	ChunkBuffer.SafeRelease();
	ChunkBufferSRV.SafeRelease();
	IndexBuffer.SafeRelease();
	ClusterBuffer.SafeRelease();
	ClusterBufferSRV.SafeRelease();
	SplatClusterIndexBuffer.SafeRelease();
	SplatClusterIndexBufferSRV.SafeRelease();
	bGPUBuffersCreated = false;
}
