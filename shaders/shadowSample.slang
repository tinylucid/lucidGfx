#include "shaders/shadowCommon.slang"
#include "shaders/shadowFilter.slang"

static const float ShadowDepthBias = 1.5f / 65535.0f; // Rounding of 16-bit depth.

// Part of the light of a local light that arrives.
static float sampleShadow(GpuMeshPassParams *pParams, uint lightIndex, GpuLight light, ShadowReceiver receiver)
{
    float3 fromLight = receiver.position - light.positionAndRange.xyz;
    float planeDistance = -dot(receiver.normal, fromLight);
    if (planeDistance <= 0.0f)
    {
        return 0.0f;
    }

    uint face = findFace(fromLight);
    float3 position = toFaceSpace(face, fromLight);
    float3 normal = toFaceSpace(face, receiver.normal);
    float faceScale = getFaceScale(pParams);
    float faceSize = float(pParams->shadowFaceSize);
    float2 facePosition = position.xy / position.z;

    // The simplified triangles here and in the shadow map may both be off by their LOD error.
    float texelWidth = (2.0f * position.z) / (faceScale * faceSize);
    float bias = (texelWidth * GpuShadowLodErrorTexels) + (length(receiver.position) * pParams->lodErrorPerDistance) +
                 MinShadowBias;
    float biasedDistance = max(planeDistance - bias, planeDistance * 0.5f);

    // 1 / z of a plane is linear on the face.
    float nearPlaneDistance = getShadowNearPlane(light);
    float texelToFace = 2.0f / (faceSize * faceScale);
    ShadowLookup lookup;
    lookup.textureIndex = pParams->shadowTextureIndex;
    lookup.atlasSize = float2(pParams->shadowAtlasWidth, pParams->shadowAtlasHeight);
    lookup.tileOrigin = float2(getFaceOrigin(pParams, lightIndex, face));
    lookup.texel = ((facePosition * (faceScale * 0.5f)) + 0.5f) * faceSize;
    lookup.planeSlope = (-normal.xy * nearPlaneDistance * texelToFace) / biasedDistance;
    lookup.planeDepth = ((-normal.z * nearPlaneDistance) / biasedDistance) -
                        (dot(lookup.planeSlope, float2(1.0f)) * faceSize * 0.5f);
    lookup.pointDepth = nearPlaneDistance / position.z;
    lookup.depthBias = ShadowDepthBias;
    return filterShadow(lookup);
}
