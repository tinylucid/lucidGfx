#include "shaders/sunShadowDrawCommon.slang"

// Like sunShadowDepth.slang, but discards texels by the alpha of the material.

struct VertexOutput
{
    float4 position : SV_Position;
    float clipDistances[4] : SV_ClipDistance;
    float2 texCoord : TEXCOORD0;
    nointerpolation uint materialId : TEXCOORD1;
};

struct FragmentInput
{
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
    nointerpolation uint materialId : TEXCOORD1;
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
        vertices[threadIndex].texCoord = float2(vertex.texCoordU, vertex.texCoordV);
        vertices[threadIndex].materialId = geometry.materialId;
    }
    if (threadIndex < geometry.triangleCount)
    {
        triangles[threadIndex] = loadMeshletTriangle(geometry.mesh, geometry.meshlet, threadIndex);
    }
}

[shader("fragment")]
void fragmentMain(FragmentInput input, uniform GpuSunShadowDrawParams *pDraw)
{
    GpuMaterial material = pDraw->sunShadowBda->meshPassBda->materialsBda[input.materialId];
    Texture2D<float4> diffuseTexture = ResourceDescriptorHeap[NonUniformResourceIndex(material.diffuseTextureIndex)];
    SamplerState materialSampler = SamplerDescriptorHeap[GpuSamplerMaterial];
    float alpha = diffuseTexture.Sample(materialSampler, input.texCoord).a * material.diffuseAndAlpha.w;
    if (alpha < material.alphaCutoff)
    {
        discard;
    }
}
