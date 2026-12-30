#include "shared/gpuAbi.h"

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

[shader("fragment")]
float4 fragmentMain(VertexOutput input, uniform GpuDebugUiParams *pParams) : SV_Target0
{
    return input.color * sampleBilinear(pParams, input.texelPos);
}
