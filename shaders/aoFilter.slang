#include "shaders/aoCommon.slang"

// Averages every 4th traced texel of 16x16 around each one, still at half the resolution. All of them have the same
// place in their 4x4 cell, so aoUpsample.slang completes the average of all 256. Comparing normals, too, keeps details
// such as the panels of a door, which are almost on one plane.
//
// What noise is left would seem to boil while the camera moves, so the result also blends into the one of the last
// frame. Nothing but the occlusion has such a history.

static const float NormalSensitivity = 16.0f;

static float filterTraced(GpuAmbientOcclusionParams *pParams, uint2 texel, SurfacePlane plane)
{
    Texture2D<uint> surfaceTexture = ResourceDescriptorHeap[pParams->surfaceTextureIndex];
    Texture2D<uint> traceTexture = ResourceDescriptorHeap[pParams->traceTextureIndex];
    float sum = 0.0f;
    float weightSum = 0.0f;
    for (int y = -6; y <= 6; y += 4)
    {
        // Loads outside of the texture return 0, which has no weight.
        int2 first = int2(texel) + int2(-6, y);
        uint4 traced = uint4(traceTexture.Load(int3(first, 0)), traceTexture.Load(int3(first + int2(4, 0), 0)),
                             traceTexture.Load(int3(first + int2(8, 0), 0)),
                             traceTexture.Load(int3(first + int2(12, 0), 0)));
        float4 weights = getPlaneWeights(plane, asfloat(traced & ~TraceOcclusionMask),
                                         float4(-12.0f, -4.0f, 4.0f, 12.0f), float4(float(y * 2)));
        weights = select(traced == 0u, float4(0.0f), weights);
        for (int i = 0; i < 4; i++)
        {
            int2 neighbor = (first + int2(i * 4, 0)) * 2;
            float3 normal = unpackSurfaceNormal(surfaceTexture.Load(int3(neighbor, 0)));
            weights[i] *= pow(saturate(dot(normal, plane.normal)), NormalSensitivity);
        }
        sum += dot(weights, unpackTracedVisibility(traced));
        weightSum += dot(weights, float4(1.0f));
    }
    return (weightSum > 0.0f) ? (sum / weightSum) : 1.0f;
}

// Finds the surface in the last frame, and blends with what has been known about it.
static float blendHistory(GpuAmbientOcclusionParams *pParams, uint2 pixel, SurfacePlane plane, float linearDepth,
                          float visibility)
{
    float2 extent = float2(pParams->viewportWidth, pParams->viewportHeight);
    float3 viewPosition = getViewDirection(pParams, (float2(pixel) + 0.5f) / extent) * linearDepth;
    float4 position = float4((pParams->viewRight.xyz * viewPosition.x) + (pParams->viewUp.xyz * viewPosition.y) +
                             (pParams->viewBackward.xyz * viewPosition.z), 1.0f);
    float previousDepth = dot(pParams->previousClip[2], position);
    if ((pParams->historyWeight <= 0.0f) || (previousDepth <= 0.0f))
    {
        return visibility;
    }
    float2 clip = float2(dot(pParams->previousClip[0], position), dot(pParams->previousClip[1], position));
    float2 previousPixel = (((clip / previousDepth) * 0.5f) + 0.5f) * extent;

    // Each texel stands for the upper left one of 2x2 pixels.
    float2 previousTexel = (previousPixel - 0.5f) * 0.5f;
    int2 corner = int2(floor(previousTexel));
    float2 fraction = previousTexel - float2(corner);
    Texture2D<uint> historyTexture = ResourceDescriptorHeap[pParams->historyTextureIndex];
    uint4 history = uint4(historyTexture.Load(int3(corner, 0)), historyTexture.Load(int3(corner + int2(1, 0), 0)),
                          historyTexture.Load(int3(corner + int2(0, 1), 0)),
                          historyTexture.Load(int3(corner + int2(1, 1), 0)));
    float4 weights = float4(1.0f - fraction.x, fraction.x, 1.0f - fraction.x, fraction.x) *
                     float4(1.0f - fraction.y, 1.0f - fraction.y, fraction.y, fraction.y);

    // Another surface was in front if the depth does not match. Steep ones differ more between texels.
    float tolerance = 0.01f + ((4.0f * (abs(plane.slope.x) + abs(plane.slope.y))) / abs(plane.facing));
    float4 errors = abs((unpackResultDepth(history) / previousDepth) - 1.0f);
    weights = select((history == 0u) || (errors > tolerance), float4(0.0f), weights);
    float weightSum = dot(weights, float4(1.0f));
    if (weightSum < 0.1f)
    {
        return visibility;
    }
    float historyVisibility = dot(weights, unpackResultVisibility(history)) / weightSum;
    return lerp(visibility, historyVisibility, pParams->historyWeight);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void filterMain(uint2 texel : SV_DispatchThreadID, uniform GpuAmbientOcclusionParams *pParams)
{
    uint2 pixel = texel * 2u;
    if (any(pixel >= uint2(pParams->viewportWidth, pParams->viewportHeight)))
    {
        return;
    }

    Texture2D<uint> surfaceTexture = ResourceDescriptorHeap[pParams->surfaceTextureIndex];
    uint surface = surfaceTexture[pixel];
    uint result = 0u;
    if (surface != 0u)
    {
        float linearDepth = asfloat(surface);
        SurfacePlane plane = loadSurfacePlane(pParams, pixel, surface);
        float visibility = filterTraced(pParams, texel, plane);
        result = packResult(linearDepth, blendHistory(pParams, pixel, plane, linearDepth, visibility));
    }
    RWTexture2D<uint> resultImage = ResourceDescriptorHeap[pParams->resultImageIndex];
    resultImage[texel] = result;
}
