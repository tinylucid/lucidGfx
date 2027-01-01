#include "shaders/lightCommon.slang"

// Finds the lights that reach each cluster. The depth buffer is not needed, so the result also holds for transparent
// surfaces.

struct ViewBox
{
    float3 minCorner;
    float3 maxCorner;
};

// View space position at depth 1 that is seen at a pixel corner.
static float2 getViewSlope(GpuMeshPassParams *pParams, uint2 pixelCorner)
{
    float2 ndc = ((float2(pixelCorner) * 2.0f) / float2(pParams->viewportWidth, pParams->viewportHeight)) - 1.0f;
    return ndc / float2(pParams->currentView.right.w, pParams->currentView.down.w);
}

static float getSliceStart(GpuMeshPassParams *pParams, uint slice)
{
    return (slice > 0u) ? exp2((float(slice) - pParams->lightSliceBias) / pParams->lightSliceScale) : 0.0f;
}

static ViewBox getClusterBounds(GpuMeshPassParams *pParams, uint3 cell)
{
    float2 minSlope = getViewSlope(pParams, cell.xy * GpuLightTileSize);
    float2 maxSlope = getViewSlope(pParams, (cell.xy + 1u) * GpuLightTileSize);
    float nearDepth = getSliceStart(pParams, cell.z);
    float farDepth = getSliceStart(pParams, cell.z + 1u);

    ViewBox bounds;
    bounds.minCorner = float3(min(minSlope * nearDepth, minSlope * farDepth), nearDepth);
    bounds.maxCorner = float3(max(maxSlope * nearDepth, maxSlope * farDepth), farDepth);
    return bounds;
}

static bool isLightInBounds(GpuMeshPassParams *pParams, GpuLight light, ViewBox bounds)
{
    float3 position = light.positionAndRange.xyz;
    float3 center = float3(dot(position, pParams->currentView.right.xyz), dot(position, pParams->currentView.down.xyz),
                           getViewDepth(pParams, position));
    float3 offset = center - clamp(center, bounds.minCorner, bounds.maxCorner);
    return dot(offset, offset) < (light.positionAndRange.w * light.positionAndRange.w);
}

[shader("compute")]
[numthreads(GpuLightCullGroupSize, 1, 1)]
void lightCullMain(uint clusterIndex : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    uint3 gridSize = getLightGridSize(pParams);
    if (clusterIndex >= (gridSize.x * gridSize.y * gridSize.z))
    {
        return;
    }

    uint row = clusterIndex / gridSize.x;
    ViewBox bounds = getClusterBounds(pParams, uint3(clusterIndex % gridSize.x, row % gridSize.y, row / gridSize.y));
    uint wordCount = getLightMaskWordCount(pParams);
    for (uint word = 0u; word < wordCount; word++)
    {
        uint firstLight = word * 32u;
        uint lightCount = min(pParams->lightCount - firstLight, 32u);
        uint mask = 0u;
        for (uint i = 0u; i < lightCount; i++)
        {
            mask |= isLightInBounds(pParams, pParams->lightsBda[firstLight + i], bounds) ? (1u << i) : 0u;
        }
        pParams->lightMasksBda[(clusterIndex * wordCount) + word] = mask;
    }
}
