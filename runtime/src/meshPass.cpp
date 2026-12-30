#include "runtime/src/meshPass.h"
#include "shared/gpuAbi.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>


static constexpr GfxFormat VisibilityFormat = GfxFormat::Rg32Uint;
static constexpr GfxFormat ColorFormat = GfxFormat::Rgba16Float;

struct FrameConstants
{
    GpuMeshPassParams params;
    GpuClusterDrawArgs drawArgs;
    GpuInstanceData instances[MeshPassMaxInstances];
    GpuClusterCullParams cullParams[MeshPassMaxInstances];
};

static bool createPsos(GfxDevice *pDevice, const MeshPassShaders &shaders, MeshPassPsos *pOutPsos);
static void destroyPsos(MeshPassPsos *pPsos);
static bool loadMesh(GfxDevice *pDevice, const char *pMeshPath, MeshPassMesh *pOutMesh, GpuMeshData *pOutMeshData);
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes);
static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes);
static bool uploadPayload(GfxDevice *pDevice, const GfxGpuHeap *pStagingHeap, const AssetBlobHeader &blob,
                          GfxGpuHeap *pOutHeap);
static void destroyTargets(MeshPass *pPass);
static u32 writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc, u32 *pOutMeshletCounts);
static void writeViewParams(const MeshPass &pass, const MeshPassDrawDesc &desc, GpuMeshPassParams *pOutParams);
static GpuInstanceData buildInstance(const MeshPassMesh &mesh, const MeshPassInstance &instance,
                                     const glm::dvec3 &cameraPosition);
static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, const u32 *pMeshletCounts,
                         u32 instanceCount);
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, GfxLoadOp loadOp);
static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes);
static FrameConstants *asFrameConstants(u8 *pBytes);
static GpuMeshData *asMeshData(u8 *pBytes);
static GpuFloat4 toGpuFloat4(const glm::vec4 &value);

bool meshPassCreate(GfxDevice *pDevice, const MeshPassShaders *pShaders, MeshPass *pOutPass)
{
    if ((pDevice == nullptr) || (pShaders == nullptr) || (pOutPass == nullptr))
    {
        return false;
    }

    pOutPass->pDevice = pDevice;
    bool ok = createPsos(pDevice, *pShaders, &pOutPass->psos);

    pOutPass->meshDataHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuMeshData) * MeshPassMaxMeshes,
                                              GfxMemoryType::CpuVisible);
    pOutPass->visibleClusterHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuVisibleCluster) * MeshPassMaxVisibleClusters,
                                                    GfxMemoryType::GpuOnly);
    ok = ok && (pOutPass->meshDataHeap.pCpu != nullptr) && (pOutPass->visibleClusterHeap.gpuAddress != 0u);
    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        pOutPass->frameHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameConstants), GfxMemoryType::CpuVisible);
        ok = ok && (pOutPass->frameHeaps[i].pCpu != nullptr);
    }

    if (!ok)
    {
        meshPassDestroy(pOutPass);
    }
    return ok;
}

static bool createPsos(GfxDevice *pDevice, const MeshPassShaders &shaders, MeshPassPsos *pOutPsos)
{
    GfxColorTargetDesc visibilityTarget{};
    visibilityTarget.format = VisibilityFormat;
    visibilityTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc visibilityDesc{};
    visibilityDesc.mesh = shaders.visibilityMesh;
    visibilityDesc.fragment = shaders.visibilityFragment;
    visibilityDesc.pColorTargets = &visibilityTarget;
    visibilityDesc.colorTargetCount = 1u;
    visibilityDesc.depthMode = GfxDepthMode::ReadWrite;
    visibilityDesc.cullMode = GfxCullMode::Clockwise;

    MeshPassPsos psos{};
    psos.pClusterCull = gfxCreateComputePso(pDevice, &shaders.clusterCull);
    psos.pVisibility = gfxCreateGraphicsPso(pDevice, &visibilityDesc);
    psos.pShade = gfxCreateComputePso(pDevice, &shaders.visibilityShade);
    if ((psos.pClusterCull == nullptr) || (psos.pVisibility == nullptr) || (psos.pShade == nullptr))
    {
        destroyPsos(&psos);
        return false;
    }

    *pOutPsos = psos;
    return true;
}

