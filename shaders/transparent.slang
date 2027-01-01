#include "shaders/surface.slang"

// Blends glass and decals over the shaded image. Uses the mesh shader of visibility.slang.

struct VertexOutput
{
    float4 position : SV_Position;
    nointerpolation uint clusterIndex : TEXCOORD0;
};

[shader("fragment")]
float4 fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID, uniform GpuMeshPassParams *pParams)
    : SV_Target0
{
    if (pParams->shadingMode == GpuShadingModeDepthPyramid)
    {
        discard;
    }

    float opacity;
    float3 color = shadeVisibility(pParams, input.position.xy, gpuPackVisibility(input.clusterIndex, triangleIndex),
                                   1.0f, opacity);
    return float4(color, opacity);
}
