#include "shaders/shadowCommon.slang"
#include "shaders/shadowFilter.slang"

static const float ShadowDepthBias = 1.5f / 65535.0f; // Rounding of 16-bit depth.

// Texel of a face that a vector from the light points at, relative to the first one of the face.
static float2 getShadowTexel(GpuMeshPassParams *pParams, uint face, float3 fromLight)
{
    float3 position = toFaceSpace(face, fromLight);
    return (((position.xy / position.z) * (getFaceScale(pParams) * 0.5f)) + 0.5f) * float(pParams->shadowFaceSize);
}

static bool isInLightRange(GpuLight light, float3 position)
{
    return length(position - light.positionAndRange.xyz) < light.positionAndRange.w;
}

// The receiver must be in the range of the light, which shading knows already.
static ShadowQuery queryLocalShadow(GpuMeshPassParams *pParams, uint lightIndex, GpuLight light,
                                    ShadowReceiver receiver)
{
    ShadowQuery query = {};
    float3 fromLight = receiver.position - light.positionAndRange.xyz;
    float planeDistance = -dot(receiver.normal, fromLight);
    if (planeDistance <= 0.0f)
    {
        query.state = GpuShadowStateFacesAway;
        return query;
    }
    if ((pParams->flags & GpuMeshPassFlagShadows) == 0u)
    {
        query.state = GpuShadowStateNoMap;
        return query;
    }

    uint face = findFace(fromLight);
    float3 position = toFaceSpace(face, fromLight);
    float3 normal = toFaceSpace(face, receiver.normal);
    float faceScale = getFaceScale(pParams);
    float faceSize = float(pParams->shadowFaceSize);

    // The simplified triangles here and in the shadow map may both be off by their LOD error.
    float texelWidth = (2.0f * position.z) / (faceScale * faceSize);
    float bias = (texelWidth * pParams->shadowLodErrorTexels) +
                 (length(receiver.position) * pParams->lodErrorPerDistance) + pParams->shadowBias;
    float biasedDistance = max(planeDistance - bias, planeDistance * 0.5f);

    // 1 / z of a plane is linear on the face.
    float nearPlaneDistance = getShadowNearPlane(pParams, light);
    float texelToFace = 2.0f / (faceSize * faceScale);
    float2 planeSlope = (-normal.xy * nearPlaneDistance * texelToFace) / biasedDistance;
    float2 faceOrigin = float2(getFaceOrigin(pParams, lightIndex, face));
    float2 texel = getShadowTexel(pParams, face, fromLight);
    query.state = GpuShadowStateFiltered;
    query.face = face;
    query.fade = 1.0f;
    query.lookup.textureIndex = pParams->shadowTextureIndex;
    query.lookup.kernelSize = pParams->shadowKernelSize;
    query.lookup.atlasWidth = float(pParams->shadowAtlasWidth);
    query.lookup.atlasHeight = float(pParams->shadowAtlasHeight);
    query.lookup.tileX = faceOrigin.x;
    query.lookup.tileY = faceOrigin.y;
    query.lookup.texelX = texel.x;
    query.lookup.texelY = texel.y;
    query.lookup.planeDepth = ((-normal.z * nearPlaneDistance) / biasedDistance) -
                              ((planeSlope.x + planeSlope.y) * faceSize * 0.5f);
    query.lookup.planeSlopeX = planeSlope.x;
    query.lookup.planeSlopeY = planeSlope.y;
    query.lookup.pointDepth = nearPlaneDistance / position.z;
    query.lookup.depthBias = ShadowDepthBias;
    return query;
}
