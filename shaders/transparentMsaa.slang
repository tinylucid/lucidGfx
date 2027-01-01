#include "shaders/surface.slang"

// Like transparent.slang, for a depth with several samples. The color has only one, so this tests the depth itself, and
// counts as much of the pixel as is in front. The edges of the transparent surfaces themselves stay jagged.

struct VertexOutput
{
    float4 position : SV_Position;
    nointerpolation uint clusterIndex : TEXCOORD0;
};

static float getVisiblePart(GpuMeshPassParams *pParams, float4 position)
{
    Texture2DMS<float> depthTexture = ResourceDescriptorHeap[pParams->depthTextureIndex];
    float2 depthGradient = float2(ddx(position.z), ddy(position.z));
    uint visibleCount = 0u;
    for (uint i = 0u; i < pParams->sampleCount; i++)
    {
        float depth = position.z + dot(depthGradient, getSamplePosition(pParams->sampleCount, i));
        visibleCount += (depth > depthTexture.Load(int2(position.xy), int(i))) ? 1u : 0u;
    }
    return float(visibleCount) / float(pParams->sampleCount);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID, uniform GpuMeshPassParams *pParams)
    : SV_Target0
{
    float visiblePart = getVisiblePart(pParams, input.position);
    if ((pParams->shadingMode == GpuShadingModeDepthPyramid) || (visiblePart == 0.0f))
    {
        discard;
    }

    float opacity;
    float3 color = shadeVisibility(pParams, input.position.xy, gpuPackVisibility(input.clusterIndex, triangleIndex),
                                   1.0f, opacity);
    return float4(color, opacity * visiblePart);
}
