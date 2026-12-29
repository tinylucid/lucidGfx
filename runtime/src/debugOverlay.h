#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"


static constexpr u32 DebugOverlayMaxGlyphs = 512u;
static constexpr u32 DebugOverlayFrameSlots = 2u;

struct DebugOverlayMetrics
{
    const char *pGpuName;
    u64 fps;
    u64 frameIntervalNs;
    u64 cpuWorkNs;
    u64 gpuFrameNs;
    u64 frameIndex;
    u32 width;
    u32 height;
    u32 swapchainImageCount;
    const char *pPresentMode;
};

struct DebugOverlay
{
    DISALLOW_COPY_AND_MOVE(DebugOverlay);

    DebugOverlay() = default;

    GfxDevice *pDevice = nullptr;
    GfxPso *pPso = nullptr;
    GfxGpuHeap fontHeap{};
    GfxGpuHeap frameHeaps[DebugOverlayFrameSlots];
    u32 activeFrameSlot = 0u;
    u32 glyphCount = 0u;
    f32 screenWidth = 3840.0f;
    f32 screenHeight = 2160.0f;
};

[[nodiscard]] bool debugOverlayCreate(GfxDevice *pDevice,
                                      const u8 *pVertBlob, u64 vertSizeBytes,
                                      const u8 *pFragBlob, u64 fragSizeBytes,
                                      GfxFormat colorFormat,
                                      DebugOverlay *pOutOverlay);
void debugOverlayDestroy(DebugOverlay *pOverlay);

void debugOverlayBeginFrame(DebugOverlay *pOverlay, u32 frameSlot, u32 screenWidth, u32 screenHeight);
void debugOverlayAddRect(DebugOverlay *pOverlay, f32 posX, f32 posY, f32 width, f32 height, u32 colorRgba);
void debugOverlayAddText(DebugOverlay *pOverlay, f32 posX, f32 posY, f32 scale, u32 colorRgba, const char *pText);
void debugOverlayAddMetrics(DebugOverlay *pOverlay, const DebugOverlayMetrics *pMetrics);
void debugOverlayDraw(DebugOverlay *pOverlay, GfxCommandBuffer *pCommands);
