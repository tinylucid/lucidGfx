#pragma once

#include "runtime/src/arena.h"
#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>


constexpr u32 MeshPassFrameSlots = 2u;
constexpr u32 MeshPassMaxFiles = 8u;
constexpr u32 MeshPassMaxMeshes = 4096u;
constexpr u32 MeshPassMaxInstances = 16384u;
constexpr u32 MeshPassMaxCullTasks = 65535u; // Largest dispatch that every device supports.
constexpr u32 MeshPassMaxVisibleClusters = 1u << 20u;
constexpr u32 MeshPassTimestampCount = 3u; // After culling, the visibility buffer and shading.

struct MeshPassInstance
{
    glm::dvec3 position;
    glm::mat3 rotation;
    f32 scale;
    u32 meshIndex;
    u32 materialIndex;
    u32 flags; // GpuInstanceFlag*
};

struct MeshPassScene
{
    glm::dvec3 boundsCenter;
    f32 boundsRadius;
    bool hasCamera;
    glm::dvec3 cameraPosition;
    glm::vec3 cameraBackward;
};

struct MeshPassDrawDesc
{
    glm::dvec3 cameraPosition;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    const MeshPassInstance *pInstances; // Same meshes, materials and count as in meshPassSetInstances.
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
    u64 meshDataAddress;
    u32 meshletCount; // Of all LODs.
    u32 sourceTriangleCount;
    u32 lodLevelCount;
    glm::vec3 boundsCenter;
    f32 boundsRadius;
};

// Sums over all instances.
struct MeshPassTotals
{
    u32 clusterCount; // Of all LODs.
    u32 lodLevelCount;
    u64 sourceTriangleCount;
};

struct MeshPassCounters
{
    u32 clusterCount;
    u32 triangleCount;
};

// GPU-driven rendering through a visibility buffer:
//   1. Culling runs over a fixed list of tasks, each a run of clusters of one instance. It selects the LOD, appends the
//      visible clusters to a list and builds the indirect draw arguments.
//   2. One indirect mesh draw writes cluster and triangle ids plus depth.
//   3. A compute pass shades every pixel from those ids.
struct MeshPass
{
    DISALLOW_COPY_AND_MOVE(MeshPass);

    MeshPass() = default;

    GfxDevice *pDevice = nullptr;
    MeshPassPsos psos{};
    GfxGpuHeap frameHeaps[MeshPassFrameSlots]{};
    GfxGpuHeap geometryHeaps[MeshPassMaxFiles]{};
    GfxGpuHeap meshDataHeap{};
    GfxGpuHeap cullTaskHeap{};
    GfxGpuHeap visibleClusterHeap{};
    GfxRenderView *pVisibilityTarget = nullptr;
    GfxRenderView *pDepthTarget = nullptr;
    GfxRenderView *pColorTarget = nullptr;
    glm::uvec2 targetExtent{ 0u, 0u };
    MeshPassMesh *pMeshes = nullptr;
    MeshPassTotals totals{};
    u32 fileCount = 0u;
    u32 meshCount = 0u;
    u32 instanceCount = 0u;
    u32 cullTaskCount = 0u;
};

[[nodiscard]] bool meshPassCreate(GfxDevice *pDevice, Arena *pArena, const MeshPassShaders *pShaders,
                                  MeshPass *pOutPass);
void meshPassDestroy(MeshPass *pPass);
// Appends a .meshbin to pPass->pMeshes and uploads it to VRAM. Blocks until the upload has finished.
[[nodiscard]] bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath);
// Does the same for all meshes of a .pak. Writes its instances to pOutInstances, which must hold MeshPassMaxInstances.
[[nodiscard]] bool meshPassAddScene(MeshPass *pPass, const char *pPakPath, MeshPassInstance *pOutInstances,
                                    u32 *pOutInstanceCount, MeshPassScene *pOutScene);
// Prepares culling for a set of instances. Their transforms may change every frame, but nothing else. The GPU must have
// finished all frames that used the pass.
[[nodiscard]] bool meshPassSetInstances(MeshPass *pPass, const MeshPassInstance *pInstances, u32 instanceCount);

// The GPU must have finished all frames that used the pass before either of these calls.
// Keeps the current shaders on failure.
[[nodiscard]] bool meshPassSetShaders(MeshPass *pPass, const MeshPassShaders *pShaders);
[[nodiscard]] bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent);

// Records all passes and returns the shaded linear color target, ready to be blitted. Call at most once per frame.
[[nodiscard]] const GfxRenderView *meshPassRender(MeshPass *pPass, GfxCommandBuffer *pCommands,
                                                  const MeshPassDrawDesc *pDesc);
// What the last frame of the slot has drawn. The GPU must have finished that frame.
[[nodiscard]] MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot);
