#include "runtime/src/debugOverlay.h"

#if defined(LUCID_DEBUG)

#include "runtime/src/stringUtil.h"
#include "shared/gpuAbi.h"


static constexpr u32 FirstAsciiChar = 32u;
static constexpr u32 LastAsciiChar = 126u;
static constexpr u32 FontGlyphCount = (LastAsciiChar - FirstAsciiChar) + 1u;
static constexpr u32 SolidRectGlyphIndex = 0xFFFFFFFFu;
static constexpr u64 FrameGlyphBytes = static_cast<u64>(DebugOverlayMaxGlyphs) * sizeof(GpuDebugTextGlyph);
static constexpr u64 FrameHeapSizeBytes = alignUp64(sizeof(GpuDebugTextParams) + FrameGlyphBytes, 16ull);

static constexpr u64 packGlyph(u8 r0, u8 r1, u8 r2, u8 r3, u8 r4, u8 r5, u8 r6, u8 r7)
{
    return (static_cast<u64>(r0)) |
           (static_cast<u64>(r1) << 8u) |
           (static_cast<u64>(r2) << 16u) |
           (static_cast<u64>(r3) << 24u) |
           (static_cast<u64>(r4) << 32u) |
           (static_cast<u64>(r5) << 40u) |
           (static_cast<u64>(r6) << 48u) |
           (static_cast<u64>(r7) << 56u);
}

