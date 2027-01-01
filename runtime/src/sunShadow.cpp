#include "runtime/src/sunShadow.h"
#include "runtime/src/platform.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>


static constexpr GfxFormat AtlasFormat = GfxFormat::D32Float;
static constexpr f64 TileStepTexels = 64.0;
static constexpr f64 BoundsMargin = 1.05;
static constexpr f64 MinExitCosine = 0.0001;
static constexpr f64 NeverExits = 1.0e9;

// Points in the view that measure how much of it each plane covers.
static constexpr f64 SampleDepths[] = { 3.0, 6.0, 10.0, 16.0, 26.0, 42.0 };
static constexpr u32 SampleColumns = 15u;
static constexpr u32 SampleRows = 9u;

struct FrameConstants
{
    GpuSunShadowParams params;
    GpuSunShadowDrawParams drawParams[GpuShadowBinCount];
    GpuClusterDrawArgs drawArgs[GpuShadowBinCount];
};

// Functions of a position relative to the camera, as factors for (position, 1). Inside the hull, x and y are from -w to
// w, and so is z, from its near plane to the far end of the scene.
struct HullSpace
{
    glm::dvec4 x;
    glm::dvec4 y;
    glm::dvec4 z;
    glm::dvec4 w;
    glm::dvec4 depthBehindNearPlane;
};

// A plane that sunlight leaves the hull through. Following the light to it is linear in the position.
struct HullPlane
{
    glm::dvec4 exitDistance;
    bool isExit;
};

static bool createPsos(GfxDevice *pDevice, const ShadowPassShaders &shaders, ShadowPassPsos *pOutPsos);
static void destroyPsos(ShadowPassPsos *pPsos);
static void destroySceneResources(SunShadow *pShadow);
static SunShadowReason findReason(const SunShadow &shadow, const SunShadowView &view);
static SunShadowHull buildHull(const SunShadowSceneDesc &scene, const SunShadowSettings &settings,
                               const SunShadowView &view);
static void setViewAxes(const SunShadowView &view, SunShadowHull *pHull);
static HullSpace makeHullSpace(const SunShadowHull &hull, const SunShadowSettings &settings);
static void findExits(const HullSpace &space, const glm::dvec3 &lightDirection, HullPlane *pOutPlanes);
static void measureCoverage(const SunShadowHull &hull, const HullPlane *pPlanes, f64 equalShare, f64 *pOutShares);
static glm::dvec4 followLight(const glm::dvec4 &function, const glm::dvec3 &lightDirection,
                              const glm::dvec4 &exitDistance);
static void writeParams(const SunShadow &shadow, const glm::dvec3 &cameraPosition, u32 frameSlot,
                        u64 meshPassParamsAddress);
static GpuSunShadowFace buildGpuFace(const SunShadowFace &face, const glm::dvec3 &cameraOffset);
static GpuFloat4 toGpuFloat4(const glm::dvec4 &value);
static FrameConstants *asFrameConstants(u8 *pBytes);

bool sunShadowCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, SunShadow *pOutShadow)
{
    if ((pDevice == nullptr) || (pShaders == nullptr) || (pOutShadow == nullptr))
    {
        return false;
    }

    pOutShadow->pDevice = pDevice;
    return createPsos(pDevice, *pShaders, &pOutShadow->psos);
}

static bool createPsos(GfxDevice *pDevice, const ShadowPassShaders &shaders, ShadowPassPsos *pOutPsos)
{
    // Nothing is culled, as many walls have no thickness.
    GfxGraphicsPsoDesc depthDesc{};
    depthDesc.mesh = shaders.depthMesh;
    depthDesc.depthMode = GfxDepthMode::ReadWrite;
    depthDesc.cullMode = GfxCullMode::None;
    GfxGraphicsPsoDesc maskedDesc = depthDesc;
    maskedDesc.mesh = shaders.maskedMesh;
    maskedDesc.fragment = shaders.maskedFragment;

    ShadowPassPsos psos{};
    psos.pCull = gfxCreateComputePso(pDevice, &shaders.cull);
    psos.pDepth = gfxCreateGraphicsPso(pDevice, &depthDesc);
    psos.pMasked = gfxCreateGraphicsPso(pDevice, &maskedDesc);
    if ((psos.pCull == nullptr) || (psos.pDepth == nullptr) || (psos.pMasked == nullptr))
    {
        destroyPsos(&psos);
        return false;
    }
    *pOutPsos = psos;
    return true;
}

