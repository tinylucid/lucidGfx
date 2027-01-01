#pragma once

#include "runtime/src/ambientOcclusion.h"
#include "runtime/src/arena.h"
#include "runtime/src/framePass.h"
#include "runtime/src/gfx.h"
#include "runtime/src/shadowPass.h"
#include "runtime/src/shadowProbe.h"
#include "runtime/src/sunShadow.h"
#include "runtime/src/texturePak.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>


constexpr u32 MeshPassFrameSlots = 2u;
constexpr u32 MeshPassMaxFiles = 8u;
constexpr u32 MeshPassMaxMeshes = 4096u;
constexpr u32 MeshPassMaxInstances = 16384u;
constexpr u32 MeshPassMaxCullTasks = 65535u; // Largest dispatch that every device supports.
constexpr u32 MeshPassMaxVisibleClusters = 1u << 20u;
constexpr u32 MeshPassMaxMaterials = 1024u;
constexpr u32 MeshPassMaxLights = 1024u;

struct MeshPassInstance
{
    glm::dvec3 position;
    glm::mat3 rotation;
    f32 scale;
    u32 meshIndex;
    u32 materialIndex;
    u32 flags; // GpuInstanceFlag*
    u32 cullBin; // GpuCullBin*
};

struct MeshPassScene
{
    glm::dvec3 boundsCenter;
    f32 boundsRadius;
    bool hasCamera;
    glm::dvec3 cameraPosition;
    glm::vec3 cameraBackward;
};

// To add another technique, add it here and to the names in debugUi.cpp, with its settings below. meshPass.cpp decides
// by it which targets and passes it needs.
enum class AntiAliasingMode : u32
{
    None = 0u,
    Msaa = 1u, // Of the visibility buffer. Shades every surface of a pixel once, and needs no history.
    Count = 2u
};

struct AntiAliasingSettings
{
    AntiAliasingMode mode = AntiAliasingMode::Msaa;
    u32 msaaSampleCount = 4u; // 2, 4 or 8.
    bool shadesTriangles = false; // Otherwise, MSAA shades triangles of the same cluster once.
};

struct MeshPassDrawDesc
{
    glm::dvec3 cameraPosition;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    const MeshPassInstance *pInstances; // Same meshes, materials and count as in meshPassSetInstances.
    u32 shadingMode; // GpuShadingMode*
    f32 lodErrorPixels; // Largest LOD error to accept on screen; 0 draws the source triangles.
    u32 debugPyramidMip; // Shown by GpuShadingModeDepthPyramid.
    f32 sunScale; // Dims the sun and the sky. The exposure follows, down to the brightness of artificial light.
    f32 exposureStops; // On top of that.
    bool isLightCullingEnabled; // Otherwise, every pixel tests all lights, with the same result.
    glm::vec3 sunDirection; // Towards the sun.
    AntiAliasingSettings antiAliasing; // Must need the same targets as in meshPassResize.
    AmbientOcclusionSettings ambientOcclusion;
    u32 inspectedLight; // Shown by the shadow views of local lights.
    const ShadowProbeRequest *pProbeRequest; // Null without any questions.
    bool areLampShadowsEnabled;
    bool isSunShadowEnabled;
    bool isOcclusionEnabled;
    bool isCullingFrozen; // Keeps drawing the clusters of the last frame, wherever the camera goes.
};

struct MeshPassShaders
{
    GfxShaderStage clusterCull;
    GfxShaderStage clusterRetest;
    GfxShaderStage depthPyramid;
    GfxShaderStage visibilityMesh;
    GfxShaderStage visibilityFragment;
    GfxShaderStage maskedMesh;
    GfxShaderStage maskedFragment;
    GfxShaderStage visibilityShade;
    GfxShaderStage transparentFragment;
    GfxShaderStage lightCull;
    ShadowPassShaders shadow;
    ShadowPassShaders sunShadow;
    GfxShaderStage shadowProbe;
    GfxShaderStage msaaDepthPyramid;
    GfxShaderStage msaaMaskedFragment;
    GfxShaderStage msaaShade;
    GfxShaderStage msaaShadeEdges;
    GfxShaderStage msaaTransparentFragment;
    AmbientOcclusionShaders ambientOcclusion;
};

struct MeshPassPsos
{
    GfxPso *pClusterCull;
    GfxPso *pClusterRetest;
    GfxPso *pDepthPyramid;
    GfxPso *pVisibility;
    GfxPso *pMasked;
    GfxPso *pShade;
    GfxPso *pTransparent;
    GfxPso *pMsaaDepthPyramid;
    GfxPso *pMsaaMasked;
    GfxPso *pMsaaShade;
    GfxPso *pMsaaShadeEdges;
    GfxPso *pMsaaTransparent;
    GfxPso *pLightCull;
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
    u32 secondPhaseClusterCount; // Part of clusterCount that last frame's depth had hidden.
    u32 occludedClusterCount;
};

// What the depth pyramid shows. Only valid if the last frame has built it.
struct MeshPassPyramidView
{
    GpuOcclusionView view;
    glm::dvec3 cameraPosition;
    bool isValid;
};