// Crisp 8x8 ASCII bitmap font (ASCII 32..126), MSB = left pixel, row 0 = top.
static constexpr u64 FontGlyphs8x8[FontGlyphCount] =
{
    packGlyph(0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00), // ' '
    packGlyph(0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00), // '!'
    packGlyph(0x66, 0x66, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00), // '"'
    packGlyph(0x6C, 0x6C, 0xFE, 0x6C, 0xFE, 0x6C, 0x6C, 0x00), // '#'
    packGlyph(0x18, 0x3E, 0x60, 0x3C, 0x06, 0x7C, 0x18, 0x00), // '$'
    packGlyph(0x00, 0xC6, 0xCC, 0x18, 0x30, 0x66, 0xC6, 0x00), // '%'
    packGlyph(0x38, 0x6C, 0x38, 0x76, 0xDC, 0xCC, 0x76, 0x00), // '&'
    packGlyph(0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00), // '''
    packGlyph(0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00), // '('
    packGlyph(0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00), // ')'
    packGlyph(0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00), // '*'
    packGlyph(0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00), // '+'
    packGlyph(0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30), // ','
    packGlyph(0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00), // '-'
    packGlyph(0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00), // '.'
    packGlyph(0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x80, 0x00), // '/'
    packGlyph(0x38, 0x6C, 0xC6, 0xD6, 0xC6, 0x6C, 0x38, 0x00), // '0'
    packGlyph(0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00), // '1'
    packGlyph(0x7C, 0xC6, 0x06, 0x1C, 0x30, 0x66, 0xFE, 0x00), // '2'
    packGlyph(0x7C, 0xC6, 0x06, 0x3C, 0x06, 0xC6, 0x7C, 0x00), // '3'
    packGlyph(0x1C, 0x3C, 0x6C, 0xCC, 0xFE, 0x0C, 0x1E, 0x00), // '4'
    packGlyph(0xFE, 0xC0, 0xFC, 0x06, 0x06, 0xC6, 0x7C, 0x00), // '5'
    packGlyph(0x38, 0x60, 0xC0, 0xFC, 0xC6, 0xC6, 0x7C, 0x00), // '6'
    packGlyph(0xFE, 0xC6, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00), // '7'
    packGlyph(0x7C, 0xC6, 0xC6, 0x7C, 0xC6, 0xC6, 0x7C, 0x00), // '8'
    packGlyph(0x7C, 0xC6, 0xC6, 0x7E, 0x06, 0x0C, 0x78, 0x00), // '9'
    packGlyph(0x00, 0x18, 0x18, 0x00, 0x00, 0x18, 0x18, 0x00), // ':'
    packGlyph(0x00, 0x18, 0x18, 0x00, 0x00, 0x18, 0x18, 0x30), // ';'
    packGlyph(0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00), // '<'
    packGlyph(0x00, 0x00, 0x7E, 0x00, 0x00, 0x7E, 0x00, 0x00), // '='
    packGlyph(0x60, 0x30, 0x18, 0x0C, 0x18, 0x30, 0x60, 0x00), // '>'
    packGlyph(0x7C, 0xC6, 0x0C, 0x18, 0x18, 0x00, 0x18, 0x00), // '?'
    packGlyph(0x7C, 0xC6, 0xDE, 0xDE, 0xDE, 0xC0, 0x78, 0x00), // '@'
    packGlyph(0x38, 0x6C, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0x00), // 'A'
    packGlyph(0xFC, 0x66, 0x66, 0x7C, 0x66, 0x66, 0xFC, 0x00), // 'B'
    packGlyph(0x3C, 0x66, 0xC0, 0xC0, 0xC0, 0x66, 0x3C, 0x00), // 'C'
    packGlyph(0xF8, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0xF8, 0x00), // 'D'
    packGlyph(0xFE, 0x62, 0x68, 0x78, 0x68, 0x62, 0xFE, 0x00), // 'E'
    packGlyph(0xFE, 0x62, 0x68, 0x78, 0x68, 0x60, 0xF0, 0x00), // 'F'
    packGlyph(0x3C, 0x66, 0xC0, 0xC0, 0xCE, 0x66, 0x3E, 0x00), // 'G'
    packGlyph(0xC6, 0xC6, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0x00), // 'H'
    packGlyph(0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00), // 'I'
    packGlyph(0x1E, 0x0C, 0x0C, 0x0C, 0xCC, 0xCC, 0x78, 0x00), // 'J'
    packGlyph(0xE6, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0xE6, 0x00), // 'K'
    packGlyph(0xF0, 0x60, 0x60, 0x60, 0x62, 0x66, 0xFE, 0x00), // 'L'
    packGlyph(0xC6, 0xEE, 0xFE, 0xFE, 0xD6, 0xC6, 0xC6, 0x00), // 'M'
    packGlyph(0xC6, 0xE6, 0xF6, 0xDE, 0xCE, 0xC6, 0xC6, 0x00), // 'N'
    packGlyph(0x38, 0x6C, 0xC6, 0xC6, 0xC6, 0x6C, 0x38, 0x00), // 'O'
    packGlyph(0xFC, 0x66, 0x66, 0x7C, 0x60, 0x60, 0xF0, 0x00), // 'P'
    packGlyph(0x78, 0xCC, 0xCC, 0xCC, 0xDC, 0x78, 0x1C, 0x00), // 'Q'
    packGlyph(0xFC, 0x66, 0x66, 0x7C, 0x6C, 0x66, 0xE6, 0x00), // 'R'
    packGlyph(0x7C, 0xC6, 0x60, 0x38, 0x0C, 0xC6, 0x7C, 0x00), // 'S'
    packGlyph(0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00), // 'T'
    packGlyph(0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00), // 'U'
    packGlyph(0xC6, 0xC6, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00), // 'V'
    packGlyph(0xC6, 0xC6, 0xD6, 0xFE, 0xFE, 0xEE, 0xC6, 0x00), // 'W'
    packGlyph(0xC6, 0x6C, 0x38, 0x38, 0x6C, 0xC6, 0xC6, 0x00), // 'X'
    packGlyph(0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x3C, 0x00), // 'Y'
    packGlyph(0xFE, 0xC6, 0x8C, 0x18, 0x32, 0x66, 0xFE, 0x00), // 'Z'
    packGlyph(0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00), // '['
    packGlyph(0xC0, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x02, 0x00), // '\'
    packGlyph(0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00), // ']'
    packGlyph(0x10, 0x38, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00), // '^'
    packGlyph(0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF), // '_'
    packGlyph(0x30, 0x18, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00), // '`'
    packGlyph(0x00, 0x00, 0x78, 0x0C, 0x7C, 0xCC, 0x76, 0x00), // 'a'
    packGlyph(0xE0, 0x60, 0x7C, 0x66, 0x66, 0x66, 0xDC, 0x00), // 'b'
    packGlyph(0x00, 0x00, 0x7C, 0xC6, 0xC0, 0xC6, 0x7C, 0x00), // 'c'
    packGlyph(0x1C, 0x0C, 0x7C, 0xCC, 0xCC, 0xCC, 0x76, 0x00), // 'd'
    packGlyph(0x00, 0x00, 0x7C, 0xC6, 0xFE, 0xC0, 0x7C, 0x00), // 'e'
    packGlyph(0x3C, 0x66, 0x60, 0xF8, 0x60, 0x60, 0xF0, 0x00), // 'f'
    packGlyph(0x00, 0x00, 0x76, 0xCC, 0xCC, 0x7C, 0x0C, 0x78), // 'g'
    packGlyph(0xE0, 0x60, 0x6C, 0x76, 0x66, 0x66, 0xE6, 0x00), // 'h'
    packGlyph(0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x3C, 0x00), // 'i'
    packGlyph(0x06, 0x00, 0x06, 0x06, 0x06, 0x66, 0x66, 0x3C), // 'j'
    packGlyph(0xE0, 0x60, 0x66, 0x6C, 0x78, 0x6C, 0xE6, 0x00), // 'k'
    packGlyph(0x38, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00), // 'l'
    packGlyph(0x00, 0x00, 0xEC, 0xFE, 0xD6, 0xC6, 0xC6, 0x00), // 'm'
    packGlyph(0x00, 0x00, 0xDC, 0x66, 0x66, 0x66, 0x66, 0x00), // 'n'
    packGlyph(0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0x7C, 0x00), // 'o'
    packGlyph(0x00, 0x00, 0xDC, 0x66, 0x66, 0x7C, 0x60, 0xF0), // 'p'
    packGlyph(0x00, 0x00, 0x76, 0xCC, 0xCC, 0x7C, 0x0C, 0x1E), // 'q'
    packGlyph(0x00, 0x00, 0xDC, 0x76, 0x60, 0x60, 0xF0, 0x00), // 'r'
    packGlyph(0x00, 0x00, 0x7E, 0xC0, 0x7C, 0x06, 0xFC, 0x00), // 's'
    packGlyph(0x30, 0x30, 0xFC, 0x30, 0x30, 0x36, 0x1C, 0x00), // 't'
    packGlyph(0x00, 0x00, 0xCC, 0xCC, 0xCC, 0xCC, 0x76, 0x00), // 'u'
    packGlyph(0x00, 0x00, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00), // 'v'
    packGlyph(0x00, 0x00, 0xC6, 0xD6, 0xFE, 0x6C, 0x6C, 0x00), // 'w'
    packGlyph(0x00, 0x00, 0xC6, 0x6C, 0x38, 0x6C, 0xC6, 0x00), // 'x'
    packGlyph(0x00, 0x00, 0xC6, 0xC6, 0xCE, 0x7E, 0x0C, 0x78), // 'y'
    packGlyph(0x00, 0x00, 0xFE, 0x8C, 0x18, 0x32, 0xFE, 0x00), // 'z'
    packGlyph(0x0E, 0x18, 0x18, 0x70, 0x18, 0x18, 0x0E, 0x00), // '{'
    packGlyph(0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00), // '|'
    packGlyph(0x70, 0x18, 0x18, 0x0E, 0x18, 0x18, 0x70, 0x00), // '}'
    packGlyph(0x76, 0xDC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00)  // '~'
};

