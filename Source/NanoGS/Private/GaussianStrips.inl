// A strip is always drawn from geometry in one pose before it enters
// the cache. Old strips can serve the opposite eye without resampling
// an already reconstructed image. All distances here are centimetres.
void FGaussianMotionPair::ChooseStrips(const FSceneView& View,const FGaussianViewKey& Key,bool& Reuse)
{
    const auto& Views=View.Family->Views;
    if(Reuse)
    {
        for(int i=0;i<2;++i)
        {
            const auto& Eye=*static_cast<const FViewInfo*>(Views[i]);
            const auto& A=Strips[0].Layer[i];
            const auto Size=Eye.ViewRect.Size();
            FMatrix P=Eye.ViewMatrices.GetProjectionNoAAMatrix();
            if(GSPulse()) P=PulseProjection(P,Size);
            Reuse &= A.Rect==(GSPulse()?FIntRect(FIntPoint::ZeroValue,Size+PulseBorder()*2):Eye.ViewRect)
                && A.Projection.Equals(P,0);
        }
    }
    if(Reuse && Previous.IsSet())
    {
        const FVector Step=Key.Origin-Previous->Origin;
        double Speed=Step.Size();
        double Angle=FMath::Acos(FMath::Clamp(Key.View.GetColumn(2)|Previous->View.GetColumn(2),-1.,1.));
        Reuse=Speed<(GSPulse()?19.:8.) && Angle<.2;
        const double Side=Step|(Views[1]->ViewMatrices.GetViewOrigin()-Key.Origin).GetSafeNormal();
        // With lateral motion, previously rendered leading strips reach the
        // trailing eye as the viewer moves. Only buy new strips when needed.
        for(auto& S:Strips) S.Update=0;
        for(int i=0;i<2 && Reuse;++i)
        {
            const auto& M=Views[i]->ViewMatrices;
            bool Trail=(i==0?Side:-Side)>.65*Speed;
            double Rate=FMath::Max(1./16.,Angle/.205);
            if(Speed>.15)
                Rate=FMath::Max(Rate,Trail ? 0. : Speed/14.);
            // The view can rotate much faster than its optical centre translates.
            // Preserve the 12 degree strip gate and keep the fresh pixel checks.
            const bool Pivot=GSAdaptive() && Speed<.35;
            if(Pivot) Rate=FMath::Max(1./24.,Angle/.32);
            if(GSPulse()) Rate=FMath::Max(Rate,FMath::Min(1.,double(Frame-Surface[i].SavedFrame)/(Pivot?24.:16.)));
            Phase[i]+=6*Rate;
            while(Phase[i]>=1.)
            {
                Strips[Cursor[i]%6].Update|=1u<<i;
                ++Cursor[i];Phase[i]-=1.;
            }
            for(int j=0;j<6;++j)
            {
                auto& S=Strips[j];
                S.Read[i]=i;
                // Select a recent depth reference even on a forced colour refresh.
                double Best=1.e9;
                for(int k=0;k<4;++k)
                {
                    const auto& A=S.Layer[k];
                    if(!A.Color || !A.Z || (!GSPulse() && !A.Opaque)) continue;
                    uint32 Lapse=Frame-A.SavedFrame;
                    double D2=FVector::DistSquared(A.Origin,M.GetViewOrigin());
                    if(Lapse>=(Pivot && D2<1.?24u:16u) || D2>=196.) continue;
                    double Alignment=1;
                    for(int axis=0;axis<3;++axis)
                        Alignment=FMath::Min(Alignment,M.GetViewMatrix().GetColumn(axis)|A.View.GetColumn(axis));
                    if(Alignment<(D2<2.25 ? .9782 : .9945)) continue;
                    double Cost=D2+.1*Lapse+((k&1)==i?0.:1.);
                    if(Cost<Best){Best=Cost;S.Read[i]=k;}
                }
                if(Best>=1.e9) { S.Update|=1u<<i; S.Read[i]=-1; }
                else if(GSCrossPatch() && Trail && (S.Read[i]&1)!=i && Best<120. &&
                        Frame-S.Layer[S.Read[i]].SavedFrame<=6 && (S.Update&(1u<<i)))
                {
                    // The preceding leading eye already sampled this strip. Retain
                    // the depth, coverage and confidence tests on every pixel.
                    S.Update &= ~(1u<<i);
                    static bool Logged=false;
                    if(!Logged) UE_LOG(LogTemp,Display,TEXT("GS_CROSS_PATCH active"));
                    Logged=true;
                }
            }
        }
        uint32 Both=3;
        for(const auto& S:Strips) Both &= S.Update;
        Refresh=Both;
        if(Both==3) Reuse=false;
    }
    if(!Reuse)
    {
        for(auto& S:Strips) S=FStrip();
        Cursor[0]=0; Cursor[1]=0;
        Phase[0]=0; Phase[1]=0;
        Refresh=3;
    }
    if(FParse::Param(FCommandLine::Get(),TEXT("MotionAudit")))
    {
        int L=0,R=0,Cross=0;
        for(const auto& S:Strips)
        {
            L+=S.Update&1;R+=(S.Update>>1)&1;
            for(int i=0;i<2;++i) if(!(S.Update&(1u<<i)) && (S.Read[i]&1)!=i) ++Cross;
        }
        UE_LOG(LogTemp,Display,TEXT("GS_STRIPS f=%u left=%d right=%d cross=%d"),Frame,L,R,Cross);
    }
}
