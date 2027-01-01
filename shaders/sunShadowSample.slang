#include "shaders/shadowFilter.slang"
#include "shaders/sunShadowCommon.slang"

static const float SunShadowDepthBias = 0.000001f; // Rounding of 32-bit depth.

// Part of the sunlight that arrives. Everything outside of the hull is lit.
static float sampleSunShadow(GpuMeshPassParams *pParams, ShadowReceiver receiver)
{
    if (dot(receiver.normal, pParams->sunDirection.xyz) <= 0.0f)
    {
        return 0.0f;
    }

    GpuSunShadowParams *pSunShadow = pParams->sunShadowBda;
    uint faceIndex = 0u;
    float nearestExit = 3.0e38f;
    for (uint i = 0u; i < pSunShadow->faceCount; i++)
    {
        float exitDistance = dot(pSunShadow->faces[i].exitDistance, float4(receiver.position, 1.0f));
        faceIndex = (exitDistance < nearestExit) ? i : faceIndex;
        nearestExit = min(exitDistance, nearestExit);
    }

    GpuSunShadowFace face = pSunShadow->faces[faceIndex];
    float4 position = projectToSunFace(face, receiver.position);
    if ((position.w <= 0.0f) || any(abs(position.xy) > position.w))
    {
        return 1.0f;
    }

    // The simplified triangles here and in the shadow map may both be off by their LOD error.
    float bias = MinShadowBias + (2.0f * length(receiver.position) * pParams->lodErrorPerDistance);
    float4 plane = float4(receiver.normal, -dot(receiver.normal, receiver.position) - bias);
    float4 facePlane = float4(dot(face.planeToClip[0], plane), dot(face.planeToClip[1], plane),
                              dot(face.planeToClip[2], plane), dot(face.planeToClip[3], plane));
    float3 planeDepth = -facePlane.xyw / facePlane.z; // Slopes and depth in the middle of the tile.

    ShadowLookup lookup;
    lookup.textureIndex = pSunShadow->textureIndex;
    lookup.atlasSize = float2(pSunShadow->atlasSize);
    lookup.tileOrigin = face.tile.xy;
    lookup.texel = (((position.xy / position.w) * 0.5f) + 0.5f) * face.tile.zw;
    lookup.planeSlope = (planeDepth.xy * 2.0f) / face.tile.zw;
    lookup.planeDepth = planeDepth.z - planeDepth.x - planeDepth.y;
    lookup.pointDepth = position.z / position.w;
    lookup.depthBias = SunShadowDepthBias;
    return filterShadow(lookup);
}