static u32 appendStr(char *pDst, u32 pos, u32 cap, const char *pSrc)
{
    if (pSrc == nullptr)
    {
        return pos;
    }

    u32 i = 0u;
    while ((pSrc[i] != '\0') && (pos + 1u < cap))
    {
        pDst[pos] = pSrc[i];
        pos += 1u;
        i += 1u;
    }
    pDst[pos] = '\0';
    return pos;
}

static u32 appendUint(char *pDst, u32 pos, u32 cap, u64 value)
{
    char digits[24];
    u32 count = 0u;
    if (value == 0u)
    {
        digits[count] = '0';
        count += 1u;
    }
    else
    {
        while (value > 0u)
        {
            digits[count] = static_cast<char>('0' + (value % 10u));
            value /= 10u;
            count += 1u;
        }
    }

    while ((count > 0u) && (pos + 1u < cap))
    {
        count -= 1u;
        pDst[pos] = digits[count];
        pos += 1u;
    }
    pDst[pos] = '\0';
    return pos;
}

static u32 appendMsFromNs(char *pDst, u32 pos, u32 cap, u64 ns)
{
    const u64 us = ns / 1000ull;
    const u64 whole = us / 1000ull;
    const u64 frac = (us % 1000ull) / 10ull;

    pos = appendUint(pDst, pos, cap, whole);
    pos = appendStr(pDst, pos, cap, ".");
    if (frac < 10ull)
    {
        pos = appendStr(pDst, pos, cap, "0");
    }
    return appendUint(pDst, pos, cap, frac);
}

