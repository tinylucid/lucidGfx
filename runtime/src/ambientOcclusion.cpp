#include "runtime/src/ambientOcclusion.h"
#include "runtime/src/platform.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>


static constexpr u32 MaxSurfaceMips = 8u;
static constexpr u32 RayCount = 16u;
static constexpr f32 GoldenAngle = 2.39996323f;
static constexpr f32 MaxScreenRadius = 0.2f; // Relative to the height of the screen.
static constexpr f32 HistoryWeight = 0.9f; // More is smoother, but follows changes more slowly.
static constexpr u32 FramePatternCount = 64u;
static constexpr f32 MipBias = -4.0f; // Finer mips are more accurate, but use the texture cache less well.

static constexpr u32 OccluderTableSize = GpuOccluderTableWidth * GpuOccluderTableWidth * GpuOccluderTableDepth;

static bool createPsos(GfxDevice *pDevice, const AmbientOcclusionShaders &shaders, AmbientOcclusionPsos *pOutPsos);
static void destroyPsos(AmbientOcclusionPsos *pPsos);
static void writeOccluderTable(u16 *pTable);
static GpuAmbientOcclusionParams makeParams(const AmbientOcclusion &occlusion, const AmbientOcclusionDrawDesc &desc);
static void writeHistoryParams(const AmbientOcclusion &occlusion, const AmbientOcclusionDrawDesc &desc,
                               GpuAmbientOcclusionParams *pOutParams);
static GpuFloat4 toGpuFloat4(const glm::vec3 &value);
static GpuAmbientOcclusionParams *asParams(u8 *pBytes);
static u16 *asOccluderTable(u8 *pBytes);

bool ambientOcclusionCreate(GfxDevice *pDevice, const AmbientOcclusionShaders *pShaders,
                            AmbientOcclusion *pOutOcclusion)
{
    if ((pDevice == nullptr) || (pShaders == nullptr) || (pOutOcclusion == nullptr))
    {
        return false;
    }

    pOutOcclusion->pDevice = pDevice;
    pOutOcclusion->occluderTableHeap = gfxCreateGpuHeap(pDevice, OccluderTableSize * sizeof(u16),
                                                        GfxMemoryType::CpuVisible);
    bool ok = createPsos(pDevice, *pShaders, &pOutOcclusion->psos) &&
              (pOutOcclusion->occluderTableHeap.pCpu != nullptr);
    for (u32 i = 0u; i < AmbientOcclusionFrameSlots; i += 1u)
    {
        pOutOcclusion->paramsHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(GpuAmbientOcclusionParams),
                                                         GfxMemoryType::CpuVisible);
        ok = ok && (pOutOcclusion->paramsHeaps[i].pCpu != nullptr);
    }
    if (!ok)
    {
        ambientOcclusionDestroy(pOutOcclusion);
        return false;
    }
    writeOccluderTable(asOccluderTable(pOutOcclusion->occluderTableHeap.pCpu));
    return true;
}

static bool createPsos(GfxDevice *pDevice, const AmbientOcclusionShaders &shaders, AmbientOcclusionPsos *pOutPsos)
{
    AmbientOcclusionPsos psos{};
    psos.pSurface = gfxCreateComputePso(pDevice, &shaders.surface);
    psos.pFilter = gfxCreateComputePso(pDevice, &shaders.filter);
    psos.pUpsample = gfxCreateComputePso(pDevice, &shaders.upsample);
    bool ok = (psos.pSurface != nullptr) && (psos.pFilter != nullptr) && (psos.pUpsample != nullptr);
    for (u32 i = 0u; i < ARRAY_COUNT(psos.pTraces); i += 1u)
    {
        psos.pTraces[i] = gfxCreateComputePso(pDevice, &shaders.traces[i]);
        ok = ok && (psos.pTraces[i] != nullptr);
    }
    if (!ok)
    {
        destroyPsos(&psos);
        return false;
    }
    *pOutPsos = psos;
    return true;
}

static void destroyPsos(AmbientOcclusionPsos *pPsos)
{
    gfxDestroyPso(pPsos->pSurface);
    gfxDestroyPso(pPsos->pFilter);
    gfxDestroyPso(pPsos->pUpsample);
    for (u32 i = 0u; i < ARRAY_COUNT(pPsos->pTraces); i += 1u)
    {
        gfxDestroyPso(pPsos->pTraces[i]);
    }
    *pPsos = AmbientOcclusionPsos{};
}

