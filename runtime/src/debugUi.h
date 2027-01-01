#pragma once

#include "runtime/src/ambientOcclusion.h"
#include "runtime/src/meshPass.h"
#include "runtime/src/arena.h"
#include "runtime/src/gfx.h"
#include "runtime/src/shadowUi.h"
#include "shared/baseTypes.h"

#include <glm/vec2.hpp>


constexpr u32 DebugUiFrameSlots = 2u;
constexpr u32 DebugUiMaxTextures = 8u;
constexpr u32 DebugUiHistoryLength = 512u;
constexpr u32 DebugUiMaxPasses = 16u;
constexpr u32 DebugUiHeapSizeClassCount = 22u;

struct ImGuiContext;
struct DebugUiFreeBlock;

struct DebugUiInput
{
    glm::uvec2 screenExtent;
    glm::vec2 pointerPos;
    f32 scrollDelta; // Positive scrolls down.
    f32 deltaSeconds;
    bool pointerInside;
    bool leftButtonDown;
    bool middleButtonDown;
    bool rightButtonDown;
};

struct DebugUiPassTime
{
    const char *pName;
    u64 gpuTimeNs;
};

// All times are those of a single frame. The UI keeps their history and averages them itself.
struct DebugUiStats
{
    const char *pGpuName;
    glm::uvec2 screenExtent;
    u64 fps;
    u64 frameIntervalNs;
    u64 cpuWorkNs;
    u64 gpuFrameNs;
    u64 gpuBudgetNs;
    const DebugUiPassTime *pPassTimes;
    u32 passCount; // At most DebugUiMaxPasses are shown.
    u32 visibleClusterCount;
    u32 totalClusterCount; // Of all LODs.
    u32 secondPhaseClusterCount;
    u32 occludedClusterCount;
    u32 renderedTriangleCount;
    u64 sourceTriangleCount;
    u32 lodLevelCount;
    u32 lightCount; // Without the sun.
    u32 textureCount;
    u64 textureSizeBytes;
    const char *const *ppPresentModeNames;
    u32 presentModeCount;
    const ShadowUiInput *pShadows; // Null without a scene, as only those have shadows.
};

// Set to the current values by the caller and changed by the UI.
struct DebugUiSettings
{
    u32 shadingMode; // GpuShadingMode*
    f32 lodErrorPixels;
    u32 presentMode;
    u32 debugPyramidMip;
    f32 sunScale;
    f32 exposureStops;
    bool isLightCullingEnabled;
    bool isOcclusionEnabled;
    bool isCullingFrozen;
    bool isTurntableEnabled;
    bool isCameraResetRequested;
    AntiAliasingSettings antiAliasing;
    AmbientOcclusionSettings ambientOcclusion;
    ShadowUiSettings shadows;
};

// Power-of-two size classes on top of one block of the runtime arena. ImGui stops allocating once its buffers have
// grown.
struct DebugUiHeap
{
    u8 *pBytes;
    u64 usedBytes;
    DebugUiFreeBlock *pFreeBlocks[DebugUiHeapSizeClassCount];
};

// Ring buffers of the times of the last frames, all written at the same index.
struct DebugUiHistory
{
    f32 frameMs[DebugUiHistoryLength];
    f32 cpuMs[DebugUiHistoryLength];
    f32 gpuMs[DebugUiHistoryLength];
    f32 passMs[DebugUiMaxPasses][DebugUiHistoryLength];
    u32 nextIndex;
    u32 count;
};

struct DebugUiTexture
{
    GfxGpuHeap texels;
    glm::uvec2 extent;
};

// Dear ImGui drawn through gfx, as a sidebar on top of the right side of the scene. ImGui supports one context per
// thread, so create at most one DebugUi.
struct DebugUi
{
    DISALLOW_COPY_AND_MOVE(DebugUi);

    DebugUi() = default;

    GfxDevice *pDevice = nullptr;
    GfxPso *pPso = nullptr;
    ImGuiContext *pContext = nullptr;
    DebugUiHeap heap{};
    GfxGpuHeap frameHeaps[DebugUiFrameSlots]{};
    DebugUiTexture textures[DebugUiMaxTextures]{};
    DebugUiHistory history{};
    ShadowUi shadows{};
    f32 scale = 0.0f;
    f32 sidebarWidth = 320.0f; // Before scaling.
    bool isVisible = false;
    bool wantsPointer = false; // The pointer is over the UI or dragging something in it.
};

[[nodiscard]] bool debugUiCreate(GfxDevice *pDevice, Arena *pArena, const GfxShaderStage *pVertexShader,
                                 const GfxShaderStage *pFragmentShader, GfxFormat colorFormat, DebugUi *pOutUi);
// Keeps the current shaders on failure. The GPU must have finished all frames that drew the UI.
[[nodiscard]] bool debugUiSetShaders(DebugUi *pUi, const GfxShaderStage *pVertexShader,
                                     const GfxShaderStage *pFragmentShader, GfxFormat colorFormat);
void debugUiDestroy(DebugUi *pUi);

// Call once per frame in this order. While the UI is hidden, only the times are recorded.
void debugUiBeginFrame(DebugUi *pUi, const DebugUiInput *pInput);
void debugUiBuild(DebugUi *pUi, const DebugUiStats *pStats, DebugUiSettings *pSettings);
// Draws into the current render pass. The GPU must have finished the last frame of the slot.
void debugUiDraw(DebugUi *pUi, GfxCommandBuffer *pCommands, u32 frameSlot);
