#include "shaders/meshCommon.slang"

struct VertexOutput
{
    float4 position : SV_Position;
    nointerpolation uint clusterIndex : TEXCOORD0;
};

// Only built-in per-primitive values are safe: slangc 2026.24.2 omits PerPrimitiveEXT on user-defined fragment inputs,
// which makes the fragment shader read garbage.
struct PrimitiveOutput
{
    uint triangleIndex : SV_PrimitiveID;
};

// The camera is the origin, so a vertex is also the vector from the camera to the triangle.
static bool isFacingAway(float3 position0, float3 position1, float3 position2)
{
    return dot(cross(position1 - position0, position2 - position0), position0) > 0.0f;
}

static float3 loadRelativePosition(GpuMeshData mesh, GpuMeshlet meshlet, float3x4 localToRelative, uint localIndex)
{
    GpuVertex vertex = loadMeshletVertex(mesh, meshlet, localIndex);
    return mul(localToRelative, float4(vertex.positionX, vertex.positionY, vertex.positionZ, 1.0f));
}

// One thread per output. On an RX 9070 this is ~3% faster than 64 threads writing two triangles each.
[shader("mesh")]
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void meshMain(uint threadIndex : SV_GroupThreadID, uint3 groupId : SV_GroupID,
              OutputVertices<VertexOutput, GpuMeshletMaxVertices> vertices,
              OutputPrimitives<PrimitiveOutput, GpuMeshletMaxTriangles> primitives,
              OutputIndices<uint3, GpuMeshletMaxTriangles> triangles,
              uniform GpuMeshPassParams *pParams)
{
    GpuClusterDrawArgs *pDrawArgs = pParams->drawArgsBda;

    // The last grid row is usually only partly filled.
    uint phaseIndex = (groupId.y * GpuClusterGridWidth) + groupId.x;
    if (phaseIndex >= pDrawArgs->clusterCount)
    {
        SetMeshOutputCounts(0u, 0u);
        return;
    }

    uint clusterIndex = pDrawArgs->firstCluster + phaseIndex;
    GpuVisibleCluster cluster = pParams->visibleClustersBda[clusterIndex];
    GpuMeshData mesh = *cluster.groupBda;
    GpuMeshlet meshlet = mesh.meshletsBda[cluster.localClusterIndex];
    uint vertexCount = gpuGetMeshletVertexCount(meshlet.vertexAndTriCount);
    uint triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
    SetMeshOutputCounts(vertexCount, triangleCount);

    GpuInstanceData instance = pParams->instancesBda[cluster.instanceId];
    float3x4 localToRelative = loadLocalToRelative(instance);
    if (threadIndex < vertexCount)
    {
        float4x4 relativeToClip = float4x4(pParams->relativeToClip[0], pParams->relativeToClip[1],
                                           pParams->relativeToClip[2], pParams->relativeToClip[3]);
        float3 relativePosition = loadRelativePosition(mesh, meshlet, localToRelative, threadIndex);
        vertices[threadIndex].position = mul(relativeToClip, float4(relativePosition, 1.0f));
        vertices[threadIndex].clusterIndex = clusterIndex;
    }

    if (threadIndex < triangleCount)
    {
        uint3 triangle = loadMeshletTriangle(mesh, meshlet, threadIndex);
        if ((instance.flags & GpuInstanceFlagDoubleSided) != 0u)
        {
            // Turning back faces around keeps them without a second pipeline that does not cull.
            float3 position0 = loadRelativePosition(mesh, meshlet, localToRelative, triangle.x);
            float3 position1 = loadRelativePosition(mesh, meshlet, localToRelative, triangle.y);
            float3 position2 = loadRelativePosition(mesh, meshlet, localToRelative, triangle.z);
            triangle = isFacingAway(position0, position1, position2) ? triangle.xzy : triangle;
        }
        triangles[threadIndex] = triangle;
        primitives[threadIndex].triangleIndex = threadIndex;
    }
}

[shader("fragment")]
uint2 fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID) : SV_Target0
{
    return uint2(input.clusterIndex, triangleIndex);
}
