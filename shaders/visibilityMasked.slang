#include "shaders/visibilityCommon.slang"

// Like visibility.slang, but discards pixels by the alpha of the material. Kept apart, as discarding slows down depth
// testing.

struct VertexOutput
{
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
    nointerpolation uint clusterIndex : TEXCOORD1;
};

struct PrimitiveOutput
{
    uint triangleIndex : SV_PrimitiveID;
};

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
        GpuVertex vertex = loadMeshletVertex(geometry.mesh, geometry.meshlet, threadIndex);
        vertices[threadIndex].position = projectPosition(pParams, loadRelativePosition(geometry, threadIndex));
        vertices[threadIndex].texCoord = float2(vertex.texCoordU, vertex.texCoordV);
        vertices[threadIndex].clusterIndex = geometry.clusterIndex;
    }
    if (threadIndex < geometry.triangleCount)
    {
        triangles[threadIndex] = loadFrontFacingTriangle(geometry, threadIndex);
        primitives[threadIndex].triangleIndex = threadIndex;
    }
}

[shader("fragment")]
uint fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID, uniform GpuMeshPassParams *pParams)
    : SV_Target0
{
    GpuMaterial material = pParams->materialsBda[pParams->visibleClustersBda[input.clusterIndex].materialId];
    Texture2D<float4> diffuseTexture = ResourceDescriptorHeap[NonUniformResourceIndex(material.diffuseTextureIndex)];
    SamplerState materialSampler = SamplerDescriptorHeap[GpuSamplerMaterial];
    float alpha = diffuseTexture.Sample(materialSampler, input.texCoord).a * material.diffuseAndAlpha.w;
    if (alpha < material.alphaCutoff)
    {
        discard;
    }
    return gpuPackVisibility(input.clusterIndex, triangleIndex);
}