// Reinterpret mapped GPU heap bytes as typed ABI structs.
static GpuDebugTextParams *asParamsPtr(u8 *pBytes)
{
    return reinterpret_cast<GpuDebugTextParams*>(pBytes);
}

static GpuDebugTextGlyph *asGlyphsPtr(u8 *pBytes)
{
    return reinterpret_cast<GpuDebugTextGlyph*>(pBytes);
}

static u64 *asFontPtr(u8 *pBytes)
{
    return reinterpret_cast<u64*>(pBytes);
}

static void pushGlyph(DebugOverlay *pOverlay, const GpuDebugTextGlyph &glyph)
{
    if (pOverlay->glyphCount >= DebugOverlayMaxGlyphs)
    {
        return;
    }

    GfxGpuHeap *pHeap = &pOverlay->frameHeaps[pOverlay->activeFrameSlot];
    GpuDebugTextGlyph *pGlyphs = asGlyphsPtr(pHeap->pCpu + sizeof(GpuDebugTextParams));
    pGlyphs[pOverlay->glyphCount] = glyph;
    pOverlay->glyphCount += 1u;
}

static GfxPso *createOverlayPso(GfxDevice *pDevice, const GfxShaderStage *pVertexShader,
                                const GfxShaderStage *pFragmentShader, GfxFormat colorFormat)
{
    GfxColorTargetDesc colorTarget{};
    colorTarget.format = colorFormat;
    colorTarget.writeMask = 0x0Fu;
    colorTarget.alphaBlend = true;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.vertex = *pVertexShader;
    psoDesc.fragment = *pFragmentShader;
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthMode = GfxDepthMode::Disabled;
    psoDesc.cullMode = GfxCullMode::None;
    return gfxCreateGraphicsPso(pDevice, &psoDesc);
}

bool debugOverlayCreate(GfxDevice *pDevice,
                        const GfxShaderStage *pVertexShader,
                        const GfxShaderStage *pFragmentShader,
                        GfxFormat colorFormat,
                        DebugOverlay *pOutOverlay)
{
    if ((pDevice == nullptr) || (pVertexShader == nullptr) || (pFragmentShader == nullptr) || (pOutOverlay == nullptr))
    {
        return false;
    }

    pOutOverlay->pDevice = pDevice;
    pOutOverlay->pPso = createOverlayPso(pDevice, pVertexShader, pFragmentShader, colorFormat);
    if (pOutOverlay->pPso == nullptr)
    {
        debugOverlayDestroy(pOutOverlay);
        return false;
    }

    pOutOverlay->fontHeap = gfxCreateGpuHeap(pDevice, sizeof(FontGlyphs8x8), GfxMemoryType::CpuVisible);
    if ((pOutOverlay->fontHeap.pCpu == nullptr) || (pOutOverlay->fontHeap.gpuAddress == 0u))
    {
        debugOverlayDestroy(pOutOverlay);
        return false;
    }

    u64 *pDstFont = asFontPtr(pOutOverlay->fontHeap.pCpu);
    for (u32 i = 0u; i < FontGlyphCount; i += 1u)
    {
        pDstFont[i] = FontGlyphs8x8[i];
    }

    for (u32 i = 0u; i < DebugOverlayFrameSlots; i += 1u)
    {
        pOutOverlay->frameHeaps[i] = gfxCreateGpuHeap(pDevice, FrameHeapSizeBytes, GfxMemoryType::CpuVisible);
        if ((pOutOverlay->frameHeaps[i].pCpu == nullptr) || (pOutOverlay->frameHeaps[i].gpuAddress == 0u))
        {
            debugOverlayDestroy(pOutOverlay);
            return false;
        }
    }

    return true;
}