static void destroyPsos(MeshPassPsos *pPsos)
{
    gfxDestroyPso(pPsos->pClusterCull);
    gfxDestroyPso(pPsos->pVisibility);
    gfxDestroyPso(pPsos->pShade);
    *pPsos = MeshPassPsos{};
}

void meshPassDestroy(MeshPass *pPass)
{
    if (pPass == nullptr)
    {
        return;
    }

    destroyTargets(pPass);
    for (u32 i = 0u; i < pPass->meshCount; i += 1u)
    {
        gfxDestroyGpuHeap(&pPass->meshes[i].geometryHeap);
    }
    pPass->meshCount = 0u;
    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pPass->frameHeaps[i]);
    }
    gfxDestroyGpuHeap(&pPass->visibleClusterHeap);
    gfxDestroyGpuHeap(&pPass->meshDataHeap);
    destroyPsos(&pPass->psos);
    pPass->pDevice = nullptr;
}

bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath)
{
    if ((pPass == nullptr) || (pPass->pDevice == nullptr) || (pMeshPath == nullptr))
    {
        return false;
    }
    if (pPass->meshCount >= MeshPassMaxMeshes)
    {
        platformLogError("Too many meshes.");
        return false;
    }

    MeshPassMesh mesh{};
    GpuMeshData meshData{};
    if (!loadMesh(pPass->pDevice, pMeshPath, &mesh, &meshData))
    {
        gfxDestroyGpuHeap(&mesh.geometryHeap);
        return false;
    }

    asMeshData(pPass->meshDataHeap.pCpu)[pPass->meshCount] = meshData;
    mesh.meshDataAddress = pPass->meshDataHeap.gpuAddress + (pPass->meshCount * sizeof(GpuMeshData));
    pPass->meshes[pPass->meshCount] = mesh;
    pPass->meshCount += 1u;
    return true;
}

static bool loadMesh(GfxDevice *pDevice, const char *pMeshPath, MeshPassMesh *pOutMesh, GpuMeshData *pOutMeshData)
{
    u64 fileSizeBytes = 0u;
    if ((platformGetFileSize(pMeshPath, &fileSizeBytes) != PlatformResult::Success) ||
        (fileSizeBytes < sizeof(AssetMeshHeader)))
    {
        platformLogError("Cannot read the cooked mesh file.");
        return false;
    }

    // Reading straight into staging memory avoids an extra copy of the whole mesh.
    GfxGpuHeap stagingHeap = gfxCreateGpuHeap(pDevice, fileSizeBytes, GfxMemoryType::CpuVisible);
    if (stagingHeap.pCpu == nullptr)
    {
        platformLogError("Failed to allocate mesh staging memory.");
        return false;
    }

    u8 *pFileBytes = nullptr;
    u64 readSizeBytes = 0u;
    bool ok = platformReadEntireFile(pMeshPath, stagingHeap.pCpu, stagingHeap.sizeBytes, 1u, &pFileBytes,
                                     &readSizeBytes) == PlatformResult::Success;
    if (ok && (readSizeBytes >= sizeof(AssetMeshHeader)))
    {
        const AssetMeshHeader header = *asMeshHeader(pFileBytes);
        ok = validateMeshHeader(header, readSizeBytes);
        if (!ok)
        {
            platformLogError("Invalid or outdated .meshbin; recook it with meshcook.");
        }
        else if (header.meshletCount > MeshPassMaxVisibleClusters)
        {
            platformLogError("The mesh has more meshlets than the visible cluster list can hold.");
            ok = false;
        }
        else
        {
            ok = uploadPayload(pDevice, &stagingHeap, header.blob, &pOutMesh->geometryHeap);
        }

        if (ok)
        {
            // File offsets become addresses by rebasing them from the payload start to the heap start.
            const u64 baseAddress = pOutMesh->geometryHeap.gpuAddress - header.blob.payloadOffsetBytes;
            pOutMeshData->verticesBda = baseAddress + header.verticesOffsetBytes;
            pOutMeshData->meshletVerticesBda = baseAddress + header.meshletVerticesOffsetBytes;
            pOutMeshData->meshletTrianglesBda = baseAddress + header.meshletTrianglesOffsetBytes;
            pOutMeshData->meshletsBda = baseAddress + header.meshletsOffsetBytes;
            pOutMeshData->clusterLodsBda = baseAddress + header.clusterLodsOffsetBytes;
            pOutMeshData->lodGroupsBda = baseAddress + header.lodGroupsOffsetBytes;
            pOutMesh->meshletCount = header.meshletCount;
            pOutMesh->sourceTriangleCount = header.sourceTriangleCount;
            pOutMesh->lodLevelCount = header.lodLevelCount;
            pOutMesh->boundsCenter = glm::vec3(header.boundsCenter[0], header.boundsCenter[1], header.boundsCenter[2]);
            pOutMesh->boundsRadius = header.boundsRadius;
        }
    }
    else
    {
        platformLogError("Failed to read the cooked mesh file.");
        ok = false;
    }

    gfxDestroyGpuHeap(&stagingHeap);
    return ok;
}

