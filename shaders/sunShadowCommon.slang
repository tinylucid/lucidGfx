#pragma once

#include "shaders/meshCommon.slang"

// The sun shadow map. Every ray of sunlight that crosses the view leaves the hull around it through exactly one plane,
// where its texel is.

static float4 projectToSunFace(GpuSunShadowFace face, float3 relativePosition)
{
    float4 position = float4(relativePosition, 1.0f);
    return float4(dot(face.relativeToClip[0], position), dot(face.relativeToClip[1], position),
                  dot(face.relativeToClip[2], position), dot(face.relativeToClip[3], position));
}

// Dot product with (x, y, 0, 1) in normalized device coordinates is 1 / w, which does not change along the sunlight.
static float4 getSunInverseW(GpuSunShadowFace face)
{
    return float4(face.planeToClip[0].w, face.planeToClip[1].w, face.planeToClip[2].w, face.planeToClip[3].w);
}
