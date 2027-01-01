#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/vec2.hpp>


struct ShadowPassShaders
{
    GfxShaderStage cull;
    GfxShaderStage depthMesh;
    GfxShaderStage maskedMesh;
    GfxShaderStage maskedFragment;
};

struct ShadowPassPsos
{
    GfxPso *pCull;
    GfxPso *pDepth;
    GfxPso *pMasked;
};

struct ShadowPassSceneDesc
{
    u32 lightCount;
    u32 cullTaskCount;
    u32 binClusterCounts[GpuShadowBinCount]; // Of all LODs.
};

// Cube shadow maps of the local lights, all in one atlas. They are rendered once, one light after the other: a compute
// pass finds the clusters for each face, and indirect mesh draws write their depth.
struct ShadowPass
{
    DISALLOW_COPY_AND_MOVE(ShadowPass);

    ShadowPass() = default;

    GfxDevice *pDevice = nullptr;
    ShadowPassPsos psos{};
    GfxGpuHeap paramsHeap{};   // Parameters and initial draw arguments of every light.
    GfxGpuHeap drawArgsHeap{};
    GfxGpuHeap clusterHeap{};  // Reused by every light.
    GfxRenderView *pAtlas = nullptr;
    glm::uvec2 atlasExtent{ 0u, 0u };
    u32 faceSize = 0u;
    ShadowPassSceneDesc scene{};
    bool isValid = false; // The atlas shows the current scene.
};

[[nodiscard]] bool shadowPassCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, ShadowPass *pOutPass);
void shadowPassDestroy(ShadowPass *pPass);

// The GPU must have finished all frames that used the pass before any of these calls. They invalidate the shadow maps.
// Keeps the current shaders on failure.
[[nodiscard]] bool shadowPassSetShaders(ShadowPass *pPass, const ShadowPassShaders *pShaders);
// Without lights, the pass does nothing. On failure, too.
[[nodiscard]] bool shadowPassSetScene(ShadowPass *pPass, const ShadowPassSceneDesc *pDesc);

// Creates the atlas if the scene needs one. Call before the parameters of the mesh pass are written, as they refer to
// it. Returns false if there are no shadows.
[[nodiscard]] bool shadowPassPrepare(ShadowPass *pPass, GfxCommandBuffer *pCommands);
// Renders all shadow maps. meshPassParamsAddress is a GpuMeshPassParams with the instances and lights of this frame.
void shadowPassRender(ShadowPass *pPass, GfxCommandBuffer *pCommands, u64 meshPassParamsAddress);
