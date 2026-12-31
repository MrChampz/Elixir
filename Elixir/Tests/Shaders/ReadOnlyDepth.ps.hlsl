[[vk::binding(0, 0)]]
Texture2D<float> depthTexture : register(t0);

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    nointerpolation uint Instance : TEXCOORD0;
};

float4 main(PS_INPUT input) : SV_TARGET
{
    const float depth = depthTexture.Load(int3(0, 0, 0));
    return float4(depth, input.Instance, 0, 1);
}
