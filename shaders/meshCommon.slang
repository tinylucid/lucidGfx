#include "shared/gpuAbi.h"

static float4 toFloat4(GpuFloat4 value)
{
    return float4(value.x, value.y, value.z, value.w);
}

static float3x4 loadLocalToRelative(GpuInstanceData instance)
{
    return float3x4(toFloat4(instance.localToRelative[0]),
                    toFloat4(instance.localToRelative[1]),
                    toFloat4(instance.localToRelative[2]));
}

static GpuInstanceData loadInstance(GpuMeshPassParams *pParams, uint instanceIndex)
{
    return ((GpuInstanceData*)pParams->instancesBda)[instanceIndex];
}

static GpuVertex loadMeshletVertex(GpuMeshData mesh, GpuMeshlet meshlet, uint localIndex)
{
    uint vertexIndex = ((uint*)mesh.meshletVerticesBda)[meshlet.vertexOffset + localIndex];
    return ((GpuVertex*)mesh.verticesBda)[vertexIndex];
}

static uint3 loadMeshletTriangle(GpuMeshData mesh, GpuMeshlet meshlet, uint triangleIndex)
{
    uint packedTriangle = ((uint*)mesh.meshletTrianglesBda)[meshlet.triangleOffset + triangleIndex];
    return uint3(gpuGetMeshletTriangleIndex(packedTriangle, 0u),
                 gpuGetMeshletTriangleIndex(packedTriangle, 1u),
                 gpuGetMeshletTriangleIndex(packedTriangle, 2u));
}
