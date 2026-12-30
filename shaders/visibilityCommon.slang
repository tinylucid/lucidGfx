#include "shaders/meshCommon.slang"

// Everything a mesh shader needs to draw one visible cluster.
struct ClusterGeometry
{
    GpuMeshData mesh;
    GpuMeshlet meshlet;
    GpuInstanceData instance;
    float3x4 localToRelative;
    uint clusterIndex; // In the visible cluster list.
    uint vertexCount;
    uint triangleCount;
};

// Returns false for groups past the end of the list, as the last row of the group grid is usually only partly filled.
static bool loadClusterGeometry(GpuMeshPassParams *pParams, uint2 groupId, out ClusterGeometry geometry)
{
    geometry = {};
    GpuClusterDrawArgs *pDrawArgs = pParams->drawArgsBda;
    uint drawOffset = (groupId.y * GpuClusterGridWidth) + groupId.x;
    if (drawOffset >= pDrawArgs->clusterCount)
    {
        return false;
    }

    geometry.clusterIndex = pDrawArgs->firstCluster + drawOffset;
    GpuVisibleCluster cluster = pParams->visibleClustersBda[geometry.clusterIndex];
    geometry.mesh = *cluster.groupBda;
    geometry.meshlet = geometry.mesh.meshletsBda[cluster.localClusterIndex];
    geometry.instance = pParams->instancesBda[cluster.instanceId];
    geometry.localToRelative = loadLocalToRelative(geometry.instance);
    geometry.vertexCount = gpuGetMeshletVertexCount(geometry.meshlet.vertexAndTriCount);
    geometry.triangleCount = gpuGetMeshletTriangleCount(geometry.meshlet.vertexAndTriCount);
    return true;
}

static float3 loadRelativePosition(ClusterGeometry geometry, uint localIndex)
{
    GpuVertex vertex = loadMeshletVertex(geometry.mesh, geometry.meshlet, localIndex);
    return mul(geometry.localToRelative, float4(vertex.positionX, vertex.positionY, vertex.positionZ, 1.0f));
}

static float4 projectPosition(GpuMeshPassParams *pParams, float3 relativePosition)
{
    float4x4 relativeToClip = float4x4(pParams->relativeToClip[0], pParams->relativeToClip[1],
                                       pParams->relativeToClip[2], pParams->relativeToClip[3]);
    return mul(relativeToClip, float4(relativePosition, 1.0f));
}

// Turning back faces of double-sided materials around keeps them without a second pipeline that does not cull.
static uint3 loadFrontFacingTriangle(ClusterGeometry geometry, uint triangleIndex)
{
    uint3 triangle = loadMeshletTriangle(geometry.mesh, geometry.meshlet, triangleIndex);
    if ((geometry.instance.flags & GpuInstanceFlagDoubleSided) == 0u)
    {
        return triangle;
    }

    // The camera is the origin, so a vertex is also the vector from the camera to the triangle.
    float3 position0 = loadRelativePosition(geometry, triangle.x);
    float3 position1 = loadRelativePosition(geometry, triangle.y);
    float3 position2 = loadRelativePosition(geometry, triangle.z);
    bool isFacingAway = dot(cross(position1 - position0, position2 - position0), position0) > 0.0f;
    return isFacingAway ? triangle.xzy : triangle;
}
