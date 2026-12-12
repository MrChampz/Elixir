struct ResetParameters
{
    uint Vertices;
    uint Faces;
    uint Hinges;
    uint Bodies;
};
[[vk::push_constant]] ConstantBuffer<ResetParameters> pc;
[[vk::binding(0, 0)]] RWStructuredBuffer<float4> PosCurrBuf;
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> VelCurrBuf;
[[vk::binding(2, 0)]] StructuredBuffer<float4> RestPosBuf;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> LastGradBuf;
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> LastUpdateBuf;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> LogScaleBuf;
[[vk::binding(6, 0)]] RWStructuredBuffer<uint4> FacesBuf;
[[vk::binding(7, 0)]] StructuredBuffer<uint4> OriginalFacesBuf;
[[vk::binding(8, 0)]] RWStructuredBuffer<float4> FaceDmBuf;
[[vk::binding(9, 0)]] StructuredBuffer<float4> OriginalFaceDmBuf;
[[vk::binding(10, 0)]] RWStructuredBuffer<float> FaceAreaBuf;
[[vk::binding(11, 0)]] StructuredBuffer<float> OriginalFaceAreaBuf;
[[vk::binding(12, 0)]] RWStructuredBuffer<float> HingeWBuf;
[[vk::binding(13, 0)]] StructuredBuffer<float> OriginalHingeWBuf;
[[vk::binding(14, 0)]] RWStructuredBuffer<float4> RigidBodyBuf;
[[vk::binding(15, 0)]] StructuredBuffer<float4> OriginalRigidBuf;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (i < pc.Vertices)
    {
        PosCurrBuf[i] = float4(RestPosBuf[i].xyz, PosCurrBuf[i].w);
        VelCurrBuf[i] = float4(0, 0, 0, VelCurrBuf[i].w);
        LastGradBuf[i] = LastUpdateBuf[i] = 0;
    }
    if (i < pc.Faces)
    {
        FacesBuf[i] = OriginalFacesBuf[i];
        FaceDmBuf[i] = OriginalFaceDmBuf[i];
        FaceAreaBuf[i] = OriginalFaceAreaBuf[i];
    }
    if (i < pc.Hinges)
        HingeWBuf[i] = OriginalHingeWBuf[i];
    if (i < pc.Bodies * 5)
        RigidBodyBuf[i] = OriginalRigidBuf[i];
    if (i == 0)
        LogScaleBuf[0] = LogScaleBuf[1] = float4(-9.21034037, -9.21034037, -9.21034037, 0);
}