static void destroyPsos(ShadowPassPsos *pPsos)
{
    gfxDestroyPso(pPsos->pCull);
    gfxDestroyPso(pPsos->pDepth);
    gfxDestroyPso(pPsos->pMasked);
    *pPsos = ShadowPassPsos{};
}

void sunShadowDestroy(SunShadow *pShadow)
{
    if (pShadow == nullptr)
    {
        return;
    }

    destroySceneResources(pShadow);
    destroyPsos(&pShadow->psos);
}

static void destroySceneResources(SunShadow *pShadow)
{
    gfxDestroyTexture(pShadow->pAtlas);
    pShadow->pAtlas = nullptr;
    for (u32 i = 0u; i < SunShadowFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pShadow->paramsHeaps[i]);
    }
    gfxDestroyGpuHeap(&pShadow->drawArgsHeap);
    gfxDestroyGpuHeap(&pShadow->clusterHeap);
    pShadow->hasScene = false;
    pShadow->isValid = false;
    pShadow->reason = SunShadowReason::NewScene;
}

bool sunShadowSetShaders(SunShadow *pShadow, const ShadowPassShaders *pShaders)
{
    if ((pShadow == nullptr) || (pShaders == nullptr))
    {
        return false;
    }

    ShadowPassPsos newPsos{};
    if (!createPsos(pShadow->pDevice, *pShaders, &newPsos))
    {
        return false;
    }
    destroyPsos(&pShadow->psos);
    pShadow->psos = newPsos;
    sunShadowInvalidate(pShadow);
    pShadow->reason = SunShadowReason::NewScene;
    return true;
}

bool sunShadowSetScene(SunShadow *pShadow, const SunShadowSceneDesc *pDesc)
{
    if (pShadow == nullptr)
    {
        return false;
    }

    destroySceneResources(pShadow);
    if (pDesc == nullptr)
    {
        return true;
    }

    // Culling appends without a bounds check, and a cluster may be in every face.
    u64 clusterCount = 0u;
    for (u32 i = 0u; i < GpuShadowBinCount; i += 1u)
    {
        clusterCount += pDesc->binClusterCounts[i];
    }
    if (clusterCount == 0u)
    {
        return true;
    }

    pShadow->clusterHeap = gfxCreateGpuHeap(pShadow->pDevice,
                                            clusterCount * GpuSunShadowMaxFaces * sizeof(GpuShadowCluster),
                                            GfxMemoryType::GpuOnly);
    pShadow->drawArgsHeap = gfxCreateGpuHeap(pShadow->pDevice, sizeof(FrameConstants::drawArgs),
                                             GfxMemoryType::GpuOnly);
    bool ok = (pShadow->clusterHeap.gpuAddress != 0u) && (pShadow->drawArgsHeap.gpuAddress != 0u);
    for (u32 i = 0u; i < SunShadowFrameSlots; i += 1u)
    {
        pShadow->paramsHeaps[i] = gfxCreateGpuHeap(pShadow->pDevice, sizeof(FrameConstants),
                                                   GfxMemoryType::CpuVisible);
        ok = ok && (pShadow->paramsHeaps[i].pCpu != nullptr);
    }
    if (!ok)
    {
        destroySceneResources(pShadow);
        return false;
    }
    pShadow->scene = *pDesc;
    pShadow->hasScene = true;
    return true;
}

