#include "shaders/surface.slang"

// Answers the questions of the debug UI: what the shadow maps say about one point, and what is in them.

static const float ProbeStep = 0.001f;

static void probeMapDepth(inout GpuShadowProbeSample sample)
{
    Texture2D<float> atlas = ResourceDescriptorHeap[sample.lookup.textureIndex];
    float2 texel = float2(sample.lookup.tileX + sample.lookup.texelX, sample.lookup.tileY + sample.lookup.texelY);
    sample.mapDepth = atlas[uint2(texel)];
}

static GpuShadowProbeSample makeSample(ShadowQuery query)
{
    GpuShadowProbeSample sample = {};
    sample.lookup = query.lookup;
    sample.state = query.state;
    sample.face = query.face;
    sample.visibility = evaluateShadow(query);
    if (query.state == GpuShadowStateFiltered)
    {
        probeMapDepth(sample);
    }
    return sample;
}

static void probeReceiver(GpuMeshPassParams *pParams, GpuShadowProbeResult *pResult, ShadowReceiver receiver)
{
    float3 stepX = normalize(cross(receiver.normal, (abs(receiver.normal.y) < 0.9f) ? float3(0.0f, 1.0f, 0.0f)
                                                                                    : float3(1.0f, 0.0f, 0.0f)));
    float3 stepY = cross(receiver.normal, stepX) * ProbeStep;
    stepX *= ProbeStep;

    GpuShadowProbeSample sun = makeSample(querySunShadow(pParams, receiver));
    if (sun.state == GpuShadowStateFiltered)
    {
        sun.texelSize = getTexelWidth(getSunTexelSteps(pParams, sun.face, receiver.position, stepX, stepY)) * ProbeStep;
    }
    pResult->sun = sun;

    uint lampCount = 0u;
    for (uint i = 0u; i < pParams->lightCount; i++)
    {
        GpuLight light = pParams->lightsBda[i];
        if (!isInLightRange(light, receiver.position))
        {
            continue;
        }
        if (lampCount < GpuShadowProbeMaxLamps)
        {
            GpuShadowProbeSample lamp = makeSample(queryLocalShadow(pParams, i, light, receiver));
            lamp.lightIndex = i;
            if (lamp.state == GpuShadowStateFiltered)
            {
                lamp.texelSize = getTexelWidth(getLocalTexelSteps(pParams, light, lamp.face, receiver.position, stepX,
                                                                  stepY)) * ProbeStep;
            }
            pResult->lamps[lampCount] = lamp;
        }
        lampCount++;
    }
    pResult->lampCount = lampCount;
    pResult->position = float4(receiver.position, 1.0f);
    pResult->normal = float4(receiver.normal, 0.0f);
    pResult->hasSurface = 1u;
}

static void probePixel(GpuMeshPassParams *pParams, GpuShadowProbeResult *pResult, uint2 pixel)
{
    Texture2D<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    uint visibility = visibilityTexture[min(pixel, uint2(pParams->viewportWidth, pParams->viewportHeight) - 1u)];
    if (visibility == GpuInvalidVisibility)
    {
        return;
    }

    GpuVisibleCluster cluster = pParams->visibleClustersBda[gpuGetVisibilityCluster(visibility)];
    pResult->instanceId = cluster.instanceId;
    pResult->materialId = cluster.materialId;
    probeReceiver(pParams, pResult, getShadowReceiver(loadSurface(pParams, float2(pixel) + 0.5f, visibility)));
}

// Heights of evenly spaced texels of the sun map, so that the UI can spread its colors over what is there.
static void probeSunRange(GpuSunShadowParams *pSunShadow, GpuShadowProbeResult *pResult, uint2 sampleIndex)
{
    Texture2D<float> atlas = ResourceDescriptorHeap[pSunShadow->textureIndex];
    float2 texel = (float2(sampleIndex) + 0.5f) * (float(pSunShadow->atlasSize) / float(GpuShadowProbeRangeSize));
    float depth = atlas[uint2(texel)];
    for (uint i = 0u; i < pSunShadow->faceCount; i++)
    {
        float4 tile = pSunShadow->faces[i].tile;
        if ((depth > 0.0f) && all(texel >= tile.xy) && all(texel < (tile.xy + tile.zw)))
        {
            float2 ndc = (((texel - tile.xy) / tile.zw) * 2.0f) - 1.0f;
            float height = (depth * pSunShadow->metersPerDepth) / dot(getSunInverseW(pSunShadow->faces[i]),
                                                                      float4(ndc, 0.0f, 1.0f));
            InterlockedMin(pResult->minHeight, asuint(height));
            InterlockedMax(pResult->maxHeight, asuint(height));
        }
    }
}

[shader("compute")]
[numthreads(GpuShadowProbeGroupSize, GpuShadowProbeGroupSize, 1)]
void probeMain(uint2 threadIndex : SV_DispatchThreadID, uniform GpuShadowProbeParams *pProbe)
{
    GpuMeshPassParams *pParams = pProbe->meshPassBda;
    GpuShadowProbeResult *pResult = pProbe->resultBda;
    if (((pProbe->flags & GpuShadowProbeFlagSunRange) != 0u) && (pParams->sunShadowBda != nullptr))
    {
        probeSunRange(pParams->sunShadowBda, pResult, threadIndex);
    }
    if (any(threadIndex != 0u))
    {
        return;
    }

    if ((pProbe->flags & GpuShadowProbeFlagMapTexel) != 0u)
    {
        Texture2D<float> atlas = ResourceDescriptorHeap[pProbe->mapTextureIndex];
        pResult->mapDepth = atlas[uint2(pProbe->mapTexelX, pProbe->mapTexelY)];
    }
    if ((pProbe->flags & GpuShadowProbeFlagReceiver) != 0u)
    {
        ShadowReceiver receiver;
        receiver.position = pProbe->receiverPosition.xyz;
        receiver.normal = pProbe->receiverNormal.xyz;
        probeReceiver(pParams, pResult, receiver);
    }
    else if ((pProbe->flags & GpuShadowProbeFlagPixel) != 0u)
    {
        probePixel(pParams, pResult, uint2(pProbe->pixelX, pProbe->pixelY));
    }
}