// Checks sizes and offsets only; meshcook has already validated every index.
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes)
{
    return assetValidateBlobHeader(&header.blob, AssetMagicMesh, AssetFormatVersionMesh,
                                   static_cast<u32>(sizeof(AssetMeshHeader)), fileSizeBytes) &&
           (header.meshletCount > 0u) && (header.lodGroupCount > 0u) &&
           isSectionValid(header.blob, header.verticesOffsetBytes, header.vertexCount, sizeof(GpuVertex)) &&
           isSectionValid(header.blob, header.meshletVerticesOffsetBytes, header.meshletVertexCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletTrianglesOffsetBytes, header.meshletTriangleCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletsOffsetBytes, header.meshletCount, sizeof(GpuMeshlet)) &&
           isSectionValid(header.blob, header.clusterLodsOffsetBytes, header.meshletCount, sizeof(GpuClusterLod)) &&
           isSectionValid(header.blob, header.lodGroupsOffsetBytes, header.lodGroupCount, sizeof(GpuLodGroup));
}

static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes)
{
    const u64 payloadEndBytes = blob.payloadOffsetBytes + blob.payloadSizeBytes;
    return ((offsetBytes % AssetGpuAlignmentBytes) == 0u) &&
           (offsetBytes >= blob.payloadOffsetBytes) &&
           (offsetBytes <= payloadEndBytes) &&
           ((count * strideBytes) <= (payloadEndBytes - offsetBytes));
}

static bool uploadPayload(GfxDevice *pDevice, const GfxGpuHeap *pStagingHeap, const AssetBlobHeader &blob,
                          GfxGpuHeap *pOutHeap)
{
    *pOutHeap = gfxCreateGpuHeap(pDevice, blob.payloadSizeBytes, GfxMemoryType::GpuOnly);
    GfxCommandPool *pPool = gfxCreateCommandPool(pDevice);
    GfxTimelineSemaphore *pTimeline = gfxCreateTimelineSemaphore(pDevice, 0u);
    GfxCommandBuffer *pCommands = gfxBeginCommands(pPool);

    bool ok = (pOutHeap->gpuAddress != 0u) && (pTimeline != nullptr) && (pCommands != nullptr);
    if (ok)
    {
        gfxCopyGpuHeap(pCommands, pOutHeap, 0u, pStagingHeap, blob.payloadOffsetBytes, blob.payloadSizeBytes);
        gfxEndCommands(pCommands);

        GfxSubmitDesc submitDesc{};
        submitDesc.ppCommands = &pCommands;
        submitDesc.commandCount = 1u;
        submitDesc.completion.pSemaphore = pTimeline;
        submitDesc.completion.value = 1u;
        ok = gfxSubmit(pDevice, &submitDesc) == GfxResult::Success;
        if (ok)
        {
            gfxWaitTimeline(submitDesc.completion);
        }
    }

    if (!ok)
    {
        platformLogError("Failed to upload the mesh to VRAM.");
    }
    gfxDestroyTimelineSemaphore(pTimeline);
    gfxDestroyCommandPool(pPool);
    return ok;
}

bool meshPassSetShaders(MeshPass *pPass, const MeshPassShaders *pShaders)
{
    if ((pPass == nullptr) || (pShaders == nullptr))
    {
        return false;
    }

    MeshPassPsos newPsos{};
    if (!createPsos(pPass->pDevice, *pShaders, &newPsos))
    {
        return false;
    }

    destroyPsos(&pPass->psos);
    pPass->psos = newPsos;
    return true;
}

bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent)
{
    if ((pPass == nullptr) || (pCommands == nullptr))
    {
        return false;
    }

    destroyTargets(pPass);

    GfxTextureDesc visibilityDesc{};
    visibilityDesc.format = VisibilityFormat;
    visibilityDesc.extent = extent;
    visibilityDesc.usage = GfxTextureUsageColorTarget | GfxTextureUsageSampled;
    pPass->pVisibilityTarget = gfxCreateTexture(pPass->pDevice, pCommands, &visibilityDesc);

    // Sampled so that the depth pyramid for occlusion culling can be built from it.
    GfxTextureDesc depthDesc{};
    depthDesc.format = GfxFormat::D32Float;
    depthDesc.extent = extent;
    depthDesc.usage = GfxTextureUsageDepthTarget | GfxTextureUsageSampled;
    pPass->pDepthTarget = gfxCreateTexture(pPass->pDevice, pCommands, &depthDesc);

    GfxTextureDesc colorDesc{};
    colorDesc.format = ColorFormat;
    colorDesc.extent = extent;
    colorDesc.usage = GfxTextureUsageStorage | GfxTextureUsageBlitSource;
    pPass->pColorTarget = gfxCreateTexture(pPass->pDevice, pCommands, &colorDesc);

    if ((pPass->pVisibilityTarget == nullptr) || (pPass->pDepthTarget == nullptr) || (pPass->pColorTarget == nullptr))
    {
        platformLogError("Failed to create the mesh pass render targets.");
        destroyTargets(pPass);
        return false;
    }
    pPass->targetExtent = extent;
    return true;
}

static void destroyTargets(MeshPass *pPass)
{
    gfxDestroyTexture(pPass->pVisibilityTarget);
    gfxDestroyTexture(pPass->pDepthTarget);
    gfxDestroyTexture(pPass->pColorTarget);
    pPass->pVisibilityTarget = nullptr;
    pPass->pDepthTarget = nullptr;
    pPass->pColorTarget = nullptr;
    pPass->targetExtent = glm::uvec2(0u);
}

const GfxRenderView *meshPassRender(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc *pDesc)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) || (pPass->pColorTarget == nullptr) ||
        (pDesc->frameSlot >= MeshPassFrameSlots) || (pDesc->instanceCount > MeshPassMaxInstances))
    {
        return nullptr;
    }

    u32 meshletCounts[MeshPassMaxInstances];
    const u32 instanceCount = writeFrameConstants(pPass, *pDesc, meshletCounts);
    cullClusters(*pPass, pCommands, pDesc->frameSlot, meshletCounts, instanceCount);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageIndirect | GfxStageGeometry | GfxStageCompute);
    drawVisibility(*pPass, pCommands, pDesc->frameSlot, GfxLoadOp::Clear);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp + 1u);
    gfxBarrier(pCommands, GfxStageRaster, GfxStageCompute);
    shadeVisibility(*pPass, pCommands, pDesc->frameSlot);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp + 2u);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageBlit | GfxStageHost);
    return pPass->pColorTarget;
}

