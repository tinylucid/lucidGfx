#pragma once

#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <vector>


struct IndexedMesh
{
    std::vector<GpuVertex> vertices;
    std::vector<u32> indices;
};

// Meshes, materials, lights and their placement. An instance refers to one mesh and one material.
struct SourceScene
{
    std::vector<IndexedMesh> meshes;
    std::vector<AssetPakMaterial> materials;
    std::vector<AssetPakInstance> instances;
    std::vector<AssetPakLight> lights;
    u32 textureCount = 0u;
    bool hasCamera = false;
    f64 cameraPosition[3]{};
    f32 cameraRotation[4]{};
    bool hasSun = false;
    f32 sunDirection[3]{};
    f32 sunIlluminance[3]{};
};

// Meshlets of all LODs, ordered from the finest level to the coarsest. Each LOD group is a contiguous range.
struct MeshletMesh
{
    std::vector<GpuVertex> vertices;
    std::vector<u32> meshletVertices;
    std::vector<u32> meshletTriangles;
    std::vector<GpuMeshlet> meshlets;
    std::vector<GpuClusterLod> clusterLods;
    std::vector<GpuLodGroup> lodGroups;
    f32 boundsCenter[3];
    f32 boundsRadius;
};
