#pragma once

#include "GaussianGlobalAccumulator.h"
#include "RenderGraphBuilder.h"
#include "RenderTargetPool.h"
#include "RHIGPUReadback.h"

struct FGaussianViewKey
{
    uint64 ResourceGeneration = 0;
    FMatrix View, Projection, LocalToWorld;
    FVector Origin;
    FIntRect Rect;
    FIntPoint Extent;
    float Opacity, Scale;
    int32 Order;
    EPixelFormat DepthFormat;
    FVector4f HGM = FVector4f(0,0,0,0);
    FMatrix MateVP = FMatrix::Identity;
    bool bLegacyTree = false;
    bool bNearCone = false;

    bool operator==(const FGaussianViewKey& B) const
    {
        return ResourceGeneration == B.ResourceGeneration && View.Equals(B.View,0) &&
            Projection.Equals(B.Projection,0) && LocalToWorld.Equals(B.LocalToWorld,0) &&
            Origin == B.Origin && Rect == B.Rect && Extent == B.Extent &&
            Opacity == B.Opacity && Scale == B.Scale && Order == B.Order && DepthFormat == B.DepthFormat &&
            HGM == B.HGM && bNearCone == B.bNearCone && bLegacyTree == B.bLegacyTree && MateVP.Equals(B.MateVP,0);
    }
};

BEGIN_SHADER_PARAMETER_STRUCT(FGaussianDrawPass,)
    RDG_BUFFER_ACCESS(ReplayArgs, ERHIAccess::IndirectArgs)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SavedLayer)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SavedDepth)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, MotionTiles)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, MotionUV)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BlockDepth)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, MotionLayer)
    SHADER_PARAMETER_RDG_TEXTURE_ARRAY(Texture2D, StripLayers, [6])
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SurfaceColor)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SurfaceZ)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SecondColor)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SecondZ)
    // 0 ordinary view, 1 padded Adaptive, 2 padded unmerged micro-motion reference.
    SHADER_PARAMETER(uint32, PaddedView)
    SHADER_PARAMETER(uint32, FreshStrips)
    // 0 reproject to mask, 1 crop geometry, 2 reproject and composite directly.
    SHADER_PARAMETER(uint32, PulseMode)
    SHADER_PARAMETER(FMatrix44f, SurfaceTransform)
    SHADER_PARAMETER(FMatrix44f, SecondTransform)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

// Render-thread owned, one entry per eye. Only retain a layer after a repeat,
// so a moving camera never pays to save or compare frame-sized textures.
struct FGaussianLayerReplay
{
    TOptional<FGaussianViewKey> Key;
    TRefCountPtr<IPooledRenderTarget> Layer, Opaque, Depth;
    void Reset() { Key.Reset(); Layer.SafeRelease(); Opaque.SafeRelease(); Depth.SafeRelease(); }
    void Prepare(FRDGBuilder& Graph, FRDGTextureRef SceneZ, FGaussianDrawPass* Draw,
        FGaussianGlobalAccumulator& Source, const FIntRect& Rect);
    void Save(FRDGBuilder& Graph, FRDGTextureRef Color, FRDGTextureRef SceneZ, const FIntRect& Rect);
    static void DrawLayer(FRHICommandListImmediate& Cmd, const FGaussianDrawPass& Draw, const FIntRect& Rect);
};

// Each anchor is a complete render. Scratch graph references are shared only
// by the two post-opaque callbacks within the same view family.
struct FGaussianMotionPair
{
    struct FEye
    {
        TRefCountPtr<IPooledRenderTarget> Color, Z, Opaque;
        FMatrix View=FMatrix::Identity;
        FMatrix VP=FMatrix::Identity, Projection=FMatrix::Identity;
        FVector Origin=FVector::ZeroVector;
        FIntRect Rect=FIntRect(0,0,0,0);
        uint32 SavedFrame=0;
    };
    // The previous leading view can be closer to the trailing eye after a refresh.
    FEye Eyes[4], Surface[2];
    bool bSurface=false;
    bool bMicro=false;
    int32 QuietSteps=0;
    FMatrix LastMicroView[2]={FMatrix::Identity,FMatrix::Identity};
    FVector LastMicroEye[2]={FVector::ZeroVector,FVector::ZeroVector};
    bool SelectMicro(bool Continuous);
    TUniquePtr<FRHIGPUTextureReadback> MicroProbe;
    bool ProbePending=false;
    uint32 ProbeFrame=0;
    double MicroDistance=50.;

    void SaveSurface(FRDGBuilder&,FRDGTextureRef,FRDGTextureRef,FRDGTextureRef,int,const FIntRect&,FRDGTextureRef,FRDGTextureRef);
    static void DrawSurface(FRHICommandListImmediate&,const FGaussianDrawPass&,const FIntRect&);
    struct FStrip
    {
        FEye Layer[4];
        int Read[2]={0,1};
        uint32 Update=3;
        FRDGTextureRef Cached[2]={};
    };
    FStrip Strips[6];
    double Phase[2]={0,0};
    uint32 Cursor[2]={0,0};
    bool bRolling=false;
    static int32 BandY(int32 B,int32 Height){return B==6 ? Height : ((B*Height/6)&~15);}
    void ChooseStrips(const FSceneView& View,const FGaussianViewKey& Key,bool& Reuse);
    uint32 Refresh=0;
    int Source[2]={0,1};
    FRDGTextureRef OldColor[2]={nullptr,nullptr};
    TOptional<FGaussianViewKey> Anchor, Previous;
    uint32 Frame=0;
    uint32 Age=0;
    FRDGTextureRef Tiles=nullptr;
    FRDGTextureRef UV=nullptr;
    FRDGTextureRef Blocks=nullptr;
    const FSceneViewFamily* Family=nullptr;
    bool bSave=false;
    bool bPartial=false;
    bool bWasPartial=false;
    void Begin(FRDGBuilder& Graph,const FSceneView& View,const FGaussianViewKey& Key,FRDGTextureRef Depth);
    void Prepare(FRDGBuilder& Graph,FRDGTextureRef Depth,FGaussianDrawPass* Draw,int32 Eye,const FIntRect& Rect);
    void Save(FRDGBuilder& Graph,FRDGTextureRef Color,FRDGTextureRef Depth,int32 Eye,const FIntRect& Rect);
    static void ReleaseTiles();
    static void RenderTiles(FRHICommandListImmediate&,const FSceneView&,FGaussianGlobalAccumulator&,
        FGaussianGlobalAccumulator&,FRHITexture*,uint32);
    static void Cover(FRHICommandListImmediate& Cmd,const FGaussianDrawPass& Draw,int32 Eye,const FIntRect& Rect);
    static void Restore(const FSceneView& View,FRHICommandListImmediate& Cmd,const FGaussianDrawPass& Draw,int32 Eye,const FIntRect& Rect);
};