// Returns the number of instances written. The frame heap is write-combined, so reading anything back from it stalls
// for microseconds; the meshlet count of every written instance is returned in pOutMeshletCounts instead.
static u32 writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc, u32 *pOutMeshletCounts)
{
    const GfxGpuHeap &frameHeap = pPass->frameHeaps[desc.frameSlot];
    FrameConstants *pConstants = asFrameConstants(frameHeap.pCpu);

    u32 instanceCount = 0u;
    u32 clusterCount = 0u;
    for (u32 i = 0u; i < desc.instanceCount; i += 1u)
    {
        const MeshPassInstance &instance = desc.pInstances[i];
        if (instance.meshIndex >= pPass->meshCount)
        {
            continue;
        }

        // Culling appends without a bounds check, so the list must be able to hold every cluster.
        const MeshPassMesh &mesh = pPass->meshes[instance.meshIndex];
        if (mesh.meshletCount > (MeshPassMaxVisibleClusters - clusterCount))
        {
            break;
        }
        clusterCount += mesh.meshletCount;

        GpuClusterCullParams cullParams{};
        cullParams.passParamsBda = frameHeap.gpuAddress + offsetof(FrameConstants, params);
        cullParams.instanceIndex = instanceCount;
        pConstants->cullParams[instanceCount] = cullParams;
        pConstants->instances[instanceCount] = buildInstance(mesh, instance, desc.cameraPosition);
        pOutMeshletCounts[instanceCount] = mesh.meshletCount;
        instanceCount += 1u;
    }

    GpuClusterDrawArgs drawArgs{};
    drawArgs.groupCountX = GpuClusterGridWidth;
    drawArgs.groupCountZ = 1u;
    pConstants->drawArgs = drawArgs;

    GpuMeshPassParams params{};
    params.instancesBda = frameHeap.gpuAddress + offsetof(FrameConstants, instances);
    params.visibleClustersBda = pPass->visibleClusterHeap.gpuAddress;
    params.drawArgsBda = frameHeap.gpuAddress + offsetof(FrameConstants, drawArgs);
    params.shadingMode = desc.shadingMode;
    params.visibilityTextureIndex = gfxGetSampledIndex(pPass->pVisibilityTarget);
    params.outputTextureIndex = gfxGetStorageIndex(pPass->pColorTarget);
    writeViewParams(*pPass, desc, &params);
    pConstants->params = params;
    return instanceCount;
}

static void writeViewParams(const MeshPass &pass, const MeshPassDrawDesc &desc, GpuMeshPassParams *pOutParams)
{
    const glm::mat4 rows = glm::transpose(desc.relativeToClip);
    for (glm::length_t row = 0; row < 4; row += 1)
    {
        pOutParams->relativeToClip[row] = toGpuFloat4(rows[row]);
    }

    // Gribb-Hartmann planes. Reverse-Z puts the near plane at z = w, and there is no far plane.
    const glm::vec4 planes[] = { rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1],
                                 rows[3] - rows[2] };
    static_assert(ARRAY_COUNT(planes) == ARRAY_COUNT(pOutParams->frustumPlanes), "Frustum plane count mismatch.");
    for (u32 i = 0u; i < ARRAY_COUNT(planes); i += 1u)
    {
        pOutParams->frustumPlanes[i] = toGpuFloat4(planes[i] / glm::length(glm::vec3(planes[i])));
    }

    // Unprojecting (x, y, 1, 1) gives a point on the near plane, whose xyz is the view ray scaled by a constant.
    const glm::dmat4 clipToRelative = glm::inverse(glm::dmat4(desc.relativeToClip));
    const glm::dvec4 rayPerPixelX = clipToRelative[0] * (2.0 / static_cast<f64>(pass.targetExtent.x));
    const glm::dvec4 rayPerPixelY = clipToRelative[1] * (2.0 / static_cast<f64>(pass.targetExtent.y));
    const glm::dvec4 rayAtOrigin = clipToRelative[2] + clipToRelative[3] - clipToRelative[0] - clipToRelative[1];
    pOutParams->pixelToRelative[0] = toGpuFloat4(glm::vec4(rayPerPixelX));
    pOutParams->pixelToRelative[1] = toGpuFloat4(glm::vec4(rayPerPixelY));
    pOutParams->pixelToRelative[2] = toGpuFloat4(glm::vec4(rayAtOrigin));

    pOutParams->viewportWidth = pass.targetExtent.x;
    pOutParams->viewportHeight = pass.targetExtent.y;

    // The view rotation keeps lengths, so the second row still has the length of the projection's y scale. The third
    // row holds only the near plane distance.
    const f32 projectionScaleY = glm::length(glm::vec3(rows[1]));
    const f32 pixelsAtUnitDistance = projectionScaleY * 0.5f * static_cast<f32>(pass.targetExtent.y);
    pOutParams->lodErrorPerDistance = desc.lodErrorPixels / pixelsAtUnitDistance;
    pOutParams->nearPlaneDistance = rows[2].w;
}