void sunShadowSetSettings(SunShadow *pShadow, const SunShadowSettings *pSettings)
{
    if ((pShadow == nullptr) || (pSettings == nullptr))
    {
        return;
    }

    const SunShadowSettings &current = pShadow->settings;
    const bool needsNewAtlas = pSettings->atlasSize != current.atlasSize;
    if (needsNewAtlas || (pSettings->hullWidening != current.hullWidening) ||
        (pSettings->maxMoveDistance != current.maxMoveDistance) ||
        (pSettings->warpDistance != current.warpDistance) || (pSettings->equalShare != current.equalShare))
    {
        pShadow->isValid = false;
        pShadow->reason = SunShadowReason::NewSettings;
    }
    if (needsNewAtlas)
    {
        gfxDestroyTexture(pShadow->pAtlas);
        pShadow->pAtlas = nullptr;
        pShadow->hasAtlasFailed = false;
    }
    pShadow->settings = *pSettings;
}

void sunShadowInvalidate(SunShadow *pShadow)
{
    if (pShadow != nullptr)
    {
        pShadow->isValid = false;
        pShadow->reason = SunShadowReason::Requested;
    }
}

u64 sunShadowUpdate(SunShadow *pShadow, GfxCommandBuffer *pCommands, const SunShadowView *pView, u32 frameSlot,
                    u64 meshPassParamsAddress)
{
    if ((pShadow == nullptr) || (pCommands == nullptr) || (pView == nullptr) || !pShadow->hasScene ||
        pShadow->hasAtlasFailed || (frameSlot >= SunShadowFrameSlots))
    {
        return 0u;
    }

    if (pShadow->pAtlas == nullptr)
    {
        GfxTextureDesc atlasDesc{};
        atlasDesc.format = AtlasFormat;
        atlasDesc.extent = glm::uvec2(pShadow->settings.atlasSize);
        atlasDesc.usage = GfxTextureUsageDepthTarget | GfxTextureUsageSampled;
        pShadow->pAtlas = gfxCreateTexture(pShadow->pDevice, pCommands, &atlasDesc);
        if (pShadow->pAtlas == nullptr)
        {
            platformLogError("Failed to create the sun shadow map; drawing without it.");
            pShadow->hasAtlasFailed = true;
            return 0u;
        }
    }

    if (pShadow->isValid)
    {
        const SunShadowReason reason = findReason(*pShadow, *pView);
        pShadow->isValid = reason == SunShadowReason::None;
        pShadow->reason = pShadow->isValid ? pShadow->reason : reason;
    }
    if (!pShadow->isValid)
    {
        pShadow->hull = buildHull(pShadow->scene, pShadow->settings, *pView);
    }
    writeParams(*pShadow, pView->cameraPosition, frameSlot, meshPassParamsAddress);
    return pShadow->paramsHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, params);
}

// Why a valid map has to be rendered again, if at all.
static SunShadowReason findReason(const SunShadow &shadow, const SunShadowView &view)
{
    if (view.sunDirection != shadow.hull.sunDirection)
    {
        return SunShadowReason::SunMoved;
    }

    const glm::dvec2 usage = sunShadowGetUsage(shadow, view);
    switch (shadow.settings.update)
    {
        case SunShadowUpdate::EveryFrame:
            return SunShadowReason::EveryFrame;
        case SunShadowUpdate::WhenNeeded:
            if (usage.x > 1.0)
            {
                return SunShadowReason::CameraMoved;
            }
            return (usage.y > 1.0) ? SunShadowReason::CameraTurned : SunShadowReason::None;
        case SunShadowUpdate::Never:
        case SunShadowUpdate::Count:
            break;
    }
    return SunShadowReason::None;
}

