#include "shaders/aoCommon.slang"

// Averages the 4x4 traced texels around each pixel, which have one of each rotation. Only those on the plane of the
// pixel count, so that the occlusion does not bleed over edges.

static const float PlaneSensitivity = 256.0f;
static const float MinWeight = 0.0001f; // Keeps an average for pixels that have no neighbor on their plane.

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

    // The ray of a pixel meets the plane at a depth of planeDistance / dot(normal, direction).
    Texture2D<uint> normalTexture = ResourceDescriptorHeap[pParams->normalTextureIndex];
    float3 normal = unpackNormal(normalTexture[pixel]);
    float3 direction = getViewDirection(pParams, (float2(pixel) + 0.5f) / float2(extent));
    float planeDistance = dot(normal, direction) * asfloat(surface);
    float2 slope = (normal.xy * float2(pParams->tanHalfFovX, -pParams->tanHalfFovY) * 2.0f) / float2(extent);

    Texture2D<uint> traceTexture = ResourceDescriptorHeap[pParams->traceTextureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    float2 traceExtent = float2((extent + 1u) / 2u);
    int2 firstTexel = (int2(pixel) >> 1) - 2 + int2(pixel & 1u);
    float sum = 0.0f;
    float weightSum = 0.0f;
    for (uint i = 0u; i < 4u; i++)
    {
        // Gathers 2x2 texels around a texel corner, in the order (0, 1), (1, 1), (1, 0), (0, 0).
        int2 corner = firstTexel + 1 + (int2(i & 1u, i >> 1u) * 2);
        uint4 traced = traceTexture.Gather(pointSampler, float2(corner) / traceExtent);
        float4 offsetsX = float4((corner.x + int4(-1, 0, 0, -1)) * 2 - int(pixel.x));
        float4 offsetsY = float4((corner.y + int4(0, 0, -1, -1)) * 2 - int(pixel.y));
        float4 facing = dot(normal, direction) + (slope.x * offsetsX) + (slope.y * offsetsY);
        float4 errors = abs(((asfloat(traced & ~TraceOcclusionMask) * facing) / planeDistance) - 1.0f);
        float4 weights = select(traced == 0u, float4(0.0f), exp2(-errors * PlaneSensitivity) + MinWeight);
        sum += dot(weights, float4(traced & TraceOcclusionMask) / float(TraceOcclusionMask));
        weightSum += dot(weights, float4(1.0f));
    }
    RWTexture2D<float> outputImage = ResourceDescriptorHeap[pParams->outputImageIndex];
    outputImage[pixel] = (weightSum > 0.0f) ? (sum / weightSum) : 1.0f;
}