bool debugOverlaySetShaders(DebugOverlay *pOverlay,
                            const GfxShaderStage *pVertexShader,
                            const GfxShaderStage *pFragmentShader,
                            GfxFormat colorFormat)
{
    if ((pOverlay == nullptr) || (pVertexShader == nullptr) || (pFragmentShader == nullptr))
    {
        return false;
    }

    GfxPso *pNewPso = createOverlayPso(pOverlay->pDevice, pVertexShader, pFragmentShader, colorFormat);
    if (pNewPso == nullptr)
    {
        return false;
    }

    gfxDestroyPso(pOverlay->pPso);
    pOverlay->pPso = pNewPso;
    return true;
}

void debugOverlayDestroy(DebugOverlay *pOverlay)
{
    if (pOverlay == nullptr)
    {
        return;
    }

    for (u32 i = 0u; i < DebugOverlayFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pOverlay->frameHeaps[i]);
    }

    gfxDestroyGpuHeap(&pOverlay->fontHeap);

    if (pOverlay->pPso != nullptr)
    {
        gfxDestroyPso(pOverlay->pPso);
        pOverlay->pPso = nullptr;
    }

    pOverlay->pDevice = nullptr;
    pOverlay->glyphCount = 0u;
}

void debugOverlayBeginFrame(DebugOverlay *pOverlay, u32 frameSlot, glm::uvec2 screenExtent)
{
    if (pOverlay == nullptr)
    {
        return;
    }

    pOverlay->activeFrameSlot = frameSlot % DebugOverlayFrameSlots;
    pOverlay->glyphCount = 0u;
    pOverlay->screenExtent = glm::vec2(
        static_cast<f32>((screenExtent.x == 0u) ? 1u : screenExtent.x),
        static_cast<f32>((screenExtent.y == 0u) ? 1u : screenExtent.y)
    );
}

void debugOverlayAddRect(DebugOverlay *pOverlay, glm::vec2 pos, glm::vec2 size, u32 colorRgba)
{
    if (pOverlay == nullptr)
    {
        return;
    }

    GpuDebugTextGlyph glyph{};
    glyph.posX = pos.x;
    glyph.posY = pos.y;
    glyph.sizeX = size.x;
    glyph.sizeY = size.y;
    glyph.glyphIndex = SolidRectGlyphIndex;
    glyph.colorRgba = colorRgba;
    pushGlyph(pOverlay, glyph);
}

void debugOverlayAddText(DebugOverlay *pOverlay, glm::vec2 pos, f32 scale, u32 colorRgba, const char *pText)
{
    if ((pOverlay == nullptr) || (pText == nullptr))
    {
        return;
    }

    const f32 glyphSize = 8.0f * scale;
    glm::vec2 cursor = pos;

    u32 index = 0u;
    while (pText[index] != '\0')
    {
        const u8 ch = static_cast<u8>(pText[index]);
        index += 1u;

        if (ch == '\n')
        {
            cursor.x = pos.x;
            cursor.y += glyphSize + (2.0f * scale);
            continue;
        }

        if ((ch < FirstAsciiChar) || (ch > LastAsciiChar))
        {
            cursor.x += glyphSize;
            continue;
        }

        if (ch != ' ')
        {
            GpuDebugTextGlyph glyph{};
            glyph.posX = cursor.x;
            glyph.posY = cursor.y;
            glyph.sizeX = glyphSize;
            glyph.sizeY = glyphSize;
            glyph.glyphIndex = static_cast<u32>(ch - FirstAsciiChar);
            glyph.colorRgba = colorRgba;
            pushGlyph(pOverlay, glyph);
        }

        cursor.x += glyphSize;
    }
}

