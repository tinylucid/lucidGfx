#include "shaders/sunShadowCommon.slang"

// Everything a mesh shader needs to draw one cluster into one face.
struct SunShadowGeometry
{
    GpuMeshData mesh;
    GpuMeshlet meshlet;
    float3x4 localToRelative;
    GpuSunShadowFace face;
    float atlasSize;
    uint materialId;
    uint vertexCount;
    uint triangleCount;
};

// Returns false for groups past the end of the list.
static bool loadSunShadowGeometry(GpuSunShadowDrawParams *pDraw, uint2 groupId, out SunShadowGeometry geometry)
{
    geometry = {};
    uint drawOffset = (groupId.y * GpuClusterGridWidth) + groupId.x;
    if (drawOffset >= pDraw->drawArgsBda->clusterCount)
    {
        return false;
    }

    GpuSunShadowParams *pSunShadow = pDraw->sunShadowBda;
    GpuShadowCluster cluster = pSunShadow->clustersBda[pDraw->drawArgsBda->firstCluster + drawOffset];
    uint instanceId = cluster.instanceAndFace & ((1u << GpuShadowInstanceBits) - 1u);
    GpuInstanceData instance = pSunShadow->meshPassBda->instancesBda[instanceId];
    geometry.mesh = *instance.meshBda;
    geometry.meshlet = geometry.mesh.meshletsBda[cluster.meshletIndex];
    geometry.localToRelative = loadLocalToRelative(instance);
    geometry.face = pSunShadow->faces[cluster.instanceAndFace >> GpuShadowInstanceBits];
    geometry.atlasSize = float(pSunShadow->atlasSize);
    geometry.materialId = instance.materialId;
    geometry.vertexCount = gpuGetMeshletVertexCount(geometry.meshlet.vertexAndTriCount);
    geometry.triangleCount = gpuGetMeshletTriangleCount(geometry.meshlet.vertexAndTriCount);
    return true;
}

// The clip distances keep triangles out of the neighboring faces.
static float4 projectToSunAtlas(SunShadowGeometry geometry, GpuVertex vertex, out float clipDistances[4])
{
    float3 localPosition = float3(vertex.positionX, vertex.positionY, vertex.positionZ);
    float4 position = projectToSunFace(geometry.face, mul(geometry.localToRelative, float4(localPosition, 1.0f)));
    clipDistances = { position.w - position.x, position.w + position.x, position.w - position.y,
                      position.w + position.y };

    float2 tileCenter = (((geometry.face.tile.xy * 2.0f) + geometry.face.tile.zw) / geometry.atlasSize) - 1.0f;
    float2 tileExtent = geometry.face.tile.zw / geometry.atlasSize;
    return float4((tileCenter * position.w) + (tileExtent * position.xy), position.z, position.w);
}
