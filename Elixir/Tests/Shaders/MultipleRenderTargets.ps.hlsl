struct PS_OUTPUT
{
    float4 First : SV_TARGET0;
    float4 Second : SV_TARGET1;
};

PS_OUTPUT main()
{
    PS_OUTPUT output;
    output.First = float4(1, 0, 0, 1);

    // The second channel only fits in a floating-point target.
    output.Second = float4(0, 4, 1, 1);
    return output;
}
