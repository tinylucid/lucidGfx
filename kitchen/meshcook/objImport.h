#pragma once

#include "meshcook/meshTypes.h"


// Triangulates and welds an .obj file. Vertices without a usable normal get a smooth, area-weighted one.
bool objImport(const char *pPath, IndexedMesh *pOutMesh);
