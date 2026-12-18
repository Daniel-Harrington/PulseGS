#include "HGMFit.h"
#include "SceneRendering.h"
#include "Misc/CommandLine.h"
#include "GaussianMotionStats.h"
#include <atomic>

static std::atomic<uint32> AnchorCount{0}, RepairCount{0}, MixedCount{0}, SurfaceCount{0};
uint32 GetGaussianSurfaceCount() {return SurfaceCount.load();}
uint32 GetGaussianMixedCount() {return MixedCount.load();}
void GetGaussianMotionCounts(uint32& Refreshes, uint32& Reprojections)
{
    Refreshes=AnchorCount.load();
    Reprojections=RepairCount.load();
}

class FGSReprojectCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSReprojectCS);
    SHADER_USE_PARAMETER_STRUCT(FGSReprojectCS,FGlobalShader);
    class FFlow : SHADER_PERMUTATION_BOOL("GS_FLOW");
    class FPadded : SHADER_PERMUTATION_BOOL("GS_PADDED");
    class FConfidence : SHADER_PERMUTATION_BOOL("GS_STRIP_CONFIDENCE");
    using FPermutationDomain=TShaderPermutationDomain<FFlow,FPadded,FConfidence>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, AnchorZ)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, ReferenceRGBA)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, FlowDepth)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, AnchorOpaque)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, CurrentZ)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<uint>, OutTiles)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<uint2>, OutUV)
        SHADER_PARAMETER(FMatrix44f, ToAnchor)
        SHADER_PARAMETER(float, NearLimit)
        SHADER_PARAMETER(uint32, ReprojectFlags)
        SHADER_PARAMETER(FUintVector2, Rows)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
        SHADER_PARAMETER(uint32, EyeIndex)
    END_SHADER_PARAMETER_STRUCT()
};
class FGSBlockDepthCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSBlockDepthCS);
    SHADER_USE_PARAMETER_STRUCT(FGSBlockDepthCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, CurrentZ)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<uint>, SourceMask)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, BlockZ)
        SHADER_PARAMETER(uint32, FineMask)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
        SHADER_PARAMETER(uint32, EyeIndex)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSBlockDepthCS,"/Plugin/NanoGS/Private/Motion.usf","BlockCS",SF_Compute);

class FGSMotionSumCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSMotionSumCS);
    SHADER_USE_PARAMETER_STRUCT(FGSMotionSumCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<uint>, SourceMask)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<uint>, Prefix)
        SHADER_PARAMETER(FUintVector2, GridSize)
        SHADER_PARAMETER(uint32, Vertical)
        SHADER_PARAMETER(uint32, FineMask)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSMotionSumCS,"/Plugin/NanoGS/Private/Motion.usf","PrefixCS",SF_Compute);

#include "GaussianRepairTiles.inl"

class FGSRestorePS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSRestorePS);
    SHADER_USE_PARAMETER_STRUCT(FGSRestorePS,FGlobalShader);
    class FLocal : SHADER_PERMUTATION_BOOL("GS_LOCAL");
    using FPermutationDomain=TShaderPermutationDomain<FLocal>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_SRV(StructuredBuffer<uint>, LocalCounts)
        SHADER_PARAMETER_SRV(StructuredBuffer<uint>, LocalSlots)
        SHADER_PARAMETER(uint32, FineMask)
        SHADER_PARAMETER_TEXTURE(Texture2D, AnchorColor)
        SHADER_PARAMETER_TEXTURE(Texture2D<uint>, MotionTiles)
        SHADER_PARAMETER_TEXTURE(Texture2D<uint2>, MotionUV)
        SHADER_PARAMETER_SAMPLER(SamplerState, LinearClamp)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
        SHADER_PARAMETER(uint32, EyeIndex)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSReprojectCS,"/Plugin/NanoGS/Private/Motion.usf","ReprojectCS",SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FGSRestorePS,"/Plugin/NanoGS/Private/Motion.usf","RestorePS",SF_Pixel);

#include "GaussianAdaptive.inl"
#include "GaussianMicro.inl"
#include "GaussianStrips.inl"
#include "GaussianPulse.inl"

