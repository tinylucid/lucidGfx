#include "shaders/shadowDebug.slang"

struct VertexOutput
{
    float4 position : SV_Position;
    float2 texelPos : TEXCOORD0;
    float4 color : COLOR0;
};

// ImGui colors are sRGB, but blending into the sRGB swapchain needs linear ones.
static float3 convertSrgbToLinear(float3 color)
{
    return select(color <= 0.04045f, color / 12.92f, pow((color + 0.055f) / 1.055f, 2.4f));
}

[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VulkanVertexID, uniform GpuDebugUiParams *pParams)
{
    GpuDebugUiVertex vertex = pParams->verticesBda[pParams->indicesBda[vertexIndex]];
    float2 pixelPos = float2(vertex.positionX, vertex.positionY);
    float2 ndc = ((pixelPos / float2(pParams->screenWidth, pParams->screenHeight)) * 2.0f) - 1.0f;
    float4 color = unpackUnorm4x8ToFloat(vertex.colorRgba);

    VertexOutput output;
    output.position = float4(ndc, 0.0f, 1.0f);
    output.texelPos = float2(vertex.texCoordU, vertex.texCoordV) *
                      float2(pParams->textureWidth, pParams->textureHeight);
    output.color = float4(convertSrgbToLinear(color.rgb), color.a);
    return output;
}

static float4 loadTexel(GpuDebugUiParams *pParams, int2 texel)
{
    int2 lastTexel = int2(pParams->textureWidth, pParams->textureHeight) - 1;
    uint2 clamped = uint2(clamp(texel, int2(0), lastTexel));
    return unpackUnorm4x8ToFloat(pParams->textureBda[(clamped.y * pParams->textureWidth) + clamped.x]);
}

static float4 sampleBilinear(GpuDebugUiParams *pParams, float2 texelPos)
{
    float2 corner = floor(texelPos - 0.5f);
    float2 weight = (texelPos - 0.5f) - corner;
    int2 texel = int2(corner);
    float4 top = lerp(loadTexel(pParams, texel), loadTexel(pParams, texel + int2(1, 0)), weight.x);
    float4 bottom = lerp(loadTexel(pParams, texel + int2(0, 1)), loadTexel(pParams, texel + int2(1, 1)), weight.x);
    return lerp(top, bottom, weight.y);
}

// Bright and warm is close, dark and cold is far.
static float3 getMapRampColor(float position)
{
    float3 near = lerp(float3(1.0f, 0.85f, 0.55f), float3(0.60f, 0.12f, 0.10f), saturate(position * 2.0f));
    return lerp(near, float3(0.02f, 0.03f, 0.10f), saturate((position * 2.0f) - 1.0f));
}

// Shadow maps hold depth, which says little by itself: distances and heights are easier to judge.
static float3 getMapTexelColor(GpuDebugUiMapView view, int2 texel)
{
    Texture2D<float> atlas = ResourceDescriptorHeap[view.lookup.textureIndex];
    int2 lastTexel = int2(float2(view.lookup.atlasWidth, view.lookup.atlasHeight)) - 1;
    uint2 clamped = uint2(clamp(texel, int2(0), lastTexel));
    float2 center = float2(clamped) + 0.5f;
    float depth = atlas[clamped];
    if (view.mode == GpuMapViewCompare)
    {
        float2 tileTexel = center - float2(view.lookup.tileX, view.lookup.tileY);
        bool isLit = depth <= getReceiverDepth(view.lookup, float4(tileTexel.x), float4(tileTexel.y)).x;
        float3 color = isLit ? float3(0.55f, 0.55f, 0.50f) : float3(0.16f, 0.03f, 0.02f);
        return color * ((((clamped.x + clamped.y) & 1u) != 0u) ? 1.0f : 0.85f);
    }
    if (depth <= 0.0f)
    {
        uint checker = ((clamped.x >> 3u) + (clamped.y >> 3u)) & 1u;
        return float3((checker != 0u) ? 0.012f : 0.008f); // Nothing in the way.
    }

    float distance;
    if (view.mode == GpuMapViewLampDistance)
    {
        float2 facePosition = (((frac(center / view.faceSize) * 2.0f) - 1.0f)) / view.faceScale;
        distance = (view.nearPlaneDistance / depth) * length(float3(facePosition, 1.0f));
    }
    else
    {
        float2 ndc = (((center - view.tile.xy) / view.tile.zw) * 2.0f) - 1.0f;
        distance = (depth * view.metersPerDepth) / dot(view.inverseW, float4(ndc, 0.0f, 1.0f));
    }
    float position = saturate((distance - view.rangeStart) / max(view.rangeEnd - view.rangeStart, 0.001f));
    return getMapRampColor((view.mode == GpuMapViewSunHeight) ? (1.0f - position) : position);
}

// Averages several texels when the map is shown smaller than it is.
static float3 drawMapView(GpuDebugUiMapView view, float2 texelPos)
{
    float2 texelsPerPixel = fwidth(texelPos);
    uint count = uint(clamp(ceil(max(texelsPerPixel.x, texelsPerPixel.y)), 1.0f, 4.0f));
    if (view.mode == GpuMapViewCompare)
    {
        count = 1u;
    }
    float3 color = float3(0.0f);
    for (uint i = 0u; i < (count * count); i++)
    {
        float2 offset = ((float2(i % count, i / count) + 0.5f) / float(count)) - 0.5f;
        color += getMapTexelColor(view, int2(floor(texelPos + (offset * texelsPerPixel))));
    }
    return color / float(count * count);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input, uniform GpuDebugUiParams *pParams) : SV_Target0
{
    if (pParams->mapView.mode != GpuMapViewNone)
    {
        return input.color * float4(drawMapView(pParams->mapView, input.texelPos), 1.0f);
    }
    return input.color * sampleBilinear(pParams, input.texelPos);
}
