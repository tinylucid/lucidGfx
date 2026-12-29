#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"


constexpr u32 DebugOverlayMaxGlyphs = 512u;
constexpr u32 DebugOverlayFrameSlots = 2u;

struct DebugOverlayMetrics
{
    const char *pGpuName;
    u64 fps;
    u64 frameIntervalNs;
    u64 cpuWorkNs;
    u64 gpuFrameNs;
    u64 frameIndex;
    u32 visibleClusterCount;
    u32 totalClusterCount;
    glm::uvec2 extent;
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
    GfxGpuHeap frameHeaps[DebugOverlayFrameSlots]{};
    u32 activeFrameSlot = 0u;
    u32 glyphCount = 0u;
    glm::vec2 screenExtent{ 3840.0f, 2160.0f };
};

[[nodiscard]] bool debugOverlayCreate(GfxDevice *pDevice,
                                      const GfxShaderStage *pVertexShader,
                                      const GfxShaderStage *pFragmentShader,
                                      GfxFormat colorFormat,
                                      DebugOverlay *pOutOverlay);
// Keeps the current shaders on failure. The GPU must have finished all frames that drew the overlay.
[[nodiscard]] bool debugOverlaySetShaders(DebugOverlay *pOverlay,
                                          const GfxShaderStage *pVertexShader,
                                          const GfxShaderStage *pFragmentShader,
                                          GfxFormat colorFormat);
void debugOverlayDestroy(DebugOverlay *pOverlay);

void debugOverlayBeginFrame(DebugOverlay *pOverlay, u32 frameSlot, glm::uvec2 screenExtent);
void debugOverlayAddRect(DebugOverlay *pOverlay, glm::vec2 pos, glm::vec2 size, u32 colorRgba);
void debugOverlayAddText(DebugOverlay *pOverlay, glm::vec2 pos, f32 scale, u32 colorRgba, const char *pText);
void debugOverlayAddMetrics(DebugOverlay *pOverlay, const DebugOverlayMetrics *pMetrics);
void debugOverlayDraw(DebugOverlay *pOverlay, GfxCommandBuffer *pCommands);
