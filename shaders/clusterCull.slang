#include "shaders/meshCommon.slang"

// True if the simplified version of the group looks the same as the group itself, within the pixel error threshold.
// Two clusters that depend on the same group must get the same answer, hence precise.
static bool isSimplifiedGroupAccurate(GpuMeshPassParams *pParams, GpuLodGroup group, float3x4 localToRelative)
{
    float3 localCenter = float3(group.boundsCenterX, group.boundsCenterY, group.boundsCenterZ);
    precise float3 center = mul(localToRelative, float4(localCenter, 1.0f));
    precise float distance = max(length(center) - group.boundsRadius, pParams->nearPlaneDistance);
    precise float acceptedError = distance * pParams->lodErrorPerDistance;
    return group.error <= acceptedError;
}

// Draws a cluster if simplifying it further would be visible, but simplifying the finer group it came from was not.
static bool isLodSelected(GpuMeshPassParams *pParams, GpuMeshData mesh, GpuClusterLod clusterLod,
                          float3x4 localToRelative)
{
    if (isSimplifiedGroupAccurate(pParams, mesh.lodGroupsBda[clusterLod.groupIndex], localToRelative))
    {
        return false;
    }
    return (clusterLod.refinedGroupIndex == GpuInvalidLodGroup) ||
           isSimplifiedGroupAccurate(pParams, mesh.lodGroupsBda[clusterLod.refinedGroupIndex], localToRelative);
}

static bool isInsideFrustum(GpuMeshPassParams *pParams, float3 center, float radius)
{
    bool isInside = true;
    for (uint i = 0u; i < 5u; i += 1u)
    {
        isInside = isInside && (dot(pParams->frustumPlanes[i], float4(center, 1.0f)) >= -radius);
    }
    return isInside;
}

// The camera is the origin of camera-relative space, so center is also the vector from the camera to the cluster.
static bool isBackfacing(float3 center, float radius, float3 coneAxis, float coneCutoff)
{
    return dot(center, coneAxis) >= ((coneCutoff * length(center)) + radius);
}

[shader("compute")]
[numthreads(GpuCullGroupSize, 1, 1)]
void cullMain(uint meshletIndex : SV_DispatchThreadID, uniform GpuClusterCullParams *pCullParams)
{
    GpuMeshPassParams *pParams = pCullParams->passParamsBda;
    uint instanceIndex = pCullParams->instanceIndex;
    GpuInstanceData instance = pParams->instancesBda[instanceIndex];

    bool isVisible = false;
    uint triangleCount = 0u;
    GpuMeshData mesh = *instance.meshBda;
    float3x4 localToRelative = loadLocalToRelative(instance);
    if ((meshletIndex < instance.meshletCount) &&
        isLodSelected(pParams, mesh, mesh.clusterLodsBda[meshletIndex], localToRelative))
    {
        GpuMeshlet meshlet = mesh.meshletsBda[meshletIndex];
        float3 localCenter = float3(meshlet.boundsCenterX, meshlet.boundsCenterY, meshlet.boundsCenterZ);
        float4 localCone = unpackSnorm4x8ToFloat(meshlet.coneAxisAndCutoff);
        float3 center = mul(localToRelative, float4(localCenter, 1.0f));
        float3 coneAxis = mul(localToRelative, float4(localCone.xyz, 0.0f));
        isVisible = isInsideFrustum(pParams, center, meshlet.boundsRadius) &&
                    !isBackfacing(center, meshlet.boundsRadius, coneAxis, localCone.w);
        triangleCount = isVisible ? gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount) : 0u;
    }

    // One atomic per wave and counter keeps contention on the shared counters low.
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    uint waveTriangleCount = WaveActiveSum(triangleCount);
    if (waveCount == 0u)
    {
        return;
    }

    GpuClusterDrawArgs *pDrawArgs = pParams->drawArgsBda;
    uint phaseOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pDrawArgs->clusterCount, waveCount, phaseOffset);
        InterlockedAdd(pDrawArgs->triangleCount, waveTriangleCount);
        InterlockedMax(pDrawArgs->groupCountY,
                       (phaseOffset + waveCount + GpuClusterGridWidth - 1u) / GpuClusterGridWidth);
    }
    phaseOffset = WaveReadLaneFirst(phaseOffset);

    if (isVisible)
    {
        GpuVisibleCluster cluster = {};
        cluster.groupBda = instance.meshBda;
        cluster.instanceId = instanceIndex;
        cluster.localClusterIndex = meshletIndex;
        uint clusterIndex = pDrawArgs->firstCluster + phaseOffset + waveOffset;
        pParams->visibleClustersBda[clusterIndex] = cluster;
    }
}
