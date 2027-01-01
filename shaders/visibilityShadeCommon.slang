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

static bool isInViewport(GpuMeshPassParams *pParams, uint2 pixel)
{
    return (pixel.x < pParams->viewportWidth) && (pixel.y < pParams->viewportHeight);
}

// The position is inside of the pixel, but not always at its center.
static float3 shadePosition(GpuMeshPassParams *pParams, float2 position, uint visibility)
{
    if (visibility == GpuInvalidVisibility)
    {
        return BackgroundColor;
    }

    float ambientVisibility = 1.0f;
    if (pParams->ambientOcclusionTextureIndex != GpuInvalidTexture)
    {
        Texture2D<float> occlusionTexture = ResourceDescriptorHeap[pParams->ambientOcclusionTextureIndex];
        ambientVisibility = occlusionTexture[uint2(position)];
    }
    float opacity;
    return shadeVisibility(pParams, position, visibility, ambientVisibility, opacity);
}

static void writeColor(GpuMeshPassParams *pParams, uint2 pixel, float3 color)
{
    if ((pParams->shadingMode == GpuShadingModeDepthPyramid) && (pParams->pyramidMipCount > 0u))
    {
        color = showDepthPyramid(pParams, pixel);
    }
    RWTexture2D<float4> outputTexture = ResourceDescriptorHeap[pParams->outputTextureIndex];
    outputTexture[pixel] = float4(color, 1.0f);
}
