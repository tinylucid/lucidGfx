#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>


constexpr u32 ShadowProbeFrameSlots = 2u;

enum class ShadowMapKind : u32
{
    Lamps = 0u,
    Sun = 1u
};

// Questions for the next frame. All of them are optional.
struct ShadowProbeRequest
{
    glm::dvec3 receiverPosition;
    glm::vec3 receiverNormal;
    glm::uvec2 pixel;
    glm::uvec2 mapTexel;
    ShadowMapKind map;
    bool hasReceiver; // Probes a fixed point, and ignores the pixel.
    bool hasPixel;    // Probes the surface behind a pixel.
    bool hasMapTexel;
    bool needsSunRange; // Heights in the sun map.
};

struct ShadowProbeResult
{
    ShadowProbeRequest request;
    glm::dvec3 cameraPosition; // That positions in the data are relative to.
    GpuShadowProbeResult data;
    bool isValid;
};

// Asks the shaders what they know about shadows, for the debug UI. They run the code of the shading pass, so the
// answers always match the image. Costs nothing while there are no questions.
struct ShadowProbe
{
    DISALLOW_COPY_AND_MOVE(ShadowProbe);

    ShadowProbe() = default;

    GfxDevice *pDevice = nullptr;
    GfxPso *pPso = nullptr;
    GfxGpuHeap paramsHeaps[ShadowProbeFrameSlots]{};
    GfxGpuHeap readbackHeaps[ShadowProbeFrameSlots]{};
    GfxGpuHeap resultHeap{};
    ShadowProbeRequest requests[ShadowProbeFrameSlots]{};
    glm::dvec3 cameraPositions[ShadowProbeFrameSlots]{};
    bool isPending[ShadowProbeFrameSlots]{};
};

struct ShadowProbeDrawDesc
{
    const ShadowProbeRequest *pRequest;
    glm::dvec3 cameraPosition;
    u64 meshPassParamsAddress; // GpuMeshPassParams of this frame.
    const GfxRenderView *pLampAtlas; // Null without shadows.
    const GfxRenderView *pSunAtlas;
};

[[nodiscard]] bool shadowProbeCreate(GfxDevice *pDevice, const GfxShaderStage *pShader, ShadowProbe *pOutProbe);
void shadowProbeDestroy(ShadowProbe *pProbe);
// Keeps the current shader on failure. The GPU must have finished all frames that used the probe.
[[nodiscard]] bool shadowProbeSetShader(ShadowProbe *pProbe, const GfxShaderStage *pShader);

// Waits for everything that has been drawn into the visibility buffer and the shadow maps.
void shadowProbeRecord(ShadowProbe *pProbe, GfxCommandBuffer *pCommands, u32 frameSlot,
                       const ShadowProbeDrawDesc *pDesc);
// Answer of the last frame of the slot, which the GPU must have finished. Not valid if nothing was asked.
[[nodiscard]] ShadowProbeResult shadowProbeRead(ShadowProbe *pProbe, u32 frameSlot);