// Moving the camera by a small distance never gets it past the sides, as the hull is warpDistance wide where it starts.
// What is left to check are the corners of the view, which must not point further out than the sides of the hull.
glm::dvec2 sunShadowGetUsage(const SunShadow &shadow, const SunShadowView &view)
{
    const SunShadowHull &hull = shadow.hull;
    SunShadowHull current{};
    setViewAxes(view, &current);
    f64 turned = 0.0;
    for (u32 i = 0u; i < 4u; i += 1u)
    {
        const f64 signX = ((i & 1u) != 0u) ? 1.0 : -1.0;
        const f64 signY = ((i & 2u) != 0u) ? 1.0 : -1.0;
        const glm::dvec3 corner = current.forward + (current.right * (signX * current.tanHalfWidth)) +
                                  (current.down * (signY * current.tanHalfHeight));
        const f64 depth = glm::dot(corner, hull.forward);
        const f64 slopeX = glm::abs(glm::dot(corner, hull.right)) / (glm::max(depth, 0.0001) * hull.tanHalfWidth);
        const f64 slopeY = glm::abs(glm::dot(corner, hull.down)) / (glm::max(depth, 0.0001) * hull.tanHalfHeight);
        turned = glm::max(turned, glm::max(slopeX, slopeY));
    }

    // Looking straight ahead, the corners already reach this far out.
    const f64 unturned = 1.0 / static_cast<f64>(shadow.settings.hullWidening);
    return glm::dvec2(glm::distance(view.cameraPosition, hull.cameraPosition) /
                          static_cast<f64>(shadow.settings.maxMoveDistance),
                      (turned - unturned) / (1.0 - unturned));
}

// The rotation keeps lengths, so the rows of x and y are the axes scaled by the projection, and that of w is the view
// direction.
static void setViewAxes(const SunShadowView &view, SunShadowHull *pHull)
{
    const glm::dmat4 rows = glm::transpose(glm::dmat4(view.relativeToClip));
    const f64 scaleX = glm::length(glm::dvec3(rows[0]));
    const f64 scaleY = glm::length(glm::dvec3(rows[1]));
    pHull->cameraPosition = view.cameraPosition;
    pHull->right = glm::dvec3(rows[0]) / scaleX;
    pHull->down = glm::dvec3(rows[1]) / scaleY;
    pHull->forward = glm::normalize(glm::dvec3(rows[3]));
    pHull->tanHalfWidth = 1.0 / scaleX;
    pHull->tanHalfHeight = 1.0 / scaleY;
    pHull->sunDirection = view.sunDirection;
}

