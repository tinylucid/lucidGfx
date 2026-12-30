#include "shared/gpuAbi.h"

struct DebugTextRootPtr
{
    GpuDebugTextParams *address;
};

[[vk::push_constant]]
ConstantBuffer<DebugTextRootPtr> pushData;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation uint glyphIndex : TEXCOORD1;
    nointerpolation float4 color : COLOR0;
};

static float4 unpackRgba(uint packed)
{
    float r = float(packed & 0xFFu) / 255.0f;
    float g = float((packed >> 8u) & 0xFFu) / 255.0f;
    float b = float((packed >> 16u) & 0xFFu) / 255.0f;
    float a = float((packed >> 24u) & 0xFFu) / 255.0f;
    return float4(r, g, b, a);
}

static float2 quadCorner(uint vertexIndex)
{
    if (vertexIndex == 0u) return float2(0.0f, 0.0f);
    if (vertexIndex == 1u) return float2(1.0f, 0.0f);
    if (vertexIndex == 2u) return float2(1.0f, 1.0f);
    if (vertexIndex == 3u) return float2(0.0f, 0.0f);
    if (vertexIndex == 4u) return float2(1.0f, 1.0f);
    return float2(0.0f, 1.0f);
}

[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VulkanVertexID, uint instanceIndex : SV_VulkanInstanceID)
{
    GpuDebugTextParams params = *pushData.address;
    GpuDebugTextGlyph *pGlyphs = (GpuDebugTextGlyph*)params.glyphsBda;
    GpuDebugTextGlyph glyph = pGlyphs[instanceIndex];

    float2 corner = quadCorner(vertexIndex);
    float2 pixelPos = float2(glyph.posX, glyph.posY) + corner * float2(glyph.sizeX, glyph.sizeY);
    float2 ndc = (pixelPos / float2(params.screenWidth, params.screenHeight)) * 2.0f - 1.0f;

    VertexOutput output;
    output.position = float4(ndc.x, ndc.y, 0.0f, 1.0f);
    output.uv = corner;
    output.glyphIndex = glyph.glyphIndex;
    output.color = unpackRgba(glyph.colorRgba);
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    if (input.glyphIndex == 0xFFFFFFFFu)
    {
        return input.color;
    }

    GpuDebugTextParams params = *pushData.address;
    uint64_t *pFont = (uint64_t*)params.fontBda;
    uint64_t bits = pFont[input.glyphIndex];

    uint px = min(uint(input.uv.x * 8.0f), 7u);
    uint py = min(uint(input.uv.y * 8.0f), 7u);
    uint bitIndex = (py * 8u) + (7u - px);

    if (((bits >> bitIndex) & 1ull) == 0ull)
    {
        discard;
    }

    return input.color;
}
