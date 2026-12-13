#include "Network.hlsl"
[numthreads(64, 1, 1)]
void main(uint3 lid : SV_GroupThreadID)
{
    nedo_normalize(lid);
}
