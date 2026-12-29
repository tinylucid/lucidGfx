#include "shaders/meshCommon.slang"

struct ClusterCullRootPtr
{
    GpuClusterCullParams *address;
};

[[vk::push_constant]]
ConstantBuffer<ClusterCullRootPtr> pushData;

static float snorm8ToFloat(uint packed, uint shift)
{
    int value = int(packed << (24u - shift)) >> 24;
    return float(value) / 127.0f;
}

static bool isInsideFrustum(GpuMeshPassParams *pParams, float3 center, float radius)
{
    bool isInside = true;
    for (uint i = 0u; i < 5u; i += 1u)
    {
        isInside = isInside && (dot(toFloat4(pParams->frustumPlanes[i]), float4(center, 1.0f)) >= -radius);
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
void cullMain(uint meshletIndex : SV_DispatchThreadID)
{
    GpuClusterCullParams cullParams = *pushData.address;
    GpuMeshPassParams *pParams = (GpuMeshPassParams*)cullParams.passParamsBda;
    GpuInstanceData instance = loadInstance(pParams, cullParams.instanceIndex);

    bool isVisible = false;
    if (meshletIndex < instance.meshletCount)
    {
        GpuMeshData mesh = *(GpuMeshData*)instance.meshBda;
        GpuMeshlet meshlet = ((GpuMeshlet*)mesh.meshletsBda)[meshletIndex];
        float3x4 localToRelative = loadLocalToRelative(instance);
        float3 localCenter = float3(meshlet.boundsCenterX, meshlet.boundsCenterY, meshlet.boundsCenterZ);
        float3 localConeAxis = float3(snorm8ToFloat(meshlet.coneAxisAndCutoff, 0u),
                                      snorm8ToFloat(meshlet.coneAxisAndCutoff, 8u),
                                      snorm8ToFloat(meshlet.coneAxisAndCutoff, 16u));
        float coneCutoff = snorm8ToFloat(meshlet.coneAxisAndCutoff, 24u);
        float3 center = mul(localToRelative, float4(localCenter, 1.0f));
        float3 coneAxis = mul(localToRelative, float4(localConeAxis, 0.0f));
        isVisible = isInsideFrustum(pParams, center, meshlet.boundsRadius) &&
                    !isBackfacing(center, meshlet.boundsRadius, coneAxis, coneCutoff);
    }

    // One atomic per wave keeps contention on the shared counter low.
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    if (waveCount == 0u)
    {
        return;
    }

    GpuClusterDrawArgs *pDrawArgs = (GpuClusterDrawArgs*)pParams->drawArgsBda;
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
        GpuVisibleCluster cluster;
        cluster.groupBda = instance.meshBda;
        cluster.instanceId = cullParams.instanceIndex;
        cluster.localClusterIndex = meshletIndex;
        cluster.materialId = 0u;
        cluster.flags = 0u;
        cluster.pad0 = 0u;
        cluster.pad1 = 0u;
        uint clusterIndex = pDrawArgs->firstCluster + phaseOffset + waveOffset;
        ((GpuVisibleCluster*)pParams->visibleClustersBda)[clusterIndex] = cluster;
    }
}