void debugOverlayAddMetrics(DebugOverlay *pOverlay, const DebugOverlayMetrics *pMetrics)
{
    if ((pOverlay == nullptr) || (pMetrics == nullptr))
    {
        return;
    }

    char gpuValue[96];
    gpuValue[0] = '\0';
    appendStr(gpuValue, 0u, ARRAY_COUNT(gpuValue),
              (pMetrics->pGpuName != nullptr) ? pMetrics->pGpuName : "Unknown GPU");

    char fpsValue[32];
    fpsValue[0] = '\0';
    appendUint(fpsValue, 0u, ARRAY_COUNT(fpsValue), pMetrics->fps);

    char frameValue[32];
    frameValue[0] = '\0';
    u32 pos = appendMsFromNs(frameValue, 0u, ARRAY_COUNT(frameValue), pMetrics->frameIntervalNs);
    appendStr(frameValue, pos, ARRAY_COUNT(frameValue), " ms");

    char cpuValue[32];
    cpuValue[0] = '\0';
    pos = appendMsFromNs(cpuValue, 0u, ARRAY_COUNT(cpuValue), pMetrics->cpuWorkNs);
    appendStr(cpuValue, pos, ARRAY_COUNT(cpuValue), " ms");

    char gpuTimeValue[32];
    gpuTimeValue[0] = '\0';
    if (pMetrics->gpuFrameNs > 0u)
    {
        pos = appendMsFromNs(gpuTimeValue, 0u, ARRAY_COUNT(gpuTimeValue), pMetrics->gpuFrameNs);
        appendStr(gpuTimeValue, pos, ARRAY_COUNT(gpuTimeValue), " ms");
    }
    else
    {
        appendStr(gpuTimeValue, 0u, ARRAY_COUNT(gpuTimeValue), "n/a");
    }

    char resolutionValue[32];
    resolutionValue[0] = '\0';
    pos = appendUint(resolutionValue, 0u, ARRAY_COUNT(resolutionValue), static_cast<u64>(pMetrics->extent.x));
    pos = appendStr(resolutionValue, pos, ARRAY_COUNT(resolutionValue), "x");
    appendUint(resolutionValue, pos, ARRAY_COUNT(resolutionValue), static_cast<u64>(pMetrics->extent.y));

    char modeValue[32];
    modeValue[0] = '\0';
    appendStr(modeValue, 0u, ARRAY_COUNT(modeValue),
              (pMetrics->pPresentMode != nullptr) ? pMetrics->pPresentMode : "VSYNC");

    char imageCountValue[32];
    imageCountValue[0] = '\0';
    appendUint(imageCountValue, 0u, ARRAY_COUNT(imageCountValue), static_cast<u64>(pMetrics->swapchainImageCount));

    char frameIndexValue[32];
    frameIndexValue[0] = '\0';
    appendUint(frameIndexValue, 0u, ARRAY_COUNT(frameIndexValue), pMetrics->frameIndex);

    char clusterValue[32];
    clusterValue[0] = '\0';
    u32 clusterLength = appendUint(clusterValue, 0u, ARRAY_COUNT(clusterValue),
                                   static_cast<u64>(pMetrics->visibleClusterCount));
    clusterLength = appendStr(clusterValue, clusterLength, ARRAY_COUNT(clusterValue), "/");
    appendUint(clusterValue, clusterLength, ARRAY_COUNT(clusterValue), static_cast<u64>(pMetrics->totalClusterCount));

    // Colors are packed 0xAABBGGRR.
    const u32 bgColor = 0xC818120Cu;
    const u32 greenKeyColor = 0xFF00FF00u;   // #00FF00
    const u32 magentaKeyColor = 0xFFFF00FFu; // #FF00FF
    const u32 valueColor = 0xFFF2ECE6u;

    struct MetricRow
    {
        const char *pKey;
        const char *pValue;
        u32 keyColor;
    };

    const MetricRow rows[] =
    {
        { "DEVICE: ", gpuValue, greenKeyColor },
        { "FPS: ", fpsValue, greenKeyColor },
        { "FRAME: ", frameValue, magentaKeyColor },
        { "CPU: ", cpuValue, greenKeyColor },
        { "GPU: ", gpuTimeValue, magentaKeyColor },
        { "CLUSTERS: ", clusterValue, magentaKeyColor },
        { "RES: ", resolutionValue, greenKeyColor },
        { "MODE: ", modeValue, greenKeyColor },
        { "SWP: ", imageCountValue, greenKeyColor },
        { "FRM: ", frameIndexValue, greenKeyColor }
    };
    const u32 rowCount = ARRAY_COUNT(rows);

    usize maxLineLength = 0u;
    for (u32 i = 0u; i < rowCount; i += 1u)
    {
        const usize lineLength = stringLength(rows[i].pKey) + stringLength(rows[i].pValue);
        if (lineLength > maxLineLength)
        {
            maxLineLength = lineLength;
        }
    }

    const f32 scale = 2.0f;
    const f32 charAdvance = 8.0f * scale;
    const f32 lineStep = 10.0f * scale;
    const glm::vec2 pad(12.0f, 10.0f);
    const glm::vec2 origin(16.0f, 16.0f);

    const glm::vec2 boxSize(
        (static_cast<f32>(maxLineLength) * charAdvance) + (pad.x * 2.0f),
        (static_cast<f32>(rowCount) * lineStep) + (pad.y * 2.0f) - (2.0f * scale)
    );

    debugOverlayAddRect(pOverlay, origin, boxSize, bgColor);

    glm::vec2 textPos = origin + pad;
    for (u32 i = 0u; i < rowCount; i += 1u)
    {
        const usize keyLength = stringLength(rows[i].pKey);
        debugOverlayAddText(pOverlay, textPos, scale, rows[i].keyColor, rows[i].pKey);
        debugOverlayAddText(pOverlay, glm::vec2(textPos.x + (static_cast<f32>(keyLength) * charAdvance), textPos.y),
                            scale, valueColor, rows[i].pValue);
        textPos.y += lineStep;
    }

    const MetricRow hints[] =
    {
        { "ORBIT: ", "DRAG", greenKeyColor },
        { "PAN: ", "RIGHT DRAG", greenKeyColor },
        { "ZOOM: ", "SCROLL", greenKeyColor },
        { "RESET VIEW: ", "R", greenKeyColor },
        { "SHADING: ", "M", greenKeyColor },
        { "DEBUG TEXT: ", "F1", greenKeyColor },
        { "DEBUG UI: ", "F2", greenKeyColor },
        { "PRESENT MODE: ", "V", greenKeyColor },
        { "QUIT: ", "ESC", greenKeyColor }
    };
    const u32 hintCount = ARRAY_COUNT(hints);
    const glm::vec2 hintPad(16.0f, 8.0f);
    const f32 hintGapX = 3.0f * charAdvance;
    const f32 barHeight = charAdvance + (hintPad.y * 2.0f);
    const f32 barTop = pOverlay->screenExtent.y - barHeight;

    debugOverlayAddRect(pOverlay, glm::vec2(0.0f, barTop), glm::vec2(pOverlay->screenExtent.x, barHeight), bgColor);

    glm::vec2 hintPos(hintPad.x, barTop + hintPad.y);
    for (u32 i = 0u; i < hintCount; i += 1u)
    {
        const usize keyLength = stringLength(hints[i].pKey);
        const usize valueLength = stringLength(hints[i].pValue);
        debugOverlayAddText(pOverlay, hintPos, scale, hints[i].keyColor, hints[i].pKey);
        hintPos.x += static_cast<f32>(keyLength) * charAdvance;
        debugOverlayAddText(pOverlay, hintPos, scale, valueColor, hints[i].pValue);
        hintPos.x += (static_cast<f32>(valueLength) * charAdvance) + hintGapX;
    }
}

void debugOverlayDraw(DebugOverlay *pOverlay, GfxCommandBuffer *pCommands)
{
    if ((pOverlay == nullptr) || (pCommands == nullptr) || (pOverlay->pPso == nullptr) || (pOverlay->glyphCount == 0u))
    {
        return;
    }

    GfxGpuHeap *pHeap = &pOverlay->frameHeaps[pOverlay->activeFrameSlot];
    GpuDebugTextParams *pParams = asParamsPtr(pHeap->pCpu);
    pParams->fontBda = pOverlay->fontHeap.gpuAddress;
    pParams->glyphsBda = pHeap->gpuAddress + sizeof(GpuDebugTextParams);
    pParams->screenWidth = pOverlay->screenExtent.x;
    pParams->screenHeight = pOverlay->screenExtent.y;
    pParams->glyphCount = pOverlay->glyphCount;
    pParams->pad0 = 0u;

    gfxBindPso(pCommands, pOverlay->pPso);
    gfxDraw(pCommands, pHeap->gpuAddress, 6u, pOverlay->glyphCount, 0u, 0u);
}

#endif
