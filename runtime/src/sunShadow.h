#pragma once

#include "runtime/src/gfx.h"
#include "runtime/src/shadowPass.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>


constexpr u32 SunShadowFrameSlots = 2u;

enum class SunShadowUpdate : u32
{
    WhenNeeded = 0u,
    EveryFrame = 1u, // Makes the edges of shadows crawl.
    Never = 2u,      // Keeps the hull wherever the camera goes, to look at it from outside.
    Count = 3u
};

// What made the last rendering of the map necessary.
enum class SunShadowReason : u32
{
    None = 0u,
    NewScene = 1u, // Or new shaders.
    NewSettings = 2u,
    Requested = 3u,
    SunMoved = 4u,
    CameraMoved = 5u,
    CameraTurned = 6u,
    EveryFrame = 7u,
    Count = 8u
};

struct SunShadowSettings
{
    SunShadowUpdate update = SunShadowUpdate::WhenNeeded;
    u32 atlasSize = 8192u;
    // A wider hull is kept for longer, but spreads the texels over more of the scene.
    f32 hullWidening = 1.5f;
    f32 maxMoveDistance = 1.0f; // In meters. The hull also starts this far behind the camera.
    f32 warpDistance = 6.0f; // From where the sides of the hull meet to its near plane, in meters.
    f32 equalShare = 0.25f; // Of the atlas, split equally. Each plane gets the rest by how much of the view it covers.

    // Only matter while shading, so changing them keeps the map.
    f32 bias = 0.001f; // In world units, on top of the LOD errors.
    u32 kernelSize = 3u; // 1, 3 or 5 texels per axis.
    f32 fadeAngle = 6.0f; // In degrees. Fades out light that hits surfaces at less, as their shadows leak.
};

struct SunShadowSceneDesc
{
    glm::dvec3 boundsCenter; // Of everything that casts or receives shadows.
    f64 boundsRadius;
    u32 cullTaskCount;
    u32 binClusterCounts[GpuShadowBinCount]; // Of all LODs.
};

struct SunShadowView
{
    glm::dvec3 cameraPosition;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    glm::vec3 sunDirection; // Towards the sun.
};

// Like GpuSunShadowFace, but for positions relative to the camera that the hull was built for.
struct SunShadowFace
{
    glm::dmat4 clipRows; // One row per column.
    glm::dvec4 exitDistance;
    glm::dvec4 tile;
    u32 plane; // Right, left, bottom, top or near.
};

// A view frustum that is wider than that of the camera and starts behind it. Its sides meet further back, so that the
// near plane has a size. This limits how much finer the shadow map is up close.
struct SunShadowHull
{
    glm::dvec3 cameraPosition;
    glm::dvec3 right; // Unit vectors.
    glm::dvec3 down;
    glm::dvec3 forward;
    f64 tanHalfWidth;
    f64 tanHalfHeight;
    f64 length; // From its near plane to its end, behind the scene.
    glm::vec3 sunDirection;
    SunShadowFace faces[GpuSunShadowMaxFaces];
    u32 faceCount;
};

// Shadow map of the sun, projected along the sunlight onto the planes of the hull where it leaves. Two to four planes
// are in use at a time. They share one atlas without seams, as every ray of light belongs to one plane only. Based on
// the idea of "Crosslight Hull" (https://firstfinal.studio/media/demos/crosslight-hull/index.html).
//
// The texels follow the camera, so rendering the map every frame makes the edges of shadows crawl. It is kept instead
// until the camera leaves the hull.
struct SunShadow
{
    DISALLOW_COPY_AND_MOVE(SunShadow);

    SunShadow() = default;

    GfxDevice *pDevice = nullptr;
    ShadowPassPsos psos{};
    GfxGpuHeap paramsHeaps[SunShadowFrameSlots]{};
    GfxGpuHeap drawArgsHeap{};
    GfxGpuHeap clusterHeap{};
    GfxRenderView *pAtlas = nullptr;
    SunShadowSceneDesc scene{};
    SunShadowSettings settings{};
    SunShadowHull hull{};
    SunShadowReason reason = SunShadowReason::None;
    u32 renderCount = 0u;
    bool hasScene = false;
    bool isValid = false; // The atlas shows the current scene from the hull.
    bool hasAtlasFailed = false; // Until another size is chosen.
};

[[nodiscard]] bool sunShadowCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, SunShadow *pOutShadow);
void sunShadowDestroy(SunShadow *pShadow);

// The GPU must have finished all frames that used the shadow map before any of these calls. They invalidate it.
// Keeps the current shaders on failure.
[[nodiscard]] bool sunShadowSetShaders(SunShadow *pShadow, const ShadowPassShaders *pShaders);
// Null if there is nothing to cast shadows. There are no shadows on failure, either.
[[nodiscard]] bool sunShadowSetScene(SunShadow *pShadow, const SunShadowSceneDesc *pDesc);
// Keeps the map if it does not depend on what has changed.
void sunShadowSetSettings(SunShadow *pShadow, const SunShadowSettings *pSettings);
void sunShadowInvalidate(SunShadow *pShadow);

// Chooses a new hull if the view has left the current one, and writes the parameters of this frame. Returns the address
// of its GpuSunShadowParams, or 0 if there are no shadows. meshPassParamsAddress is a GpuMeshPassParams that holds the
// instances of this frame.
[[nodiscard]] u64 sunShadowUpdate(SunShadow *pShadow, GfxCommandBuffer *pCommands, const SunShadowView *pView,
                                  u32 frameSlot, u64 meshPassParamsAddress);
// Depth in the map * w * this is the height above the far end of the scene, towards the sun.
[[nodiscard]] f64 sunShadowGetMetersPerDepth(const SunShadow &shadow);
// How much of the way out of the hull the camera has gone, for moving and turning. The hull is replaced above 1.
[[nodiscard]] glm::dvec2 sunShadowGetUsage(const SunShadow &shadow, const SunShadowView &view);
// Renders the map. Only needed if it is not valid after an update.
void sunShadowRender(SunShadow *pShadow, GfxCommandBuffer *pCommands, u32 frameSlot);
