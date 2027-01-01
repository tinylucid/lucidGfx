#include "shaders/sunShadowDrawCommon.slang"

struct VertexOutput
{
    float4 position : SV_Position;
    float clipDistances[4] : SV_ClipDistance;
};

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void meshMain(uint threadIndex : SV_GroupThreadID, uint3 groupId : SV_GroupID,
              OutputVertices<VertexOutput, GpuMeshletMaxVertices> vertices,
              OutputIndices<uint3, GpuMeshletMaxTriangles> triangles,
              uniform GpuSunShadowDrawParams *pDraw)
{
    SunShadowGeometry geometry;
    if (!loadSunShadowGeometry(pDraw, groupId.xy, geometry))
    {
        SetMeshOutputCounts(0u, 0u);
        return;
    }

    SetMeshOutputCounts(geometry.vertexCount, geometry.triangleCount);
    if (threadIndex < geometry.vertexCount)
    {
        GpuVertex vertex = loadMeshletVertex(geometry.mesh, geometry.meshlet, threadIndex);
        float clipDistances[4];
        vertices[threadIndex].position = projectToSunAtlas(geometry, vertex, clipDistances);
        vertices[threadIndex].clipDistances = clipDistances;
    }
    if (threadIndex < geometry.triangleCount)
    {
        triangles[threadIndex] = loadMeshletTriangle(geometry.mesh, geometry.meshlet, threadIndex);
    }
}