void FGaussianMotionPair::Begin(FRDGBuilder& Graph,const FSceneView& View,const FGaussianViewKey& Key,FRDGTextureRef Depth)
{
    static const int32 Interval=[](){
        int32 N=10;
        FParse::Value(FCommandLine::Get(),TEXT("MotionInterval="),N);
        return FMath::Clamp(N,2,12);
    }();
    const auto& Views=View.Family->Views;
    const bool Continuous=Frame+1==View.Family->FrameNumber;
    Frame=View.Family->FrameNumber;
    Family=View.Family;
    bWasPartial=bPartial;
    bPartial=bSave=bSurface=false;
    Refresh=0;
    Source[0]=0;Source[1]=1;
    const bool Predict=GSVariant(1);
    bRolling=GSFlow() && Key.Rect.Height()>=96;
    Tiles=UV=Blocks=nullptr;
    if (!GSPulse() && Continuous && !View.bCameraCut && !Views[1]->bCameraCut && Previous.IsSet() && Previous.GetValue()==Key && !bWasPartial) return;
    const bool ResetMotion=SelectMicro(Continuous);
    bool Reuse=!ResetMotion && Continuous && !View.bCameraCut && !Views[1]->bCameraCut && Anchor.IsSet() &&
        (Predict || Age+1<uint32(Interval)) && (GSPulse() || !Previous.IsSet() || !(Previous.GetValue()==Key));
    if (Reuse)
    {
        // Compare every non-pose input with the last *complete* stereo render.
        auto Common=Key;
        Common.Origin=Anchor->Origin;
        Common.View=Anchor->View;
        Common.MateVP=Anchor->MateVP;
        Reuse=Common==Anchor.GetValue() && (Predict || FVector::DistSquared(Key.Origin,Anchor->Origin)<64.);
        if (!Predict) for (int i=0;i<3;++i)
            Reuse &= (Key.View.GetColumn(i) | Anchor->View.GetColumn(i)) > .9945;
        if(!bRolling) for (int i=0;i<2;++i)
        {
            const auto& A=Eyes[i];
            const auto& Eye=*static_cast<const FViewInfo*>(Views[i]);
            Reuse &= A.Color && A.Z && A.Opaque && A.Rect==Eye.ViewRect &&
                A.Projection.Equals(Eye.ViewMatrices.GetProjectionNoAAMatrix(),0) &&
                (Predict || (FVector::DistSquared(A.Origin,Eye.ViewMatrices.GetViewOrigin())<64. &&
                A.SavedFrame==Eyes[0].SavedFrame && Frame-A.SavedFrame<uint32(Interval)));
        }
    }
    if(Reuse && bRolling && GSPulse())
    {
        // Always start from a pair that traversed the scene. Never feed a
        // synthesized surface back into the cache. Invalidate both eyes together.
        bool Valid=true;
        for(int i=0;i<2;++i)
        {
            const auto& A=Surface[i];
            const auto& Eye=*static_cast<const FViewInfo*>(Views[i]);
            Valid &= A.Color && A.Z && A.Rect==Eye.ViewRect &&
                A.Projection.Equals(Eye.ViewMatrices.GetProjectionNoAAMatrix(),0) &&
                (bMicro || GSSurfaceFresh(Frame-A.SavedFrame,Eye.ViewMatrices.GetViewOrigin()-A.Origin,Eye.ViewMatrices.GetViewMatrix()) || (A.View.Equals(Eye.ViewMatrices.GetViewMatrix(),0))) &&
                FVector::DistSquared(Eye.ViewMatrices.GetViewOrigin(),A.Origin)<176.;
            for(int j=0;j<3;++j)
                Valid &= (Eye.ViewMatrices.GetViewMatrix().GetColumn(j)|A.View.GetColumn(j))>.9978;
        }
        if(Valid)
        {
            bSurface=true; bPartial=true; Age=Frame-Surface[0].SavedFrame;
            return;
        }
    }
    // Only a complete unmerged geometry pass may seed the micro-motion path.
    if(bMicro) Reuse=false;
    if(bRolling) ChooseStrips(View,Key,Reuse);
    else if (Reuse && Predict && Previous.IsSet())
    {
        // Select a complete reference independently per eye. A trailing eye
        // can cross the previous leading eye's position during a sideways move.
        const FVector Step=Key.Origin-Previous->Origin;
        double Risk[2]={};
        for(int i=0;i<2;++i)
        {
            const auto& M=Views[i]->ViewMatrices;
            double Best=1.e9;
            for(int j=0;j<4;++j)
            {
                const auto& A=Eyes[j];
                if(!A.Color || !A.Z || !A.Opaque) continue;
                const bool Turning=Step.SizeSquared()<.09 && FVector::DistSquared(M.GetViewOrigin(),A.Origin)<2.25;
                if(Frame-A.SavedFrame>=uint32(Turning ? FMath::Min(16,Interval+6) : Interval)) continue;
                bool Match=true;
                for(int k=0;k<3;++k)
                    Match &= (M.GetViewMatrix().GetColumn(k)|A.View.GetColumn(k))>(Turning ? .9782 : .9945);
                const FVector D=M.GetViewOrigin()-A.Origin;
                if(!Match || D.SizeSquared()>=64.) continue;
                const double Cost=D.SizeSquared()+(i==(j&1) ? 0. : 1.)+.1*(Frame-A.SavedFrame);
                if(Cost>=Best) continue;
                Best=Cost; Source[i]=j;
                // One frame of linear head motion, capped so a cut never
                // causes speculative work far away from the real view.
                Risk[i]=(D+Step.GetClampedToMaxSize(3.2)).SizeSquared();
            }
            if(Best>=1.e9) Refresh|=1u<<i;
        }
        if(!Refresh && Step.SizeSquared()>.15)
        {
            int lead=(Step|(Views[1]->ViewMatrices.GetViewOrigin()-Key.Origin))>0 ? 1 : 0;
            if(Risk[lead]>=64.) Refresh=1u<<lead;
        }
        if(Refresh==3) Reuse=false;
    }
    Previous=Key;
    if (!Reuse)
    {
        Anchor=Key;
        Age=0;
        bSave=true;
        Refresh=3;
        if(bRolling) return;
        Eyes[2]=FEye();
        Eyes[3]=FEye();
        for (int i=0;i<2;++i)
        {
            const auto& Eye=*static_cast<const FViewInfo*>(Views[i]);
            auto& A=Eyes[i];
            A.View=Eye.ViewMatrices.GetViewMatrix();
            A.VP=Eye.ViewMatrices.GetViewMatrix()*Eye.ViewMatrices.GetProjectionNoAAMatrix();
            A.Rect=Eye.ViewRect;
            A.Projection=Eye.ViewMatrices.GetProjectionNoAAMatrix();
            A.Origin=Eye.ViewMatrices.GetViewOrigin();
        }
        return;
    }
    Age=bRolling ? Frame-Strips[0].Layer[0].SavedFrame : Predict ? Frame-Eyes[Source[0]].SavedFrame : Age+1;
    if(!bRolling) for(int i=0;i<2;++i) OldColor[i]=Graph.RegisterExternalTexture(Eyes[Source[i]].Color);
    bPartial=true;
    auto Size=Key.Rect.Size();
    if(GSPulse() && bRolling) Size+=PulseBorder()*2;
    const FIntPoint Grid((Size.X+7)/8,(Size.Y+7)/8);
    auto Make=[&](FIntPoint S, EPixelFormat Format, const TCHAR* Name)
    {
        return Graph.CreateTexture(FRDGTextureDesc::Create2D(FIntPoint(S.X*2,S.Y),Format,
            FClearValueBinding::None,TexCreate_UAV|TexCreate_ShaderResource),Name);
    };
    const int Edge=GSFlow()?2:4;
    const FIntPoint Cells((Size.X+Edge-1)/Edge,(Size.Y+Edge-1)/Edge);
    auto* Mask=Make(Cells,PF_R32_UINT,TEXT("GS.MotionMask"));
    UV=Make(Size,PF_R32G32_UINT,TEXT("GS.MotionUV"));
    FGSReprojectCS::FPermutationDomain Perm;
    Perm.Set<FGSReprojectCS::FFlow>(bRolling);
    const bool Padded=bRolling && GSPulse();
    Perm.Set<FGSReprojectCS::FPadded>(Padded);
    static const bool ConfidenceRequested=!FParse::Param(FCommandLine::Get(),TEXT("GSNoConfidence"));
    const bool UseConfidence=bRolling && ConfidenceRequested;
    Perm.Set<FGSReprojectCS::FConfidence>(UseConfidence);
    if(UseConfidence)
    {
        static bool Reported=false;
        if(!Reported) UE_LOG(LogTemp,Display,TEXT("GS_CONFIDENCE strip repair active"));
        Reported=true;
    }
    if(bRolling) Blocks=Make(Grid,PF_R32_FLOAT,TEXT("GS.FlowDepth"));
    TShaderMapRef<FGSReprojectCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel),Perm);
    for (int i=0;i<2;++i)
    {
        for(int j=0;j<(bRolling?6:1);++j)
        {
        auto& S=Strips[j];
        bool HasSource=!bRolling || S.Read[i]>=0;
        const auto& A=bRolling?S.Layer[HasSource?S.Read[i]:i]:Eyes[Source[i]];
        if(bRolling) S.Cached[i]=Graph.RegisterExternalTexture(A.Color);
        const auto& M=Views[i]->ViewMatrices;
        auto* P=Graph.AllocParameters<FGSReprojectCS::FParameters>();
        if(bRolling)
        {
            P->ReferenceRGBA=S.Cached[i];
            P->FlowDepth=Graph.CreateUAV(Blocks);
        }
        P->NearLimit=float(A.Projection.M[2][2]+A.Projection.M[3][2]/100.);
        FMatrix Proj=M.GetProjectionNoAAMatrix();
        if(GSPulse() && bRolling) Proj=PulseProjection(Proj,Key.Rect.Size());
        P->ToAnchor=FMatrix44f((M.GetViewMatrix()*Proj).Inverse()*A.VP);
        auto Rect=static_cast<const FViewInfo*>(Views[i])->ViewRect;
        if(GSPulse() && bRolling) Rect=FIntRect(FIntPoint::ZeroValue,Size);
        uint32 Update=bRolling ? S.Update : Refresh;
        int32 Y=bRolling?BandY(j,Size.Y):0;
        int32 End=bRolling?BandY(j+1,Size.Y):Size.Y;
        P->Rows=FUintVector2(Y,End);
        P->ReprojectFlags=(!HasSource?8u:0u)+(GSFlow()?4u:0u)+((Update>>i)&1)+(GSSeven() && FVector::DistSquared(M.GetViewOrigin(),A.Origin)>1 ? 2:0);
        // Tighten confidence on stale sources and displaced cross-eye samples.
        // The low four bits retain all original invalidation and refresh rules.
        if(UseConfidence && HasSource && (Frame-A.SavedFrame>=8u ||
            ((S.Read[i]&1)!=i && FVector::DistSquared(M.GetViewOrigin(),A.Origin)>1.)))
            P->ReprojectFlags|=16u;
        P->RectMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
        P->RectSize=FUintVector2(Size.X,Size.Y);
        P->EyeIndex=i;
        P->AnchorZ=Graph.RegisterExternalTexture(A.Z);
        if(!Padded)
        {
            P->AnchorOpaque=Graph.RegisterExternalTexture(A.Opaque);
            P->CurrentZ=Depth;
        }
        P->OutTiles=Graph.CreateUAV(Mask);
        P->OutUV=Graph.CreateUAV(UV);
        FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.MotionReproject"),Shader,P,FIntVector(Grid.X,(End-Y+7)/8,1));
        }
    }
    if(!bRolling && GSVariant(2) && (!Refresh || GSFlow()))
    {
        const FIntPoint Level((Size.X+15)/16,(Size.Y+15)/16);
        Blocks=Make(Level,PF_R32_FLOAT,TEXT("GS.BlockDepth"));
        TShaderMapRef<FGSBlockDepthCS> Reduce(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        for(int i=0;i<2;++i)
        {
            auto Rect=static_cast<const FViewInfo*>(Views[i])->ViewRect;
            auto* P=Graph.AllocParameters<FGSBlockDepthCS::FParameters>();
            P->RectMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
            P->RectSize=FUintVector2(Size.X,Size.Y);
            P->EyeIndex=i; P->CurrentZ=Depth; P->SourceMask=Mask;
            P->FineMask=GSFlow();
            P->BlockZ=Graph.CreateUAV(Blocks);
            FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.BlockDepth"),Reduce,P,FIntVector(Level.X,Level.Y,1));
        }
    }
    // Store the inclusive prefix sum plus the local repair bit. A projected
    // ellipse of any size now needs exactly four reads to test its bounds.
    TShaderMapRef<FGSMotionSumCS> Sum(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    for (int Axis=0;Axis<2;++Axis)
    {
        Tiles=Make(Cells,PF_R32_UINT,TEXT("GS.MotionPrefix"));
        auto* P=Graph.AllocParameters<FGSMotionSumCS::FParameters>();
        P->SourceMask=Mask;
        P->Prefix=Graph.CreateUAV(Tiles);
        P->GridSize=FUintVector2(Cells.X,Cells.Y);
        P->Vertical=Axis;
        P->FineMask=GSFlow();
        FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.MotionPrefix"),Sum,P,FIntVector(Axis?Cells.X:Cells.Y,2,1));
        Mask=Tiles;
    }
}
void FGaussianMotionPair::Prepare(FRDGBuilder& Graph,FRDGTextureRef Depth,FGaussianDrawPass* Draw,int32 Eye,const FIntRect& Rect)
{
    if(bSurface)
    {
        const auto& M=Family->Views[Eye]->ViewMatrices;
        const FMatrix Inverse=(M.GetViewMatrix()*M.GetProjectionNoAAMatrix()).Inverse();
        // During sideways motion the previous leading eye can be much
        // closer than this eye's previous origin. Keep a same-eye tie bias.
        const int Primary=FVector::DistSquared(M.GetViewOrigin(),Surface[1-Eye].Origin)+2.0 <
            FVector::DistSquared(M.GetViewOrigin(),Surface[Eye].Origin) ? 1-Eye : Eye;
        const auto& A=Surface[Primary];
        const auto& B=Surface[1-Primary];
        Draw->PulseMode=0;
        Draw->SurfaceColor=Graph.RegisterExternalTexture(A.Color);
        Draw->SurfaceZ=Graph.RegisterExternalTexture(A.Z);
        Draw->SecondColor=Graph.RegisterExternalTexture(B.Color);
        Draw->SecondZ=Graph.RegisterExternalTexture(B.Z);
        Draw->SurfaceTransform=FMatrix44f(Inverse*A.VP);
        Draw->SecondTransform=FMatrix44f(Inverse*B.VP);
        if(!Eye)
        {
            ++SurfaceCount;
            static const bool Audit=FParse::Param(FCommandLine::Get(),TEXT("MotionAudit"));
            if(Audit) UE_LOG(LogTemp,Display,TEXT("GS_MOTION frame=%u kind=surface age=%u"),Frame,Age);
        }
        return;
    }
    Draw->FreshStrips=0;
    if(bRolling && (bSave || bPartial))
    {
        for(int j=0;j<6;++j)
        {
            auto& S=Strips[j];
            if(bPartial)
            {
                Draw->StripLayers[j]=S.Cached[Eye];
                if(S.Update&(1u<<Eye)) Draw->FreshStrips|=1u<<j;
            }
            if(!(S.Update&(1u<<Eye))) continue;
            auto& A=S.Layer[Eye];
            S.Layer[Eye+2]=A;
            A.Rect=Rect;
            FIntRect Cut=Rect;
            Cut.Min.Y+=BandY(j,Rect.Height());
            Cut.Max.Y=Rect.Min.Y+BandY(j+1,Rect.Height());
            // Pulse renders splats alone and tests scene depth at resolve.
            if(!GSPulse()) Graph.QueueTextureExtraction(SaveEyeDepth(Graph,Depth,Cut),&A.Opaque);
        }
    }
    else if (Refresh&(1u<<Eye))
    {
        if(bPartial) Eyes[Eye+2]=Eyes[Eye];
        Graph.QueueTextureExtraction(SaveEyeDepth(Graph,Depth,Rect),&Eyes[Eye].Opaque);
    }
    if (bPartial)
    {
        Draw->BlockDepth=Blocks;
        Draw->MotionTiles=Tiles;
        Draw->MotionUV=UV;
        if(!bRolling) Draw->MotionLayer=OldColor[Eye];
    }
    if (!Eye)
    {
        static bool ReportedSeven=false;
        static const bool Audit=FParse::Param(FCommandLine::Get(),TEXT("MotionAudit"));
        if(GSSeven() && (Audit || !ReportedSeven))
            UE_LOG(LogTemp,Display,TEXT("GS_SEVEN refresh=%u sources=%d%d predict=%d occlusion=%d material=%d tiles=%d"),
                Refresh,Source[0],Source[1],GSVariant(1),GSVariant(2),GSVariant(4),GSVariant(8));
        if(GSFlow() && !ReportedSeven) UE_LOG(LogTemp,Display,TEXT("GS_FLOW per-pixel repair"));
        if(GSPulse() && !ReportedSeven) UE_LOG(LogTemp,Display,TEXT("GS_PULSE active interval=%d"),PulseInterval());
        ReportedSeven=true;
        if (bSave) ++AnchorCount;
        if (bPartial) ++RepairCount;
        if (bPartial && Refresh) ++MixedCount;
        static bool Logged=false;
        if (Audit || (bPartial && !Logged))
            UE_LOG(LogTemp,Display,TEXT("GS_MOTION frame=%u kind=%s age=%u"),Frame,
                bPartial ? TEXT("repair") : bSave ? TEXT("anchor") : TEXT("static"),Age);
        Logged |= bPartial;
    }
}
void FGaussianMotionPair::Save(FRDGBuilder& Graph,FRDGTextureRef Color,FRDGTextureRef Depth,int32 Eye,const FIntRect& Rect)
{
    if(!bSave && !bPartial) return;
    for(int j=0;j<(bRolling?6:1);++j)
    {
    if (!((bRolling?Strips[j].Update:Refresh)&(1u<<Eye))) continue;
    auto& A=bRolling?Strips[j].Layer[Eye]:Eyes[Eye];
    FIntRect Cut=Rect;
    if(bRolling)
    {
        Cut.Min.Y+=BandY(j,Rect.Height());
        Cut.Max.Y=Rect.Min.Y+BandY(j+1,Rect.Height());
    }
    const auto& M=Family->Views[Eye]->ViewMatrices;
    A.View=M.GetViewMatrix();
    A.Projection=M.GetProjectionNoAAMatrix();
    if(GSPulse() && bRolling) A.Projection=PulseProjection(A.Projection,Rect.Size()-PulseBorder()*2);
    A.VP=A.View*A.Projection;
    A.Origin=M.GetViewOrigin();
    A.SavedFrame=Frame;
    auto* Crop=Graph.CreateTexture(FRDGTextureDesc::Create2D(Cut.Size(),Color->Desc.Format,
        FClearValueBinding::None,TexCreate_ShaderResource|TexCreate_RenderTargetable),TEXT("GS.MotionAnchor"));
    FRHICopyTextureInfo Copy;
    Copy.SourcePosition=FIntVector(Cut.Min.X,Cut.Min.Y,0);
    Copy.Size=FIntVector(Cut.Width(),Cut.Height(),1);
    AddCopyTexturePass(Graph,Color,Crop,Copy);
    Graph.QueueTextureExtraction(Crop,&A.Color);
    if(bRolling)
    {
        auto* Moment=Graph.CreateTexture(FRDGTextureDesc::Create2D(Cut.Size(),Depth->Desc.Format,
            FClearValueBinding::None,TexCreate_ShaderResource),TEXT("GS.StripMoment"));
        AddCopyTexturePass(Graph,Depth,Moment,Copy);
        Graph.QueueTextureExtraction(Moment,&A.Z);
    }
    else Graph.QueueTextureExtraction(SaveEyeDepth(Graph,Depth,Cut),&A.Z);
    }
}
void FGaussianMotionPair::Restore(const FSceneView& View,FRHICommandListImmediate& Cmd,const FGaussianDrawPass& Draw,int32 Eye,const FIntRect& Rect)
{
    RHI_BREADCRUMB_EVENT_STAT(Cmd,GSReplay,"GSReplay");
    TShaderMapRef<FGaussianSplatCompositeVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    bool Local=Repairs.Family==View.Family && Repairs.Frame==View.Family->FrameNumber;
    FGSRestorePS::FPermutationDomain Perm;
    Perm.Set<FGSRestorePS::FLocal>(Local);
    TShaderMapRef<FGSRestorePS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel),Perm);
    FGraphicsPipelineStateInitializer State;
    Cmd.ApplyCachedRenderTargets(State);
    State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
    // Cached pixels overwrite the fringes of any splats that crossed a tile
    // boundary. Tiles with opaque geometry are always rendered from scratch.
    State.DepthStencilState=TStaticDepthStencilState<true,CF_Always,
        true,CF_Always,SO_Keep,SO_Keep,SO_Replace,false,CF_Always,SO_Keep,SO_Keep,SO_Keep,0x08,0x08>::GetRHI();
    if(Draw.PaddedView) State.DepthStencilState=TStaticDepthStencilState<true,CF_Always>::GetRHI();
    State.BlendState=TStaticBlendState<>::GetRHI();
    State.PrimitiveType=PT_TriangleList;
    State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
    State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();
    State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
    SetGraphicsPipelineState(Cmd,State,0x08);
    Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
    FGSRestorePS::FParameters P{};
    if(Local) {P.LocalSlots=Repairs.Slots.SRV; P.LocalCounts=Repairs.Counts.SRV;}
    P.FineMask=GSFlow();

    P.MotionTiles=Draw.MotionTiles->GetRHI();
    P.MotionUV=Draw.MotionUV->GetRHI();
    P.LinearClamp=TStaticSamplerState<SF_Bilinear,AM_Clamp,AM_Clamp,AM_Clamp>::GetRHI();
    P.RectMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
    P.RectSize=FUintVector2(Rect.Width(),Rect.Height());
    P.EyeIndex=Eye;
    Cmd.SetStreamSource(0,nullptr,0);
    const bool Rolling=Draw.StripLayers[0]!=nullptr;
    for(int j=0;j<(Rolling?6:1);++j)
    {
        // A refreshed strip sets every repair bit. RestorePS would discard every pixel.
        if(Rolling && (Draw.FreshStrips&(1u<<j))) continue;
        if(Rolling) Cmd.SetScissorRect(true,Rect.Min.X,Rect.Min.Y+BandY(j,Rect.Height()),
            Rect.Max.X,Rect.Min.Y+BandY(j+1,Rect.Height()));
        P.AnchorColor=(Rolling?Draw.StripLayers[j]:Draw.MotionLayer)->GetRHI();
        SetShaderParameters(Cmd,PS,PS.GetPixelShader(),P);
        Cmd.DrawPrimitive(0,1,1);
    }
    if(Rolling) Cmd.SetScissorRect(false,0,0,0,0);
}