static SunShadowHull buildHull(const SunShadowSceneDesc &scene, const SunShadowSettings &settings,
                               const SunShadowView &view)
{
    SunShadowHull hull{};
    setViewAxes(view, &hull);
    const f64 sceneEnd = glm::dot(scene.boundsCenter - hull.cameraPosition, hull.forward) + scene.boundsRadius;
    const f64 warpDistance = static_cast<f64>(settings.warpDistance);
    hull.length = glm::max(sceneEnd + static_cast<f64>(settings.maxMoveDistance), warpDistance);

    // A ray of light also enters the hull through one plane only, so its direction can be chosen. Following it towards
    // the camera never leads to the far plane, which would have hardly any texels for what is close.
    const glm::dvec3 sunDirection = glm::normalize(glm::dvec3(view.sunDirection));
    const glm::dvec3 lightDirection = (glm::dot(sunDirection, hull.forward) < 0.0) ? sunDirection : -sunDirection;

    f64 shares[GpuSunShadowMaxFaces]{};
    HullPlane planes[GpuSunShadowMaxFaces]{};
    findExits(makeHullSpace(hull, settings), lightDirection, planes);
    measureCoverage(hull, planes, static_cast<f64>(settings.equalShare), shares);

    hull.tanHalfWidth *= static_cast<f64>(settings.hullWidening);
    hull.tanHalfHeight *= static_cast<f64>(settings.hullWidening);
    const HullSpace space = makeHullSpace(hull, settings);
    findExits(space, lightDirection, planes);

    const f64 radius = scene.boundsRadius * BoundsMargin;
    const f64 centerDistance = glm::dot(view.cameraPosition - scene.boundsCenter, sunDirection);
    // w is at least warpDistance on every plane, which keeps the depth between 0 and 1. It is constant along the light,
    // so dividing by it does not change which caster is the closest to the sun.
    const glm::dvec4 depth = glm::dvec4(sunDirection, centerDistance + radius) * (warpDistance / (2.0 * radius));

    const glm::dvec4 *const ppAxes[GpuSunShadowMaxFaces][2] =
    {
        { &space.z, &space.y }, { &space.z, &space.y }, { &space.z, &space.x }, { &space.z, &space.x },
        { &space.x, &space.y }
    };
    const f64 atlasSize = static_cast<f64>(settings.atlasSize);
    f64 firstRow = 0.0;
    for (u32 i = 0u; i < GpuSunShadowMaxFaces; i += 1u)
    {
        if (!planes[i].isExit)
        {
            continue;
        }

        const f64 rowCount = glm::max(glm::floor((shares[i] * atlasSize) / TileStepTexels), 1.0) *
                             TileStepTexels;
        SunShadowFace *pFace = &hull.faces[hull.faceCount];
        hull.faceCount += 1u;
        pFace->plane = i;
        pFace->exitDistance = planes[i].exitDistance;
        pFace->tile = glm::dvec4(0.0, firstRow, atlasSize, glm::min(rowCount, atlasSize - firstRow));
        firstRow += rowCount;

        // Leaves room for filtering across the edges of the plane.
        const f64 borderTexels = 2.0 * static_cast<f64>(GpuShadowBorderTexels);
        const glm::dvec2 scale = 1.0 - (borderTexels / glm::dvec2(pFace->tile.z, pFace->tile.w));
        pFace->clipRows[0] = followLight(*ppAxes[i][0], lightDirection, planes[i].exitDistance) * scale.x;
        pFace->clipRows[1] = followLight(*ppAxes[i][1], lightDirection, planes[i].exitDistance) * scale.y;
        pFace->clipRows[2] = depth;
        pFace->clipRows[3] = followLight(space.w, lightDirection, planes[i].exitDistance);
    }
    return hull;
}

// The hull starts maxMoveDistance behind the camera, so that stepping back stays inside. It ends behind the scene.
static HullSpace makeHullSpace(const SunShadowHull &hull, const SunShadowSettings &settings)
{
    const f64 warpDistance = static_cast<f64>(settings.warpDistance);
    HullSpace space{};
    space.depthBehindNearPlane = glm::dvec4(hull.forward, static_cast<f64>(settings.maxMoveDistance));
    space.x = glm::dvec4(hull.right / hull.tanHalfWidth, 0.0);
    space.y = glm::dvec4(hull.down / hull.tanHalfHeight, 0.0);
    space.w = space.depthBehindNearPlane + glm::dvec4(0.0, 0.0, 0.0, warpDistance);
    space.z = (space.depthBehindNearPlane * (2.0 * ((hull.length + warpDistance) / hull.length))) - space.w;
    return space;
}

// In the order right, left, bottom, top, near.
static void findExits(const HullSpace &space, const glm::dvec3 &lightDirection, HullPlane *pOutPlanes)
{
    const glm::dvec4 outwards[GpuSunShadowMaxFaces] = { space.x - space.w, -space.x - space.w, space.y - space.w,
                                                         -space.y - space.w, -space.depthBehindNearPlane };
    for (u32 i = 0u; i < GpuSunShadowMaxFaces; i += 1u)
    {
        const f64 speed = glm::dot(glm::dvec3(outwards[i]), lightDirection);
        pOutPlanes[i].isExit = speed > MinExitCosine;
        pOutPlanes[i].exitDistance = pOutPlanes[i].isExit ? (outwards[i] / -speed)
                                                          : glm::dvec4(0.0, 0.0, 0.0, NeverExits);
    }
}

