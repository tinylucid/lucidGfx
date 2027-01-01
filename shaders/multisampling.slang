#pragma once

#include "shaders/meshCommon.slang"

// Reads the visibility buffer and the depth, which have several samples per pixel with MSAA.

// Standard positions relative to the center of the pixel, for 2, 4 and 8 samples.
static const float2 SamplePositions[14] =
{
    float2(0.25f, 0.25f), float2(-0.25f, -0.25f),
    float2(-0.125f, -0.375f), float2(0.375f, -0.125f), float2(-0.375f, 0.125f), float2(0.125f, 0.375f),
    float2(0.0625f, -0.1875f), float2(-0.0625f, 0.1875f), float2(0.3125f, 0.0625f), float2(-0.1875f, -0.3125f),
    float2(-0.3125f, 0.3125f), float2(-0.4375f, -0.0625f), float2(0.1875f, 0.4375f), float2(0.4375f, -0.4375f)
};

static float2 getSamplePosition(uint sampleCount, uint sampleIndex)
{
    return SamplePositions[(sampleCount - 2u) + sampleIndex];
}

// For passes that only need one surface per pixel.
static uint loadFirstVisibility(GpuMeshPassParams *pParams, uint2 pixel)
{
    if (pParams->sampleCount > 1u)
    {
        Texture2DMS<uint> samples = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
        return samples.Load(int2(pixel), 0);
    }
    Texture2D<uint> texture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    return texture[pixel];
}

static float loadFirstDepth(GpuMeshPassParams *pParams, uint2 pixel)
{
    if (pParams->sampleCount > 1u)
    {
        Texture2DMS<float> samples = ResourceDescriptorHeap[pParams->depthTextureIndex];
        return samples.Load(int2(pixel), 0);
    }
    Texture2D<float> texture = ResourceDescriptorHeap[pParams->depthTextureIndex];
    return texture[pixel];
}

// Samples with the same key are shaded once. Triangles of one cluster usually belong to a smooth surface, but the edge
// between two sides of a box may be inside of a cluster, too.
static uint getSurfaceKey(GpuMeshPassParams *pParams, uint visibility)
{
    return ((pParams->flags & GpuMeshPassFlagShadeTriangles) != 0u) ? visibility : gpuGetVisibilityCluster(visibility);
}
