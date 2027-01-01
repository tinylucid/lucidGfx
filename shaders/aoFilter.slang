#include "shaders/aoCommon.slang"

// Averages every 4th traced texel of 16x16 around each one, still at half the resolution. All of them have the same
// place in their 4x4 cell, so aoUpsample.slang completes the average of all 256. Comparing normals, too, keeps details
// such as the panels of a door, which are almost on one plane.

static const float NormalSensitivity = 16.0f;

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
        Texture2D<uint> traceTexture = ResourceDescriptorHeap[pParams->traceTextureIndex];
        SurfacePlane plane = loadSurfacePlane(pParams, pixel, surface);
        float sum = 0.0f;
        float weightSum = 0.0f;
        for (int y = -6; y <= 6; y += 4)
        {
            // Loads outside of the texture return 0, which has no weight.
            int2 first = int2(texel) + int2(-6, y);
            uint4 traced = uint4(traceTexture.Load(int3(first, 0)), traceTexture.Load(int3(first + int2(4, 0), 0)),
                                 traceTexture.Load(int3(first + int2(8, 0), 0)),
                                 traceTexture.Load(int3(first + int2(12, 0), 0)));
            float4 weights = getPlaneWeights(plane, traced, float4(-12.0f, -4.0f, 4.0f, 12.0f), float4(float(y * 2)));
            for (int i = 0; i < 4; i++)
            {
                int2 neighbor = (first + int2(i * 4, 0)) * 2;
                float3 normal = unpackSurfaceNormal(surfaceTexture.Load(int3(neighbor, 0)));
                weights[i] *= pow(saturate(dot(normal, plane.normal)), NormalSensitivity);
            }
            sum += dot(weights, unpackTracedVisibility(traced));
            weightSum += dot(weights, float4(1.0f));
        }
        float visibility = (weightSum > 0.0f) ? (sum / weightSum) : 1.0f;
        result = (surface & ~TraceOcclusionMask) | uint(round(visibility * float(TraceOcclusionMask)));
    }
    RWTexture2D<uint> filterImage = ResourceDescriptorHeap[pParams->filterImageIndex];
    filterImage[texel] = result;
}
