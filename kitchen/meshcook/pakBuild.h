#pragma once

#include "meshcook/meshTypes.h"


struct PakStats
{
    u64 uniqueTriangleCount;
    u64 uniqueMeshletCount;
    u64 instancedTriangleCount;
    u64 instancedMeshletCount;
};

// Cooks every mesh of the scene and packs everything into the contents of a .pak file.
bool pakBuild(const SourceScene &scene, std::vector<u8> *pOutPak, PakStats *pOutStats);
