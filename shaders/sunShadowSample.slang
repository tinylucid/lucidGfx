#include "shaders/shadowFilter.slang"
#include "shaders/sunShadowCommon.slang"

static const float SunShadowDepthBias = 0.000001f; // Rounding of 32-bit depth.

// The plane that the sunlight through a position leaves the hull through.
static uint findSunFace(GpuSunShadowParams *pSunShadow, float3 relativePosition)
{
    uint faceIndex = 0u;
    float nearestExit = 3.0e38f;
    for (uint i = 0u; i < pSunShadow->faceCount; i++)
    {
        float exitDistance = dot(pSunShadow->faces[i].exitDistance, float4(relativePosition, 1.0f));
        faceIndex = (exitDistance < nearestExit) ? i : faceIndex;
        nearestExit = min(exitDistance, nearestExit);
    }
    return faceIndex;
}

static float2 getSunShadowTexel(GpuSunShadowFace face, float4 facePosition)
{
    return (((facePosition.xy / facePosition.w) * 0.5f) + 0.5f) * face.tile.zw;
}

static ShadowQuery querySunShadow(GpuMeshPassParams *pParams, ShadowReceiver receiver)
{
    ShadowQuery query = {};
    if (dot(receiver.normal, pParams->sunDirection.xyz) <= 0.0f)
    {
        query.state = GpuShadowStateFacesAway;
        return query;
    }
    if (pParams->sunShadowBda == nullptr)
    {
        query.state = GpuShadowStateNoMap;
        return query;
    }

    GpuSunShadowParams *pSunShadow = pParams->sunShadowBda;
    uint faceIndex = findSunFace(pSunShadow, receiver.position);
    GpuSunShadowFace face = pSunShadow->faces[faceIndex];
    float4 position = projectToSunFace(face, receiver.position);
    if ((position.w <= 0.0f) || any(abs(position.xy) > position.w))
    {
        query.state = GpuShadowStateOutsideMap;
        return query;
    }

    // The simplified triangles here and in the shadow map may both be off by their LOD error.
    float bias = pParams->sunShadowBias + (2.0f * length(receiver.position) * pParams->lodErrorPerDistance);
    float4 plane = float4(receiver.normal, -dot(receiver.normal, receiver.position) - bias);
    float4 facePlane = float4(dot(face.planeToClip[0], plane), dot(face.planeToClip[1], plane),
                              dot(face.planeToClip[2], plane), dot(face.planeToClip[3], plane));
    float3 planeDepth = -facePlane.xyw / facePlane.z; // Slopes and depth in the middle of the tile.
    float2 texel = getSunShadowTexel(face, position);

    query.state = GpuShadowStateFiltered;
    query.face = faceIndex;

    // Light that only skims a surface stretches texels and the bias along it, by 64 times at 0.9 degrees. Shadows then
    // leak light in the shape of saw teeth. Little light arrives there, so fading it out hides them.
    query.fade = smoothstep(0.0f, pParams->sunShadowFadeSine, dot(receiver.normal, pParams->sunDirection.xyz));
    query.lookup.textureIndex = pSunShadow->textureIndex;
    query.lookup.kernelSize = pParams->sunShadowKernelSize;
    query.lookup.atlasWidth = float(pSunShadow->atlasSize);
    query.lookup.atlasHeight = float(pSunShadow->atlasSize);
    query.lookup.tileX = face.tile.x;
    query.lookup.tileY = face.tile.y;
    query.lookup.texelX = texel.x;
    query.lookup.texelY = texel.y;
    query.lookup.planeDepth = planeDepth.z - planeDepth.x - planeDepth.y;
    query.lookup.planeSlopeX = (planeDepth.x * 2.0f) / face.tile.z;
    query.lookup.planeSlopeY = (planeDepth.y * 2.0f) / face.tile.w;
    query.lookup.pointDepth = position.z / position.w;
    query.lookup.depthBias = SunShadowDepthBias;
    return query;
}