// For each direction to a disc and each size of it, the rays that it blocks. Directions are mapped to a circle, as if
// seen in a mirrored ball. aoTrace.slang does the same.
static void writeOccluderTable(u16 *pTable)
{
    glm::vec3 rays[RayCount];
    for (u32 i = 0u; i < RayCount; i += 1u)
    {
        const f32 angle = static_cast<f32>(i) * GoldenAngle;
        const f32 radius2 = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(RayCount);
        const glm::vec2 position = glm::vec2(glm::cos(angle), glm::sin(angle)) * glm::sqrt(radius2);
        rays[i] = glm::vec3(position, glm::sqrt(1.0f - radius2));
    }

    const u32 sliceSize = GpuOccluderTableWidth * GpuOccluderTableWidth;
    for (u32 i = 0u; i < OccluderTableSize; i += 1u)
    {
        const glm::uvec2 cell(i % GpuOccluderTableWidth, (i % sliceSize) / GpuOccluderTableWidth);
        const glm::vec2 position = ((glm::vec2(cell) + 0.5f) / static_cast<f32>(GpuOccluderTableWidth)) - 0.5f;
        const f32 z = 1.0f - (8.0f * glm::min(glm::dot(position, position), 0.25f));
        const glm::vec3 direction(position * glm::sqrt(8.0f * (z + 1.0f)), z);
        const f32 slice = (static_cast<f32>(i / sliceSize) + 0.5f) / static_cast<f32>(GpuOccluderTableDepth);
        const f32 cosAngle = glm::max(1.0f - (slice * slice), 0.0f); // The radius is the slice times sqrt(2).
        u32 blockedRays = 0u;
        for (u32 j = 0u; j < RayCount; j += 1u)
        {
            blockedRays |= (glm::dot(rays[j], direction) > cosAngle) ? (1u << j) : 0u;
        }
        pTable[i] = static_cast<u16>(blockedRays);
    }
}

void ambientOcclusionDestroy(AmbientOcclusion *pOcclusion)
{
    if (pOcclusion == nullptr)
    {
        return;
    }

    ambientOcclusionDestroyTargets(pOcclusion);
    destroyPsos(&pOcclusion->psos);
    gfxDestroyGpuHeap(&pOcclusion->occluderTableHeap);
    for (u32 i = 0u; i < AmbientOcclusionFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pOcclusion->paramsHeaps[i]);
    }
}

bool ambientOcclusionSetShaders(AmbientOcclusion *pOcclusion, const AmbientOcclusionShaders *pShaders)
{
    AmbientOcclusionPsos psos{};
    if ((pOcclusion == nullptr) || (pShaders == nullptr) || !createPsos(pOcclusion->pDevice, *pShaders, &psos))
    {
        return false;
    }
    destroyPsos(&pOcclusion->psos);
    pOcclusion->psos = psos;
    return true;
}

bool ambientOcclusionResize(AmbientOcclusion *pOcclusion, GfxCommandBuffer *pCommands, glm::uvec2 extent)
{
    if ((pOcclusion == nullptr) || (pCommands == nullptr))
    {
        return false;
    }
    ambientOcclusionDestroyTargets(pOcclusion);

    u32 mipCount = 1u;
    while ((mipCount < MaxSurfaceMips) && ((glm::max(extent.x, extent.y) >> mipCount) > 0u))
    {
        mipCount += 1u;
    }

    GfxTextureDesc desc{};
    desc.format = GfxFormat::R32Uint;
    desc.extent = extent;
    desc.mipCount = 1u;
    desc.usage = GfxTextureUsageStorage | GfxTextureUsageSampled;
    pOcclusion->pNormals = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    desc.mipCount = mipCount;
    pOcclusion->pSurfaces = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    desc.mipCount = 1u;
    desc.extent = (extent + 1u) / 2u;
    pOcclusion->pTraced = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    pOcclusion->pResults[0] = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    pOcclusion->pResults[1] = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    desc.format = GfxFormat::R8Unorm;
    desc.extent = extent;
    pOcclusion->pOutput = gfxCreateTexture(pOcclusion->pDevice, pCommands, &desc);
    if ((pOcclusion->pNormals == nullptr) || (pOcclusion->pSurfaces == nullptr) ||
        (pOcclusion->pTraced == nullptr) || (pOcclusion->pResults[0] == nullptr) ||
        (pOcclusion->pResults[1] == nullptr) || (pOcclusion->pOutput == nullptr))
    {
        ambientOcclusionDestroyTargets(pOcclusion);
        return false;
    }
    pOcclusion->extent = extent;
    pOcclusion->surfaceMipCount = mipCount;
    return true;
}

