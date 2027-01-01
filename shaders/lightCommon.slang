#include "shaders/meshCommon.slang"

// The grid of light clusters. View space has x to the right, y down and z forward.

static uint3 getLightGridSize(GpuMeshPassParams *pParams)
{
    uint2 viewport = uint2(pParams->viewportWidth, pParams->viewportHeight);
    return uint3((viewport + (GpuLightTileSize - 1u)) / GpuLightTileSize, GpuLightSliceCount);
}

static uint getLightMaskWordCount(GpuMeshPassParams *pParams)
{
    return (pParams->lightCount + 31u) / 32u;
}

static float getViewDepth(GpuMeshPassParams *pParams, float3 relativePosition)
{
    return dot(relativePosition, pParams->currentView.forward.xyz);
}

// Of the cluster that contains a point on the surface behind the pixel. Points past the last slice belong to it, too.
static uint getLightClusterIndex(GpuMeshPassParams *pParams, uint2 pixel, float viewDepth)
{
    uint3 gridSize = getLightGridSize(pParams);
    float slice = (log2(max(viewDepth, pParams->nearPlaneDistance)) * pParams->lightSliceScale) +
                  pParams->lightSliceBias;
    uint3 cell = uint3(pixel / GpuLightTileSize, uint(clamp(slice, 0.0f, float(GpuLightSliceCount - 1u))));
    return (((cell.z * gridSize.y) + cell.y) * gridSize.x) + cell.x;
}
