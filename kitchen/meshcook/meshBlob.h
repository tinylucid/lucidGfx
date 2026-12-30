#pragma once

#include "meshcook/meshTypes.h"


// Builds the contents of a .meshbin file. Returns false if the mesh violates anything the runtime relies on.
bool meshBlobBuild(const MeshletMesh &mesh, std::vector<u8> *pOutBlob);
