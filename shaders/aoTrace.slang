#include "shaders/aoCommon.slang"

// Traces 16 rays per texel against a few discs, which stand for the surfaces around it. AoSampleCount must be defined
// before including this, as the loop is only fast when it is unrolled.

static const uint RayCount = 16u;
static const float GoldenAngle = 2.39996323f;
static const float TwoPi = 6.28318531f;
static const float MaxSlopeCompensation = 4.0f;
static const float BackSideThreshold = 0.5f;
static const float SampleSkew = 1.75f; // Above 0.5, more of the samples are close to the center.

// Every 16x16 texels use 256 rotations once. The filters average as many, so no noise is left that could flicker. The
// 4x4 texels that each of them reads are spread evenly as well.
struct TracePattern
{
    float2 sampleRotation;
    float2 rayRotation;
    float ringPosition;
    bool isMirrored;
};

// Numbers 4x4 cells so that close ones are far apart in the order.
static uint getCellOrder(uint2 cell)
{
    cell &= 3u;
    uint diagonal = cell.x ^ cell.y;
    return ((diagonal & 1u) * 8u) + ((cell.y & 1u) * 4u) + (diagonal & 2u) + (cell.y >> 1u);
}

static TracePattern getTracePattern(uint2 texel, uint frameIndex)
{
    // The R3 sequence spreads any number of points evenly over all combinations of the three values. With random ones,
    // or any that form clusters, the average would differ between close surfaces and change with every step.
    // Every frame continues the sequence, so that the history averages new points.
    uint order = (frameIndex * 256u) + (getCellOrder(texel) * 16u) + getCellOrder(texel >> 2u);
    float3 point = frac(0.5f + (float(order) * float3(0.8191725f, 0.6710436f, 0.5497005f)));
    float sampleAngle = point.x * TwoPi;
    float rayAngle = point.y * TwoPi;
    TracePattern pattern;
    pattern.sampleRotation = float2(cos(sampleAngle), sin(sampleAngle));
    pattern.rayRotation = float2(cos(rayAngle), sin(rayAngle));
    pattern.ringPosition = point.z;
    pattern.isMirrored = ((texel.x ^ texel.y) & 1u) == 0u;
    return pattern;
}

// Frisvad's basis around a unit vector.
static void getBasis(float3 normal, out float3 tangent, out float3 bitangent)
{
    float a = 1.0f / max(1.0f + normal.z, 0.0001f);
    float b = normal.x * normal.y * a;
    tangent = float3((normal.x * normal.x * a) - 1.0f, b, normal.x);
    bitangent = float3(b, (normal.y * normal.y * a) - 1.0f, normal.y);
}

// Texture coordinates of a view space position, before dividing by z.
static float3 projectToTexture(GpuAmbientOcclusionParams *pParams, float3 position)
{
    return float3(((position.x / pParams->tanHalfFovX) - position.z) * 0.5f,
                  ((-position.y / pParams->tanHalfFovY) - position.z) * 0.5f, -position.z);
}

// Bits of the rays that a disc blocks. The direction is relative to the surface.
static uint loadBlockedRays(GpuAmbientOcclusionParams *pParams, float3 direction, float radius)
{
    if (direction.z <= -0.99f)
    {
        return 0u;
    }
    float2 position = (direction.xy * rsqrt((direction.z * 8.0f) + 8.0f)) + 0.5f;
    uint2 cell = min(uint2(position * float(GpuOccluderTableWidth)), GpuOccluderTableWidth - 1u);
    uint slice = min(uint(radius * sqrt(0.5f) * float(GpuOccluderTableDepth)), GpuOccluderTableDepth - 1u);
    uint index = (((slice * GpuOccluderTableWidth) + cell.y) * GpuOccluderTableWidth) + cell.x;
    return (pParams->occluderTableBda[index >> 1u] >> ((index & 1u) * 16u)) & 0xFFFFu;
}

