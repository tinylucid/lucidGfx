static const uint AoSampleCount = 8u;

#include "shaders/aoTrace.slang"

[shader("compute")]
[numthreads(16, 16, 1)]
void traceMain(uint2 texel : SV_DispatchThreadID, uniform GpuAmbientOcclusionParams *pParams)
{
    traceTexel(pParams, texel);
}
