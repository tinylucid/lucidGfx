#include "shaders/aoCommon.slang"

// Averages the 4x4 filtered texels around each pixel. Only those on the plane of the pixel count, so that the occlusion
// does not bleed over edges.

[shader("compute")]
[numthreads(8, 8, 1)]
void upsampleMain(uint2 pixel : SV_DispatchThreadID, uniform GpuAmbientOcclusionParams *pParams)
{
    uint2 extent = uint2(pParams->viewportWidth, pParams->viewportHeight);
    if (any(pixel >= extent))
    {
        return;
    }
    Texture2D<uint> surfaceTexture = ResourceDescriptorHeap[pParams->surfaceTextureIndex];
    uint surface = surfaceTexture[pixel];
    if (surface == 0u)
    {
        return;
    }

    SurfacePlane plane = loadSurfacePlane(pParams, pixel, surface);
    Texture2D<uint> resultTexture = ResourceDescriptorHeap[pParams->resultTextureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    float2 traceExtent = float2((extent + 1u) / 2u);
    int2 firstTexel = (int2(pixel) >> 1) - 2 + int2(pixel & 1u);
    float sum = 0.0f;
    float weightSum = 0.0f;
    for (uint i = 0u; i < 4u; i++)
    {
        // Gathers 2x2 texels around a texel corner, in the order (0, 1), (1, 1), (1, 0), (0, 0).
        int2 corner = firstTexel + 1 + (int2(i & 1u, i >> 1u) * 2);
        uint4 results = resultTexture.Gather(pointSampler, float2(corner) / traceExtent);
        float4 offsetsX = float4((corner.x + int4(-1, 0, 0, -1)) * 2 - int(pixel.x));
        float4 offsetsY = float4((corner.y + int4(0, 0, -1, -1)) * 2 - int(pixel.y));
        float4 weights = getPlaneWeights(plane, unpackResultDepth(results), offsetsX, offsetsY);
        weights = select(results == 0u, float4(0.0f), weights);
        sum += dot(weights, unpackResultVisibility(results));
        weightSum += dot(weights, float4(1.0f));
    }
    RWTexture2D<float> outputImage = ResourceDescriptorHeap[pParams->outputImageIndex];
    outputImage[pixel] = (weightSum > 0.0f) ? (sum / weightSum) : 1.0f;
}
