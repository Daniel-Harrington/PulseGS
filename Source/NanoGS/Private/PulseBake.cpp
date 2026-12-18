#include "GaussianSplatAsset.h"
#if WITH_EDITOR
#include "GaussianSplatRenderData.h"
#include "Async/ParallelFor.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopedSlowTask.h"
#include <algorithm>
#include <cmath>

// Native version of the Detail / Pulse GFV4 bake. All positions, scales,
// colours and rotations come from the same records as the GPU.
namespace PulseBake
{
struct FSplat
{
    FVector3d P;
    double Cov[6]{}, M=0, Radius=0, Spread=0, Optical=0;
    const FFloat16* SH=nullptr;
};

struct FLevel
{
    float* Bounds;
    float* Shape;
    FFloat16* Colour;
    FFloat16* Flags;
    FLevel(uint8* Base, int32 N, uint8* Meta)
        : Bounds((float*)Base), Shape((float*)(Base+16*N)),
          Colour((FFloat16*)(Base+48*N)), Flags((FFloat16*)Meta) {}
};

static double Area(const double* C)
{
    return std::sqrt(std::max(1e-20,C[0]*C[3]+C[0]*C[5]+C[3]*C[5]-C[1]*C[1]-C[2]*C[2]-C[4]*C[4]));
}
static void Add(double* C,FVector3d V,double W)
{
    C[0]+=V.X*V.X*W; C[1]+=V.X*V.Y*W; C[2]+=V.X*V.Z*W;
    C[3]+=V.Y*V.Y*W; C[4]+=V.Y*V.Z*W; C[5]+=V.Z*V.Z*W;
}
struct FTables
{
    double Tau[2049], Scale[256], Opacity[256];
    FTables()
    {
        for (int k=0;k<=2048;k++)
        {
            double T=0;
            for (int j=0;j<512;j++)
            {
                const double W=(std::exp(-4.*(j+.5)/512.)-std::exp(-4.))/(1.-std::exp(-4.));
                T-=std::log1p(-W*k/2048.);
            }
            Tau[k]=T/512.;
        }
        for(int i=0;i<256;i++)
        {
            Scale[i]=i ? std::exp(-8.+(i-1)*22./254.) : 0;
            const double T=i*2048./255.;
            const int K=std::min(2047,int(T));
            Opacity[i]=Tau[K]+(Tau[K+1]-Tau[K])*(T-K);
        }
    }
};
static void Decode(FSplat& D,const uint8* R,const FTables& LUT)
{
    double X=R[10]*(2./255)-1, Y=R[11]*(2./255)-1, Z=1-std::abs(X)-std::abs(Y);
    if(Z<0){ X+=X<0 ? -Z : Z; Y+=Y<0 ? -Z : Z; }
    const FQuat4d Q(FVector3d(X,Y,Z).GetSafeNormal(),R[15]*(UE_DOUBLE_PI/255.));
    const double A=LUT.Scale[R[12]],B=LUT.Scale[R[13]],C=LUT.Scale[R[14]];
    Add(D.Cov,Q.GetAxisX(),A*A); Add(D.Cov,Q.GetAxisY(),B*B); Add(D.Cov,Q.GetAxisZ(),C*C);
    const double S=std::sqrt(A*A*B*B+B*B*C*C+A*A*C*C);
    D.M=S*R[3]/255.; D.Optical=S*LUT.Opacity[R[3]];
    D.Radius=4*FMath::Max3(A,B,C);
}

// Fit a parent by matching its first two moments. Coarse parents combine
// the fine nodes so their bounds always include every child.
static void Merge(FLevel L,int32 I,const FSplat* D,int N,int Width,const FTables& LUT)
{
    double Total=0, Optical=0;
    for(int J=0;J<N;J++){Total+=D[J].M; Optical+=D[J].Optical;}
    FVector3d Centre=FVector3d::ZeroVector;
    auto Weight=[&](int J){return Total>0 ? D[J].M/Total : 1./N;};
    for(int J=0;J<N;J++) Centre+=Weight(J)*D[J].P;
    double C[6]{},Colour[48]{},Radius=0,Spread=0;
    for(int J=0;J<N;J++)
    {
        const double W=Weight(J);
        const FVector3d V=D[J].P-Centre;
        Add(C,V,W);
        Radius=std::max(Radius,V.Size()+D[J].Radius);
        Spread=std::max(Spread,V.Size()+D[J].Spread);
        for(int K=0;K<6;K++) C[K]+=W*D[J].Cov[K];
        for(int K=0;K<48;K++) Colour[K]+=W*D[J].SH[K].GetFloat();
    }
    float* B=L.Bounds+4*I;
    float* S=L.Shape+8*I;
    FFloat16* H=L.Colour+48*I;
    FFloat16* F=L.Flags+4*I;
    B[0]=float(Centre.X); B[1]=float(Centre.Y); B[2]=float(Centre.Z);
    B[3]=float(std::max(Radius,4*std::sqrt(C[0]+C[3]+C[5])));
    for(int K=0;K<6;K++) S[K]=float(C[K]);
    S[6]=float(std::min(1.,Total/Area(C))); S[7]=float(Spread);
    for(int K=0;K<48;K++) H[K]=FFloat16(float(Colour[K]));
    // Pulse mode 5 uses the risk and coverage fields only at the fine level.
    // Other levels get conservative flags and unchanged opacity/covariance.
    F[0]=FFloat16(1.f); F[1]=FFloat16(1.f); F[2]=FFloat16(1.f); F[3]=FFloat16(S[6]);
    if(Width!=4 || Optical<=0) return;

    const double Target=Optical/Area(C);
    const double Eps=1e-7*(C[0]+C[3]+C[5])+1e-12;
    C[0]+=Eps; C[3]+=Eps; C[5]+=Eps;
    const double A=C[3]*C[5]-C[4]*C[4], V=C[2]*C[4]-C[1]*C[5], U=C[1]*C[4]-C[2]*C[3];
    const double E=C[0]*C[5]-C[2]*C[2], G=C[1]*C[2]-C[0]*C[4], R=C[0]*C[3]-C[1]*C[1];
    const double Det=std::max(1e-36,C[0]*A+C[1]*V+C[2]*U);
    double Mean=0,Peak=0,Worst=0;
    for(int J=0;J<N;J++)
    {
        double RGB[3]{};
        for(int K=0;K<48;K++)
        {
            const double Diff=D[J].SH[K].GetFloat()-H[K].GetFloat();
            RGB[K%3]+=Diff*Diff;
        }
        const double Risk=FMath::Max3(RGB[0],RGB[1],RGB[2])/(4*UE_DOUBLE_PI);
        const double W=D[J].Optical/Optical;
        Mean+=W*Risk;
        if(W<=.1/Width) continue;
        Peak=std::max(Peak,Risk);
        const FVector3d T=D[J].P-Centre;
        Worst=std::max(Worst,(T.X*T.X*A+T.Y*T.Y*E+T.Z*T.Z*R+2*(T.X*T.Y*V+T.X*T.Z*U+T.Y*T.Z*G))/Det);
    }
    const double Factor=FMath::Clamp(std::max(Worst/5.5,Target/LUT.Tau[2048]),1.,1.56);
    const double Z=std::min(Target/Factor,LUT.Tau[2048]);
    const int K=FMath::Clamp(int(std::lower_bound(LUT.Tau,LUT.Tau+2049,Z)-LUT.Tau),1,2048);
    const double Alpha=(K-1+(Z-LUT.Tau[K-1])/(LUT.Tau[K]-LUT.Tau[K-1]))/2048.;
    const double Edge=Alpha*std::max(0.,(std::exp(-.5*Worst/Factor)-std::exp(-4.))/(1.-std::exp(-4.)));
    const double Reject=std::max(1./(255*std::max(1e-6,Edge)),Target/(Factor*LUT.Tau[2048]*1.6));
    F[0]=FFloat16(float(std::min(65504.,std::max(std::sqrt(Mean),.45*std::sqrt(Peak)))));
    F[1]=FFloat16(float(std::min(65504.,Reject)));
    F[2]=FFloat16(float(Factor)); F[3]=FFloat16(float(Alpha));
}
}

