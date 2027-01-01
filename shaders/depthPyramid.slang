static const bool IsMultisampled = false;

#include "shaders/depthPyramidCommon.slang"

[shader("compute")]
[numthreads(GroupWidth, GroupWidth, 1)]
void buildMain(uint2 groupId : SV_GroupID, uint2 threadId : SV_GroupThreadID, uint threadIndex : SV_GroupIndex,
               uniform GpuDepthPyramidParams *pParams)
{
    buildPyramid(pParams, groupId, threadId, threadIndex);
}
