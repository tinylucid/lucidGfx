#include "shaders/meshCommon.slang"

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
    if (meshletIndex < instance.meshletCount)
    {
        GpuMeshlet meshlet = instance.meshBda->meshletsBda[meshletIndex];
        float3x4 localToRelative = loadLocalToRelative(instance);
        float3 localCenter = float3(meshlet.boundsCenterX, meshlet.boundsCenterY, meshlet.boundsCenterZ);
        float4 localCone = unpackSnorm4x8ToFloat(meshlet.coneAxisAndCutoff);
        float3 center = mul(localToRelative, float4(localCenter, 1.0f));
        float3 coneAxis = mul(localToRelative, float4(localCone.xyz, 0.0f));
        isVisible = isInsideFrustum(pParams, center, meshlet.boundsRadius) &&
                    !isBackfacing(center, meshlet.boundsRadius, coneAxis, localCone.w);
    }

    // One atomic per wave keeps contention on the shared counter low.
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    if (waveCount == 0u)
    {
        return;
    }

    GpuClusterDrawArgs *pDrawArgs = pParams->drawArgsBda;
    uint phaseOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pDrawArgs->clusterCount, waveCount, phaseOffset);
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
