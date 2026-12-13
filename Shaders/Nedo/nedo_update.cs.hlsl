#include "Network.hlsl"
[numthreads(UPDATE_GROUP_SIZE, 1, 1)]
void main(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID, uint3 wid : SV_GroupID)
{
    nedo_update(gid, lid);
}
