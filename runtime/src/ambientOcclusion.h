#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>


constexpr u32 AmbientOcclusionFrameSlots = 2u;

enum class AmbientOcclusionQuality : u32
{
    Samples8 = 0u,
    Samples16 = 1u,
    Count = 2u
};

struct AmbientOcclusionSettings
{
    bool isEnabled = true;
    AmbientOcclusionQuality quality = AmbientOcclusionQuality::Samples16;
    bool hasHistory = true; // Blends with earlier frames. Without, the occlusion flickers in motion.
    f32 radius = 2.0f; // In meters. Anything farther away does not occlude.
};

struct AmbientOcclusionShaders
{
    GfxShaderStage surface;
    GfxShaderStage traces[static_cast<u32>(AmbientOcclusionQuality::Count)];
    GfxShaderStage filter;
    GfxShaderStage upsample;
};

struct AmbientOcclusionPsos
{
    GfxPso *pSurface;
    GfxPso *pTraces[static_cast<u32>(AmbientOcclusionQuality::Count)];
    GfxPso *pFilter;
    GfxPso *pUpsample;
};

// How much of the sky each pixel sees, from the depth and the normals on screen. The noise repeats every 16x16
// texels. Averaging as many removes most of it, and a history of its own the rest.
struct AmbientOcclusion
{
    DISALLOW_COPY_AND_MOVE(AmbientOcclusion);

    AmbientOcclusion() = default;

    GfxDevice *pDevice = nullptr;
    AmbientOcclusionPsos psos{};
    GfxGpuHeap paramsHeaps[AmbientOcclusionFrameSlots]{};
    GfxGpuHeap occluderTableHeap{};
    GfxRenderView *pNormals = nullptr;
    GfxRenderView *pSurfaces = nullptr; // Linear depth and coarse normals, with mips.
    GfxRenderView *pTraced = nullptr; // At half the resolution, like the results.
    GfxRenderView *pResults[2]{}; // Of the last two frames.
    GfxRenderView *pOutput = nullptr;
    glm::uvec2 extent{ 0u };
    u32 surfaceMipCount = 0u;

    u32 resultIndex = 0u; // Of the last frame.
    u32 frameIndex = 0u;
    bool isHistoryValid = false;
    glm::mat4 previousRelativeToClip{ 1.0f };
    glm::dvec3 previousCameraPosition{ 0.0 };
};

struct AmbientOcclusionDrawDesc
{
    AmbientOcclusionSettings settings;
    glm::mat4 relativeToClip;
    glm::dvec3 cameraPosition;
    u64 meshPassParamsAddress; // GpuMeshPassParams of this frame.
    const GfxRenderView *pVisibility;
    const GfxRenderView *pDepth;
};

[[nodiscard]] bool ambientOcclusionCreate(GfxDevice *pDevice, const AmbientOcclusionShaders *pShaders,
                                          AmbientOcclusion *pOutOcclusion);
void ambientOcclusionDestroy(AmbientOcclusion *pOcclusion);
// Keeps the current shaders on failure. The GPU must have finished all frames that used them.
[[nodiscard]] bool ambientOcclusionSetShaders(AmbientOcclusion *pOcclusion, const AmbientOcclusionShaders *pShaders);
// The GPU must have finished all frames that used the previous targets.
[[nodiscard]] bool ambientOcclusionResize(AmbientOcclusion *pOcclusion, GfxCommandBuffer *pCommands,
                                          glm::uvec2 extent);
void ambientOcclusionDestroyTargets(AmbientOcclusion *pOcclusion);

// Waits for the visibility buffer and the depth, and writes pOutput. Frames that skip this must discard the history.
void ambientOcclusionRecord(AmbientOcclusion *pOcclusion, GfxCommandBuffer *pCommands, u32 frameSlot,
                            const AmbientOcclusionDrawDesc *pDesc);
void ambientOcclusionDiscardHistory(AmbientOcclusion *pOcclusion);