// Shares of the atlas, by the number of sample points in the view whose light leaves through each plane.
static void measureCoverage(const SunShadowHull &hull, const HullPlane *pPlanes, f64 equalShare, f64 *pOutShares)
{
    u32 exitCount = 0u;
    for (u32 i = 0u; i < GpuSunShadowMaxFaces; i += 1u)
    {
        exitCount += pPlanes[i].isExit ? 1u : 0u;
    }

    const f64 sampleShare = (1.0 - equalShare) /
                            static_cast<f64>(ARRAY_COUNT(SampleDepths) * SampleColumns * SampleRows);
    for (u32 i = 0u; i < (SampleColumns * SampleRows); i += 1u)
    {
        const f64 x = (((static_cast<f64>(i % SampleColumns) + 0.5) * 2.0) / SampleColumns) - 1.0;
        const f64 y = (((static_cast<f64>(i / SampleColumns) + 0.5) * 2.0) / SampleRows) - 1.0;
        const glm::dvec3 ray = hull.forward + (hull.right * (x * hull.tanHalfWidth)) +
                               (hull.down * (y * hull.tanHalfHeight));
        for (u32 j = 0u; j < ARRAY_COUNT(SampleDepths); j += 1u)
        {
            const glm::dvec4 position(ray * SampleDepths[j], 1.0);
            u32 exit = 0u;
            for (u32 k = 1u; k < GpuSunShadowMaxFaces; k += 1u)
            {
                const bool isNearer = glm::dot(pPlanes[k].exitDistance, position) <
                                      glm::dot(pPlanes[exit].exitDistance, position);
                exit = isNearer ? k : exit;
            }
            pOutShares[exit] += sampleShare;
        }
    }

    for (u32 i = 0u; i < GpuSunShadowMaxFaces; i += 1u)
    {
        pOutShares[i] += pPlanes[i].isExit ? (equalShare / static_cast<f64>(exitCount)) : 0.0;
    }
}

// The same function, but evaluated where the light from the position reaches the plane.
static glm::dvec4 followLight(const glm::dvec4 &function, const glm::dvec3 &lightDirection,
                              const glm::dvec4 &exitDistance)
{
    return function + (exitDistance * glm::dot(glm::dvec3(function), lightDirection));
}

static void writeParams(const SunShadow &shadow, const glm::dvec3 &cameraPosition, u32 frameSlot,
                        u64 meshPassParamsAddress)
{
    const GfxGpuHeap &heap = shadow.paramsHeaps[frameSlot];
    FrameConstants *pConstants = asFrameConstants(heap.pCpu);
    const glm::dvec3 cameraOffset = cameraPosition - shadow.hull.cameraPosition;
    GpuSunShadowParams params{};
    for (u32 i = 0u; i < shadow.hull.faceCount; i += 1u)
    {
        params.faces[i] = buildGpuFace(shadow.hull.faces[i], cameraOffset);
        params.packedPlanes |= shadow.hull.faces[i].plane << (i * GpuSunShadowPlaneBits);
    }
    params.meshPassBda = meshPassParamsAddress;
    params.clustersBda = shadow.clusterHeap.gpuAddress;
    params.faceCount = shadow.hull.faceCount;
    params.atlasSize = shadow.settings.atlasSize;
    params.textureIndex = gfxGetSampledIndex(shadow.pAtlas);
    params.metersPerDepth = static_cast<f32>(sunShadowGetMetersPerDepth(shadow));
    pConstants->params = params;

    u32 firstCluster = 0u;
    for (u32 i = 0u; i < GpuShadowBinCount; i += 1u)
    {
        GpuSunShadowDrawParams drawParams{};
        drawParams.sunShadowBda = heap.gpuAddress + offsetof(FrameConstants, params);
        drawParams.drawArgsBda = shadow.drawArgsHeap.gpuAddress + (i * sizeof(GpuClusterDrawArgs));
        pConstants->drawParams[i] = drawParams;

        GpuClusterDrawArgs drawArgs{};
        drawArgs.groupCountX = GpuClusterGridWidth;
        drawArgs.groupCountZ = 1u;
        drawArgs.firstCluster = firstCluster;
        pConstants->drawArgs[i] = drawArgs;
        firstCluster += shadow.scene.binClusterCounts[i] * GpuSunShadowMaxFaces;
    }
}

