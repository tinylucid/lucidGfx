#include "shaders/shadowSample.slang"
#include "shaders/sunShadowSample.slang"

// Shadow views of the scene and helpers of the shadow probe.

static float3 unpackDebugColor(uint color)
{
    return unpackUnorm4x8ToFloat(color).rgb;
}

// Texels that a small step on the surface covers, along two directions. The steps must stay on the same face.
static float2x2 getSunTexelSteps(GpuMeshPassParams *pParams, uint face, float3 position, float3 stepX, float3 stepY)
{
    GpuSunShadowFace sunFace = pParams->sunShadowBda->faces[face];
    float2 texel = getSunShadowTexel(sunFace, projectToSunFace(sunFace, position));
    return float2x2(getSunShadowTexel(sunFace, projectToSunFace(sunFace, position + stepX)) - texel,
                    getSunShadowTexel(sunFace, projectToSunFace(sunFace, position + stepY)) - texel);
}

static float2x2 getLocalTexelSteps(GpuMeshPassParams *pParams, GpuLight light, uint face, float3 position, float3 stepX,
                                   float3 stepY)
{
    float3 fromLight = position - light.positionAndRange.xyz;
    float2 texel = getShadowTexel(pParams, face, fromLight);
    return float2x2(getShadowTexel(pParams, face, fromLight + stepX) - texel,
                    getShadowTexel(pParams, face, fromLight + stepY) - texel);
}

// Edge length of the square with the same area as one texel, in units of the steps.
static float getTexelWidth(float2x2 texelSteps)
{
    return 1.0f / sqrt(max(abs(determinant(texelSteps)), 1.0e-12f));
}

// How far the surface behind the pixel extends until the next one.
static float3 getPixelStep(ShadowReceiver receiver, float3 ray, float3 rayStep)
{
    float3 nextRay = ray + rayStep;
    return (nextRay * (dot(receiver.normal, receiver.position) / dot(receiver.normal, nextRay))) - receiver.position;
}

static float3 getHeatColor(float heat)
{
    float position = saturate(heat) * float(GpuHeatColorCount - 1u);
    uint first = min(uint(position), GpuHeatColorCount - 2u);
    return lerp(unpackDebugColor(GpuHeatColors[first]), unpackDebugColor(GpuHeatColors[first + 1u]),
                position - float(first));
}

// A little shading keeps the shapes of the scene readable.
static float3 shadeShadowView(GpuMeshPassParams *pParams, float2 pixelCenter, ShadowReceiver receiver)
{
    bool isSun = pParams->shadingMode <= GpuShadingModeSunTexelSize;
    uint lightIndex = min(pParams->inspectedLight, max(pParams->lightCount, 1u) - 1u);
    ShadowQuery query = {};
    query.state = GpuShadowStateOutOfRange;
    GpuLight light = {};
    if (isSun)
    {
        query = querySunShadow(pParams, receiver);
    }
    else if (pParams->lightCount > 0u)
    {
        light = pParams->lightsBda[lightIndex];
        if (isInLightRange(light, receiver.position))
        {
            query = queryLocalShadow(pParams, lightIndex, light, receiver);
        }
    }

    float shade = 0.6f + (0.4f * abs(dot(receiver.normal, normalize(receiver.position))));
    if (query.state != GpuShadowStateFiltered)
    {
        return unpackDebugColor(GpuShadowStateColors[query.state]) * shade;
    }

    float visibility = evaluateShadow(query);
    if ((pParams->shadingMode == GpuShadingModeSunShadow) || (pParams->shadingMode == GpuShadingModeLampShadow))
    {
        return float3(lerp(0.03f, 1.0f, visibility) * shade);
    }

    float3 color;
    if (pParams->shadingMode == GpuShadingModeSunPlane)
    {
        uint plane = (pParams->sunShadowBda->packedPlanes >> (query.face * GpuSunShadowPlaneBits)) &
                     ((1u << GpuSunShadowPlaneBits) - 1u);
        color = unpackDebugColor(GpuSunPlaneColors[plane]);
    }
    else
    {
        float3 ray = (pParams->pixelToRelative[0].xyz * pixelCenter.x) +
                     (pParams->pixelToRelative[1].xyz * pixelCenter.y) + pParams->pixelToRelative[2].xyz;
        float3 stepX = getPixelStep(receiver, ray, pParams->pixelToRelative[0].xyz);
        float3 stepY = getPixelStep(receiver, ray, pParams->pixelToRelative[1].xyz);
        float2x2 texelSteps = isSun ? getSunTexelSteps(pParams, query.face, receiver.position, stepX, stepY)
                                    : getLocalTexelSteps(pParams, light, query.face, receiver.position, stepX, stepY);
        float heat = (log2(getTexelWidth(texelSteps)) - GpuTexelSizeHeatStart) /
                     (GpuTexelSizeHeatEnd - GpuTexelSizeHeatStart);
        color = getHeatColor(heat);
    }
    return color * (shade * lerp(0.25f, 1.0f, visibility));
}
