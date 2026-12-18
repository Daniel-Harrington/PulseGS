// Estimate centre motion using the actual per-eye focal lengths. Translation
// uses an estimated inspection distance in centimetres, with a 50 cm fallback.
// Include roll and both eye positions. This is a refresh heuristic, not a
// bound on disocclusion or a filter on the pose submitted for display.
static double GSMicroShift(const FViewMatrices& M,const FMatrix& PreviousView,
                           const FVector& PreviousEye,FIntPoint Size,double Distance)
{
    const FMatrix& P=M.GetProjectionNoAAMatrix();
    const double Focal=.5*FMath::Max(Size.X*FMath::Abs(P.M[0][0]),Size.Y*FMath::Abs(P.M[1][1]));
    // Frobenius difference / sqrt(2) equals 2 sin(theta/2).
    double Rot2=0.;
    for(int Axis=0;Axis<3;++Axis)
        Rot2+=(M.GetViewMatrix().GetColumn(Axis)-PreviousView.GetColumn(Axis)).SizeSquared();
    return Focal*(FMath::Sqrt(.5*Rot2)+(M.GetViewOrigin()-PreviousEye).Size()/Distance);
}

bool FGaussianMotionPair::SelectMicro(bool Continuous)
{
    static const bool Enabled=GSAdaptive() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoMicro"));
    if(!Enabled || !bRolling) return false;
    const bool WasMicro=bMicro;
    const bool Stable=Continuous && !Family->Views[0]->bCameraCut && !Family->Views[1]->bCameraCut;
    if(!Stable || !WasMicro) MicroDistance=50.;
    if(ProbePending && MicroProbe->IsReady())
    {
        ProbePending=false;
        if(Stable && WasMicro && ProbeFrame==Surface[0].SavedFrame)
        {
            int32 Pitch=0;
            const float* Pixels=static_cast<const float*>(MicroProbe->Lock(Pitch));
            const auto& P=Surface[0].Projection;
            TArray<double,TInlineAllocator<256>> Range;
            if(Pixels && Pitch>=16)
                for(int32 y=0;y<16;++y)
                    for(int32 x=0;x<16;++x)
                    {
                        const double Z=Pixels[y*Pitch+x];
                        const double Div=Z*P.M[2][3]-P.M[2][2];
                        if(Z>0 && Z<=1 && Div>1.e-8)
                            Range.Add((P.M[3][2]-Z*P.M[3][3])/Div);
                    }
            MicroProbe->Unlock();
            Range.Sort();
            // Bias toward the closer surface at a depth edge. Bound the
            // relaxation so we still refresh for lateral parallax.
            MicroDistance=Range.Num()>=128 ? FMath::Clamp(Range[Range.Num()/4],20.,400.) : 50.;
        }
    }
    double Step=0,Offset=0,Forecast=0;
    for(int i=0;i<2;++i)
    {
        const auto& V=*static_cast<const FViewInfo*>(Family->Views[i]);
        const auto& M=V.ViewMatrices;
        if(Stable)
        {
            Step=FMath::Max(Step,GSMicroShift(M,LastMicroView[i],LastMicroEye[i],V.ViewRect.Size(),50.));
            Forecast=FMath::Max(Forecast,GSMicroShift(M,LastMicroView[i],LastMicroEye[i],V.ViewRect.Size(),MicroDistance));
            if(WasMicro)
                Offset=FMath::Max(Offset,GSMicroShift(M,Surface[i].View,Surface[i].Origin,V.ViewRect.Size(),MicroDistance));
        }
        LastMicroView[i]=M.GetViewMatrix();
        LastMicroEye[i]=M.GetViewOrigin();
    }
    // Require three small steps. Separate entry and exit thresholds prevent
    // mode chatter. Always leave on a cut, skipped frame or rapid movement.
    QuietSteps=Stable && Step<=.50 ? FMath::Min(3,QuietSteps+1) : 0;
    bMicro=Stable && (QuietSteps==3 || (WasMicro && Step<=.80));
    const uint32 Lapse=Frame-Surface[0].SavedFrame;
    // Reserve another step of motion before reusing the current anchor.
    // A confirmed still pose is handled separately by FGaussianSettle.
    const bool RefreshNow=bMicro && (!WasMicro || Lapse>=16 || Offset+Forecast>=1.85);
    static const bool Audit=FParse::Param(FCommandLine::Get(),TEXT("MotionAudit"));
    if(Audit && (bMicro || WasMicro))
        UE_LOG(LogTemp,Display,TEXT("GS_MICRO frame=%u active=%d step=%.4f shift=%.4f refresh=%d range_cm=%.2f"),
            Frame,int32(bMicro),Step,Offset,int32(RefreshNow),MicroDistance);
    return RefreshNow || WasMicro!=bMicro;
}
