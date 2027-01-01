#pragma once

#include "runtime/src/gfx.h"
#include "runtime/src/shadowPass.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>


constexpr u32 SunShadowFrameSlots = 2u;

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
    SunShadowHull hull{};
    bool hasScene = false;
    bool isValid = false; // The atlas shows the current scene from the hull.
};

[[nodiscard]] bool sunShadowCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, SunShadow *pOutShadow);
void sunShadowDestroy(SunShadow *pShadow);

// The GPU must have finished all frames that used the shadow map before any of these calls. They invalidate it.
// Keeps the current shaders on failure.
[[nodiscard]] bool sunShadowSetShaders(SunShadow *pShadow, const ShadowPassShaders *pShaders);
// Null if there is nothing to cast shadows. There are no shadows on failure, either.
[[nodiscard]] bool sunShadowSetScene(SunShadow *pShadow, const SunShadowSceneDesc *pDesc);

// Chooses a new hull if the view has left the current one, and writes the parameters of this frame. Returns the address
// of its GpuSunShadowParams, or 0 if there are no shadows. meshPassParamsAddress is a GpuMeshPassParams that holds the
// instances of this frame.
[[nodiscard]] u64 sunShadowUpdate(SunShadow *pShadow, GfxCommandBuffer *pCommands, const SunShadowView *pView,
                                  u32 frameSlot, u64 meshPassParamsAddress);
// Renders the map. Only needed if it is not valid after an update.
void sunShadowRender(SunShadow *pShadow, GfxCommandBuffer *pCommands, u32 frameSlot);