static uint traceRays(GpuAmbientOcclusionParams *pParams, uint2 texel, float2 texCoord, float linearDepth,
                      float3 normal)
{
    float3 viewDirection = getViewDirection(pParams, texCoord);
    float3 position = (viewDirection * linearDepth) + (normal * (pParams->normalOffsetPerDepth * linearDepth));
    float3 toCamera = -normalize(viewDirection);

    // A sphere looks larger than its radius from close by.
    float radius = min(pParams->radius, linearDepth * pParams->maxRadiusPerDepth);
    float apparentRadius = radius * rsqrt((linearDepth * linearDepth) - (radius * radius));
    float mipBias = log2(apparentRadius * rsqrt(toCamera.z)) + pParams->mipBias;

    TracePattern pattern = getTracePattern(texel, pParams->frameIndex);
    float3 right;
    float3 up;
    getBasis(toCamera, right, up);
    right = pattern.isMirrored ? -right : right;
    float2 axisScale = pattern.sampleRotation * (apparentRadius * linearDepth);
    float3 centerCoord = projectToTexture(pParams, position);
    float3 axisX = projectToTexture(pParams, (right * axisScale.x) + (up * axisScale.y));
    float3 axisY = projectToTexture(pParams, (up * axisScale.x) - (right * axisScale.y));

    float3 basisX;
    float3 basisY;
    getBasis(normal, basisX, basisY);
    float3 tangent = (basisX * pattern.rayRotation.x) + (basisY * pattern.rayRotation.y);
    float3 bitangent = (basisY * pattern.rayRotation.x) - (basisX * pattern.rayRotation.y);

    Texture2D<uint> surfaceTexture = ResourceDescriptorHeap[pParams->surfaceTextureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    uint blockedRays = 0u;
    [unroll]
    for (uint i = 0u; i < AoSampleCount; i++)
    {
        // Each sample covers one ring of the disc around the position.
        float innerRadius = pow(float(i) / float(AoSampleCount), SampleSkew);
        float outerRadius = pow(float(i + 1u) / float(AoSampleCount), SampleSkew);
        float ringWidth = sqrt((outerRadius * outerRadius) - (innerRadius * innerRadius));
        float2 spiral = float2(cos(float(i) * GoldenAngle), sin(float(i) * GoldenAngle));
        float2 offset = spiral * lerp(innerRadius, outerRadius, pattern.ringPosition);
        float3 projected = centerCoord + (axisX * offset.x) + (axisY * offset.y);
        float2 sampleCoord = projected.xy / projected.z;
        if (any(sampleCoord < 0.0f) || any(sampleCoord >= 1.0f))
        {
            continue;
        }

        uint surface = surfaceTexture.SampleLevel(pointSampler, sampleCoord, mipBias + log2(outerRadius));
        float3 toSample = (getViewDirection(pParams, sampleCoord) * asfloat(surface)) - position;
        float distance2 = dot(toSample, toSample);
        if ((distance2 >= (radius * radius)) || (dot(toSample, normal) <= 0.0f))
        {
            continue;
        }

        // Surfaces seen at an angle have fewer samples, so each one stands for a larger disc.
        float inverseDistance = rsqrt(distance2);
        float3 direction = toSample * inverseDistance;
        float3 sampleNormal = unpackSurfaceNormal(surface);
        float slopeCompensation = rsqrt(max(dot(sampleNormal, toCamera), 1.0f / MaxSlopeCompensation));
        float discRadius = radius * ringWidth * slopeCompensation * inverseDistance;
        if (dot(sampleNormal, direction) < BackSideThreshold)
        {
            // Moves the disc into the object, or flat surfaces would occlude themselves.
            float shift = discRadius / max(1.0f - (discRadius * discRadius * 0.5f), 0.000001f);
            direction = normalize(direction - (sampleNormal * shift));
        }
        blockedRays |= loadBlockedRays(pParams, float3(dot(direction, tangent), dot(direction, bitangent),
                                                       dot(direction, normal)), discRadius);
    }
    return blockedRays;
}

// Traces at half the resolution. Each texel stands for the upper left one of 2x2 pixels.
static void traceTexel(GpuAmbientOcclusionParams *pParams, uint2 texel)
{
    uint2 extent = uint2(pParams->viewportWidth, pParams->viewportHeight);
    uint2 pixel = texel * 2u;
    if (any(pixel >= extent))
    {
        return;
    }

    Texture2D<uint> surfaceTexture = ResourceDescriptorHeap[pParams->surfaceTextureIndex];
    uint surface = surfaceTexture[pixel];
    uint result = 0u;
    if (surface != 0u)
    {
        Texture2D<uint> normalTexture = ResourceDescriptorHeap[pParams->normalTextureIndex];
        float2 texCoord = (float2(pixel) + 0.5f) / float2(extent);
        uint blockedRays = traceRays(pParams, texel, texCoord, asfloat(surface), unpackNormal(normalTexture[pixel]));
        uint visibility = ((RayCount - countbits(blockedRays)) * TraceOcclusionMask) / RayCount;
        result = (surface & ~TraceOcclusionMask) | visibility;
    }
    RWTexture2D<uint> traceImage = ResourceDescriptorHeap[pParams->traceImageIndex];
    traceImage[texel] = result;
}
