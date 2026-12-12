struct Output
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
};
Output main(uint id : SV_VertexID)
{
    Output o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.Position = float4(uv * 2 - 1, 0, 1);
    o.UV = uv;
    return o;
}
