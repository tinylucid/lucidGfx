#include "shaders/surface.slang"

static const float3 BackgroundColor = float3(0.06f, 0.08f, 0.12f);

// Bright is near. Logarithmic, as reverse-Z depth is inversely proportional to the distance.
static float3 showDepthPyramid(GpuMeshPassParams *pParams, uint2 pixel)
{
    Texture2D<float> pyramid = ResourceDescriptorHeap[pParams->pyramidTextureIndex];
    uint mip = min(pParams->debugPyramidMip, pParams->pyramidMipCount - 1u);
    float depth = pyramid.Load(int3(pixel >> (mip + GpuPyramidFirstShift), mip));
    return (depth > 0.0f) ? float3(saturate(1.0f + (log2(depth) / 16.0f))) : float3(0.0f);
}

[shader("compute")]
[numthreads(GpuShadeTileSize, GpuShadeTileSize, 1)]
void shadeMain(uint2 pixel : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    if ((pixel.x >= pParams->viewportWidth) || (pixel.y >= pParams->viewportHeight))
    {
        return;
    }

    Texture2D<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    RWTexture2D<float4> outputTexture = ResourceDescriptorHeap[pParams->outputTextureIndex];
    uint visibility = visibilityTexture[pixel];
    float opacity = 1.0f;
    float3 color = BackgroundColor;
    if (visibility != GpuInvalidVisibility)
    {
        float ambientVisibility = 1.0f;
        if (pParams->ambientOcclusionTextureIndex != GpuInvalidTexture)
        {
            Texture2D<float> occlusionTexture = ResourceDescriptorHeap[pParams->ambientOcclusionTextureIndex];
            ambientVisibility = occlusionTexture[pixel];
        }
        color = shadeVisibility(pParams, float2(pixel) + 0.5f, visibility, ambientVisibility, opacity);
    }
    if ((pParams->shadingMode == GpuShadingModeDepthPyramid) && (pParams->pyramidMipCount > 0u))
    {
        color = showDepthPyramid(pParams, pixel);
    }
    outputTexture[pixel] = float4(color, 1.0f);
}
