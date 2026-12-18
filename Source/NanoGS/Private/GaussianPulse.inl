// Pulse renders every view at the requested pose. Only geometry passes
// update the source pair. Cache colours remain in linear FP16 storage
// containing the original premultiplied splat accumulation.
class FGSPulseStoreCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSPulseStoreCS);
    SHADER_USE_PARAMETER_STRUCT(FGSPulseStoreCS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, Incoming)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, Weight)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, SceneZ)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, OutDepth)
        SHADER_PARAMETER(FUintVector2, EyeOrigin)
        SHADER_PARAMETER(FUintVector2, EyeSize)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSPulseStoreCS,"/Plugin/NanoGS/Private/Pulse.usf","StoreCS",SF_Compute);

class FGSPulsePS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FGSPulsePS);
    SHADER_USE_PARAMETER_STRUCT(FGSPulsePS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER(uint32, PulseMode)
        SHADER_PARAMETER_TEXTURE(Texture2D<float4>, FirstColor)
        SHADER_PARAMETER_TEXTURE(Texture2D<float4>, OtherColor)
        SHADER_PARAMETER_TEXTURE(Texture2D<float>, FirstZ)
        SHADER_PARAMETER_TEXTURE(Texture2D<float>, OtherZ)
        SHADER_PARAMETER(FMatrix44f, ToFirst)
        SHADER_PARAMETER(FMatrix44f, ToOther)
        SHADER_PARAMETER_SAMPLER(SamplerState, LinearClamp)
        SHADER_PARAMETER(FUintVector2, EyeOrigin)
        SHADER_PARAMETER(FUintVector2, EyeSize)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FGSPulsePS,"/Plugin/NanoGS/Private/Pulse.usf","PulsePS",SF_Pixel);

void FGaussianMotionPair::SaveSurface(FRDGBuilder& Graph,FRDGTextureRef Color,FRDGTextureRef Moment,
    FRDGTextureRef Depth,int Eye,const FIntRect& Rect,FRDGTextureRef Target,FRDGTextureRef SceneDepth)
{
    auto& A=Surface[Eye];
    const auto& M=Family->Views[Eye]->ViewMatrices;
    A.View=M.GetViewMatrix();
    A.Projection=M.GetProjectionNoAAMatrix();
    A.Origin=M.GetViewOrigin();
    A.Rect=Rect;
    A.VP=A.View*A.Projection;
    A.SavedFrame=Frame;
    const FIntPoint Padded=Color->Desc.Extent;
    auto* Z=Graph.CreateTexture(FRDGTextureDesc::Create2D(Padded,PF_R32_FLOAT,FClearValueBinding::None,
        TexCreate_ShaderResource|TexCreate_UAV),TEXT("GS.PulseZ"));
    auto* P=Graph.AllocParameters<FGSPulseStoreCS::FParameters>();
    P->Incoming=Color;
    P->Weight=Moment;
    P->SceneZ=Depth;
    P->OutDepth=Graph.CreateUAV(Z);
    P->EyeOrigin=FUintVector2(0,0);
    P->EyeSize=FUintVector2(Padded.X,Padded.Y);
    TShaderMapRef<FGSPulseStoreCS> CS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(Graph,RDG_EVENT_NAME("GS.PulseStore"),CS,P,
        FComputeShaderUtils::GetGroupCount(Padded,FIntPoint(8,8)));
    Graph.QueueTextureExtraction(Color,&A.Color);
    if(bMicro && !Eye && !ProbePending)
    {
        // Read the centre of the new reference asynchronously. No wait on
        // this frame. The next poses use the fallback until the data arrives.
        if(!MicroProbe) MicroProbe=MakeUnique<FRHIGPUTextureReadback>(TEXT("GS.InspectionDepth"));
        const int32 X=Padded.X/2, Y=Padded.Y/2;
        AddEnqueueCopyPass(Graph,MicroProbe.Get(),Z,FResolveRect(X-8,Y-8,X+8,Y+8));
        ProbePending=true;
        ProbeFrame=Frame;
    }
    Graph.QueueTextureExtraction(Z,&A.Z);
    auto* Resolve=Graph.AllocParameters<FGaussianDrawPass>();
    Resolve->PulseMode=1;
    Resolve->SurfaceColor=Resolve->SecondColor=Color;
    Resolve->SurfaceZ=Resolve->SecondZ=Depth;
    Resolve->SurfaceTransform=Resolve->SecondTransform=FMatrix44f::Identity;
    Resolve->RenderTargets[0]=FRenderTargetBinding(Target,ERenderTargetLoadAction::EClear);
    Resolve->RenderTargets.DepthStencil=FDepthStencilBinding(SceneDepth,ERenderTargetLoadAction::ELoad,
        ERenderTargetLoadAction::ELoad,FExclusiveDepthStencil::DepthWrite_StencilWrite);
    Graph.AddPass(RDG_EVENT_NAME("GS.PulseResolve"),Resolve,ERDGPassFlags::Raster,
        [Resolve,Rect](FRHICommandListImmediate& Cmd){ FGaussianMotionPair::DrawSurface(Cmd,*Resolve,Rect); });
}

void FGaussianMotionPair::DrawSurface(FRHICommandListImmediate& Cmd,const FGaussianDrawPass& D,const FIntRect& Rect)
{
    RHI_BREADCRUMB_EVENT_STAT(Cmd,GSReplay,"GSReplay");
    TShaderMapRef<FGaussianSplatCompositeVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    TShaderMapRef<FGSPulsePS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FGraphicsPipelineStateInitializer State;
    Cmd.ApplyCachedRenderTargets(State);
    State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
    State.DepthStencilState=TStaticDepthStencilState<true,CF_DepthNearOrEqual,
        true,CF_Always,SO_Keep,SO_Keep,SO_Replace,false,CF_Always,SO_Keep,SO_Keep,SO_Keep,0x08,0x08>::GetRHI();
    State.BlendState=D.PulseMode==2
        ? TStaticBlendState<CW_RGB,BO_Add,BF_One,BF_InverseSourceAlpha,BO_Add,BF_One,BF_InverseSourceAlpha>::GetRHI()
        : TStaticBlendState<>::GetRHI();
    State.PrimitiveType=PT_TriangleList;
    State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
    State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();
    State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
    SetGraphicsPipelineState(Cmd,State,0x08);
    Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
    FGSPulsePS::FParameters P{};
    P.PulseMode=D.PulseMode;
    P.FirstColor=D.SurfaceColor->GetRHI();
    P.FirstZ=D.SurfaceZ->GetRHI();
    P.OtherColor=D.SecondColor->GetRHI();
    P.OtherZ=D.SecondZ->GetRHI();
    P.ToFirst=D.SurfaceTransform;
    P.ToOther=D.SecondTransform;
    P.LinearClamp=TStaticSamplerState<SF_Bilinear,AM_Clamp,AM_Clamp,AM_Clamp>::GetRHI();
    P.EyeOrigin=FUintVector2(Rect.Min.X,Rect.Min.Y);
    P.EyeSize=FUintVector2(Rect.Width(),Rect.Height());
    SetShaderParameters(Cmd,PS,PS.GetPixelShader(),P);
    Cmd.SetStreamSource(0,nullptr,0);
    Cmd.DrawPrimitive(0,1,1);
}