// GPU-driven rendering through a visibility buffer with two-phase occlusion culling:
//   1. Culling runs over a fixed list of tasks, each a run of clusters of one instance. It selects the LOD and appends
//      the clusters that were not hidden in the last frame to a list, and the others to a retest list.
//   2. Indirect mesh draws write cluster and triangle ids plus depth, one for opaque and one for alpha-masked clusters.
//   3. A pyramid of the farthest depths is built.
//   4. The retest list is tested against it, and what is visible after all is appended to the first list.
//   5. More indirect draws add those clusters.
//   6. The first frame of a scene also renders the shadow maps of its lights, which are kept from then on. That of the
//      sun is rendered again whenever the camera has moved or turned too far.
//   7. The view is divided into light clusters, and each one gets a bit mask of the lights that reach it.
//   8. A compute pass shades every pixel from the ids, with the lights of its light cluster.
//   9. Transparent clusters are blended over the image, in no particular order.
// The next frame reuses the pyramid. It lacks the clusters of step 5, which were too few in the Bistro to pay for a
// rebuild. Heavier scenes may change that.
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
    GfxGpuHeap materialHeap{};
    TexturePak textures{};
    ShadowPass shadows{};
    SunShadow sunShadow{};
    ShadowProbe shadowProbe{};
    AmbientOcclusion ambientOcclusion{};
    GfxGpuHeap visibleClusterHeap{};
    GfxGpuHeap retestClusterHeap{};
    GfxGpuHeap cullingStateHeap{};
    GfxGpuHeap pyramidTileHeap{};
    GfxGpuHeap lightMaskHeap{}; // Depends on the targets. Empty without lights.
    GfxGpuHeap edgePixelHeap{}; // The state and the list. Empty without MSAA.
    GfxRenderView *pVisibilityTarget = nullptr;
    GfxRenderView *pDepthTarget = nullptr;
    GfxRenderView *pColorTarget = nullptr;
    GfxRenderView *pDepthPyramid = nullptr; // Null if the targets are too large for it.
    u32 pyramidMipCount = 0u;
    bool hasPyramid = false; // Built by the last frame that was not frozen.
    MeshPassPyramidView pyramidView{};
    glm::uvec2 targetExtent{ 0u, 0u };
    u32 sampleCount = 1u; // Of the visibility and depth targets.
    MeshPassMesh *pMeshes = nullptr;
    AssetPakLight *pLights = nullptr;
    glm::dvec3 sceneCenter{ 0.0 }; // Bounds of a .pak.
    f32 sceneRadius = 0.0f; // 0 without one.
    glm::vec3 sunDirection{ 0.0f }; // Towards the sun, as in the scene.
    glm::vec3 sunIlluminance{ 0.0f };
    MeshPassTotals totals{};
    u32 fileCount = 0u;
    u32 meshCount = 0u;
    u32 instanceCount = 0u;
    u32 lightCount = 0u;
    u32 cullTaskCount = 0u;
    u32 firstClusters[GpuCullBinCount]{}; // Start of every bin in the visible cluster list.
    bool hasClusters[GpuCullBinCount]{};
};

[[nodiscard]] bool meshPassCreate(GfxDevice *pDevice, Arena *pArena, const MeshPassShaders *pShaders,
                                  MeshPass *pOutPass);
void meshPassDestroy(MeshPass *pPass);
// Appends a .meshbin to pPass->pMeshes and uploads it to VRAM. Blocks until the upload has finished.
[[nodiscard]] bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath);
// Does the same for all meshes of a .pak, and loads its lights, materials and textures. Without the texture pak, the
// materials only have their factors. Writes the instances to pOutInstances, which must hold MeshPassMaxInstances. Call
// at most once.
[[nodiscard]] bool meshPassAddScene(MeshPass *pPass, Arena *pArena, const char *pPakPath, const char *pTexturePakPath,
                                    MeshPassInstance *pOutInstances, u32 *pOutInstanceCount,
                                    MeshPassScene *pOutScene);
// Prepares culling for a set of instances. Their transforms may change every frame, but nothing else. Shadows do
// not follow such changes until the next call, and only scenes from a .pak have any. The GPU must have finished all
// frames that used the pass.
[[nodiscard]] bool meshPassSetInstances(MeshPass *pPass, const MeshPassInstance *pInstances, u32 instanceCount);

// The GPU must have finished all frames that used the pass before either of these calls.
// Keeps the current shaders on failure.
[[nodiscard]] bool meshPassSetShaders(MeshPass *pPass, const MeshPassShaders *pShaders);
[[nodiscard]] bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent,
                                  const AntiAliasingSettings *pAntiAliasing);
// Whether the targets fit, or meshPassResize must be called.
[[nodiscard]] bool meshPassHasTargets(const MeshPass *pPass, glm::uvec2 extent,
                                      const AntiAliasingSettings *pAntiAliasing);

// Records the passes from CullFirst to ShadowProbe and returns the shaded linear color target, ready to be blitted.
// Call at most once per frame.
[[nodiscard]] const GfxRenderView *meshPassRender(MeshPass *pPass, FramePassRecorder *pRecorder,
                                                  const MeshPassDrawDesc *pDesc);
// What the last frame of the slot has drawn. The GPU must have finished that frame.
[[nodiscard]] MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot);
