#include "shaders/shadowCullCommon.slang"
#include "shaders/sunShadowCommon.slang"

// Finds the clusters that cast shadows on each face of the sun shadow map, wherever they are between it and the sun.

static bool isInsideFace(GpuSunShadowFace face, float3 center, float radius)
{
    float4 rowX = face.relativeToClip[0];
    float4 rowY = face.relativeToClip[1];
    float4 rowW = face.relativeToClip[3];
    float4 planes[4] = { rowW + rowX, rowW - rowX, rowW + rowY, rowW - rowY };
    bool isInside = true;
    for (uint i = 0u; i < 4u; i++)
    {
        isInside = isInside && (dot(planes[i], float4(center, 1.0f)) >= (-radius * length(planes[i].xyz)));
    }
    return isInside;
}

[shader("compute")]
[numthreads(GpuCullGroupSize, 1, 1)]
void sunShadowCullMain(uint taskIndex : SV_GroupID, uint threadIndex : SV_GroupThreadID,
                       uniform GpuSunShadowDrawParams *pDraw)
{
    GpuSunShadowParams *pSunShadow = pDraw->sunShadowBda;
    GpuMeshPassParams *pParams = pSunShadow->meshPassBda;
    GpuCullTask task = pParams->cullTasksBda[taskIndex];
    GpuInstanceData instance = pParams->instancesBda[task.instanceId];
    if (instance.cullBin >= GpuShadowBinCount)
    {
        return;
    }

    // The whole group agrees on this, so clusters of instances outside are never read.
    GpuMeshData mesh = *instance.meshBda;
    float3x4 localToRelative = loadLocalToRelative(instance);
    float3 meshCenter = mul(localToRelative,
                            float4(mesh.boundsCenterX, mesh.boundsCenterY, mesh.boundsCenterZ, 1.0f));
    uint faceMask = 0u;
    for (uint i = 0u; i < pSunShadow->faceCount; i++)
    {
        faceMask |= isInsideFace(pSunShadow->faces[i], meshCenter, mesh.boundsRadius * instance.scale) ? (1u << i) : 0u;
    }
    if (faceMask == 0u)
    {
        return;
    }

    // The same LODs as on screen, as far as the camera has not moved since.
    LodView lodView;
    lodView.position = float3(0.0f);
    lodView.nearPlaneDistance = pParams->nearPlaneDistance;
    lodView.errorPerDistance = pParams->lodErrorPerDistance;

    bool isSelected = false;
    float3 center = float3(0.0f);
    float radius = 0.0f;
    uint triangleCount = 0u;
    uint meshletIndex = task.firstMeshlet + threadIndex;
    if ((threadIndex < task.meshletCount) &&
        isLodSelected(lodView, mesh, mesh.clusterLodsBda[meshletIndex], localToRelative, instance.scale))
    {
        GpuMeshlet meshlet = mesh.meshletsBda[meshletIndex];
        center = loadMeshletCenter(meshlet, localToRelative);
        radius = meshlet.boundsRadius * instance.scale;
        triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
        isSelected = true;
    }

    while (faceMask != 0u)
    {
        uint face = firstbitlow(faceMask);
        faceMask &= faceMask - 1u;
        GpuShadowCluster cluster;
        cluster.instanceAndFace = task.instanceId | (face << GpuShadowInstanceBits);
        cluster.meshletIndex = meshletIndex;
        bool isVisible = isSelected && isInsideFace(pSunShadow->faces[face], center, radius);
        appendShadowCluster(pSunShadow->clustersBda, pDraw->drawArgsBda + instance.cullBin, isVisible, triangleCount,
                            cluster);
    }
}
