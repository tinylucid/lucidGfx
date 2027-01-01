#include "shaders/cullCommon.slang"

// The camera is the origin of camera-relative space, so center is also the vector from the camera to the cluster.
static bool isBackfacing(float3 center, float radius, float3 coneAxis, float coneCutoff)
{
    return dot(center, coneAxis) >= ((coneCutoff * length(center)) + radius);
}

[shader("compute")]
[numthreads(GpuCullGroupSize, 1, 1)]
void cullMain(uint taskIndex : SV_GroupID, uint threadIndex : SV_GroupThreadID, uniform GpuMeshPassParams *pParams)
{
    GpuCullTask task = pParams->cullTasksBda[taskIndex];
    GpuInstanceData instance = pParams->instancesBda[task.instanceId];
    GpuMeshData mesh = *instance.meshBda;
    float3x4 localToRelative = loadLocalToRelative(instance);

    // The whole group agrees on this, so clusters of instances outside the view are never read.
    float3 meshCenter = float3(mesh.boundsCenterX, mesh.boundsCenterY, mesh.boundsCenterZ);
    if (!isInsideFrustum(pParams, mul(localToRelative, float4(meshCenter, 1.0f)), mesh.boundsRadius * instance.scale))
    {
        return;
    }

    LodView lodView;
    lodView.position = float3(0.0f);
    lodView.nearPlaneDistance = pParams->nearPlaneDistance;
    lodView.errorPerDistance = pParams->lodErrorPerDistance;

    bool isVisible = false;
    bool needsRetest = false;
    uint triangleCount = 0u;
    uint meshletIndex = task.firstMeshlet + threadIndex;
    if ((threadIndex < task.meshletCount) &&
        isLodSelected(lodView, mesh, mesh.clusterLodsBda[meshletIndex], localToRelative, instance.scale))
    {
        GpuMeshlet meshlet = mesh.meshletsBda[meshletIndex];
        float4 localCone = unpackSnorm4x8ToFloat(meshlet.coneAxisAndCutoff);
        float3 center = loadMeshletCenter(meshlet, localToRelative);
        float3 coneAxis = mul(localToRelative, float4(localCone.xyz, 0.0f)) / instance.scale;
        float radius = meshlet.boundsRadius * instance.scale;
        bool isDoubleSided = (instance.flags & GpuInstanceFlagDoubleSided) != 0u;
        isVisible = isInsideFrustum(pParams, center, radius) &&
                    (isDoubleSided || !isBackfacing(center, radius, coneAxis, localCone.w));
        // Only a guess, as last frame's depth may be outdated. The second phase corrects it.
        needsRetest = isVisible && ((pParams->flags & GpuMeshPassFlagTestPreviousPyramid) != 0u) &&
                      isOccluded(pParams, pParams->previousView, center, radius);
        isVisible = isVisible && !needsRetest;
        triangleCount = isVisible ? gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount) : 0u;
    }

    appendRetestClusters(pParams, needsRetest, task.instanceId, meshletIndex);
    appendVisibleClusters(pParams, 0u, instance.cullBin, isVisible, triangleCount, instance, task.instanceId,
                          meshletIndex);
}
