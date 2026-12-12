#include "Network.hlsl"
[numthreads(64, 1, 1)]
void main(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID, uint3 wid : SV_GroupID)
{
    nedo_finish(gid, lid, wid);
}
