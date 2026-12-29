#pragma once

#include "meshcook/meshTypes.h"


// The mesh must contain at least one triangle.
void meshletBuild(const IndexedMesh &mesh, MeshletMesh *pOutMesh);
