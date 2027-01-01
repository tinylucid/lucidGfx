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

struct ShadowPassSettings
{
    u32 faceSize = 256u; // Texels per axis, with the border. Smaller if the atlas would get too large.
    f32 lodErrorTexels = 0.1f; // Finer than on screen, as the maps are rendered only once.
    f32 nearPlaneShare = 1.0f / 64.0f; // Of the range of a light. Anything closer casts no shadow.

    // Only matter while shading, so changing them keeps the maps.
    f32 bias = 0.001f; // In world units, on top of the LOD errors.
    u32 kernelSize = 3u; // 1, 3 or 5 texels per axis.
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
    ShadowPassSettings settings{};
    u32 renderCount = 0u;
    bool isValid = false; // The atlas shows the current scene.
    bool hasAtlasFailed = false; // Until another size is chosen.
};

[[nodiscard]] bool shadowPassCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, ShadowPass *pOutPass);
void shadowPassDestroy(ShadowPass *pPass);

// The GPU must have finished all frames that used the pass before any of these calls. They invalidate the shadow maps.
// Keeps the current shaders on failure.
[[nodiscard]] bool shadowPassSetShaders(ShadowPass *pPass, const ShadowPassShaders *pShaders);
// Without lights, the pass does nothing. On failure, too.
[[nodiscard]] bool shadowPassSetScene(ShadowPass *pPass, const ShadowPassSceneDesc *pDesc);
// Keeps the maps if they do not depend on what has changed.
void shadowPassSetSettings(ShadowPass *pPass, const ShadowPassSettings *pSettings);
void shadowPassInvalidate(ShadowPass *pPass);

// Creates the atlas if the scene needs one. Call before the parameters of the mesh pass are written, as they refer to
// it. Returns false if there are no shadows.
[[nodiscard]] bool shadowPassPrepare(ShadowPass *pPass, GfxCommandBuffer *pCommands);
// Renders all shadow maps. meshPassParamsAddress is a GpuMeshPassParams with the instances and lights of this frame.
void shadowPassRender(ShadowPass *pPass, GfxCommandBuffer *pCommands, u64 meshPassParamsAddress);
