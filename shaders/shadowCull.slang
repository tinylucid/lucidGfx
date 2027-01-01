#include "shaders/cullCommon.slang"
#include "shaders/shadowCommon.slang"

// Finds the clusters that cast shadows from one light, for every face of its cube. Back faces count too, as many walls
// have no thickness.

// The center is in face space.
static bool isInsideFace(float3 center, float radius, float faceScale)
{
    // The sides of the face are at |x| = z / faceScale.
    float2 distances = (center.z - (abs(center.xy) * faceScale)) / sqrt(1.0f + (faceScale * faceScale));
    return all(distances >= -radius);
}

// Must be called by all lanes, with the same bin. The list has room for every cluster in every face.
static void appendShadowCluster(GpuShadowPassParams *pShadow, uint bin, bool isVisible, uint triangleCount,
                                GpuShadowCluster cluster)
{
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    uint waveTriangleCount = WaveActiveSum(isVisible ? triangleCount : 0u);
    if (waveCount == 0u)
    {
        return;
    }

    GpuClusterDrawArgs *pDrawArgs = pShadow->drawArgsBda + bin;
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
        pShadow->clustersBda[pDrawArgs->firstCluster + drawOffset + waveOffset] = cluster;
    }
}

[shader("compute")]
[numthreads(GpuCullGroupSize, 1, 1)]
void shadowCullMain(uint taskIndex : SV_GroupID, uint threadIndex : SV_GroupThreadID,
                    uniform GpuShadowPassParams *pShadow)
{
    GpuMeshPassParams *pParams = pShadow->meshPassBda;
    GpuCullTask task = pParams->cullTasksBda[taskIndex];
    GpuInstanceData instance = pParams->instancesBda[task.instanceId];
    if (((instance.flags & GpuInstanceFlagNoShadow) != 0u) || (instance.cullBin >= GpuShadowBinCount))
    {
        return;
    }

    GpuLight light = pParams->lightsBda[pShadow->lightIndex];
    float3 lightPosition = light.positionAndRange.xyz;
    float range = light.positionAndRange.w;
    GpuMeshData mesh = *instance.meshBda;
    float3x4 localToRelative = loadLocalToRelative(instance);
    float3 meshCenter = float3(mesh.boundsCenterX, mesh.boundsCenterY, mesh.boundsCenterZ);
    float3 toMesh = mul(localToRelative, float4(meshCenter, 1.0f)) - lightPosition;
    if (length(toMesh) >= (range + (mesh.boundsRadius * instance.scale)))
    {
        return;
    }

    float faceScale = getFaceScale(pParams);
    LodView lodView;
    lodView.position = lightPosition;
    lodView.nearPlaneDistance = getShadowNearPlane(light);
    lodView.errorPerDistance = (2.0f * GpuShadowLodErrorTexels) / (faceScale * float(pParams->shadowFaceSize));

    bool isInRange = false;
    float3 toCluster = float3(0.0f);
    float radius = 0.0f;
    uint triangleCount = 0u;
    uint meshletIndex = task.firstMeshlet + threadIndex;
    if ((threadIndex < task.meshletCount) &&
        isLodSelected(lodView, mesh, mesh.clusterLodsBda[meshletIndex], localToRelative, instance.scale))
    {
        GpuMeshlet meshlet = mesh.meshletsBda[meshletIndex];
        toCluster = loadMeshletCenter(meshlet, localToRelative) - lightPosition;
        radius = meshlet.boundsRadius * instance.scale;
        triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
        isInRange = length(toCluster) < (range + radius);
    }

    for (uint face = 0u; face < GpuShadowFaceCount; face++)
    {
        GpuShadowCluster cluster;
        cluster.instanceAndFace = task.instanceId | (face << GpuShadowInstanceBits);
        cluster.meshletIndex = meshletIndex;
        bool isVisible = isInRange && isInsideFace(toFaceSpace(face, toCluster), radius, faceScale);
        appendShadowCluster(pShadow, instance.cullBin, isVisible, triangleCount, cluster);
    }
}
