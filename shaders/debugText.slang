#include "shared/gpuAbi.h"

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation uint glyphIndex : TEXCOORD1;
    nointerpolation float4 color : COLOR0;
};

static const float2 QuadCorners[6] =
{
    float2(0.0f, 0.0f),
    float2(1.0f, 0.0f),
    float2(1.0f, 1.0f),
    float2(0.0f, 0.0f),
    float2(1.0f, 1.0f),
    float2(0.0f, 1.0f)
};

[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VulkanVertexID, uint instanceIndex : SV_VulkanInstanceID,
                        uniform GpuDebugTextParams *pParams)
{
    GpuDebugTextGlyph glyph = pParams->glyphsBda[instanceIndex];

    float2 corner = QuadCorners[vertexIndex];
    float2 pixelPos = float2(glyph.posX, glyph.posY) + corner * float2(glyph.sizeX, glyph.sizeY);
    float2 ndc = (pixelPos / float2(pParams->screenWidth, pParams->screenHeight)) * 2.0f - 1.0f;

    VertexOutput output;
    output.position = float4(ndc.x, ndc.y, 0.0f, 1.0f);
    output.uv = corner;
    output.glyphIndex = glyph.glyphIndex;
    output.color = unpackUnorm4x8ToFloat(glyph.colorRgba);
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input, uniform GpuDebugTextParams *pParams) : SV_Target0
{
    if (input.glyphIndex == 0xFFFFFFFFu)
    {
        return input.color;
    }

    uint64_t bits = pParams->fontBda[input.glyphIndex];

    uint px = min(uint(input.uv.x * 8.0f), 7u);
    uint py = min(uint(input.uv.y * 8.0f), 7u);
    uint bitIndex = (py * 8u) + (7u - px);

    if (((bits >> bitIndex) & 1ull) == 0ull)
    {
        discard;
    }

    return input.color;
}
