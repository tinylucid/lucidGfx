#pragma once

#include "shaders/meshCommon.slang"

static const float MinShadowBias = 0.001f;

struct ShadowReceiver
{
    float3 position; // Camera-relative.
    float3 normal;   // Of the triangle, on the side of the camera.
};

// A point on a tile of a shadow atlas with reversed depth. Texels are relative to the origin of the tile.
struct ShadowLookup
{
    uint textureIndex;
    float2 atlasSize;
    float2 tileOrigin;
    float2 texel;
    float planeDepth; // Depth of the plane of the triangle at texel 0, and its change per texel.
    float2 planeSlope;
    float pointDepth;
    float depthBias;
};

// Part of the light that arrives, averaged over 3x3 texels around the point. The depth to compare with each texel
// follows from the plane of the triangle, so that a surface does not shadow itself and hardly needs a bias. Never going
// beyond the depth of the point itself keeps whatever is behind a steep triangle from shadowing it.
static float filterShadow(ShadowLookup lookup)
{
    Texture2D<float> atlas = ResourceDescriptorHeap[lookup.textureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    float2 corner = floor(lookup.texel - 0.5f);
    float2 fraction = (lookup.texel - 0.5f) - corner;
    float4 weightsX = float4(1.0f - fraction.x, 1.0f, 1.0f, fraction.x);
    float4 weightsY = float4(1.0f - fraction.y, 1.0f, 1.0f, fraction.y);
    float visibility = 0.0f;
    for (uint i = 0u; i < 4u; i++)
    {
        // Gathers 2x2 texels around a texel corner, in the order (0, 1), (1, 1), (1, 0), (0, 0).
        uint2 block = uint2(i & 1u, i >> 1u) * 2u;
        float2 blockCorner = corner + float2(block);
        float4 depths = atlas.Gather(pointSampler, (lookup.tileOrigin + blockCorner) / lookup.atlasSize);
        float4 texelsX = blockCorner.x + float4(-0.5f, 0.5f, 0.5f, -0.5f);
        float4 texelsY = blockCorner.y + float4(0.5f, 0.5f, -0.5f, -0.5f);
        float4 planeDepths = lookup.planeDepth + (lookup.planeSlope.x * texelsX) + (lookup.planeSlope.y * texelsY);
        float4 isLit = select(depths <= (max(planeDepths, lookup.pointDepth) + lookup.depthBias), float4(1.0f),
                              float4(0.0f));
        float4 weights = float4(weightsX[block.x], weightsX[block.x + 1u], weightsX[block.x + 1u], weightsX[block.x]) *
                         float4(weightsY[block.y + 1u], weightsY[block.y + 1u], weightsY[block.y], weightsY[block.y]);
        visibility += dot(isLit, weights);
    }
    return visibility / 9.0f;
}