static GpuInstanceData buildInstance(const MeshPassMesh &mesh, const MeshPassInstance &instance,
                                     const glm::dvec3 &cameraPosition)
{
    // Subtracting in double precision keeps vertices stable far away from the world origin.
    const glm::vec3 relativePosition = glm::vec3(instance.position - cameraPosition);
    glm::mat4 localToRelative = glm::mat4(instance.rotation);
    localToRelative[3] = glm::vec4(relativePosition, 1.0f);
    const glm::mat4 rows = glm::transpose(localToRelative);

    GpuInstanceData data{};
    for (glm::length_t row = 0; row < 3; row += 1)
    {
        data.localToRelative[row] = toGpuFloat4(rows[row]);
    }
    data.meshBda = mesh.meshDataAddress;
    data.meshletCount = mesh.meshletCount;
    return data;
}

static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, const u32 *pMeshletCounts,
                         u32 instanceCount)
{
    const GfxGpuHeap &frameHeap = pass.frameHeaps[frameSlot];

    gfxBeginLabel(pCommands, "clusterCull");
    gfxBindPso(pCommands, pass.psos.pClusterCull);
    for (u32 i = 0u; i < instanceCount; i += 1u)
    {
        const u64 rootAddress = frameHeap.gpuAddress + offsetof(FrameConstants, cullParams) +
                                (i * sizeof(GpuClusterCullParams));
        const u32 groupCount = (pMeshletCounts[i] + GpuCullGroupSize - 1u) / GpuCullGroupSize;
        gfxDispatch(pCommands, rootAddress, glm::uvec3(groupCount, 1u, 1u));
    }
    gfxEndLabel(pCommands);
}

// The first culling phase of a frame clears the targets; later phases load them and add to the same image.
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, GfxLoadOp loadOp)
{
    GfxColorAttachment visibilityAttachment{};
    visibilityAttachment.pRenderView = pass.pVisibilityTarget;
    visibilityAttachment.load = loadOp;
    visibilityAttachment.store = GfxStoreOp::Store;
    visibilityAttachment.clearUint = glm::uvec4(GpuInvalidCluster);

    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pass.pDepthTarget;
    depthAttachment.load = loadOp;
    depthAttachment.store = GfxStoreOp::Store;
    depthAttachment.clear = 0.0f;

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &visibilityAttachment;
    renderingDesc.colorCount = 1u;
    renderingDesc.pDepth = &depthAttachment;

    const GfxGpuHeap &frameHeap = pass.frameHeaps[frameSlot];
    gfxBeginLabel(pCommands, "visibility");
    gfxBeginRendering(pCommands, &renderingDesc);
    gfxBindPso(pCommands, pass.psos.pVisibility);
    gfxDrawMeshTasksIndirect(pCommands, frameHeap.gpuAddress + offsetof(FrameConstants, params), &frameHeap,
                             offsetof(FrameConstants, drawArgs));
    gfxEndRendering(pCommands);
    gfxEndLabel(pCommands);
}

static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const glm::uvec2 tileCount = (pass.targetExtent + (GpuShadeTileSize - 1u)) / GpuShadeTileSize;
    gfxBeginLabel(pCommands, "visibilityShade");
    gfxBindPso(pCommands, pass.psos.pShade);
    gfxDispatch(pCommands, pass.frameHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, params),
                glm::uvec3(tileCount, 1u));
    gfxEndLabel(pCommands);
}

MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot)
{
    if ((pPass == nullptr) || (frameSlot >= MeshPassFrameSlots) || (pPass->frameHeaps[frameSlot].pCpu == nullptr))
    {
        return MeshPassCounters{};
    }

    const GpuClusterDrawArgs drawArgs = asFrameConstants(pPass->frameHeaps[frameSlot].pCpu)->drawArgs;
    MeshPassCounters counters{};
    counters.clusterCount = drawArgs.clusterCount;
    counters.triangleCount = drawArgs.triangleCount;
    return counters;
}

// Reinterpret file and mapped GPU heap bytes as typed ABI structs.
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes)
{
    return reinterpret_cast<const AssetMeshHeader*>(pBytes);
}

static FrameConstants *asFrameConstants(u8 *pBytes)
{
    return reinterpret_cast<FrameConstants*>(pBytes);
}

static GpuMeshData *asMeshData(u8 *pBytes)
{
    return reinterpret_cast<GpuMeshData*>(pBytes);
}

static GpuFloat4 toGpuFloat4(const glm::vec4 &value)
{
    return GpuFloat4{ value.x, value.y, value.z, value.w };
}
