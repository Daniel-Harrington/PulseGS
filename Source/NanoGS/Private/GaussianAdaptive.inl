// View motion is measured from the last geometry sample, never a warped output.
// The caller still checks both projections, guard angles, displacement and camera cuts.
static bool GSAdaptive()
{
    static const bool Enabled=GSPulse() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoAdaptive"));
    return Enabled;
}
static bool GSCrossPatch()
{
    static const bool Enabled=GSPulse() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoCrossPatch"));
    return Enabled;
}
static bool GSSurfaceFresh(uint32 Age,const FVector& Delta,const FMatrix& View)
{
    if(!GSAdaptive()) return Age<uint32(PulseInterval());
    static const int32 MaxAge=[](){
        int32 V=10;
        FParse::Value(FCommandLine::Get(),TEXT("GSMaxAge="),V);
        return FMath::Clamp(V,5,14);
    }();
    static bool Logged=false;
    if(!Logged)
    {
        UE_LOG(LogTemp,Display,TEXT("GS_ADAPTIVE max interval=%d"),MaxAge);
        Logged=true;
    }
    // Small rotations admit longer reuse. Perspective shifts and lateral parallax
    // shorten the window. No accumulation of previous reprojection errors.
    const double D2=Delta.SizeSquared();
    if(D2<=.25) return Age<uint32(MaxAge);
    const double Axial=FMath::Abs(Delta | View.GetColumn(2));
    if(Axial>2. && Axial*Axial>.6*D2) return Age<4;
    if(D2<=36.) return Age<7;
    return Age<5;
}
