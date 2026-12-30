#include "shaders/meshCommon.slang"

struct MeshPassRootPtr
{
    GpuMeshPassParams *address;
};

[[vk::push_constant]]
ConstantBuffer<MeshPassRootPtr> pushData;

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

// One thread per output. On an RX 9070 this is ~3% faster than 64 threads writing two triangles each.
[shader("mesh")]
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void meshMain(uint threadIndex : SV_GroupThreadID, uint3 groupId : SV_GroupID,
              OutputVertices<VertexOutput, GpuMeshletMaxVertices> vertices,
              OutputPrimitives<PrimitiveOutput, GpuMeshletMaxTriangles> primitives,
              OutputIndices<uint3, GpuMeshletMaxTriangles> triangles)
{
    GpuMeshPassParams *pParams = pushData.address;
    GpuClusterDrawArgs *pDrawArgs = (GpuClusterDrawArgs*)pParams->drawArgsBda;

    // The last grid row is usually only partly filled.
    uint phaseIndex = (groupId.y * GpuClusterGridWidth) + groupId.x;
    if (phaseIndex >= pDrawArgs->clusterCount)
    {
        SetMeshOutputCounts(0u, 0u);
        return;
    }

    uint clusterIndex = pDrawArgs->firstCluster + phaseIndex;
    GpuVisibleCluster cluster = ((GpuVisibleCluster*)pParams->visibleClustersBda)[clusterIndex];
    GpuMeshData mesh = *(GpuMeshData*)cluster.groupBda;
    GpuMeshlet meshlet = ((GpuMeshlet*)mesh.meshletsBda)[cluster.localClusterIndex];
    uint vertexCount = gpuGetMeshletVertexCount(meshlet.vertexAndTriCount);
    uint triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
    SetMeshOutputCounts(vertexCount, triangleCount);

    if (threadIndex < vertexCount)
    {
        float4x4 relativeToClip = float4x4(toFloat4(pParams->relativeToClip[0]),
                                           toFloat4(pParams->relativeToClip[1]),
                                           toFloat4(pParams->relativeToClip[2]),
                                           toFloat4(pParams->relativeToClip[3]));
        float3x4 localToRelative = loadLocalToRelative(loadInstance(pParams, cluster.instanceId));
        GpuVertex vertex = loadMeshletVertex(mesh, meshlet, threadIndex);
        float3 localPosition = float3(vertex.positionX, vertex.positionY, vertex.positionZ);
        float3 relativePosition = mul(localToRelative, float4(localPosition, 1.0f));
        vertices[threadIndex].position = mul(relativeToClip, float4(relativePosition, 1.0f));
        vertices[threadIndex].clusterIndex = clusterIndex;
    }

    if (threadIndex < triangleCount)
    {
        triangles[threadIndex] = loadMeshletTriangle(mesh, meshlet, threadIndex);
        primitives[threadIndex].triangleIndex = threadIndex;
    }
}

[shader("fragment")]
uint2 fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID) : SV_Target0
{
    return uint2(input.clusterIndex, triangleIndex);
}
