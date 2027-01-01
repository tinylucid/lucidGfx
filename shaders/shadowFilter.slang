#pragma once

#include "shaders/meshCommon.slang"

struct ShadowReceiver
{
    float3 position; // Camera-relative.
    float3 normal;   // Of the triangle, on the side of the camera.
};

// Where to look up the light that reaches a point. The lookup is only valid if the state is GpuShadowStateFiltered.
struct ShadowQuery
{
    GpuShadowLookup lookup;
    uint state; // GpuShadowState*
    uint face;
    float fade; // Part of the light to keep where it arrives.
};

// Depth to compare each texel with. It follows from the plane of the triangle, so that a surface does not shadow itself
// and hardly needs a bias. Never going beyond the depth of the point itself keeps whatever is behind a steep triangle
// from shadowing it.
static float4 getReceiverDepth(GpuShadowLookup lookup, float4 texelsX, float4 texelsY)
{
    float4 planeDepths = lookup.planeDepth + (lookup.planeSlopeX * texelsX) + (lookup.planeSlopeY * texelsY);
    return max(planeDepths, lookup.pointDepth) + lookup.depthBias;
}

// Averages texels around the point, as many per axis as the kernel size, which is twice the block count minus one.
// Moving the point by less than a texel fades the texels at the edge of the kernel in and out.
static float filterShadowBlocks(GpuShadowLookup lookup, uint blockCount)
{
    Texture2D<float> atlas = ResourceDescriptorHeap[lookup.textureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    float2 atlasSize = float2(lookup.atlasWidth, lookup.atlasHeight);
    float2 tileOrigin = float2(lookup.tileX, lookup.tileY);
    float2 texel = float2(lookup.texelX, lookup.texelY);
    float2 corner = floor(texel - 0.5f);
    float2 fraction = (texel - 0.5f) - corner;
    float2 firstCorner = corner + 2.0f - float(blockCount);
    uint lastBlock = blockCount - 1u;
    float visibility = 0.0f;
    for (uint i = 0u; i < (blockCount * blockCount); i++)
    {
        // Gathers 2x2 texels around a texel corner, in the order (0, 1), (1, 1), (1, 0), (0, 0).
        uint2 block = uint2(i % blockCount, i / blockCount);
        float2 blockCorner = firstCorner + float2(block * 2u);
        float4 depths = atlas.Gather(pointSampler, (tileOrigin + blockCorner) / atlasSize);
        float4 texelsX = blockCorner.x + float4(-0.5f, 0.5f, 0.5f, -0.5f);
        float4 texelsY = blockCorner.y + float4(0.5f, 0.5f, -0.5f, -0.5f);
        float4 isLit = select(depths <= getReceiverDepth(lookup, texelsX, texelsY), float4(1.0f), float4(0.0f));
        float2 first = select(block == 0u, 1.0f - fraction, float2(1.0f));
        float2 last = select(block == lastBlock, fraction, float2(1.0f));
        visibility += dot(isLit, float4(first.x, last.x, last.x, first.x) * float4(last.y, last.y, first.y, first.y));
    }
    float kernelSize = float((blockCount * 2u) - 1u);
    return visibility / (kernelSize * kernelSize);
}

// Constant block counts let the compiler unroll the loops.
static float filterShadow(GpuShadowLookup lookup)
{
    switch (lookup.kernelSize)
    {
        case 1u:
            return filterShadowBlocks(lookup, 1u);
        case 3u:
            return filterShadowBlocks(lookup, 2u);
        default:
            return filterShadowBlocks(lookup, 3u);
    }
}

// Part of the light that arrives.
static float evaluateShadow(ShadowQuery query)
{
    if (query.state == GpuShadowStateFiltered)
    {
        return filterShadow(query.lookup) * query.fade;
    }
    return ((query.state == GpuShadowStateOutsideMap) || (query.state == GpuShadowStateNoMap)) ? 1.0f : 0.0f;
}
