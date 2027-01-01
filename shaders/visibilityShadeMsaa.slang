#include "shaders/visibilityShadeCommon.slang"

// Shades the pixels that contain a single surface, and lists the others for visibilityShadeEdges.slang. Shading those
// here would make whole waves wait for a few pixels.

static void appendEdgePixel(GpuMeshPassParams *pParams, bool isEdge, uint2 pixel)
{
    uint waveCount = WaveActiveCountBits(isEdge);
    uint waveOffset = WavePrefixCountBits(isEdge);
    if (waveCount == 0u)
    {
        return;
    }

    GpuEdgePixelState *pState = pParams->edgePixelStateBda;
    uint listOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pState->pixelCount, waveCount, listOffset);
        InterlockedMax(pState->groupCountX, (listOffset + waveCount + GpuEdgeGroupSize - 1u) / GpuEdgeGroupSize);
    }
    listOffset = WaveReadLaneFirst(listOffset);
    if (isEdge)
    {
        pParams->edgePixelsBda[listOffset + waveOffset] = pixel.x | (pixel.y << 16u);
    }
}

[shader("compute")]
[numthreads(GpuShadeTileSize, GpuShadeTileSize, 1)]
void shadeMain(uint2 pixel : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    bool isInside = isInViewport(pParams, pixel);
    uint firstVisibility = GpuInvalidVisibility;
    bool isEdge = false;
    bool hasTriangles = false;
    if (isInside)
    {
        Texture2DMS<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
        firstVisibility = visibilityTexture.Load(int2(pixel), 0);
        uint firstKey = getSurfaceKey(pParams, firstVisibility);
        for (uint i = 1u; i < pParams->sampleCount; i++)
        {
            uint visibility = visibilityTexture.Load(int2(pixel), int(i));
            hasTriangles = hasTriangles || (visibility != firstVisibility);
            isEdge = isEdge || (getSurfaceKey(pParams, visibility) != firstKey);
        }
    }
    appendEdgePixel(pParams, isEdge, pixel);
    if (!isInside || isEdge)
    {
        return;
    }

    // The center is only sure to be on the triangle if all samples are.
    float2 position = float2(pixel) + 0.5f;
    position += hasTriangles ? getSamplePosition(pParams->sampleCount, 0u) : float2(0.0f);
    writeColor(pParams, pixel, shadePosition(pParams, position, firstVisibility));
}
