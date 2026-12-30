#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>


constexpr u32 MeshPassFrameSlots = 2u;
constexpr u32 MeshPassMaxMeshes = 8u;
constexpr u32 MeshPassMaxInstances = 8u;
constexpr u32 MeshPassMaxVisibleClusters = 1u << 20u;
constexpr u32 MeshPassTimestampCount = 3u; // After culling, the visibility buffer and shading.

struct MeshPassInstance
{
    glm::dvec3 position;
    glm::mat3 rotation;
    u32 meshIndex;
};

struct MeshPassDrawDesc
{
    glm::dvec3 cameraPosition;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    const MeshPassInstance *pInstances;
    u32 instanceCount;
    u32 frameSlot;
    u32 shadingMode; // GpuShadingMode*
    f32 lodErrorPixels; // Largest LOD error to accept on screen; 0 draws the source triangles.
    u32 firstTimestamp; // MeshPassTimestampCount timestamps of the frame slot are written from here on.
};

struct MeshPassShaders
{
    GfxShaderStage clusterCull;
    GfxShaderStage visibilityMesh;
    GfxShaderStage visibilityFragment;
    GfxShaderStage visibilityShade;
};

struct MeshPassPsos
{
    GfxPso *pClusterCull;
    GfxPso *pVisibility;
    GfxPso *pShade;
};

struct MeshPassMesh
{
    GfxGpuHeap geometryHeap;
    u64 meshDataAddress;
    u32 meshletCount; // Of all LODs.
    u32 sourceTriangleCount;
    u32 lodLevelCount;
    glm::vec3 boundsCenter;
    f32 boundsRadius;
};

struct MeshPassCounters
{
    u32 clusterCount;
    u32 triangleCount;
};

// GPU-driven rendering through a visibility buffer:
//   1. Culling selects the LOD, appends the visible clusters to a list and builds the indirect draw arguments.
//   2. One indirect mesh draw writes cluster and triangle ids plus depth.
//   3. A compute pass shades every pixel from those ids.
struct MeshPass
{
    DISALLOW_COPY_AND_MOVE(MeshPass);

    MeshPass() = default;

    GfxDevice *pDevice = nullptr;
    MeshPassPsos psos{};
    GfxGpuHeap frameHeaps[MeshPassFrameSlots]{};
    GfxGpuHeap meshDataHeap{};
    GfxGpuHeap visibleClusterHeap{};
    GfxRenderView *pVisibilityTarget = nullptr;
    GfxRenderView *pDepthTarget = nullptr;
    GfxRenderView *pColorTarget = nullptr;
    glm::uvec2 targetExtent{ 0u, 0u };
    MeshPassMesh meshes[MeshPassMaxMeshes]{};
    u32 meshCount = 0u;
};

[[nodiscard]] bool meshPassCreate(GfxDevice *pDevice, const MeshPassShaders *pShaders, MeshPass *pOutPass);
void meshPassDestroy(MeshPass *pPass);
// Appends a .meshbin to pPass->meshes and uploads it to VRAM. Blocks until the upload has finished.
[[nodiscard]] bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath);

// The GPU must have finished all frames that used the pass before either of these calls.
// Keeps the current shaders on failure.
[[nodiscard]] bool meshPassSetShaders(MeshPass *pPass, const MeshPassShaders *pShaders);
[[nodiscard]] bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent);

// Records all passes and returns the shaded linear color target, ready to be blitted. Call at most once per frame.
[[nodiscard]] const GfxRenderView *meshPassRender(MeshPass *pPass, GfxCommandBuffer *pCommands,
                                                  const MeshPassDrawDesc *pDesc);
// What the last frame of the slot has drawn. The GPU must have finished that frame.
[[nodiscard]] MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot);