class FGSFlowCoverPS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSFlowCoverPS);
    SHADER_USE_PARAMETER_STRUCT(FGSFlowCoverPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D<uint>, MotionTiles)
        SHADER_PARAMETER(FUintVector2, RectMin)
        SHADER_PARAMETER(FUintVector2, RectSize)
        SHADER_PARAMETER(uint32, EyeIndex)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSFlowCoverPS,"/Plugin/NanoGS/Private/Motion.usf","CoverPS",SF_Pixel);

void FGaussianMotionPair::Cover(FRHICommandListImmediate& Cmd,const FGaussianDrawPass& Draw,int32 Eye,const FIntRect& Rect)
{
    // The matching restore pass always replaces both colour and depth here.
    TShaderMapRef<FGaussianSplatCompositeVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FGSFlowCoverPS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FGraphicsPipelineStateInitializer State;
    Cmd.ApplyCachedRenderTargets(State);
    State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
    State.DepthStencilState=TStaticDepthStencilState<true,CF_Always>::GetRHI();
    State.BlendState=TStaticBlendState<CW_NONE,BO_Add,BF_One,BF_Zero,BO_Add,BF_One,BF_Zero,CW_NONE>::GetRHI();
    State.PrimitiveType=PT_TriangleList;
    State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
    State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();
    State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
    SetGraphicsPipelineState(Cmd,State,0);
    Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
    FGSFlowCoverPS::FParameters P{};
    P.MotionTiles=Draw.MotionTiles->GetRHI();
    P.RectMin=FUintVector2(Rect.Min.X,Rect.Min.Y);
    P.RectSize=FUintVector2(Rect.Width(),Rect.Height());
    P.EyeIndex=Eye;
    SetShaderParameters(Cmd,PS,PS.GetPixelShader(),P);
    Cmd.SetStreamSource(0,nullptr,0);
    Cmd.DrawPrimitive(0,1,1);
}
