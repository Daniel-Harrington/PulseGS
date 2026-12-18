// Copyright Epic Games, Inc. All Rights Reserved.

#include "NanoGS.h"
#include "HGMFit.h"
#include "GaussianSplatViewExtension.h"
#include "GaussianSplatRenderer.h"
#include "GaussianFoveation.h"
#include "GaussianPointerOverlay.h"
#include "GaussianFrameValidation.h"
#include "GaussianLayerReplay.h"
#include "GaussianMotionStats.h"
#include <atomic>
#include "StereoRendering.h"
#include "GaussianTiledRenderer.h"
#include "GaussianSplatSceneProxy.h"
#include "GaussianGlobalAccumulator.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ShaderCore.h"
#include "SceneViewExtension.h"
#include "Misc/CoreDelegates.h"
#include "Engine/Engine.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "SceneView.h"
#include "SceneRendering.h"
#include "ScreenPass.h"

#define LOCTEXT_NAMESPACE "FNanoGSModule"

static FGaussianLayerReplay EyeLayers[2];
static FGaussianMotionPair MotionPair;
#include "GaussianSettle.inl"
static TAutoConsoleVariable<float> CHGM(TEXT("gs.HGM"),3.f,TEXT("Projected merge tolerance in pixels. 0 disables."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CHGMCoarse(TEXT("gs.HGMCoarse"),1.f,TEXT("Multiplier for the 64-leaf level."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CHGMNear(TEXT("gs.HGMNear"),1000.f,TEXT("Protect geometry within this many cm."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CHGMNearCone(TEXT("gs.HGMNearCone"),1,
    TEXT("HGM near protection: 0 fixed depth, 1 full/half/one-fifth depth from centre to edge."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CHGMSupport(TEXT("gs.HGMSupport"),1.f,TEXT("Parent support radius. A value below 1 approximates the outer Gaussian tails."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CHGMQuads(TEXT("gs.HGMQuads"),1,TEXT("Tighten quads to the opacity cutoff."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CHGMLegacy(TEXT("gs.HGMLegacy"),0,TEXT("Compare the original GFV3 tree."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarPair(TEXT("gs.PairedStereo"),1,
    TEXT("Project both parallel eyes together and sort the union once."), ECVF_RenderThreadSafe);

// The sort key is a function of clip Z and W only. Reject even a one-bit
// difference in either column after conversion to the shader's precision.
static bool ShareDepth(const FSceneView& A, const FSceneView& B, bool bPadded)
{
    const FMatrix44f L(A.ViewMatrices.GetViewMatrix() * A.ViewMatrices.GetProjectionNoAAMatrix());
    const FMatrix44f R(B.ViewMatrices.GetViewMatrix() * B.ViewMatrices.GetProjectionNoAAMatrix());
    // For parallel perspective eyes, a constant offset in axial distance
    // leaves the ordering unchanged. Permit roundoff in the translation
    // only. The angular part and projection must still match exactly.
    if(bPadded && A.ViewMatrices.GetProjectionNoAAMatrix().Equals(B.ViewMatrices.GetProjectionNoAAMatrix(),0)
        && L.M[3][2]==R.M[3][2] && FMath::Abs(L.M[3][3]-R.M[3][3])<.001f)
    {
        bool Parallel=true;
        for(int I=0;I<3;++I)
            Parallel &= L.M[I][2]==R.M[I][2] && L.M[I][3]==R.M[I][3];
        if(Parallel) return true;
    }
    for (int I=0; I<4; ++I)
        if (FMemory::Memcmp(&L.M[I][2], &R.M[I][2], sizeof(float)*2)) return false;
    return true;
}

// Keep the two eye caches independently usable after the paired frame.
void MirrorOrder(FRHICommandListImmediate&, FGaussianGlobalAccumulator&, FGaussianGlobalAccumulator&, uint32);
static TAutoConsoleVariable<int32> CVarEyeCache(TEXT("gs.EyeCache"),2,
    TEXT("Dense game views: 0 shared scratch, 1 retain per-eye projection and order, 2 also replay depth-checked stationary layers."),
    ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarDenseVisibility(TEXT("gs.DenseVisibility"),1,
    TEXT("Stably remove only already-invalid projected splats before dense sorting/drawing."),ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarForceResort(TEXT("gs.ForceResort"),0,
    TEXT("Validation/benchmark: recompute view and sort on stationary frames."),ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarForceSplatVelocity(TEXT("gs.ForceSplatVelocity"), 0,
    TEXT("1 always writes splat motion vectors. 0 automatically selects the shader for the current view."), ECVF_RenderThreadSafe);

static const TCHAR* SplatVelocityConsumer(const FSceneView& View)
{
    if (CVarForceSplatVelocity.GetValueOnRenderThread()) return TEXT("forced");
    if (View.bIsSceneCapture || !View.Family->EngineShowFlags.Game) return TEXT("auxiliary view");
    // Plugins can consume scene velocity independently of Unreal's built-in effects.
    static const auto* DLSSG = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.Streamline.DLSSG.Enable"));
    if (DLSSG && DLSSG->GetValueOnRenderThread()) return TEXT("DLSS frame generation");
    static const IConsoleVariable* XRFrameSynthesis = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFrameSynthesis"));
    static const IConsoleVariable* XRDirectVectors = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Velocity.DirectlyRenderOpenXRMotionVectors"));
    if ((XRFrameSynthesis && XRFrameSynthesis->GetBool()) || (XRDirectVectors && XRDirectVectors->GetBool()))
        return TEXT("OpenXR motion vectors");
    if (View.Family->GetTemporalUpscalerInterface() || IsTemporalAccumulationBasedMethod(View.AntiAliasingMethod))
        return TEXT("temporal upscaling or AA");
    if (View.Family->EngineShowFlags.VisualizeBuffer) return TEXT("buffer visualization");
    const auto& Flags = View.Family->EngineShowFlags;
    if (Flags.VisualizeMotionBlur || Flags.VisualizeTemporalUpscaler || Flags.VisualizeReprojection ||
        Flags.VisualizeDistanceFieldAO) return TEXT("velocity visualization");

    const auto& Settings = View.FinalPostProcessSettings;
    static const auto* MotionBlurQuality = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.MotionBlurQuality"));
    if (Flags.PostProcessing && Flags.MotionBlur && MotionBlurQuality && MotionBlurQuality->GetValueOnRenderThread() > 0 &&
        Settings.MotionBlurAmount > .001f && Settings.MotionBlurMax > .001f) return TEXT("motion blur");

    if (Settings.DynamicGlobalIlluminationMethod != EDynamicGlobalIlluminationMethod::None ||
        Settings.ReflectionMethod != EReflectionMethod::None || IsRayTracingEnabled())
        return TEXT("lighting or reflections");
    static const auto* WaterReflections = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.Water.SingleLayer.Reflection"));
    if (WaterReflections && WaterReflections->GetValueOnRenderThread() > 1) return TEXT("water reflections");
    static const auto* DistanceFields = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.GenerateMeshDistanceFields"));
    if (Flags.DistanceFieldAO && DistanceFields && DistanceFields->GetValueOnRenderThread()) return TEXT("distance-field AO");
    if (static_cast<const FViewInfo&>(View).bHasDistortionPrimitives) return TEXT("refraction");

    FBlendableEntry* Iterator = nullptr;
    if (Flags.PostProcessing && Settings.BlendableManager.IterateBlendables<FPostProcessMaterialNode>(Iterator))
        return TEXT("post-process material");
    return nullptr;
}

// Pass 2 parameter struct: declares IntermediateTexture as an RDG-tracked shader resource
// so that RDG inserts the proper RTV→SRV barrier between Pass 1 (write) and Pass 2 (read).
BEGIN_SHADER_PARAMETER_STRUCT(FGaussianCompositePassParameters, )
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IntermediateTexture)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, OceanXLBackground)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PointerDepthTexture)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

//----------------------------------------------------------------------
// Console Variables for Gaussian Splatting
//----------------------------------------------------------------------

/** Show cluster debug visualization (Nanite-style coloring) */
TAutoConsoleVariable<int32> CVarShowClusterBounds(
	TEXT("gs.ShowClusterBounds"),
	0,
	TEXT("Debug visualization for Gaussian Splat clusters (Nanite-style).\n")
	TEXT("When enabled, shows cluster colors on black background (like Nanite debug view).\n")
	TEXT(" 0: Off (default)\n")
	TEXT(" 1: Show cluster colors (each cluster gets a unique random color)"),
	ECVF_RenderThreadSafe);

/** Maximum number of splats the global accumulator will allocate working buffers for.
 *  Caps VRAM usage for ViewData/sort/histogram buffers. If total visible splats exceed
 *  this budget (after Nanite LOD compaction), excess splats are simply not rendered.
 *  When budget is active, closer assets get priority (farther assets culled first).
 *  Default: 0 (unlimited). Example: 3M budget uses ~195 MB working buffers. */
TAutoConsoleVariable<int32> CVarMaxRenderBudget(
	TEXT("gs.MaxRenderBudget"),
	0,
	TEXT("Maximum number of splats to render per frame (render budget).\n")
	TEXT("Caps global accumulator buffer allocation and GPU-side visible count.\n")
	TEXT("When budget is exceeded, farther assets are culled first (closer assets have priority).\n")
	TEXT("Default: 0 (unlimited). Set to a positive value (e.g. 3000000) to limit splat count."),
	ECVF_RenderThreadSafe);

TAutoConsoleVariable<int32> CVarDenseSampleStride(
	TEXT("gs.DenseSampleStride"),
	1,
	TEXT("Stable sample stride for non-clustered assets with at least five million splats. 1 renders every splat."),
	ECVF_RenderThreadSafe);

/** Debug: Force a specific LOD level for debugging LOD hierarchy */
TAutoConsoleVariable<int32> CVarDebugForceLODLevel(
	TEXT("gs.DebugForceLODLevel"),
	-1,
	TEXT("Force rendering of a specific LOD level for debugging (only affects Nanite-enabled assets).\n")
	TEXT("This ignores normal LOD selection and forces all clusters to use specified level.\n")
	TEXT(" -1: Auto - normal LOD selection based on distance/error (default)\n")
	TEXT("  0: Force leaf clusters only - render original splats (finest detail)\n")
	TEXT("  1+: Force specific LOD level (1 = first parent level, 2 = second, etc.)\n")
	TEXT("Note: Higher levels have fewer, coarser splats. Max level depends on asset size.\n")
	TEXT("Use with gs.ShowClusterBounds 2 to visualize which LOD level is being rendered."),
	ECVF_RenderThreadSafe);

// Export for other modules
int32 GGaussianSplatShowClusterBounds = 0;

// Helper to get the renderer module
static IRendererModule& GetRendererModuleRef()
{
	return FModuleManager::GetModuleChecked<IRendererModule>("Renderer");
}

void FNanoGSModule::StartupModule()
{
	// Register the shader directory so we can use our custom shaders
	UE_LOG(LogTemp, Display, TEXT("PulseGS | Independent fork of NanoGS by Tim Chen (TimChen1383) and contributors | https://github.com/TimChen1383/NanoGaussianSplatting"));
	FString PluginShaderDir = FPaths::Combine(IPluginManager::Get().FindPlugin(TEXT("PulseGS"))->GetBaseDir(), TEXT("Shaders"));
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/NanoGS"), PluginShaderDir);

	// Allocate the global accumulator (buffers are created lazily on first render)
	GlobalAccumulator = MakeUnique<FGaussianGlobalAccumulator>();
    RightAccumulator = MakeUnique<FGaussianGlobalAccumulator>();

	// Register post-opaque render delegate for rendering
	PostOpaqueRenderDelegateHandle = GetRendererModuleRef().RegisterPostOpaqueRenderDelegate(
		FPostOpaqueRenderDelegate::CreateRaw(this, &FNanoGSModule::OnPostOpaqueRender_RenderThread));

	// Defer view extension creation until GEngine is valid
	// (StartupModule runs before GEngine is initialized, causing an ensure failure)
	PostEngineInitDelegateHandle = FCoreDelegates::OnPostEngineInit.AddRaw(this, &FNanoGSModule::OnPostEngineInit);

	UE_LOG(LogTemp, Log, TEXT("GaussianSplatting module started. Shader directory: %s"), *PluginShaderDir);
}

void FNanoGSModule::OnPostEngineInit()
{
	// Skip view extension creation during cooking/commandlet — GEngine is null in those contexts
	if (IsRunningCommandlet() || !GEngine)
	{
		UE_LOG(LogTemp, Log, TEXT("GaussianSplatting: Skipping ViewExtension creation (commandlet/cook mode)"));
		return;
	}

	// Now GEngine is valid — safe to create the view extension
	ViewExtension = FSceneViewExtensions::NewExtension<FGaussianSplatViewExtension>();

	if (!ViewExtension.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("GaussianSplatting: Failed to create ViewExtension!"));
	}
	else
	{
		UE_LOG(LogTemp, Log, TEXT("GaussianSplatting: ViewExtension created successfully (deferred init)"));
	}
}

void FNanoGSModule::OnPostOpaqueRender_RenderThread(FPostOpaqueRenderParameters& Parameters)
{
	FGaussianSplatViewExtension* Ext = FGaussianSplatViewExtension::Get();
	if (!Ext || !Parameters.GraphBuilder || !Parameters.View)
	{
		return;
	}

	FRDGBuilder& GraphBuilder = *Parameters.GraphBuilder;
	const FSceneView* SceneView = reinterpret_cast<const FSceneView*>(Parameters.View);

	TArray<FGaussianSplatSceneProxy*> Proxies;
	Ext->GetRegisteredProxies(Proxies);

	if (GMaxRHIFeatureLevel < ERHIFeatureLevel::SM6 && !Proxies.IsEmpty())
    {
        static bool Warned=false;
        if (!Warned) UE_LOG(LogTemp,Warning,TEXT("NanoGS Pulse requires Shader Model 6. Select DX12 and SM6 in Windows project settings, then restart Unreal."));
        Warned=true;
        return;
    }

    if (Proxies.Num() == 0)
	{
		return;
	}

	// Sort proxies back-to-front for correct depth ordering
	if (Proxies.Num() > 1)
	{
		FVector CameraPosition = SceneView->ViewMatrices.GetViewOrigin();
		Proxies.Sort([CameraPosition](const FGaussianSplatSceneProxy& A, const FGaussianSplatSceneProxy& B)
		{
			float DistA = FVector::DistSquared(CameraPosition, A.GetBounds().Origin);
			float DistB = FVector::DistSquared(CameraPosition, B.GetBounds().Origin);
			return DistA > DistB;
		});
	}

	FRDGTexture* ColorTexture = Parameters.ColorTexture;
	FRDGTexture* DepthTexture = Parameters.DepthTexture;
	FRDGTexture* VelocityTexture = Parameters.VelocityTexture;
	if (!ColorTexture)
	{
		return;
	}

	int32 DebugMode = CVarShowClusterBounds.GetValueOnRenderThread();

	// Create intermediate render target for sRGB-space alpha blending.
	// Gaussian splatting trains in sRGB space, so blending must happen in sRGB space
	// to produce correct colors. After compositing, we convert sRGB→linear for SceneColor.
	FRDGTextureDesc IntermediateDesc = FRDGTextureDesc::Create2D(
		ColorTexture->Desc.Extent,
		PF_FloatRGBA,  // Need alpha channel for accumulation tracking
		FClearValueBinding(FLinearColor::Transparent),
		TexCreate_RenderTargetable | TexCreate_ShaderResource);
	FRDGTexture* IntermediateTexture = GraphBuilder.CreateTexture(IntermediateDesc, TEXT("GaussianSplatIntermediateRT"));

	// Pass 1: Render splats to intermediate RT (sRGB blending)
	auto* Pass1Parameters = GraphBuilder.AllocParameters<FGaussianDrawPass>();
	Pass1Parameters->RenderTargets[0] = FRenderTargetBinding(IntermediateTexture, ERenderTargetLoadAction::EClear);
	// The active draw path selects the velocity attachment below.
	if (DepthTexture)
	{
		// Enable depth writes so TSR/TAA can properly detect disocclusion
		// Splats will write their center depth for each rendered pixel
		Pass1Parameters->RenderTargets.DepthStencil = FDepthStencilBinding(
			DepthTexture,
			ERenderTargetLoadAction::ELoad,
			ERenderTargetLoadAction::ELoad,
			FExclusiveDepthStencil::DepthWrite_StencilWrite
		);
	}

	if (!GlobalAccumulator.IsValid())
	{
		return;
	}

	//------------------------------------------------------------------
	// GLOBAL ACCUMULATOR PATH: Phase 1 (per-proxy CalcViewData) +
	// Phase 2 (single CalcDistances + RadixSort) + single DrawSplats
	//------------------------------------------------------------------

		// Build the list of visible proxies and compute total splat count (CPU-side)
		struct FProxyRenderInfo
		{
			FGaussianSplatSceneProxy* Proxy;
			FMatrix LocalToWorld;
			uint32 GlobalBaseOffset;
			uint32 SampleStride;
			bool bFoveated;
			bool bUseLODRendering;
			float DistanceToCamera;  // For budget priority sorting (closer = higher priority)
		};
		TArray<FProxyRenderInfo> VisibleProxies;
		uint32 TotalSplatCount = 0;
		bool bAllNanite = true;  // True if every visible proxy supports compaction
		const int32 CurrentDebugForceLODLevel = CVarDebugForceLODLevel.GetValueOnRenderThread();
		const uint32 DenseStride = DebugMode == 0 && CurrentDebugForceLODLevel < 0
			? FMath::Clamp(CVarDenseSampleStride.GetValueOnRenderThread(), 1, 3) : 1;

		FVector CameraLocation = SceneView->ViewLocation;

		for (FGaussianSplatSceneProxy* Proxy : Proxies)
		{
			if (!Proxy) continue;
			if (&Proxy->GetScene() != SceneView->Family->Scene) continue;
			if (!Proxy->IsShown(SceneView)) continue;

			const FBoxSphereBounds& Bounds = Proxy->GetBounds();
			if (!SceneView->ViewFrustum.IntersectBox(Bounds.Origin, Bounds.BoxExtent)) continue;

			FGaussianSplatGPUResources* GPUResources = Proxy->GetGPUResources();
			if (!GPUResources || !GPUResources->IsValid()) continue;

			FProxyRenderInfo Info;
			Info.Proxy = Proxy;
			Info.LocalToWorld = Proxy->GetLocalToWorld();
			Info.GlobalBaseOffset = 0;  // Will be computed after sorting
            Info.bFoveated = GaussianFoveation::IsEnabled() && DebugMode == 0 && CurrentDebugForceLODLevel < 0
                && !SceneView->bIsSceneCapture && GPUResources->EnsureFoveationResources(FRHICommandListImmediate::Get());
			Info.SampleStride = !Info.bFoveated && !GPUResources->bEnableNanite && Proxy->GetSplatCount() >= 5000000 ? DenseStride : 1;
			Info.bUseLODRendering = GPUResources->bEnableNanite && GPUResources->bHasLODSplats;
			Info.DistanceToCamera = FVector::Dist(Bounds.Origin, CameraLocation);
			VisibleProxies.Add(Info);

			// All proxies must support Nanite compaction for the fast global path
			if (!GPUResources->bEnableNanite || !GPUResources->bHasClusterData || !GPUResources->bSupportsCompaction)
			{
				bAllNanite = false;
			}
		}

		// Sort by distance: closer proxies first (get budget priority when MaxRenderBudget is active)
		VisibleProxies.Sort([](const FProxyRenderInfo& A, const FProxyRenderInfo& B)
		{
			return A.DistanceToCamera < B.DistanceToCamera;
		});

		// Compute GlobalBaseOffset and TotalSplatCount after sorting
		for (FProxyRenderInfo& Info : VisibleProxies)
		{
			Info.GlobalBaseOffset = TotalSplatCount;
			TotalSplatCount += FMath::DivideAndRoundUp((uint32)Info.Proxy->GetSplatCount(), Info.SampleStride);
		}

		// Safety: global accumulator only supports up to MAX_PROXY_COUNT proxies
		if ((uint32)VisibleProxies.Num() > FGaussianGlobalAccumulator::MAX_PROXY_COUNT)
		{
			bAllNanite = false;
		}

		if (TotalSplatCount == 0)
		{
			return;
		}

		// Check camera-static skip: if nothing has changed, skip Phase 1+2 and reuse cached sort
		// Use ProjectionNoAAMatrix to ignore TSR/TAA per-frame jitter that changes every frame
		FMatrix CurrentVP = SceneView->ViewMatrices.GetViewMatrix() * SceneView->ViewMatrices.GetProjectionNoAAMatrix();
		const bool bFoveatedView = VisibleProxies.ContainsByPredicate([](const FProxyRenderInfo& Info){ return Info.bFoveated; });
        TOptional<FGaussianFoveationFocus> Focus;
        if (bFoveatedView) Focus = GaussianFoveation::GetFocus(*SceneView);
        int32 CurrentDebugMode = DebugMode;
        const FIntRect CurrentViewRect = static_cast<const FViewInfo&>(*SceneView).ViewRect;

        const bool bOceanXL = VisibleProxies.Num() == 1 && VisibleProxies[0].Proxy->GetGPUResources()->OceanXLBufferSRV.IsValid();
		const bool bDenseVisibility = !bAllNanite && DebugMode == 0 && (bOceanXL || bFoveatedView || CVarDenseVisibility.GetValueOnRenderThread()!=0);
        const bool bTiled = !bOceanXL && bDenseVisibility && DepthTexture && FGaussianTiledRenderer::IsEnabled();
        const TCHAR* VelocityReason = (bDenseVisibility && !bTiled) ? SplatVelocityConsumer(*SceneView) : TEXT("alternate renderer");
        const bool bColorOnly = VelocityReason == nullptr;
        if (!bColorOnly && VelocityTexture)
            Pass1Parameters->RenderTargets[1] = FRenderTargetBinding(VelocityTexture, ERenderTargetLoadAction::ELoad);
        if (!SceneView->bIsSceneCapture && SceneView->Family->EngineShowFlags.Game)
        {
            static const TCHAR* PreviousMode = nullptr;
            const TCHAR* Mode = bColorOnly ? TEXT("colour only") : VelocityReason;
            if (PreviousMode != Mode)
            {
                UE_LOG(LogTemp, Display, TEXT("NanoGS motion vectors: %s"), Mode);
                PreviousMode = Mode;
            }
        }
        // The shared proxy cache cannot represent both eyes. Associate immutable
        // resource identity and all projection inputs with the actual GPU buffers.
        const int32 CacheMode = CVarEyeCache.GetValueOnRenderThread();
        const bool bEligible = CacheMode > 0 && bDenseVisibility && bColorOnly && !bOceanXL &&
            !bFoveatedView && VisibleProxies.Num()==1 && !VisibleProxies[0].Proxy->GetGPUResources()->bHasClusterData &&
            !SceneView->bIsSceneCapture && DepthTexture && DepthTexture->Desc.NumSamples == 1 &&
            DenseStride == 1 && CVarMaxRenderBudget.GetValueOnRenderThread() == 0 &&
            CVarForceResort.GetValueOnRenderThread() == 0 && CurrentDebugForceLODLevel < 0;
        FVector4f HGM(0,0,0,0);
        const bool bNearCone = CHGMNearCone.GetValueOnRenderThread() != 0;
        const bool bLegacyTree = CHGMLegacy.GetValueOnRenderThread() != 0;
        const float MergePixels = CHGM.GetValueOnRenderThread();
        if (bEligible && !bTiled && MergePixels > 0 && VisibleProxies[0].Proxy->GetSHOrder()>0 &&
            VisibleProxies[0].Proxy->GetGPUResources()->EnsureHGM(FRHICommandListImmediate::Get(),bLegacyTree))
        {
            HGM = FVector4f(MergePixels, FMath::Max(0.f,CHGMCoarse.GetValueOnRenderThread()),
                FMath::Max(0.f,CHGMNear.GetValueOnRenderThread()), (CHGMQuads.GetValueOnRenderThread() ? 1.f : -1.f) * FMath::Clamp(CHGMSupport.GetValueOnRenderThread(),.55f,1.f));
        }
        const int32 Eye = bEligible && IStereoRendering::IsStereoEyeView(*SceneView) &&
            !IStereoRendering::IsAPrimaryView(*SceneView) ? 1 : 0;
        auto* RawAccumulator = Eye ? RightAccumulator.Get() : GlobalAccumulator.Get();
        auto* Replay = &EyeLayers[Eye];
        TOptional<FGaussianViewKey> Key;
        if (bEligible)
        {
            const auto& Info = VisibleProxies[0];
            Key.Emplace(FGaussianViewKey{
                Info.Proxy->GetGPUResources()->ResourceGeneration, SceneView->ViewMatrices.GetViewMatrix(),
                SceneView->ViewMatrices.GetProjectionNoAAMatrix(), Info.LocalToWorld,
                SceneView->ViewMatrices.GetViewOrigin(), CurrentViewRect, IntermediateDesc.Extent,
                Info.Proxy->GetOpacityScale(), Info.Proxy->GetSplatScale(), Info.Proxy->GetSHOrder(), DepthTexture->Desc.Format});
            if (HGM.X > 0)
            {
                Key->HGM = HGM;
                Key->bLegacyTree = bLegacyTree;
                Key->bNearCone = bNearCone;
                if (IStereoRendering::IsStereoEyeView(*SceneView) && SceneView->Family->Views.Num() == 2)
                {
                    const auto& Mate = SceneView->Family->Views[1-Eye]->ViewMatrices;
                    Key->MateVP = Mate.GetViewMatrix() * Mate.GetProjectionNoAAMatrix();
                }
            }
        }
		bool bCanSkip = !bEligible && !Replay->Key.IsSet() && RawAccumulator->CachedFoveation == Focus && CVarForceResort.GetValueOnRenderThread()==0 && RawAccumulator->bHasCachedSortData &&
			RawAccumulator->bCachedDenseVisibility == bDenseVisibility &&
			RawAccumulator->CachedTotalSplatCount == TotalSplatCount &&
            RawAccumulator->CachedViewRect == CurrentViewRect &&
			RawAccumulator->CachedViewProjectionMatrix.Equals(CurrentVP, 0.0f);

		if (bCanSkip)
		{
			for (const FProxyRenderInfo& Info : VisibleProxies)
			{
				FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
				float ProxyErrorThreshold = FMath::Max(0.1f, Info.Proxy->GetLODErrorThreshold());
				if (!GPUResources->bHasCachedSortData ||
					!GPUResources->CachedViewProjectionMatrix.Equals(CurrentVP, 0.0f) ||
					!GPUResources->CachedLocalToWorld.Equals(Info.LocalToWorld, 0.0f) ||
					GPUResources->CachedOpacityScale != Info.Proxy->GetOpacityScale() ||
					GPUResources->CachedSplatScale != Info.Proxy->GetSplatScale() ||
					GPUResources->CachedErrorThreshold != ProxyErrorThreshold ||
					GPUResources->CachedDebugMode != CurrentDebugMode ||
					GPUResources->CachedDebugForceLODLevel != CurrentDebugForceLODLevel)
				{
					bCanSkip = false;
					break;
				}
			}
		}

        static const bool MotionEnabled=PulseDefault();
        bool bMotion = MotionEnabled && bEligible && CacheMode>=2 && HGM.X==3.f && !bTiled &&
            Key.IsSet() && IStereoRendering::IsStereoEyeView(*SceneView) && SceneView->Family->Views.Num()==2 &&
            SceneView->Family->Views[Eye]==SceneView && SceneView->Family->Views[1-Eye]->bIsViewInfo &&
            CurrentViewRect.Size()==static_cast<const FViewInfo*>(SceneView->Family->Views[1-Eye])->ViewRect.Size() &&
            SceneView->IsPerspectiveProjection() && !SplatVelocityConsumer(*SceneView->Family->Views[1-Eye]);
        static const bool Refine=GSPulse() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoAdaptive")) &&
            !FParse::Param(FCommandLine::Get(),TEXT("GSNoRefine"));
        static const bool TimeSettle=FParse::Param(FCommandLine::Get(),TEXT("GorgeSettleTiming"));
        const bool bSettled=bMotion && Refine && Settle.Select(*SceneView,Eye,Key.GetValue());
        if (TimeSettle && bMotion && Refine && !Eye) Settle.Observe();
        if (bSettled)
        {
            // Use the original Full path. Zero W too, otherwise its quads
            // would still use the Detail trim. Never save a warped layer.
            bMotion=false;
            HGM=FVector4f(0,0,0,0);
            Key->HGM=HGM;
            Key->bLegacyTree=Key->bNearCone=false;
            Key->MateVP=FMatrix::Identity;
        }
        FRDGTextureRef Weighted=nullptr;
        bool QueueTiles=false;
        if (bMotion && !Eye)
        {
            MotionPair.Begin(GraphBuilder,*SceneView,Key.GetValue(),DepthTexture);
            QueueTiles=!GSFlow() && GSVariant(8) && MotionPair.bPartial && MotionPair.Age<=2 && !MotionPair.Refresh &&
                FVector::DistSquared(MotionPair.Eyes[MotionPair.Source[0]].Origin,Key->Origin)<.25;
            // An incomplete list must never become a stationary cache hit.
            if (MotionPair.bPartial || MotionPair.bWasPartial)
                for (auto& Entry : EyeLayers) Entry.Reset();
        }
        if (bMotion && MotionPair.Family==SceneView->Family && MotionPair.Frame==SceneView->Family->FrameNumber)
        {
            if(!Eye && MotionPair.bMicro) ++MicroCount;
            const bool Padding=GSPulse() && MotionPair.bRolling && !MotionPair.bSurface;
            MotionPair.Prepare(GraphBuilder,DepthTexture,Pass1Parameters,Eye,
                Padding?FIntRect(FIntPoint::ZeroValue,CurrentViewRect.Size()+PulseBorder()*2):CurrentViewRect);
        }
        const bool bMicroPass=bMotion && MotionPair.bMicro && MotionPair.Family==SceneView->Family &&
            MotionPair.Frame==SceneView->Family->FrameNumber;
        const bool SurfacePass=Pass1Parameters->SurfaceColor!=nullptr;
        const bool Guard=bMotion && GSPulse() && MotionPair.bRolling && !SurfacePass;
        Pass1Parameters->PaddedView=Guard ? (bMicroPass ? 2u : 1u) : 0u;
        FRDGTextureRef Layer=IntermediateTexture;
        FRDGTextureRef LayerDepth=DepthTexture;
        if(Guard)
        {
            IntermediateDesc.Extent=CurrentViewRect.Size()+PulseBorder()*2;
            Layer=GraphBuilder.CreateTexture(IntermediateDesc,TEXT("GS.Padded"));
            LayerDepth=GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(IntermediateDesc.Extent,
                PF_DepthStencil,FClearValueBinding::DepthFar,TexCreate_ShaderResource|TexCreate_DepthStencilTargetable),
                TEXT("GS.PaddedZ"));
            Pass1Parameters->RenderTargets[0]=FRenderTargetBinding(Layer,ERenderTargetLoadAction::EClear);
            Pass1Parameters->RenderTargets.DepthStencil=FDepthStencilBinding(LayerDepth,
                ERenderTargetLoadAction::EClear,ERenderTargetLoadAction::EClear,FExclusiveDepthStencil::DepthWrite_StencilWrite);
        }
        if(bMotion && GSFlow() && CurrentViewRect.Height()>=96 && !SurfacePass)
        {
            Weighted=GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(IntermediateDesc.Extent,
                PF_R16F,FClearValueBinding::Black,TexCreate_ShaderResource|TexCreate_RenderTargetable),TEXT("GS.WeightedDepth"));
            Pass1Parameters->RenderTargets[1]=FRenderTargetBinding(Weighted,ERenderTargetLoadAction::EClear);
        }
        static const bool bCount = FParse::Param(FCommandLine::Get(), TEXT("ArcticCountPasses"));
        static const bool bRawAccumulationProbe = FParse::Param(FCommandLine::Get(), TEXT("ArcticSplatAccumulationProbe"));
        // Reproject straight into scene colour when nothing needs the intermediate mask.
        const bool Direct=SurfacePass && !bCount && !bRawAccumulationProbe && !FGaussianPointerOverlay::NeedsMask(*SceneView)
            && ColorTexture->Desc.NumSamples==1 && GMaxRHIShaderPlatform==SP_PCD3D_SM6;
        if(Direct)
        {
            Pass1Parameters->RenderTargets[0]=FRenderTargetBinding(ColorTexture,ERenderTargetLoadAction::ELoad);
            Pass1Parameters->PulseMode=2;
            static bool ReportedDirect=false;
            if(!ReportedDirect) UE_LOG(LogTemp,Display,TEXT("GS_PULSE direct composite"));
            ReportedDirect=true;
        }
        if(SurfacePass) bCanSkip=false;
        if (bEligible && !SurfacePass)
            bCanSkip = Key.IsSet() && Replay->Key == Key && RawAccumulator->bHasCachedSortData &&
                RawAccumulator->CachedTotalSplatCount == TotalSplatCount;
        if (!bCanSkip) Replay->Reset();
        const bool bPairable = bEligible && !bTiled && GMaxRHIFeatureLevel >= ERHIFeatureLevel::SM5 && CVarPair.GetValueOnRenderThread() &&
            IStereoRendering::IsStereoEyeView(*SceneView) && SceneView->Family->Views.Num() == 2;
        auto* Other = RightAccumulator.Get();
        // Save the opaque depth and full colour on the first exact draw,
        // without waiting for another identical pose to prime the cache.
        const bool bCheckLayer = bEligible && (bCanSkip || bSettled) && CacheMode >= 2;
        if (bCheckLayer)
            Replay->Prepare(GraphBuilder,DepthTexture,Pass1Parameters,*RawAccumulator,CurrentViewRect);

        if (bSettled && !Eye)
        {
            const bool Cached=Pass1Parameters->ReplayArgs!=nullptr;
            if (Cached) ++SettleReuseCount; else ++SettleCount;
            static const bool Audit=FParse::Param(FCommandLine::Get(),TEXT("MotionAudit"));
            if (Audit || Settle.bFirst)
                UE_LOG(LogTemp,Display,TEXT("GS_SETTLE frame=%u route=%s"),Settle.Frame,Cached?TEXT("depth_checked"):TEXT("full"));
            if (Audit)
                UE_LOG(LogTemp,Display,TEXT("GS_MOTION frame=%u kind=%s age=0"),Settle.Frame,Cached?TEXT("static"):TEXT("anchor"));
        }

        // Grab index buffer from the first proxy (all proxies use identical quad geometry)
		FBufferRHIRef SharedIndexBuffer;
		if (VisibleProxies.Num() > 0)
		{
			FGaussianSplatGPUResources* FirstRes = VisibleProxies[0].Proxy->GetGPUResources();
			SharedIndexBuffer = FirstRes ? FirstRes->IndexBuffer : FBufferRHIRef();
		}



		// Read render budget for global accumulator buffer cap.
		// Disable budget when forcing LOD level — the debug command needs to show
		// all assets regardless of splat count (user expects to see quality vs performance).
		int32 BudgetVal = CVarMaxRenderBudget.GetValueOnRenderThread();
		uint32 MaxRenderBudget = (BudgetVal > 0) ? (uint32)BudgetVal : 0;
		if (CurrentDebugForceLODLevel >= 0)
		{
			MaxRenderBudget = 0;  // Unlimited — debug mode overrides budget
		}

		const auto OpaqueDepthProbe = CaptureGaussianOpaqueDepth(GraphBuilder, *SceneView, DepthTexture);
		GraphBuilder.AddPass(
			RDG_EVENT_NAME("GaussianSplat_RenderToIntermediate"),
			Pass1Parameters,
			ERDGPassFlags::Raster,
			[SceneView, VisibleProxies, TotalSplatCount, bCanSkip, bAllNanite, RawAccumulator,
			 SharedIndexBuffer, CurrentVP, CurrentViewRect, CurrentDebugMode,
			 CurrentDebugForceLODLevel, DebugMode, MaxRenderBudget, bDenseVisibility, bTiled, bColorOnly, Focus, Replay, Key, Pass1Parameters, Other, Eye, bPairable, QueueTiles, HGM](FRHICommandListImmediate& RHICmdList)
			{
				if (!SceneView) return;
                const bool Guard=Pass1Parameters->PaddedView!=0;
                const bool Micro=Pass1Parameters->PaddedView==2;
                const auto LayerRect=Guard?FIntRect(FIntPoint::ZeroValue,CurrentViewRect.Size()+PulseBorder()*2):CurrentViewRect;
                if(Pass1Parameters->SurfaceColor)
                {
                    FGaussianMotionPair::DrawSurface(RHICmdList,*Pass1Parameters,CurrentViewRect);
                    Replay->Reset();
                    RawAccumulator->bHasCachedSortData=false;
                    return;
                }
                if (bTiled) FGaussianTiledRenderer::BeginView();
				SCOPED_DRAW_EVENT(RHICmdList, GaussianSplatRendering_Global);

				// SAFETY CHECK: Re-validate all proxies before rendering.
				// Proxies may have been destroyed between when we built VisibleProxies
				// and when this lambda executes (RDG deferred execution).
				// We need to rebuild the list with only valid proxies.
				TArray<FProxyRenderInfo> ValidProxies;
				ValidProxies.Reserve(VisibleProxies.Num());
				uint32 NewTotalSplatCount = 0;

				for (const auto& Info : VisibleProxies)
				{
					// Check if proxy is still valid (not destroyed or pending destruction)
					if (Info.Proxy && Info.Proxy->IsValidForRendering())
					{
						FProxyRenderInfo ValidInfo = Info;
						ValidInfo.GlobalBaseOffset = NewTotalSplatCount;
						NewTotalSplatCount += FMath::DivideAndRoundUp((uint32)Info.Proxy->GetSplatCount(), Info.SampleStride);
						ValidProxies.Add(ValidInfo);
					}
				}

				// If no valid proxies remain, skip rendering entirely
				if (ValidProxies.Num() == 0 || NewTotalSplatCount == 0)
				{
					return;
				}

				// Invalidate cache skip if the proxy list changed (some proxies were destroyed)
				// This ensures we don't use stale cached data when the scene has changed
				// Another eye/view can overwrite these shared buffers after graph setup.
                // Recheck the cache at execution, immediately before it is consumed.
                // The primary pass may have populated the right eye after graph setup.
                // Accept it only when the full projection key and the actual buffers agree.
                const bool bCheckPair = Eye && bPairable && Key.IsSet() &&
                    RawAccumulator->CachedTotalSplatCount == NewTotalSplatCount;
                bool bCanSkipAdjusted = (bCanSkip || bCheckPair) && Replay->Key == Key && RawAccumulator->bHasCachedSortData
                    && RawAccumulator->CachedViewProjectionMatrix.Equals(CurrentVP,0.0f)
                    && RawAccumulator->CachedFoveation == Focus
                    && RawAccumulator->bCachedDenseVisibility==bDenseVisibility
                    && RawAccumulator->CachedViewRect==CurrentViewRect;
				if (ValidProxies.Num() != VisibleProxies.Num() || NewTotalSplatCount != TotalSplatCount)
				{
					bCanSkipAdjusted = false;
					// Also invalidate the global accumulator cache since proxy set changed
					RawAccumulator->bHasCachedSortData = false;
				}

				// Initialize color textures (deferred init) - only for valid proxies
				for (const auto& Info : ValidProxies)
				{
					Info.Proxy->TryInitializeColorTexture(RHICmdList);
				}

				// Ensure global buffers are large enough for all splats
				RawAccumulator->ResizeIfNeeded(RHICmdList, NewTotalSplatCount);
                const bool bOceanXLNow = ValidProxies.Num() == 1 && ValidProxies[0].Proxy->GetGPUResources()->OceanXLBufferSRV.IsValid();
                if (RawAccumulator->bOceanXLView != bOceanXLNow) bCanSkipAdjusted = false;
                RawAccumulator->SetOceanXLView(RHICmdList, bOceanXLNow);

				// Re-check if all valid proxies support Nanite compaction
				bool bAllValidNanite = true;
				for (const auto& Info : ValidProxies)
				{
					FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
					if (!GPUResources || !GPUResources->bEnableNanite || !GPUResources->bHasClusterData || !GPUResources->bSupportsCompaction)
					{
						bAllValidNanite = false;
						break;
					}
				}

				// Cap to MAX_PROXY_COUNT
				if ((uint32)ValidProxies.Num() > FGaussianGlobalAccumulator::MAX_PROXY_COUNT)
				{
					bAllValidNanite = false;
				}

				if (bAllValidNanite)
				{
					//==================================================
					// GLOBAL + COMPACTION PATH
					// All proxies are Nanite-enabled: GPU compaction
					// reduces working set from TotalSplatCount → TotalVisible
					// (~140x reduction at LOD5 for a 719K-splat tile).
					//==================================================

					// Ensure fixed-size prefix-sum buffers exist (allocated once)
					RawAccumulator->EnsureCompactionBuffersAllocated(RHICmdList);

					if (!bCanSkipAdjusted)
					{
						// --------------------------------------------------
						// Phase 0: Per-proxy culling + compaction + indirect args
						// Early-out: skip proxies once cumulative splat count
						// exceeds MaxRenderBudget (CPU-side estimate using total
						// splat count as conservative upper bound for visible count).
						// Proxies are sorted by distance, so closer ones get priority.
						// --------------------------------------------------
						int32 NumProcessedProxies = 0;
						uint32 CumulativeSplatCount = 0;

						for (const auto& Info : ValidProxies)
						{
							// Budget early-out: if cumulative total already exceeds budget,
							// skip culling/compaction for remaining (farther) proxies
							if (MaxRenderBudget > 0 && CumulativeSplatCount >= MaxRenderBudget)
							{
								break;
							}

							FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
							if (!GPUResources) continue;  // Extra safety check
							int32 SplatCount = Info.Proxy->GetSplatCount();
							int32 OriginalSplatCount = SplatCount - GPUResources->LODSplatCount;

							// Cluster culling → fills ClusterVisibilityBitmap
							FGaussianSplatRenderer::DispatchClusterCulling(
								RHICmdList, *SceneView, GPUResources,
								Info.LocalToWorld, Info.Proxy->GetLODErrorThreshold(), Info.bUseLODRendering);

							// Compact → fills CompactedSplatIndices + VisibleSplatCountBuffer
							FGaussianSplatRenderer::DispatchCompactSplats(
								RHICmdList, GPUResources,
								SplatCount, OriginalSplatCount, Info.bUseLODRendering);

							// PrepareIndirectArgs → fills IndirectDispatchArgsBuffer for CalcViewData
							FGaussianSplatRenderer::DispatchPrepareIndirectArgs(RHICmdList, GPUResources);

							CumulativeSplatCount += (uint32)SplatCount;
							NumProcessedProxies++;
						}

						// --------------------------------------------------
						// Phase 1: Gather visible counts + GPU prefix sum
						// Only gather from proxies that were actually processed
						// --------------------------------------------------
						for (int32 i = 0; i < NumProcessedProxies; i++)
						{
							FGaussianSplatGPUResources* GPUResources = ValidProxies[i].Proxy->GetGPUResources();
							if (!GPUResources) continue;  // Extra safety check
							FGaussianSplatRenderer::DispatchGatherVisibleCount(
								RHICmdList, GPUResources, RawAccumulator, i);
						}

						// Single 1-thread dispatch: computes prefix sums + writes all indirect args
						FGaussianSplatRenderer::DispatchPrefixSumVisibleCounts(
							RHICmdList, RawAccumulator, NumProcessedProxies, MaxRenderBudget);

						// --------------------------------------------------
						// Phase 2: Per-proxy CalcViewData → global buffer
						// (indirect dispatch, only visible splats per proxy)
						// Only process proxies that went through culling/compaction
						// --------------------------------------------------
						for (int32 i = 0; i < NumProcessedProxies; i++)
						{
							const auto& Info = ValidProxies[i];
							FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
							if (!GPUResources) continue;  // Extra safety check
							int32 SplatCount = Info.Proxy->GetSplatCount();
							int32 OriginalSplatCount = SplatCount - GPUResources->LODSplatCount;

							FGaussianSplatRenderer::DispatchCalcViewDataCompactedGlobal(
								RHICmdList, *SceneView, GPUResources,
								Info.LocalToWorld,
								SplatCount,
								OriginalSplatCount,
								Info.Proxy->GetSHOrder(),
								Info.Proxy->GetOpacityScale(),
								Info.Proxy->GetSplatScale(),
								i,
								RawAccumulator,
								MaxRenderBudget);
						}

						// --------------------------------------------------
						// Phase 3: Single global CalcDistances + RadixSort
						// (all indirect — count driven by GPU prefix sum)
						// --------------------------------------------------
						FGaussianSplatRenderer::DispatchCalcDistancesGlobalIndirect(RHICmdList, RawAccumulator);
						FGaussianSplatRenderer::DispatchRadixSortGlobalIndirect(RHICmdList, RawAccumulator);

						// Update caches — only for processed proxies
						RawAccumulator->bHasCachedSortData = true;
						RawAccumulator->CachedTotalSplatCount = NewTotalSplatCount;
						RawAccumulator->CachedFoveation.Reset();
						RawAccumulator->CachedViewProjectionMatrix = CurrentVP;
                        RawAccumulator->CachedViewRect=CurrentViewRect;

						for (int32 i = 0; i < ValidProxies.Num(); i++)
						{
							FGaussianSplatGPUResources* GPUResources = ValidProxies[i].Proxy->GetGPUResources();
							if (!GPUResources) continue;

							if (i < NumProcessedProxies)
							{
								const auto& Info = ValidProxies[i];
								GPUResources->CachedViewProjectionMatrix = CurrentVP;
								GPUResources->CachedLocalToWorld = Info.LocalToWorld;
								GPUResources->CachedOpacityScale = Info.Proxy->GetOpacityScale();
								GPUResources->CachedSplatScale = Info.Proxy->GetSplatScale();
								GPUResources->CachedErrorThreshold = FMath::Max(0.1f, Info.Proxy->GetLODErrorThreshold());
								GPUResources->CachedDebugMode = CurrentDebugMode;
								GPUResources->CachedDebugForceLODLevel = CurrentDebugForceLODLevel;
								GPUResources->bHasCachedSortData = true;
							}
							else
							{
								// Invalidate cache for budget-skipped proxies so they
								// don't block the camera-static skip check
								GPUResources->bHasCachedSortData = false;
							}
						}
					}

					// Single draw call — instance count from GlobalDrawIndirectArgsBuffer
					FGaussianSplatRenderer::DrawSplatsGlobalIndirect(
						RHICmdList, *SceneView, RawAccumulator, SharedIndexBuffer, DebugMode);
				}
				else
				{
					//==================================================
					// NON-COMPACTION GLOBAL PATH (fallback)
					// Not all proxies are Nanite-enabled.
					// Sorts all NewTotalSplatCount splats (no compaction benefit).
					// Still provides correct cross-tile alpha blending.
					//==================================================

					// Cap splat count to render budget (CPU-side enforcement)
					uint32 CappedTotalSplatCount = NewTotalSplatCount;
					if (MaxRenderBudget > 0 && CappedTotalSplatCount > MaxRenderBudget)
					{
						CappedTotalSplatCount = MaxRenderBudget;
					}

                    const FSceneView* Pair = nullptr;
                    TOptional<FGaussianViewKey> RightKey;
                    if (!bCanSkipAdjusted && bPairable && !Eye && NewTotalSplatCount == TotalSplatCount &&
                        SceneView->Family->Views[0] == SceneView)
                    {
                        const FSceneView* R = SceneView->Family->Views[1];
                        if (R && R->bIsViewInfo && IStereoRendering::IsStereoEyeView(*R) &&
                            !IStereoRendering::IsAPrimaryView(*R) && !SplatVelocityConsumer(*R) &&
                            static_cast<const FViewInfo&>(*R).ViewRect.Size() == CurrentViewRect.Size() && ShareDepth(*SceneView,*R,Guard))
                        {
                            RightKey = Key;
                            if (HGM.X > 0) RightKey->MateVP = CurrentVP;
                            RightKey->View = R->ViewMatrices.GetViewMatrix();
                            RightKey->Projection = R->ViewMatrices.GetProjectionNoAAMatrix();
                            RightKey->Origin = R->ViewMatrices.GetViewOrigin();
                            RightKey->Rect = static_cast<const FViewInfo&>(*R).ViewRect;
                            if (EyeLayers[1].Key != RightKey)
                            {
                                Pair = R;
                                EyeLayers[1].Reset();
                                Other->ResizeIfNeeded(RHICmdList, NewTotalSplatCount);
                                Other->SetOceanXLView(RHICmdList, false);
                            }
                        }
                    }
                    if (!bCanSkipAdjusted)
                    {
                        // --------------------------------------------------
                        // Phase 1: Per-proxy ClusterCulling + CalcViewData
						// --------------------------------------------------
						for (const auto& Info : ValidProxies)
						{
							// Skip proxies that would write beyond the render budget
							if (MaxRenderBudget > 0 && Info.GlobalBaseOffset >= MaxRenderBudget)
							{
								break;  // All subsequent proxies also exceed the budget
							}

							FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
							if (!GPUResources) continue;  // Extra safety check

							// Cluster culling for Nanite-enabled proxies
							if (GPUResources->bEnableNanite && GPUResources->bHasClusterData)
							{
								FGaussianSplatRenderer::DispatchClusterCulling(
									RHICmdList, *SceneView, GPUResources,
									Info.LocalToWorld, Info.Proxy->GetLODErrorThreshold(), Info.bUseLODRendering);
							}

							// CalcViewData → writes to GlobalViewDataBuffer at GlobalBaseOffset
							FGaussianSplatRenderer::DispatchCalcViewDataGlobal(
								RHICmdList, *SceneView, GPUResources,
								Info.LocalToWorld,
								Info.Proxy->GetSplatCount(),
								Info.Proxy->GetSHOrder(),
								Info.Proxy->GetOpacityScale(),
								Info.Proxy->GetSplatScale(),
								Info.bUseLODRendering,
								Info.GlobalBaseOffset,
								Info.SampleStride,
								Info.bFoveated ? &Focus.GetValue() : nullptr,
                                bDenseVisibility,
								MaxRenderBudget,
								RawAccumulator, Pair, Other, Micro ? FVector4f(0,0,0,0) : HGM, !Micro && Key.IsSet() && Key->bNearCone,
                                Pass1Parameters->MotionTiles ? Pass1Parameters->MotionTiles->GetRHI() : nullptr, Eye,
                                Pass1Parameters->BlockDepth ? Pass1Parameters->BlockDepth->GetRHI() : nullptr,Guard);
						}

						// --------------------------------------------------
						// Phase 2: Single global CalcDistances + RadixSort
						// --------------------------------------------------
						if (bDenseVisibility)
						{
							if(QueueTiles && Pair && Pass1Parameters->MotionTiles)
                                FGaussianMotionPair::RenderTiles(RHICmdList,*SceneView,*RawAccumulator,*Other,
                                    Pass1Parameters->MotionTiles->GetRHI(),CappedTotalSplatCount);
                            FGaussianSplatRenderer::DispatchDenseVisibility(RHICmdList,RawAccumulator,CappedTotalSplatCount,true);
							FGaussianSplatRenderer::DispatchRadixSortGlobalIndirect(RHICmdList,RawAccumulator);
                            if (Pair)
                            {
                                MirrorOrder(RHICmdList,*RawAccumulator,*Other,CappedTotalSplatCount);
                                Other->CachedViewProjectionMatrix = RightKey->View * RightKey->Projection;
                                Other->CachedViewRect = RightKey->Rect;
                                Other->CachedTotalSplatCount = NewTotalSplatCount;
                                Other->CachedFoveation.Reset();
                                Other->bCachedDenseVisibility = Other->bHasCachedSortData = true;
                                EyeLayers[1].Key = RightKey;
                                static bool Reported = false;
                                if (!Reported) UE_LOG(LogTemp,Display,TEXT("NanoGS paired projection and union sort active"));
                                Reported = true;
                            }
						}
						else
						{
							FGaussianSplatRenderer::DispatchCalcDistancesGlobal(RHICmdList, RawAccumulator, (int32)CappedTotalSplatCount);
							FGaussianSplatRenderer::DispatchRadixSortGlobal(RHICmdList, RawAccumulator, (int32)CappedTotalSplatCount);
						}
						RawAccumulator->bCachedDenseVisibility=bDenseVisibility;
                        RawAccumulator->CachedFoveation = Focus;

						// Update caches
						RawAccumulator->bHasCachedSortData = true;
						RawAccumulator->CachedTotalSplatCount = NewTotalSplatCount;
						RawAccumulator->CachedViewProjectionMatrix = CurrentVP;
                        RawAccumulator->CachedViewRect=CurrentViewRect;

						for (const auto& Info : ValidProxies)
						{
							FGaussianSplatGPUResources* GPUResources = Info.Proxy->GetGPUResources();
							if (!GPUResources) continue;  // Extra safety check
							GPUResources->CachedViewProjectionMatrix = CurrentVP;
							GPUResources->CachedLocalToWorld = Info.LocalToWorld;
							GPUResources->CachedOpacityScale = Info.Proxy->GetOpacityScale();
							GPUResources->CachedSplatScale = Info.Proxy->GetSplatScale();

							GPUResources->CachedErrorThreshold = FMath::Max(0.1f, Info.Proxy->GetLODErrorThreshold());
							GPUResources->CachedDebugMode = CurrentDebugMode;
							GPUResources->CachedDebugForceLODLevel = CurrentDebugForceLODLevel;
							GPUResources->bHasCachedSortData = true;
						}
					}

					// Single draw call for ALL proxies (capped to render budget)
                    if (bTiled)
                    {
                        FGaussianTiledRenderer::Prepare(RHICmdList,*SceneView,RawAccumulator,CappedTotalSplatCount);
                        RHICmdList.Transition(FRHITransitionInfo(RawAccumulator->GlobalSortKeysBuffer,ERHIAccess::Unknown,ERHIAccess::SRVGraphics));
                        FGaussianSplatRenderer::DrawSplatsGlobalIndirect(RHICmdList,*SceneView,RawAccumulator,SharedIndexBuffer,DebugMode,FGaussianTiledRenderer::GetFallbackArgs());
                    }
                    else if (bDenseVisibility)
                    {
                        const bool bReplay = bCanSkipAdjusted && Pass1Parameters->ReplayArgs;
                        if (GSFlow() && Pass1Parameters->MotionTiles)
                            FGaussianMotionPair::Cover(RHICmdList,*Pass1Parameters,Eye,LayerRect);
                        if (bReplay)
                            FGaussianLayerReplay::DrawLayer(RHICmdList,*Pass1Parameters,CurrentViewRect);
                        FGaussianSplatRenderer::DrawSplatsGlobalIndirect(RHICmdList,*SceneView,RawAccumulator,
                            SharedIndexBuffer,DebugMode,bReplay ? Pass1Parameters->ReplayArgs->GetRHI() : nullptr,true,bColorOnly,!Micro && HGM.W>0,bColorOnly && Pass1Parameters->RenderTargets[1].GetTexture()!=nullptr,Guard);
                        if (Pass1Parameters->MotionTiles)
                            FGaussianMotionPair::Restore(*SceneView,RHICmdList,*Pass1Parameters,Eye,LayerRect);
                    }
					else
						FGaussianSplatRenderer::DrawSplatsGlobal(
							RHICmdList, *SceneView, RawAccumulator,
							SharedIndexBuffer, (int32)CappedTotalSplatCount, DebugMode);
				}
                if (!bCanSkipAdjusted) Replay->Reset();
                Replay->Key = Key;
                if (Micro || Pass1Parameters->MotionTiles)
                {
                    Replay->Key.Reset();
                    RawAccumulator->bHasCachedSortData=false;
                }
			}
		);
        if (bMotion && MotionPair.Family==SceneView->Family && MotionPair.Frame==SceneView->Family->FrameNumber)
        {
            if(!SurfacePass)
            {
                if(Guard)
                {
                    if(!bMicroPass) MotionPair.Save(GraphBuilder,Layer,Weighted,Eye,FIntRect(FIntPoint::ZeroValue,Layer->Desc.Extent));
                    MotionPair.SaveSurface(GraphBuilder,Layer,Weighted,LayerDepth,Eye,CurrentViewRect,IntermediateTexture,DepthTexture);
                }
                else MotionPair.Save(GraphBuilder,IntermediateTexture,Weighted?Weighted:DepthTexture,Eye,CurrentViewRect);
            }
        }
        if (bCheckLayer && !Pass1Parameters->ReplayArgs)
            Replay->Save(GraphBuilder, IntermediateTexture, DepthTexture, CurrentViewRect);

        FRDGTextureRef TileSamples=nullptr;
        if (bTiled) TileSamples=FGaussianTiledRenderer::AddRenderPasses(GraphBuilder,*SceneView,RawAccumulator,IntermediateTexture,DepthTexture,VelocityTexture);
        FRDGTextureRef OceanXLBackground = nullptr;
        if (bOceanXL)
        {
            OceanXLBackground = GraphBuilder.CreateTexture(ColorTexture->Desc, TEXT("OceanXLBackgroundCopy"));
            AddCopyTexturePass(GraphBuilder, ColorTexture, OceanXLBackground);
        }

		if(!Direct)
        {
            // Pass 2: Composite intermediate sRGB RT onto SceneColor (sRGB → linear conversion)
    		// Use FGaussianCompositePassParameters to declare IntermediateTexture as an RDG-tracked
    		// shader resource input. This ensures RDG inserts the required RTV→SRV resource barrier
    		// between Pass 1 (which writes IntermediateTexture as a render target) and this pass
    		// (which reads it as a shader resource). Without this, the GPU may read stale/partial
    		// data from IntermediateTexture, producing rectangular block artifacts.
    		ERenderTargetLoadAction CompositeColorLoadAction = (DebugMode > 0) ? ERenderTargetLoadAction::EClear : ERenderTargetLoadAction::ELoad;
    		FGaussianCompositePassParameters* Pass2Parameters = GraphBuilder.AllocParameters<FGaussianCompositePassParameters>();
    		Pass2Parameters->IntermediateTexture = IntermediateTexture;
            Pass2Parameters->OceanXLBackground = OceanXLBackground;
    		Pass2Parameters->PointerDepthTexture = DepthTexture;
    		Pass2Parameters->RenderTargets[0] = FRenderTargetBinding(ColorTexture, CompositeColorLoadAction);

    		GraphBuilder.AddPass(
    			RDG_EVENT_NAME("GaussianSplat_CompositeToSceneColor"),
    			Pass2Parameters,
    			ERDGPassFlags::Raster,
    			[SceneView, IntermediateTexture, DepthTexture, OceanXLBackground](FRHICommandListImmediate& RHICmdList)
    			{
    				if (!SceneView) return;

    				FRHITexture* IntermediateRHI = IntermediateTexture->GetRHI();
    				if (!IntermediateRHI) return;

    				FGaussianSplatRenderer::CompositeToSceneColor(
    					RHICmdList, *SceneView, IntermediateRHI, OceanXLBackground ? OceanXLBackground->GetRHI() : nullptr);
    				FGaussianPointerOverlay::Draw(RHICmdList, *SceneView, IntermediateRHI, DepthTexture ? DepthTexture->GetRHI() : nullptr);
    			}
    		);
        }
#if !UE_BUILD_SHIPPING
        if (TimeSettle && bSettled && Eye && Settle.bFirst) Settle.Mark(GraphBuilder,ColorTexture);
        // Offline only. Readbacks serialize the GPU and must never enter timing results.
        if (bCount && bDenseVisibility && VisibleProxies.Num() == 1 && !SceneView->bIsSceneCapture)
        {
            const auto* Proxy = VisibleProxies[0].Proxy;
            AddGaussianCountProbe(GraphBuilder,*SceneView,IntermediateTexture,RawAccumulator,TotalSplatCount,
                FMath::Min(Proxy->GetSHOrder(), Proxy->GetGPUResources()->GetSHBands()),bCanSkip);
        }
#endif
        AddGaussianFrameValidation(GraphBuilder,*SceneView,bRawAccumulationProbe ? IntermediateTexture : ColorTexture,DepthTexture,RawAccumulator,SurfacePass?0:TotalSplatCount,bDenseVisibility && !SurfacePass,TileSamples,OpaqueDepthProbe);
}

void FNanoGSModule::ShutdownModule()
{
	// Remove deferred init delegate
	if (PostEngineInitDelegateHandle.IsValid())
	{
		FCoreDelegates::OnPostEngineInit.Remove(PostEngineInitDelegateHandle);
		PostEngineInitDelegateHandle.Reset();
	}

	// Unregister post-opaque render delegate
	if (PostOpaqueRenderDelegateHandle.IsValid())
	{
		GetRendererModuleRef().RemovePostOpaqueRenderDelegate(PostOpaqueRenderDelegateHandle);
		PostOpaqueRenderDelegateHandle.Reset();
	}

	// Release global accumulator GPU buffers from the render thread
	if (GlobalAccumulator.IsValid())
	{
		auto* RawAccumulator = GlobalAccumulator.Release();
        auto* Right = RightAccumulator.Release();
		ENQUEUE_RENDER_COMMAND(ReleaseGlobalAccumulator)(
			[RawAccumulator,Right](FRHICommandListImmediate& RHICmdList)
			{
				FGaussianTiledRenderer::Release();
                for (auto& Entry : EyeLayers) Entry.Reset();
                FGaussianMotionPair::ReleaseTiles();
                MotionPair = FGaussianMotionPair();
                Settle = FGaussianSettle();
                Right->Release();
                delete Right;
                RawAccumulator->Release();
				delete RawAccumulator;
			});
	}

	// Clear the view extension
	ViewExtension.Reset();
}

FNanoGSModule& FNanoGSModule::Get()
{
	return FModuleManager::LoadModuleChecked<FNanoGSModule>("NanoGS");
}

bool FNanoGSModule::IsAvailable()
{
	return FModuleManager::Get().IsModuleLoaded("NanoGS");
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FNanoGSModule, NanoGS)
