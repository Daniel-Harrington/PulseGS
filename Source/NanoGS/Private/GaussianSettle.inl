// Called on the render thread, before either eye schedules Pulse work.
// Keep a separate previous key: a reprojected frame need not update the
// geometry anchor. Even a subpixel pose change must leave the exact path.
struct FGaussianSettle
{
    TOptional<FGaussianViewKey> Last;
    FMatrix RightView=FMatrix::Identity, RightProjection=FMatrix::Identity;
    FIntRect RightRect=FIntRect(0,0,0,0);
    uint32 Frame=0;
    const FSceneViewFamily* Family=nullptr;
    bool bFull=false;
    bool bFirst=false;
    FGPUFenceRHIRef Fence;
    double Started=0;

    bool Select(const FSceneView& View,int32 Eye,const FGaussianViewKey& K)
    {
        const auto& Views=View.Family->Views;
        const uint32 Current=View.Family->FrameNumber;
        if(Eye) return bFull && Frame==Current && Family==View.Family;
        const auto& Mate=Views[1]->ViewMatrices;
        const auto Rect=static_cast<const FViewInfo&>(*Views[1]).ViewRect;
        const bool Valid=!View.bCameraCut && !Views[1]->bCameraCut;
        const bool Same=Valid && Last.IsSet() && Frame+1==Current && K==Last.GetValue() &&
            RightView.Equals(Mate.GetViewMatrix(),0) &&
            RightProjection.Equals(Mate.GetProjectionNoAAMatrix(),0) && RightRect==Rect;
        bFirst=Same && !bFull;
        bFull=Same;
        Frame=Current;
        Family=View.Family;
        if(Valid) Last=K; else Last.Reset();
        RightView=Mate.GetViewMatrix();
        RightProjection=Mate.GetProjectionNoAAMatrix();
        RightRect=Rect;
        return bFull;
    }

    // Diagnostic only. One nonblocking poll per primary view, so the elapsed
    // time includes queueing and the delay until the next successful poll.
    void Observe()
    {
        if(Fence && Fence->NumPendingWriteCommands.GetValue()==0 && Fence->Poll())
        {
            UE_LOG(LogTemp,Display,TEXT("GS_SETTLE_GPU observed_ms=%.4f frame=%u"),
                1000.*(FPlatformTime::Seconds()-Started),Frame);
            Fence.SafeRelease();
        }
        if(bFirst && !Fence) Started=FPlatformTime::Seconds();
    }
    void Mark(FRDGBuilder& Graph,FRDGTextureRef Color)
    {
        if(Fence) return;
        Fence=RHICreateGPUFence(TEXT("GS.Settle"));
        AddReadbackTexturePass(Graph,RDG_EVENT_NAME("GS.SettleFence"),Color,
            [Signal=Fence](FRHICommandListImmediate& Cmd){Cmd.WriteGPUFence(Signal.GetReference());});
    }
};
static FGaussianSettle Settle;
static std::atomic<uint32> MicroCount{0};
uint32 GetGaussianMicroCount() {return MicroCount.load();}
static std::atomic<uint32> SettleCount{0}, SettleReuseCount{0};
void GetGaussianSettleCounts(uint32& Full,uint32& Cached)
{
    Full=SettleCount.load();
    Cached=SettleReuseCount.load();
}
