#include "Physics.hlsl"
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    ClothGradient(id.x);
}