void UGaussianSplatAsset::BakePulseTree()
{
    using namespace PulseBake;
    const int32 N=GetSplatCount();
    const int32 Stride=3*(SHBands+1)*(SHBands+1);
    if (N<=0 || SHBands<1 || SHBands>3 || GetOceanXLPrimitiveCount() || IsNaniteEnabled() ||
        GetSHDataSize()!=int64(N)*Stride*2)
    {
        UE_LOG(LogTemp,Display,TEXT("PULSE_BAKE standard rendering for %s (SH%d, %d splats)"),*GetName(),SHBands,N);
        return;
    }
    const int32 Fine=(N+3)/4, Root=(Fine+15)/16, Mid=(Fine+3)/4;
    const int64 Bytes=32+4LL*N+16LL*Fine+152LL*(Fine+Root+Mid);
    if(Bytes>MAX_int32 || int64(N)*96>MAX_int32) return;
    const double Start=FPlatformTime::Seconds();
    FScopedSlowTask Task(3.f,FText::FromString(TEXT("Building Pulse stereo detail hierarchy")));
    Task.EnterProgressFrame(1.f,FText::FromString(TEXT("Packing Gaussian records")));
    TArray<uint8> Packed,Raw;
    FGaussianSplatRenderData::BuildPackedGPUData(this,Packed);
    GetSHData(Raw);
    TArray<FFloat16> Padded;
    const FFloat16* SH=(const FFloat16*)Raw.GetData();
    if(Stride!=48)
    {
        Padded.SetNumZeroed(N*48);
        for(int I=0;I<N;I++) FMemory::Memcpy(Padded.GetData()+I*48,SH+I*Stride,Stride*2);
        Raw.Empty();
        SH=Padded.GetData();
    }
    TArray<FVector3f> P;
    TArray<int32> Order;
    P.SetNumUninitialized(N); Order.SetNumUninitialized(N);
    for(int I=0;I<N;I++)
    {
        const FFloat16* V=(const FFloat16*)(Packed.GetData()+16*I+4);
        P[I]=FVector3f(V[0].GetFloat(),V[1].GetFloat(),V[2].GetFloat());
        if(P[I].ContainsNaN()) return;
        Order[I]=I;
    }
    Task.EnterProgressFrame(1.f,FText::FromString(TEXT("Grouping local splats")));
    // Largest-axis spatial partition, aligned to complete groups of four.
    for(int Half=1<<FMath::FloorLog2(uint32(N-1));Half>=4;Half>>=1)
    {
        const int Span=2*Half;
        ParallelFor((N+Span-1)/Span,[&](int I)
        {
            int32* First=Order.GetData()+I*Span;
            const int Count=FMath::Min(Span,N-I*Span);
            if(Count<=Half) return;
            FVector3f Lo=P[*First],Hi=Lo;
            for(int J=1;J<Count;J++){ Lo=Lo.ComponentMin(P[First[J]]); Hi=Hi.ComponentMax(P[First[J]]); }
            const FVector3f Range=Hi-Lo;
            int Axis=Range.Y>Range.X ? 1 : 0;
            if(Range.Z>Range[Axis]) Axis=2;
            std::nth_element(First,First+Half,First+Count,[&](int A,int B)
            { return P[A][Axis]==P[B][Axis] ? A<B : P[A][Axis]<P[B][Axis]; });
        });
    }
    Task.EnterProgressFrame(1.f,FText::FromString(TEXT("Fitting colour, coverage and shape")));
    static const FTables LUT;
    PulseTree.Lock(LOCK_READ_WRITE);
    uint8* Header=(uint8*)PulseTree.Realloc(Bytes);
    FMemory::Memcpy(Header,"GFV4",4);
    FMemory::Memcpy(Header+4,&N,4);
    FMemory::Memcpy(Header+8,&Fine,4);
    FSHA1::HashBuffer(Packed.GetData(),Packed.Num(),Header+12);
    uint32* Tags=(uint32*)(Header+32);
    uint8* Base=Header+32+4*N;
    uint32* Members=(uint32*)(Base+144*(Fine+Root));
    uint8* Extra=(uint8*)(Members+4*Fine);
    uint8* Meta=Extra+144*Mid;
    for(int I=0;I<N;I++)
    {
        Members[I]=Order[I];
        Tags[Order[I]]=uint32(I/4) | (I%4 ? 0u : 0x80000000u);
    }
    for(int I=N;I<Fine*4;I++) Members[I]=MAX_uint32;
    const FLevel Small(Base,Fine,Meta), Large(Base+144*Fine,Root,Meta+8*Fine);
    const FLevel Middle(Extra,Mid,Meta+8*(Fine+Root));
    ParallelFor(Root,[&](int I)
    {
        FSplat Leaves[64],Nodes[16];
        const int Count=FMath::Min(N-I*64,64);
        for(int J=0;J<Count;J++)
        {
            const int Id=Order[I*64+J];
            Leaves[J].P=FVector3d(P[Id]);
            Leaves[J].SH=SH+Id*48;
            Decode(Leaves[J],Packed.GetData()+16*Id,LUT);
        }
        for(int J=0;J<Count;J+=4)
        {
            const int Id=I*16+J/4;
            Merge(Small,Id,Leaves+J,FMath::Min(Count-J,4),4,LUT);
            FSplat& D=Nodes[J/4];
            float* B=Small.Bounds+4*Id;
            float* S=Small.Shape+8*Id;
            D.P=FVector3d(B[0],B[1],B[2]); D.Radius=B[3]; D.Spread=S[7];
            D.SH=Small.Colour+48*Id;
            for(int K=0;K<6;K++) D.Cov[K]=S[K];
            D.M=std::max(1e-15,S[6]*Area(D.Cov));
        }
        for(int J=0;J<Count;J+=16) Merge(Middle,I*4+J/16,Leaves+J,FMath::Min(Count-J,16),16,LUT);
        Merge(Large,I,Nodes,(Count+3)/4,64,LUT);
    });
    PulseTree.Unlock();
    PulseTree.SetBulkDataFlags(BULKDATA_Force_NOT_InlinePayload);
    bHasPulseTree=true;
    UE_LOG(LogTemp,Display,TEXT("PULSE_BAKE %s SH%d splats=%d bytes=%lld seconds=%.3f"),*GetName(),SHBands,N,Bytes,FPlatformTime::Seconds()-Start);
}
#endif
