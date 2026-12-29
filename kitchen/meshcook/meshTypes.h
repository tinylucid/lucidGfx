#pragma once

#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <vector>


struct IndexedMesh
{
    std::vector<GpuVertex> vertices;
    std::vector<u32> indices;
};

struct MeshletMesh
{
    std::vector<GpuVertex> vertices;
    std::vector<u32> meshletVertices;
    std::vector<u32> meshletTriangles;
    std::vector<GpuMeshlet> meshlets;
    f32 boundsCenter[3];
    f32 boundsRadius;
};
