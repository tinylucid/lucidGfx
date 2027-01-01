#include "shaders/cullCommon.slang"

// Must be called by all lanes, with the same draw arguments. The list has room for every cluster in every face.
static void appendShadowCluster(GpuShadowCluster *pClusters, GpuClusterDrawArgs *pDrawArgs, bool isVisible,
                                uint triangleCount, GpuShadowCluster cluster)
{
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    uint waveTriangleCount = WaveActiveSum(isVisible ? triangleCount : 0u);
    if (waveCount == 0u)
    {
        return;
    }

    uint drawOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pDrawArgs->clusterCount, waveCount, drawOffset);
        InterlockedAdd(pDrawArgs->triangleCount, waveTriangleCount);
        InterlockedMax(pDrawArgs->groupCountY,
                       (drawOffset + waveCount + GpuClusterGridWidth - 1u) / GpuClusterGridWidth);
    }
    drawOffset = WaveReadLaneFirst(drawOffset);
    if (isVisible)
    {
        pClusters[pDrawArgs->firstCluster + drawOffset + waveOffset] = cluster;
    }
}
