#pragma once

#include "shaders/meshCommon.slang"

// Shadow maps of local lights. In the space of a cube face, z is the distance along the axis of the face, and x and y
// are the other two axes. Depth is reversed, as on screen: 1 at the near plane and 0 at infinity.

// Turns a vector from the light into the space of a face.
static float3 toFaceSpace(uint face, float3 vector)
{
    uint axis = face >> 1u;
    float3 result = (axis == 0u) ? vector.yzx : ((axis == 1u) ? vector.zxy : vector);
    result.z = ((face & 1u) != 0u) ? -result.z : result.z;
    return result;
}

static uint findFace(float3 vector)
{
    float3 size = abs(vector);
    uint axis = ((size.x >= size.y) && (size.x >= size.z)) ? 0u : ((size.y >= size.z) ? 1u : 2u);
    return (axis * 2u) + ((vector[axis] < 0.0f) ? 1u : 0u);
}

// Shrinks the face, whose x / z and y / z are within -1 to 1, to leave room for the border.
static float getFaceScale(GpuMeshPassParams *pParams)
{
    return 1.0f - (float(2u * GpuShadowBorderTexels) / float(pParams->shadowFaceSize));
}

static float getShadowNearPlane(GpuMeshPassParams *pParams, GpuLight light)
{
    return light.positionAndRange.w * pParams->shadowNearPlaneShare;
}

static uint2 getFaceOrigin(GpuMeshPassParams *pParams, uint lightIndex, uint face)
{
    uint facesPerRow = pParams->shadowAtlasWidth / pParams->shadowFaceSize;
    uint index = (lightIndex * GpuShadowFaceCount) + face;
    return uint2(index % facesPerRow, index / facesPerRow) * pParams->shadowFaceSize;
}
