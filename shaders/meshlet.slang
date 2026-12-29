#include "shared/gpuAbi.h"

struct MeshPassRootPtr
{
    GpuMeshPassParams *address;
};

[[vk::push_constant]]
ConstantBuffer<MeshPassRootPtr> pushData;

struct VertexOutput
{
    float4 position : SV_Position;
    float3 normal : NORMAL0;
    nointerpolation uint meshletIndex : TEXCOORD0;
};

static float4 toFloat4(GpuFloat4 value)
{
    return float4(value.x, value.y, value.z, value.w);
}

static float3 meshletColor(uint meshletIndex)
{
    uint hash = meshletIndex * 2654435761u;
    hash ^= hash >> 15u;
    return float3(uint3(hash, hash >> 8u, hash >> 16u) & 0xFFu) / 255.0f;
}

// One thread per output. On an RX 9070 this is ~3% faster than 64 threads writing two triangles each.
[shader("mesh")]
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void meshMain(uint threadIndex : SV_GroupThreadID, uint3 groupId : SV_GroupID,
              OutputVertices<VertexOutput, GpuMeshletMaxVertices> vertices,
              OutputIndices<uint3, GpuMeshletMaxTriangles> triangles)
{
    GpuMeshPassParams *pParams = pushData.address;
    uint meshletIndex = groupId.x;
    GpuMeshlet meshlet = ((GpuMeshlet*)pParams->meshletsBda)[meshletIndex];
    uint vertexCount = gpuGetMeshletVertexCount(meshlet.vertexAndTriCount);
    uint triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
    SetMeshOutputCounts(vertexCount, triangleCount);

    if (threadIndex < vertexCount)
    {
        uint vertexIndex = ((uint*)pParams->meshletVerticesBda)[meshlet.vertexOffset + threadIndex];
        GpuVertex vertex = ((GpuVertex*)pParams->verticesBda)[vertexIndex];
        GpuInstanceData instance = *(GpuInstanceData*)pParams->instancesBda;
        float3x4 localToRelative = float3x4(toFloat4(instance.localToRelative[0]),
                                            toFloat4(instance.localToRelative[1]),
                                            toFloat4(instance.localToRelative[2]));
        float4x4 relativeToClip = float4x4(toFloat4(pParams->relativeToClip[0]),
                                           toFloat4(pParams->relativeToClip[1]),
                                           toFloat4(pParams->relativeToClip[2]),
                                           toFloat4(pParams->relativeToClip[3]));

        float3 localPosition = float3(vertex.positionX, vertex.positionY, vertex.positionZ);
        float3 localNormal = float3(vertex.normalX, vertex.normalY, vertex.normalZ);
        float3 relativePosition = mul(localToRelative, float4(localPosition, 1.0f));

        VertexOutput output;
        output.position = mul(relativeToClip, float4(relativePosition, 1.0f));
        output.normal = mul(localToRelative, float4(localNormal, 0.0f));
        output.meshletIndex = meshletIndex;
        vertices[threadIndex] = output;
    }

    if (threadIndex < triangleCount)
    {
        uint packedTriangle = ((uint*)pParams->meshletTrianglesBda)[meshlet.triangleOffset + threadIndex];
        triangles[threadIndex] = uint3(gpuGetMeshletTriangleIndex(packedTriangle, 0u),
                                       gpuGetMeshletTriangleIndex(packedTriangle, 1u),
                                       gpuGetMeshletTriangleIndex(packedTriangle, 2u));
    }
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    const float3 lightDirection = normalize(float3(0.4f, 0.6f, 0.7f));
    float diffuse = saturate(dot(normalize(input.normal), lightDirection));
    float3 color = lerp(float3(0.5f), meshletColor(input.meshletIndex), 0.6f);
    return float4(color * (0.08f + (0.92f * diffuse)), 1.0f);
}