void ambientOcclusionDestroyTargets(AmbientOcclusion *pOcclusion)
{
    if (pOcclusion == nullptr)
    {
        return;
    }

    gfxDestroyTexture(pOcclusion->pNormals);
    gfxDestroyTexture(pOcclusion->pSurfaces);
    gfxDestroyTexture(pOcclusion->pTraced);
    gfxDestroyTexture(pOcclusion->pResults[0]);
    gfxDestroyTexture(pOcclusion->pResults[1]);
    gfxDestroyTexture(pOcclusion->pOutput);
    pOcclusion->pNormals = nullptr;
    pOcclusion->pSurfaces = nullptr;
    pOcclusion->pTraced = nullptr;
    pOcclusion->pResults[0] = nullptr;
    pOcclusion->pResults[1] = nullptr;
    pOcclusion->pOutput = nullptr;
    pOcclusion->extent = glm::uvec2(0u);
    pOcclusion->isHistoryValid = false;
}

void ambientOcclusionRecord(AmbientOcclusion *pOcclusion, GfxCommandBuffer *pCommands, u32 frameSlot,
                            const AmbientOcclusionDrawDesc *pDesc)
{
    if ((pOcclusion == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) || (pOcclusion->pOutput == nullptr) ||
        (frameSlot >= AmbientOcclusionFrameSlots))
    {
        return;
    }
    ASSERT(pDesc->settings.quality < AmbientOcclusionQuality::Count);

    const GfxGpuHeap &paramsHeap = pOcclusion->paramsHeaps[frameSlot];
    *asParams(paramsHeap.pCpu) = makeParams(*pOcclusion, *pDesc);

    gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster, GfxStageCompute);
    gfxBindPso(pCommands, pOcclusion->psos.pSurface);
    gfxDispatch(pCommands, paramsHeap.gpuAddress, glm::uvec3((pOcclusion->extent + 7u) / 8u, 1u));

    gfxBarrier(pCommands, GfxStageCompute, GfxStageCompute);
    gfxBindPso(pCommands, pOcclusion->psos.pTraces[static_cast<u32>(pDesc->settings.quality)]);
    gfxDispatch(pCommands, paramsHeap.gpuAddress, glm::uvec3((pOcclusion->extent + 31u) / 32u, 1u));

    gfxBarrier(pCommands, GfxStageCompute, GfxStageCompute);
    gfxBindPso(pCommands, pOcclusion->psos.pFilter);
    gfxDispatch(pCommands, paramsHeap.gpuAddress, glm::uvec3((pOcclusion->extent + 15u) / 16u, 1u));

    gfxBarrier(pCommands, GfxStageCompute, GfxStageCompute);
    gfxBindPso(pCommands, pOcclusion->psos.pUpsample);
    gfxDispatch(pCommands, paramsHeap.gpuAddress, glm::uvec3((pOcclusion->extent + 7u) / 8u, 1u));

    pOcclusion->resultIndex ^= 1u;
    pOcclusion->frameIndex = (pOcclusion->frameIndex + 1u) % FramePatternCount;
    pOcclusion->isHistoryValid = true;
    pOcclusion->previousRelativeToClip = pDesc->relativeToClip;
    pOcclusion->previousCameraPosition = pDesc->cameraPosition;
}

void ambientOcclusionDiscardHistory(AmbientOcclusion *pOcclusion)
{
    if (pOcclusion != nullptr)
    {
        pOcclusion->isHistoryValid = false;
    }
}

