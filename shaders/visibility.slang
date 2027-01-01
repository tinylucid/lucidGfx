#include "shaders/visibilityCommon.slang"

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
              OutputIndices<uint3, GpuMeshletMaxTriangles> triangles,
              uniform GpuMeshPassParams *pParams)
{
    ClusterGeometry geometry;
    if (!loadClusterGeometry(pParams, groupId.xy, geometry))
    {
        SetMeshOutputCounts(0u, 0u);
        return;
    }

    SetMeshOutputCounts(geometry.vertexCount, geometry.triangleCount);
    if (threadIndex < geometry.vertexCount)
    {
        vertices[threadIndex].position = projectPosition(pParams, loadRelativePosition(geometry, threadIndex));
        vertices[threadIndex].clusterIndex = geometry.clusterIndex;
    }
    if (threadIndex < geometry.triangleCount)
    {
        triangles[threadIndex] = loadFrontFacingTriangle(geometry, threadIndex);
        primitives[threadIndex].triangleIndex = threadIndex;
    }
}

[shader("fragment")]
uint fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID) : SV_Target0
{
    return gpuPackVisibility(input.clusterIndex, triangleIndex);
}
