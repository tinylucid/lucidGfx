#pragma once

#include "shaders/meshCommon.slang"

// Ambient occlusion in view space, where X points right, Y up and Z at the camera. The ao*.slang files and
// ambientOcclusion.cpp are derived from CORTAO (https://github.com/theagentd/CORTAO):
//
// MIT License
//
// Copyright (c) 2026 Daniel Isheden
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
// Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
// OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

// The low bits of the linear depth make room for a coarse normal. Both parts together are 0 where there is no surface.
static const uint SurfaceNormalBits = 5u; // Per component.
static const uint SurfaceNormalMask = (1u << (SurfaceNormalBits * 2u)) - 1u;
static const float SurfaceNormalScale = float((1u << (SurfaceNormalBits - 1u)) - 1u);

// The traced texels hold the occlusion in the low bits of the depth.
static const uint TraceOcclusionMask = 0xFFu;

static const float PlaneSensitivity = 1024.0f;
static const float MinPlaneWeight = 0.0001f; // Keeps an average for pixels that have no neighbor on their plane.

static uint packSurface(float linearDepth, float3 normal)
{
    int2 encoded = int2(round(normal.xy * rsqrt((normal.z * 2.0f) + 2.0f) * SurfaceNormalScale));
    uint mask = (1u << SurfaceNormalBits) - 1u;
    uint packedNormal = (uint(encoded.x) & mask) | ((uint(encoded.y) & mask) << SurfaceNormalBits);
    return (asuint(linearDepth) & ~SurfaceNormalMask) | packedNormal;
}

static float3 unpackSurfaceNormal(uint surface)
{
    uint2 shifts = uint2(32u - SurfaceNormalBits, 32u - (SurfaceNormalBits * 2u));
    float2 encoded = float2(int2(surface << shifts) >> int(32u - SurfaceNormalBits)) / SurfaceNormalScale;
    float z = max(1.0f - dot(encoded, encoded), 0.0f);
    return float3(encoded * (2.0f * sqrt(z)), (z * 2.0f) - 1.0f);
}

// Octahedral, with 16 bits per component.
static uint packNormal(float3 normal)
{
    normal /= abs(normal.x) + abs(normal.y) + abs(normal.z);
    float2 folded = (1.0f - abs(normal.yx)) * select(normal.xy >= 0.0f, float2(1.0f), float2(-1.0f));
    int2 encoded = int2(round(((normal.z >= 0.0f) ? normal.xy : folded) * 32767.0f));
    return (uint(encoded.x) & 0xFFFFu) | (uint(encoded.y) << 16u);
}

static float3 unpackNormal(uint packed)
{
    float2 encoded = float2(int2(int(packed << 16u) >> 16, int(packed) >> 16)) / 32767.0f;
    float3 normal = float3(encoded, 1.0f - abs(encoded.x) - abs(encoded.y));
    float fold = saturate(-normal.z);
    normal.xy += select(normal.xy >= 0.0f, float2(-fold), float2(fold));
    return normalize(normal);
}

// Scaled by the linear depth, this is the position.
static float3 getViewDirection(GpuAmbientOcclusionParams *pParams, float2 texCoord)
{
    float2 position = (texCoord * 2.0f) - 1.0f;
    return float3(position.x * pParams->tanHalfFovX, -position.y * pParams->tanHalfFovY, -1.0f);
}

// The plane of a surface, to tell which of the texels around it belong to the same surface.
struct SurfacePlane
{
    float3 normal;
    float distance;
    float facing; // Of the ray through the pixel, and how it changes per pixel.
    float2 slope;
};

static SurfacePlane loadSurfacePlane(GpuAmbientOcclusionParams *pParams, uint2 pixel, uint surface)
{
    Texture2D<uint> normalTexture = ResourceDescriptorHeap[pParams->normalTextureIndex];
    float2 extent = float2(pParams->viewportWidth, pParams->viewportHeight);
    SurfacePlane plane;
    plane.normal = unpackNormal(normalTexture[pixel]);
    plane.facing = dot(plane.normal, getViewDirection(pParams, (float2(pixel) + 0.5f) / extent));
    plane.distance = plane.facing * asfloat(surface);
    plane.slope = (plane.normal.xy * float2(pParams->tanHalfFovX, -pParams->tanHalfFovY) * 2.0f) / extent;
    return plane;
}

// Results have 16 bits for the visibility, as blending in little of it per frame would get stuck with less, and 16 for
// the logarithm of the depth. They are 0 where there is no surface.
static const float MinResultLogDepth = -6.0f;
static const float ResultLogDepthScale = 65535.0f / 20.0f;

static uint packResult(float linearDepth, float visibility)
{
    uint logDepth = uint(clamp(round((log2(linearDepth) - MinResultLogDepth) * ResultLogDepthScale), 1.0f, 65535.0f));
    return (logDepth << 16u) | uint(round(saturate(visibility) * 65535.0f));
}

static float4 unpackResultDepth(uint4 results)
{
    return exp2((float4(results >> 16u) / ResultLogDepthScale) + MinResultLogDepth);
}

static float4 unpackResultVisibility(uint4 results)
{
    return float4(results & 0xFFFFu) / 65535.0f;
}

// Weights of texels at offsets in pixels. Close to 0 if they are not on the plane.
static float4 getPlaneWeights(SurfacePlane plane, float4 linearDepths, float4 offsetsX, float4 offsetsY)
{
    // A ray meets the plane at a depth of distance / facing.
    float4 facing = plane.facing + (plane.slope.x * offsetsX) + (plane.slope.y * offsetsY);
    float4 errors = abs(((linearDepths * facing) / plane.distance) - 1.0f);
    return exp2(-errors * PlaneSensitivity) + MinPlaneWeight;
}

static float4 unpackTracedVisibility(uint4 traced)
{
    return float4(traced & TraceOcclusionMask) / float(TraceOcclusionMask);
}
