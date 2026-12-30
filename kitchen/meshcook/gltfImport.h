#pragma once

#include "meshcook/meshTypes.h"


// Reads the default scene of a .gltf or .glb file. Every primitive becomes a mesh, and every node that uses it an
// instance. Instances have uniform scale only: stretching and mirroring are baked into copies of the mesh. Rejects
// transforms with shear.
bool gltfImport(const char *pPath, SourceScene *pOutScene);
