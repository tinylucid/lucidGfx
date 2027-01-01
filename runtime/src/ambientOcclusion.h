#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>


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

// How much of the sky each pixel sees, from the depth and the normals on screen. Without any history: the noise
// repeats every 16x16 texels, and averaging as many removes it.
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
    GfxRenderView *pTraced = nullptr; // At half the resolution, like the next one.
    GfxRenderView *pFiltered = nullptr;
    GfxRenderView *pOutput = nullptr;
    glm::uvec2 extent{ 0u };
    u32 surfaceMipCount = 0u;
};

struct AmbientOcclusionDrawDesc
{
    AmbientOcclusionSettings settings;
    glm::mat4 relativeToClip;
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

// Waits for the visibility buffer and the depth, and writes pOutput.
void ambientOcclusionRecord(AmbientOcclusion *pOcclusion, GfxCommandBuffer *pCommands, u32 frameSlot,
                            const AmbientOcclusionDrawDesc *pDesc);