static GpuAmbientOcclusionParams makeParams(const AmbientOcclusion &occlusion, const AmbientOcclusionDrawDesc &desc)
{
    // The rows of the matrix are the axes of the view, scaled by the projection.
    const glm::mat4 rows = glm::transpose(desc.relativeToClip);
    const f32 projectionX = glm::length(glm::vec3(rows[0]));
    const f32 projectionY = glm::length(glm::vec3(rows[1]));

    GpuAmbientOcclusionParams params{};
    params.meshPassBda = desc.meshPassParamsAddress;
    params.occluderTableBda = occlusion.occluderTableHeap.gpuAddress;
    params.viewRight = toGpuFloat4(glm::vec3(rows[0]) / projectionX);
    params.viewUp = toGpuFloat4(-glm::vec3(rows[1]) / projectionY);
    params.viewBackward = toGpuFloat4(-glm::normalize(glm::vec3(rows[3])));
    params.tanHalfFovX = 1.0f / projectionX;
    params.tanHalfFovY = 1.0f / projectionY;
    params.nearPlaneDistance = rows[2].w;
    params.viewportWidth = occlusion.extent.x;
    params.viewportHeight = occlusion.extent.y;

    const f32 maxApparentRadius = 2.0f * MaxScreenRadius / projectionY;
    params.radius = desc.settings.radius;
    params.maxRadiusPerDepth = maxApparentRadius / glm::sqrt(1.0f + (maxApparentRadius * maxApparentRadius));
    params.mipBias = glm::log2(projectionY * static_cast<f32>(occlusion.extent.y) * 0.5f) + MipBias;
    params.normalOffsetPerDepth = glm::sqrt(2.0f) / (projectionX * static_cast<f32>(occlusion.extent.x));

    params.visibilityTextureIndex = gfxGetSampledIndex(desc.pVisibility);
    params.depthTextureIndex = gfxGetSampledIndex(desc.pDepth);
    params.normalTextureIndex = gfxGetSampledIndex(occlusion.pNormals);
    params.normalImageIndex = gfxGetStorageIndex(occlusion.pNormals, 0u);
    params.surfaceTextureIndex = gfxGetSampledIndex(occlusion.pSurfaces);
    params.surfaceImageIndex = gfxGetStorageIndex(occlusion.pSurfaces, 0u);
    params.surfaceMipCount = occlusion.surfaceMipCount;
    params.traceTextureIndex = gfxGetSampledIndex(occlusion.pTraced);
    params.traceImageIndex = gfxGetStorageIndex(occlusion.pTraced, 0u);
    params.outputImageIndex = gfxGetStorageIndex(occlusion.pOutput, 0u);
    writeHistoryParams(occlusion, desc, &params);
    return params;
}

static void writeHistoryParams(const AmbientOcclusion &occlusion, const AmbientOcclusionDrawDesc &desc,
                               GpuAmbientOcclusionParams *pOutParams)
{
    const GfxRenderView *pHistory = occlusion.pResults[occlusion.resultIndex];
    const GfxRenderView *pResult = occlusion.pResults[occlusion.resultIndex ^ 1u];
    pOutParams->historyTextureIndex = gfxGetSampledIndex(pHistory);
    pOutParams->resultTextureIndex = gfxGetSampledIndex(pResult);
    pOutParams->resultImageIndex = gfxGetStorageIndex(pResult, 0u);
    pOutParams->historyWeight = (desc.settings.hasHistory && occlusion.isHistoryValid) ? HistoryWeight : 0.0f;
    pOutParams->frameIndex = desc.settings.hasHistory ? occlusion.frameIndex : 0u;

    // Positions are relative to the current camera, so the last frame sees them moved by its motion.
    const glm::mat4 rows = glm::transpose(occlusion.previousRelativeToClip);
    const glm::vec3 motion(desc.cameraPosition - occlusion.previousCameraPosition);
    const u32 rowIndices[] = { 0u, 1u, 3u };
    static_assert(ARRAY_COUNT(rowIndices) == ARRAY_COUNT(pOutParams->previousClip), "Row count mismatch.");
    for (u32 i = 0u; i < ARRAY_COUNT(rowIndices); i += 1u)
    {
        const glm::vec3 axis(rows[rowIndices[i]]);
        pOutParams->previousClip[i] = GpuFloat4{ axis.x, axis.y, axis.z, glm::dot(axis, motion) };
    }
}

static GpuFloat4 toGpuFloat4(const glm::vec3 &value)
{
    return GpuFloat4{ value.x, value.y, value.z, 0.0f };
}

static GpuAmbientOcclusionParams *asParams(u8 *pBytes)
{
    return reinterpret_cast<GpuAmbientOcclusionParams*>(pBytes);
}

static u16 *asOccluderTable(u8 *pBytes)
{
    return reinterpret_cast<u16*>(pBytes);
}
