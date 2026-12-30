#pragma once

#include "meshcook/meshTypes.h"


// Builds the meshlets of every LOD and the DAG that connects them. The mesh must contain at least one triangle.
void meshletBuild(const IndexedMesh &mesh, MeshletMesh *pOutMesh);
