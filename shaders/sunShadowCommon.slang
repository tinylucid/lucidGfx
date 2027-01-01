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
