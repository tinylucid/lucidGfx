#pragma once

#include "shared/gpuAbi.h"

static float3x4 loadLocalToRelative(GpuInstanceData instance)
{
    return float3x4(instance.localToRelative[0], instance.localToRelative[1], instance.localToRelative[2]);
}

static GpuVertex loadMeshletVertex(GpuMeshData mesh, GpuMeshlet meshlet, uint localIndex)
{
    return mesh.verticesBda[mesh.meshletVerticesBda[meshlet.vertexOffset + localIndex]];
}

static uint3 loadMeshletTriangle(GpuMeshData mesh, GpuMeshlet meshlet, uint triangleIndex)
{
    uint packedTriangle = mesh.meshletTrianglesBda[meshlet.triangleOffset + triangleIndex];
    return uint3(gpuGetMeshletTriangleIndex(packedTriangle, 0u),
                 gpuGetMeshletTriangleIndex(packedTriangle, 1u),
                 gpuGetMeshletTriangleIndex(packedTriangle, 2u));
}
