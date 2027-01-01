#include "shaders/visibilityShadeCommon.slang"

[shader("compute")]
[numthreads(GpuShadeTileSize, GpuShadeTileSize, 1)]
void shadeMain(uint2 pixel : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    if (!isInViewport(pParams, pixel))
    {
        return;
    }

    Texture2D<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    writeColor(pParams, pixel, shadePosition(pParams, float2(pixel) + 0.5f, visibilityTexture[pixel]));
}