f64 sunShadowGetMetersPerDepth(const SunShadow &shadow)
{
    return (2.0 * shadow.scene.boundsRadius * BoundsMargin) / static_cast<f64>(shadow.settings.warpDistance);
}

// Moves the origin from the camera of the hull to the current one.
static GpuSunShadowFace buildGpuFace(const SunShadowFace &face, const glm::dvec3 &cameraOffset)
{
    const glm::dvec4 offset(cameraOffset, 1.0);
    glm::dmat4 clipRows = face.clipRows;
    for (glm::length_t i = 0; i < 4; i += 1)
    {
        clipRows[i].w = glm::dot(face.clipRows[i], offset);
    }

    // clipRows is already transposed.
    const glm::dmat4 planeRows = glm::transpose(glm::inverse(clipRows));
    GpuSunShadowFace data{};
    for (glm::length_t i = 0; i < 4; i += 1)
    {
        data.relativeToClip[i] = toGpuFloat4(clipRows[i]);
        data.planeToClip[i] = toGpuFloat4(planeRows[i]);
    }
    data.exitDistance = toGpuFloat4(glm::dvec4(glm::dvec3(face.exitDistance), glm::dot(face.exitDistance, offset)));
    data.tile = toGpuFloat4(face.tile);
    return data;
}

void sunShadowRender(SunShadow *pShadow, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    if ((pShadow == nullptr) || (pCommands == nullptr) || (pShadow->pAtlas == nullptr) ||
        (frameSlot >= SunShadowFrameSlots))
    {
        return;
    }

    const GfxGpuHeap &heap = pShadow->paramsHeaps[frameSlot];
    const u64 drawParamsAddress = heap.gpuAddress + offsetof(FrameConstants, drawParams);
    gfxCopyGpuHeap(pCommands, &pShadow->drawArgsHeap, 0u, &heap, offsetof(FrameConstants, drawArgs),
                   sizeof(FrameConstants::drawArgs));
    gfxBindPso(pCommands, pShadow->psos.pCull);
    gfxDispatch(pCommands, drawParamsAddress, glm::uvec3(pShadow->scene.cullTaskCount, 1u, 1u));
    gfxBarrier(pCommands, GfxStageCompute, GfxStageIndirect | GfxStageGeometry);

    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pShadow->pAtlas;
    depthAttachment.load = GfxLoadOp::Clear;
    depthAttachment.store = GfxStoreOp::Store;
    depthAttachment.clear = 0.0f;
    GfxRenderingDesc renderingDesc{};
    renderingDesc.pDepth = &depthAttachment;

    const GfxPso *const ppPsos[GpuShadowBinCount] = { pShadow->psos.pDepth, pShadow->psos.pMasked };
    gfxBeginRendering(pCommands, &renderingDesc);
    for (u32 i = 0u; i < GpuShadowBinCount; i += 1u)
    {
        if (pShadow->scene.binClusterCounts[i] > 0u)
        {
            gfxBindPso(pCommands, ppPsos[i]);
            gfxDrawMeshTasksIndirect(pCommands, drawParamsAddress + (i * sizeof(GpuSunShadowDrawParams)),
                                     &pShadow->drawArgsHeap, i * sizeof(GpuClusterDrawArgs));
        }
    }
    gfxEndRendering(pCommands);
    pShadow->renderCount += 1u;
    pShadow->isValid = true;
}

static GpuFloat4 toGpuFloat4(const glm::dvec4 &value)
{
    return GpuFloat4{ static_cast<f32>(value.x), static_cast<f32>(value.y), static_cast<f32>(value.z),
                      static_cast<f32>(value.w) };
}

static FrameConstants *asFrameConstants(u8 *pBytes)
{
    return reinterpret_cast<FrameConstants*>(pBytes);
}
