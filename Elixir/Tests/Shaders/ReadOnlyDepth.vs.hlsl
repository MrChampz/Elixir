struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    nointerpolation uint Instance : TEXCOORD0;
};

VS_OUTPUT main(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    const float2 position = float2((vertex << 1) & 2, vertex & 2);

    // Later instances are farther away.
    VS_OUTPUT output;
    output.Position = float4(position * 2 - 1, 0.75f - 0.25f * instance, 1);
    output.Instance = instance;
    return output;
}
