#include "shaders/visibilityShadeCommon.slang"

// Shades every surface of the pixels listed by visibilityShadeMsaa.slang once, weighted by its samples. The colors are
// tone mapped already, which keeps edges next to bright lights smooth.

[shader("compute")]
[numthreads(GpuEdgeGroupSize, 1, 1)]
void shadeMain(uint listIndex : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    if (listIndex >= pParams->edgePixelStateBda->pixelCount)
    {
        return;
    }

    uint packedPixel = pParams->edgePixelsBda[listIndex];
    uint2 pixel = uint2(packedPixel & 0xFFFFu, packedPixel >> 16u);
    Texture2DMS<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    uint sampleCount = pParams->sampleCount;
    uint visibilities[GpuMaxSampleCount];
    for (uint i = 0u; i < sampleCount; i++)
    {
        visibilities[i] = visibilityTexture.Load(int2(pixel), int(i));
    }

    float3 sum = float3(0.0f);
    uint surfaceCount = 0u;
    uint remainingSamples = (1u << sampleCount) - 1u;
    while (remainingSamples != 0u)
    {
        uint first = firstbitlow(remainingSamples);
        uint key = getSurfaceKey(pParams, visibilities[first]);
        uint coveredSamples = 0u;
        for (uint i = first; i < sampleCount; i++)
        {
            coveredSamples |= (getSurfaceKey(pParams, visibilities[i]) == key) ? (1u << i) : 0u;
        }
        remainingSamples &= ~coveredSamples;

        // Unlike the center, a sample is sure to be on its triangle.
        float2 position = float2(pixel) + 0.5f + getSamplePosition(sampleCount, first);
        sum += shadePosition(pParams, position, visibilities[first]) * float(countbits(coveredSamples));
        surfaceCount++;
    }

    float3 color = sum / float(sampleCount);
    if (pParams->shadingMode == GpuShadingModeSurfaceCount)
    {
        color = getHeatColor(float(surfaceCount - 1u) / 3.0f);
    }
    writeColor(pParams, pixel, color);
}
