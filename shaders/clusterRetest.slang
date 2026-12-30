#include "shaders/cullCommon.slang"

// Second culling phase: tests the clusters that the first phase considered occluded against the depth of this frame.
[shader("compute")]
[numthreads(GpuCullGroupSize, 1, 1)]
void retestMain(uint listIndex : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    GpuCullingState *pState = pParams->cullingStateBda;
    GpuRetestCluster cluster = {};
    GpuInstanceData instance = {};
    bool isVisible = false;
    uint triangleCount = 0u;
    if (listIndex < pState->retestClusterCount)
    {
        cluster = pParams->retestClustersBda[listIndex];
        instance = pParams->instancesBda[cluster.instanceId];
        GpuMeshlet meshlet = instance.meshBda->meshletsBda[cluster.meshletIndex];
        float3 center = loadMeshletCenter(meshlet, loadLocalToRelative(instance));
        isVisible = !isOccluded(pParams, pParams->currentView, center, meshlet.boundsRadius * instance.scale);
        triangleCount = isVisible ? gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount) : 0u;
    }

    // The clusters of the first phase come first in the shared list.
    uint firstCluster = pState->drawArgs[0].clusterCount;
    appendVisibleClusters(pParams, pParams->drawArgsBda, firstCluster, isVisible, triangleCount, instance,
                          cluster.instanceId, cluster.meshletIndex);
}
