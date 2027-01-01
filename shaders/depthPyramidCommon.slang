#include "shared/gpuAbi.h"

// Builds all mips of the depth pyramid in one dispatch. IsMultisampled must be defined before including this. A texel
// holds the farthest depth, the minimum with reverse-Z, of the pixels it covers. The structure follows AMD's
// FidelityFX Single Pass Downsampler: each group reduces one tile, and the group that finishes last reduces the
// results of all tiles.

static const uint GroupWidth = 16u;

groupshared float TileDepths[GroupWidth][GroupWidth];
groupshared bool IsLastGroup;

// Positions outside of the viewport repeat its edge. That never changes the result of a texel that is partly covered,
// as the edge is in it too. A test for every load instead would double the time of the whole pass.
static float loadSource(GpuDepthPyramidParams *pParams, uint2 position, bool isTileSource)
{
    uint2 viewport = uint2(pParams->viewportWidth, pParams->viewportHeight);
    uint2 sourceExtent = isTileSource ? ((viewport + GpuPyramidTileSize - 1u) / GpuPyramidTileSize) : viewport;
    position = min(position, sourceExtent - 1u);
    if (isTileSource)
    {
        // Atomic, because other groups have written these values during the same dispatch.
        uint depthBits;
        InterlockedOr(pParams->tileDepthsBda[(position.y * GpuPyramidMaxTilesPerAxis) + position.x], 0u, depthBits);
        return asfloat(depthBits);
    }
    Texture2D<float> depthTexture = ResourceDescriptorHeap[pParams->depthTextureIndex];
    return depthTexture[position];
}

// Farthest depth of 2x2 pixels. The constant count lets the compiler unroll the loop. Otherwise, every read would wait
// for the one before it, which takes ten times as long.
static float reduceSamples<let SampleCount : int>(GpuDepthPyramidParams *pParams, uint2 position)
{
    Texture2DMS<float> depthTexture = ResourceDescriptorHeap[pParams->depthTextureIndex];
    int2 lastPixel = int2(pParams->viewportWidth, pParams->viewportHeight) - 1;
    float farthestDepth = 1.0f;
    [ForceUnroll]
    for (int i = 0; i < (SampleCount * 4); i++)
    {
        int2 pixel = min(int2(position) + int2(i & 1, (i >> 1) & 1), lastPixel);
        farthestDepth = min(farthestDepth, depthTexture.Load(pixel, i >> 2));
    }
    return farthestDepth;
}

static float reduceSource(GpuDepthPyramidParams *pParams, uint2 position, bool isTileSource)
{
    if (IsMultisampled && !isTileSource)
    {
        switch (pParams->sampleCount)
        {
            case 2u:
                return reduceSamples<2>(pParams, position);
            case 4u:
                return reduceSamples<4>(pParams, position);
            default:
                return reduceSamples<8>(pParams, position);
        }
    }
    return min(min(loadSource(pParams, position, isTileSource),
                   loadSource(pParams, position + uint2(1u, 0u), isTileSource)),
               min(loadSource(pParams, position + uint2(0u, 1u), isTileSource),
                   loadSource(pParams, position + uint2(1u, 1u), isTileSource)));
}

// Stores the texel that covers 2^shift pixels per axis, if the pyramid has such a mip.
static void storeTexel(GpuDepthPyramidParams *pParams, uint shift, uint2 texel, float depth)
{
    uint mip = shift - GpuPyramidFirstShift;
    if ((shift >= GpuPyramidFirstShift) && (mip < pParams->mipCount))
    {
        RWTexture2D<float> mipTexture = ResourceDescriptorHeap[pParams->firstMipTextureIndex + mip];
        mipTexture[texel] = depth;
    }
}

// Reduces 64x64 source texels, each covering 2^sourceShift pixels per axis, to the one in TileDepths[0][0].
static void reduceTile(GpuDepthPyramidParams *pParams, uint2 groupId, uint2 threadId, uint sourceShift,
                       bool isTileSource)
{
    uint2 threadTexel = (groupId * GroupWidth) + threadId;
    float farthestDepth = 1.0f;
    for (uint i = 0u; i < 4u; i += 1u)
    {
        uint2 texel = (threadTexel * 2u) + uint2(i & 1u, i >> 1u);
        float depth = reduceSource(pParams, texel * 2u, isTileSource);
        storeTexel(pParams, sourceShift + 1u, texel, depth);
        farthestDepth = min(farthestDepth, depth);
    }
    storeTexel(pParams, sourceShift + 2u, threadTexel, farthestDepth);
    TileDepths[threadId.y][threadId.x] = farthestDepth;

    // Every round, a quarter of the threads continue. Each reads three values that no other thread touches anymore.
    uint shift = sourceShift + 3u;
    for (uint stride = 1u; stride < GroupWidth; stride *= 2u)
    {
        GroupMemoryBarrierWithGroupSync();
        if (all((threadId % (stride * 2u)) == 0u))
        {
            float depth = min(min(TileDepths[threadId.y][threadId.x],
                                  TileDepths[threadId.y][threadId.x + stride]),
                              min(TileDepths[threadId.y + stride][threadId.x],
                                  TileDepths[threadId.y + stride][threadId.x + stride]));
            TileDepths[threadId.y][threadId.x] = depth;
            storeTexel(pParams, shift, threadTexel / (stride * 2u), depth);
        }
        shift += 1u;
    }
    GroupMemoryBarrierWithGroupSync();
}

static void buildPyramid(GpuDepthPyramidParams *pParams, uint2 groupId, uint2 threadId, uint threadIndex)
{
    reduceTile(pParams, groupId, threadId, 0u, false);

    if (threadIndex == 0u)
    {
        uint previousBits;
        InterlockedExchange(pParams->tileDepthsBda[(groupId.y * GpuPyramidMaxTilesPerAxis) + groupId.x],
                            asuint(TileDepths[0][0]), previousBits);
        DeviceMemoryBarrier(); // The tile must be visible to whoever sees the counter.
        uint previousCount;
        InterlockedAdd(*pParams->finishedGroupCountBda, 1u, previousCount);
        IsLastGroup = previousCount == (pParams->groupCount - 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!IsLastGroup)
    {
        return;
    }

    DeviceMemoryBarrier();
    reduceTile(pParams, uint2(0u), threadId, GpuPyramidTileShift, true);
}
