#pragma once
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

// The portable build needs no demo launcher. -GSNoPulse disables temporal reuse.
inline bool PulseDefault()
{
    static const bool Enabled=!FParse::Param(FCommandLine::Get(),TEXT("GSNoPulse"));
    return Enabled;
}
inline bool GSSeven()
{
    static const bool Enabled=PulseDefault();
    return Enabled;
}
inline bool GSFlow()
{
    static const bool Enabled=GSSeven() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoFlow"));
    return Enabled;
}
inline bool GSPulse()
{
    static const bool Enabled=GSFlow() && !FParse::Param(FCommandLine::Get(),TEXT("GSNoPulse"));
    return Enabled;
}
inline int32 PulseInterval()
{
    static const int32 N=[](){int32 V=5; FParse::Value(FCommandLine::Get(),TEXT("PulseInterval="),V); return FMath::Clamp(V,1,6);}();
    return N;
}
inline bool GSVariant(uint32 Bit)
{
    static const int32 Mask=[](){int32 V=15; FParse::Value(FCommandLine::Get(),TEXT("GSVariants="),V); return V;}();
    return GSSeven() && (Mask&Bit)!=0;
}

// Immutable per process so the replay cache cannot alias an experimental layer.
inline uint32 HGMFitMode()
{
    static const uint32 Mode = []()
    {
        if (GSSeven()) return 5u;
        int32 Value=0;
        FParse::Value(FCommandLine::Get(),TEXT("HGMFit="),Value);
        return Value>=1 && Value<=4 ? uint32(Value) : 0u;
    }();
    return Mode;
}

inline FIntPoint PulseBorder()
{
    return FIntPoint(96,64);
}
inline FMatrix PulseProjection(const FMatrix& Clip,FIntPoint Size)
{
    const auto Large=Size+PulseBorder()*2;
    FMatrix P=Clip;
    for(int i=0;i<4;++i)
    {
        P.M[i][0]*=double(Size.X)/Large.X;
        P.M[i][1]*=double(Size.Y)/Large.Y;
    }
    return P;
}
