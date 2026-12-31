float4 main(uint vertex : SV_VertexID) : SV_POSITION
{
    float2 position = float2((vertex << 1) & 2, vertex & 2);
    return float4(position * 2 - 1, 0, 1);
}
